# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for raye-store-windows, without network or a Windows program."""
import hashlib
import importlib.machinery
import importlib.util
import io
import json
import os
import pathlib
import subprocess
import tempfile
import unittest
import urllib.request
import zipfile

HELPER = pathlib.Path(__file__).resolve().parent.parent / "src" / "raye-store-windows"
loader = importlib.machinery.SourceFileLoader("raye_store_windows", str(HELPER))
spec = importlib.util.spec_from_loader("raye_store_windows", loader)
rsw = importlib.util.module_from_spec(spec)
loader.exec_module(rsw)

PAYLOAD = b"MZ a pretend installer"
GOOD = hashlib.sha256(PAYLOAD).hexdigest()


class FakeResponse(io.BytesIO):
    def __init__(self, data):
        super().__init__(data)
        self.headers = {"Content-Length": str(len(data))}

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()


class FakeOpener:
    def __init__(self, data):
        self.data = data
        self.urls = []

    def open(self, request, timeout=0):
        self.urls.append(request)
        return FakeResponse(self.data)


def program(sha=GOOD, size=len(PAYLOAD), file="winrar-x64-723.exe"):
    return {"profile": "winrar", "name": "WinRAR",
            "installer": {"url": "https://example.org/" + file, "file": file, "size": size, "sha256": sha}}


def zipped(members, inner="Install_tool_1_0.exe", payload=PAYLOAD):
    """a maker's zip around its setup, and the list entry for it"""
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as z:
        for name, data in members.items():
            z.writestr(name, data)
    data = buf.getvalue()
    p = program(sha=hashlib.sha256(data).hexdigest(), size=len(data), file="Install_tool_1_0.zip")
    p["installer"]["unpack"] = {"file": inner, "size": len(payload), "sha256": hashlib.sha256(payload).hexdigest()}
    return p, data


class Runner:
    """Stands in for the runner and raye-windows: records what was run,
    and has the space hold a program once the setup ran."""

    def __init__(self, installs=True, rc=0, prepare_rc=0, writes=None, sizes=(1000,)):
        self.installs = installs
        # how many bytes each run of the setup leaves (the last one repeats)
        self.sizes = list(sizes)
        self.rc = rc
        self.prepare_rc = prepare_rc
        # a file the setup leaves in the space, under drive_c
        self.writes = writes
        self.calls = []
        self.seen_file = None
        self.uninstalled = []

    def popen(self, argv, **kw):
        self.calls.append(argv)
        if argv[1] == "--space":
            self.prepared = argv
            return Done(self.prepare_rc)
        self.env = kw.get("env") or {}
        if self.writes:
            made = pathlib.Path(rsw.space_dir("winrar"), "drive_c", self.writes)
            made.parent.mkdir(parents=True, exist_ok=True)
            size = self.sizes.pop(0) if len(self.sizes) > 1 else self.sizes[0]
            made.write_bytes(b"MZ".ljust(size, b"\0"))
        self.seen_file = (os.path.basename(argv[1]), open(argv[1], "rb").read())
        self.ran = True
        return Done(self.rc)

    def __call__(self, argv, **kw):
        self.calls.append(argv)
        if argv[1] == "list":
            ran = getattr(self, "ran", False)
            found = [{"key": "WinRAR archiver", "name": "WinRAR", "removable": True}] if ran and self.installs else []
            return subprocess.CompletedProcess(argv, 0, json.dumps(found), "")
        if argv[1] == "uninstall":
            self.uninstalled.append(argv[3])
            return subprocess.CompletedProcess(argv, 0, "{}", "")
        raise AssertionError(argv)


class Done:
    def __init__(self, rc):
        self.rc = rc

    def wait(self, timeout=None):
        return self.rc


class Slow:
    """a setup that takes a few ticks, writing as it goes"""

    def __init__(self, ticks, rc=0):
        self.ticks = ticks
        self.rc = rc

    def wait(self, timeout=None):
        if self.ticks:
            self.ticks -= 1
            raise subprocess.TimeoutExpired("setup", timeout)
        return self.rc


class Quiet:
    def __enter__(self):
        self.old = rsw.say
        rsw.say = lambda line: None

    def __exit__(self, *exc):
        rsw.say = self.old


class TestWindowsHelper(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        os.environ["XDG_CACHE_HOME"] = self.tmp.name
        os.environ["XDG_DATA_HOME"] = os.path.join(self.tmp.name, "data")

    def tearDown(self):
        self.tmp.cleanup()

    def test_runs_the_checked_installer_under_its_own_name(self):
        run = Runner()
        with Quiet():
            rc = rsw.install("winrar", program(), run=run, popen=run.popen, opener=FakeOpener(PAYLOAD))
        self.assertEqual(rc, 0)
        self.assertEqual(run.seen_file, ("winrar-x64-723.exe", PAYLOAD))
        self.assertEqual(run.calls[-1], [rsw.TOOL, "list", "winrar", "--json"])

    def test_nothing_runs_when_the_hash_differs(self):
        run = Runner()
        with Quiet(), self.assertRaises(ValueError):
            rsw.install("winrar", program(size=len(PAYLOAD) + 1), run=run, popen=run.popen, opener=FakeOpener(PAYLOAD + b"!"))
        self.assertEqual(run.calls, [])

    def test_bigger_than_the_list_says(self):
        run = Runner()
        with Quiet(), self.assertRaises(ValueError):
            rsw.install("winrar", program(size=4), run=run, popen=run.popen, opener=FakeOpener(PAYLOAD))
        self.assertEqual(run.calls, [])

    def test_installer_is_not_kept(self):
        with Quiet():
            run = Runner()
            rsw.install("winrar", program(), run=run, popen=run.popen, opener=FakeOpener(PAYLOAD))
        left = [f for _, _, fs in os.walk(self.tmp.name) for f in fs]
        self.assertEqual(left, [])

    def test_setup_closed_without_installing(self):
        with Quiet():
            run = Runner(installs=False)
            rc = rsw.install("winrar", program(), run=run, popen=run.popen, opener=FakeOpener(PAYLOAD))
        self.assertEqual(rc, 1)

    def test_remove_leaves_plugins_and_drivers(self):
        run = Runner()
        def shared(argv, **kw):
            if argv[1] == "list":
                rows = [{"key": n, "name": n} for n in ("FL Studio ASIO", "FL Studio 2026", "Supermassive")]
                return subprocess.CompletedProcess(argv, 0, json.dumps(rows), "")
            return run(argv, **kw)
        with Quiet():
            self.assertEqual(rsw.remove("fl-studio", run=shared, catalog=HELPER.parents[1] / "data/windows-programs.json"), 0)
        self.assertEqual(run.uninstalled, ["FL Studio 2026"])

    def test_remove_uninstalls_what_the_space_holds(self):
        run = Runner()
        run.ran = True
        with Quiet():
            self.assertEqual(rsw.remove("winrar", run=run, catalog=HELPER.parents[1] / "data/windows-programs.json"), 0)
        self.assertEqual(run.uninstalled, ["WinRAR archiver"])

    def test_tiktok_live_studio_installs_in_one_click(self):
        # TikTok's page hands its downloader out without an account
        # (checked 2026-12-16): the Store fetches that exact file
        p = rsw.entry_for("tiktok-live-studio", HELPER.parents[1] / "data/windows-programs.json")
        inst = p["installer"]
        self.assertEqual(inst["url"], "https://www.tiktok.com/tos-live-studio/releases/882541617/"
                         "0.0.1/win32-x64/tiktok_live_studio_downloader-v0.0.1.exe")
        self.assertEqual(inst["sha256"], "f993ac107328a20ea010871fd0c4d1eee22842799b7bd88b2bec533bfe4248c6")
        self.assertEqual(inst["size"], 4101888)
        self.assertNotIn("download", p)

    def test_catalog_entries(self):
        path = os.path.join(self.tmp.name, "w.json")
        with open(path, "w") as f:
            json.dump({"programs": [program(), {"profile": "steam", "name": "Steam", "native": "com.valvesoftware.Steam"},
                                    dict(program(file="../x.exe"), profile="bad"),
                                    dict(program(sha="12"), profile="short"),
                                    {"profile": "live", "name": "Live", "download": {"page": "https://example.org/get", "file": "live.exe"}}]}, f)
        self.assertEqual(rsw.entry_for("winrar", path)["name"], "WinRAR")
        for space, error in (("steam", ValueError), ("bad", ValueError), ("short", ValueError), ("bash", LookupError)):
            with self.assertRaises(error):
                rsw.entry_for(space, path)
        # its maker hands the setup out on its own page: nothing to download here
        with self.assertRaisesRegex(ValueError, "maker's own page"):
            rsw.entry_for("live", path)

    def test_progress_lines(self):
        lines = []
        dest = os.path.join(self.tmp.name, "x.exe")
        rsw.download(program()["installer"], dest, opener=FakeOpener(PAYLOAD), report=lines.append)
        self.assertIn("progress 100", lines)
        self.assertIn("bytes %d %d" % (len(PAYLOAD), len(PAYLOAD)), lines)

    def test_download_looks_like_a_browser(self):
        opener = FakeOpener(PAYLOAD)
        rsw.download(program()["installer"], os.path.join(self.tmp.name, "x.exe"), opener=opener, report=lambda _: None)
        request = opener.urls[0]
        self.assertEqual(request.full_url, "https://example.org/winrar-x64-723.exe")
        agent = request.get_header("User-agent") or ""
        self.assertTrue(agent.startswith("Mozilla/5.0"), agent)
        self.assertNotIn("Python", agent)
        # the agent follows the redirects (GitHub, the makers' mirrors)
        moved = rsw.HttpsOnly().redirect_request(request, None, 302, "Found", {}, "https://mirror.example.org/x.exe")
        self.assertEqual(moved.get_header("User-agent"), agent)

    def test_quiet_setup_gets_its_switches(self):
        run = Runner()
        p = program()
        p["installer"]["silent"] = ["/S"]
        lines = []
        old, rsw.say = rsw.say, lines.append
        try:
            self.assertEqual(rsw.install("winrar", p, run=run, popen=run.popen, opener=FakeOpener(PAYLOAD)), 0)
        finally:
            rsw.say = old
        setup = run.calls[0]
        self.assertEqual(setup[0], rsw.RUNNER)
        self.assertEqual(setup[2:], ["--args", "/S"])
        # what is left once it ends is stopped, so the registry is written
        self.assertEqual(run.env.get("RAYE_WINDOWS_SETTLE_END"), "stop")
        self.assertLessEqual(int(run.env["RAYE_WINDOWS_SETTLE"]), 5)
        self.assertIn("phase installing", lines)
        self.assertNotIn("phase setup", lines)
        self.assertEqual(lines[-1], "progress 100")

    def inspector(self, answer):
        """A raye-windows-inspect that prints this JSON."""
        path = os.path.join(self.tmp.name, "inspect")
        with open(path, "w") as f:
            f.write("#!/bin/sh\ncat <<'END'\n%s\nEND\n" % answer)
        os.chmod(path, 0o755)
        return path

    def install_with_inspector(self, answer):
        run = Runner()
        lines = []
        old, oldi, rsw.say = rsw.say, rsw.INSPECT, lines.append
        rsw.INSPECT = self.inspector(answer)
        try:
            rsw.install("winrar", program(), run=run, popen=run.popen, opener=FakeOpener(PAYLOAD))
        finally:
            rsw.say, rsw.INSPECT = old, oldi
        return run, lines

    # a setup the list gives no switches for: raye-windows-inspect reads
    # which installer made it (NSIS, Inno...) and the switches it takes
    def test_setup_without_listed_switches_takes_the_ones_inspect_reads(self):
        run, lines = self.install_with_inspector('{"kind": "installer", "installer": "nsis", "quiet": ["/S"]}')
        self.assertEqual(run.calls[0][2:], ["--args", "/S"])
        self.assertIn("phase installing", lines)
        self.assertNotIn("phase setup", lines)

    # TikTok's downloader is NSIS, but /S makes it end at once with nothing
    # installed (measured 2026-12-16): "silent": [] says "open its window"
    def test_an_empty_list_of_switches_means_none(self):
        run = Runner()
        lines = []
        prog = program()
        prog["installer"]["silent"] = []
        old, oldi, rsw.say = rsw.say, rsw.INSPECT, lines.append
        rsw.INSPECT = self.inspector('{"kind": "installer", "installer": "nsis", "quiet": ["/S"]}')
        try:
            rsw.install("winrar", prog, run=run, popen=run.popen, opener=FakeOpener(PAYLOAD))
        finally:
            rsw.say, rsw.INSPECT = old, oldi
        self.assertEqual(len(run.calls[0]), 2)
        self.assertIn("phase setup", lines)

    def test_inspected_switches_that_look_wrong_are_not_used(self):
        run, lines = self.install_with_inspector('{"installer": "nsis", "quiet": ["/S; rm -rf ~"]}')
        self.assertEqual(len(run.calls[0]), 2)
        self.assertIn("phase setup", lines)
        run, lines = self.install_with_inspector('{"installer": "unknown", "quiet": []}')
        self.assertEqual(len(run.calls[0]), 2)
        run, lines = self.install_with_inspector('not json')
        self.assertEqual(len(run.calls[0]), 2)

    def test_setup_without_switches_opens_its_window(self):
        run = Runner()
        lines = []
        old, oldi, rsw.say = rsw.say, rsw.INSPECT, lines.append
        rsw.INSPECT = os.path.join(self.tmp.name, "no-inspect")
        try:
            rsw.install("winrar", program(), run=run, popen=run.popen, opener=FakeOpener(PAYLOAD))
        finally:
            rsw.say, rsw.INSPECT = old, oldi
        self.assertEqual(len(run.calls[0]), 2)
        self.assertIn("phase setup", lines)
        # a program a setup starts at the end is not stopped
        self.assertNotIn("RAYE_WINDOWS_SETTLE_END", run.env)

    def test_odd_switches_or_folders_are_refused(self):
        path = os.path.join(self.tmp.name, "w.json")
        for key, value in (("silent", ["/S; rm -rf ~"]), ("silent", "/S"), ("silent", ["/D=C:\\x"]),
                           ("folder", "../../.ssh"), ("folder", "/etc")):
            p = program()
            p["installer"][key] = value
            with open(path, "w") as f:
                json.dump({"programs": [p]}, f)
            with self.assertRaises(ValueError, msg=value):
                rsw.entry_for("winrar", path)
        p = program()
        p["installer"].update(silent=["/S", "/VERYSILENT", "/SP-", "/qn", "-silent"], folder="Program Files/WinRAR")
        with open(path, "w") as f:
            json.dump({"programs": [p]}, f)
        self.assertEqual(rsw.entry_for("winrar", path)["name"], "WinRAR")
        p["installer"]["folder"] = ["Program Files/Image-Line", "Program Files (x86)/Microsoft"]
        with open(path, "w") as f:
            json.dump({"programs": [p]}, f)
        self.assertEqual(rsw.entry_for("winrar", path)["name"], "WinRAR")

    def test_progress_while_the_setup_writes(self):
        written = iter([0, 300, 600, 600, 600, 600, 600, 600, 2000])
        clock = iter(range(100))
        lines = []
        rc = rsw.watch_setup(Slow(9), "/x", 1000, report=lines.append, tick=0,
                             clock=lambda: next(clock), measure=lambda _: next(written))
        self.assertEqual(rc, 0)
        shown = [int(l.split()[1]) for l in lines]
        self.assertEqual(shown, sorted(shown))      # never goes back
        self.assertIn(30, shown)
        self.assertIn(60, shown)
        self.assertGreater(shown[-2], 60)           # crept on while nothing moved
        self.assertLessEqual(shown[-2], 68)         # but not far
        self.assertEqual(shown[-1], 99)             # never says done before it is

    def test_progress_counts_every_folder(self):
        # FL Studio's setup puts a web view in a second folder at the end
        sizes = {"/a": 400, "/b": 300}
        lines = []
        rsw.watch_setup(Slow(1), ["/a", "/b"], 1000, report=lines.append, tick=0,
                        clock=lambda: 0, measure=sizes.get)
        self.assertEqual(lines, ["progress 70"])

    def test_folder_bytes(self):
        d = pathlib.Path(self.tmp.name, "drive_c", "Program Files", "X")
        (d / "sub").mkdir(parents=True)
        (d / "a.exe").write_bytes(b"x" * 100)
        (d / "sub" / "b.dll").write_bytes(b"y" * 50)
        self.assertEqual(rsw.folder_bytes(str(d)), 150)
        self.assertEqual(rsw.folder_bytes(str(d / "missing")), 0)

    def png(self, path, width):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"\x89PNG\r\n\x1a\n" + b"\0\0\0\rIHDR" + width.to_bytes(4, "big") * 2 + b"rest")

    def entry(self, name, target):
        desktop = pathlib.Path(self.tmp.name, "apps", name + ".desktop")
        desktop.parent.mkdir(parents=True, exist_ok=True)
        desktop.write_text("[Desktop Entry]\nIcon=%s\nExec=raye-run-windows --space s --run "
                           "\"C:\\\\Program Files\\\\7-Zip\\\\%s\"\n" % (name, target))
        return str(desktop)

    def test_small_program_icons_get_the_lists_picture(self):
        icons = pathlib.Path(self.tmp.name, "hicolor")
        picture = pathlib.Path(self.tmp.name, "7-zip.png")
        self.png(picture, 128)
        for size in (48, 32):
            self.png(icons / ("%dx%d" % (size, size)) / "apps" / "raye-win-7-zip-fm.png", size)
            self.png(icons / ("%dx%d" % (size, size)) / "apps" / "raye-win-7-zip-help.png", size)
        found = [{"desktopFiles": [self.entry("raye-win-7-zip-fm", "7zFM.exe"),
                                   self.entry("raye-win-7-zip-help", "7-zip.chm")]}]
        program = {"main": "7zFM.exe", "icon": str(picture)}
        placed = rsw.sharpen_icons(program, found, icons=str(icons))
        self.assertEqual(placed, [str(icons / "128x128" / "apps" / "raye-win-7-zip-fm.png")])
        self.assertEqual(rsw.png_size(placed[0]), 128)
        # a program whose own icons are big enough keeps them
        self.png(icons / "256x256" / "apps" / "raye-win-7-zip-help.png", 256)
        program["main"] = "7-zip.chm"
        self.assertEqual(rsw.sharpen_icons(program, found, icons=str(icons)), [])
        # without a main program named, nothing is touched
        self.assertEqual(rsw.sharpen_icons({"icon": str(picture)}, found, icons=str(icons)), [])

    def test_zipped_setup_runs_under_its_own_name(self):
        p, data = zipped({"Install_tool_1_0.exe": PAYLOAD, "readme.txt": b"hi"})
        run = Runner()
        with Quiet():
            rc = rsw.install("winrar", p, run=run, popen=run.popen, opener=FakeOpener(data))
        self.assertEqual(rc, 0)
        self.assertEqual(run.seen_file, ("Install_tool_1_0.exe", PAYLOAD))
        left = [f for _, _, fs in os.walk(self.tmp.name) for f in fs]
        self.assertEqual(left, [])

    def test_zipped_setup_must_match_the_list(self):
        cases = (
            {"Install_tool_1_0.exe": PAYLOAD + b"!"},          # another setup inside
            {"readme.txt": PAYLOAD},                          # not there at all
            {"sub/Install_tool_1_0.exe": PAYLOAD},             # only in a folder
        )
        for members in cases:
            p, data = zipped(members)
            run = Runner()
            with self.subTest(list(members)), Quiet(), self.assertRaises(ValueError):
                rsw.install("winrar", p, run=run, popen=run.popen, opener=FakeOpener(data))
            self.assertEqual(run.calls, [])
        left = [f for _, _, fs in os.walk(self.tmp.name) for f in fs]
        self.assertEqual(left, [])

    def test_zip_entries_in_the_list(self):
        path = os.path.join(self.tmp.name, "w.json")
        p, _ = zipped({})
        with open(path, "w") as f:
            json.dump({"programs": [p]}, f)
        self.assertEqual(rsw.entry_for("winrar", path)["installer"]["unpack"]["file"], "Install_tool_1_0.exe")
        for change in ({"unpack": None}, {"unpack": {"file": "../x.exe", "sha256": "a" * 64}},
                       {"unpack": {"file": "x.exe", "sha256": "12"}}, {"unpack": {"file": "x.zip", "sha256": "a" * 64}}):
            q = json.loads(json.dumps(p))
            q["installer"].update(change)
            if q["installer"]["unpack"] is None:
                del q["installer"]["unpack"]
            with open(path, "w") as f:
                json.dump({"programs": [q]}, f)
            with self.subTest(change), self.assertRaises(ValueError):
                rsw.entry_for("winrar", path)

    def installed_with_lines(self, run, p, opener=None):
        lines = []
        old, rsw.say = rsw.say, lines.append
        try:
            rc = rsw.install("winrar", p, run=run, popen=run.popen, opener=opener or FakeOpener(PAYLOAD), tick=0)
        finally:
            rsw.say = old
        return rc, lines

    def quiet_program(self):
        p = program()
        p["main"] = "WinRAR.exe"
        p["installer"].update(silent=["/S"], folder="Program Files/WinRAR", installed_size=1000)
        return p

    def setups_run(self, run):
        return [c for c in run.calls if c[1] != "--space" and c[0] == rsw.RUNNER]

    def test_a_setup_that_left_files_out_runs_again(self):
        # a setup cut short leaves part of the program (FL Studio without
        # QuickFontCache.dll): the same setup again completes it
        run = Runner(writes="Program Files/WinRAR/WinRAR.exe", sizes=(300, 1000))
        rc, lines = self.installed_with_lines(run, self.quiet_program())
        self.assertEqual(rc, 0)
        self.assertEqual(len(self.setups_run(run)), 2)

    def test_still_missing_files_is_not_called_installed(self):
        run = Runner(writes="Program Files/WinRAR/WinRAR.exe", sizes=(300, 600))
        rc, lines = self.installed_with_lines(run, self.quiet_program())
        self.assertEqual(rc, 1)
        self.assertIn("error setup-stopped", lines)
        self.assertEqual(len(self.setups_run(run)), 2)

    def test_a_rerun_that_adds_nothing_is_taken_as_complete(self):
        # the catalog's size can be off (a part downloaded at install time
        # is newer): the setup run again changes nothing, so it is complete
        run = Runner(writes="Program Files/WinRAR/WinRAR.exe", sizes=(500, 500))
        rc, lines = self.installed_with_lines(run, self.quiet_program())
        self.assertEqual(rc, 0)
        self.assertNotIn("error setup-stopped", lines)

    def test_a_complete_setup_runs_once(self):
        run = Runner(writes="Program Files/WinRAR/WinRAR.exe", sizes=(980,))
        rc, _ = self.installed_with_lines(run, self.quiet_program())
        self.assertEqual(rc, 0)
        self.assertEqual(len(self.setups_run(run)), 1)

    def test_one_bar_from_the_download_to_the_end(self):
        # one bar for the whole install: it never goes back between the
        # steps, and each step is named for the Store
        run = Runner(writes="Program Files/WinRAR/WinRAR.exe")
        rc, lines = self.installed_with_lines(run, self.quiet_program())
        self.assertEqual(rc, 0)
        phases = [l.split()[1] for l in lines if l.startswith("phase ")]
        self.assertEqual(phases, ["downloading", "verifying", "installing", "dependencies"])
        shown = [int(l.split()[1]) for l in lines if l.startswith("progress ")]
        self.assertEqual(shown, sorted(shown), lines)
        self.assertEqual(shown[-1], 100)
        # the download is only the first part of the bar
        at = lines.index("phase verifying")
        self.assertLess(max(int(l.split()[1]) for l in lines[:at] if l.startswith("progress ")), 50)
        # each step starts with where the bar is, so it never empties
        for i, l in enumerate(lines):
            if l.startswith("phase "):
                self.assertTrue(lines[i + 1].startswith("progress "), lines)

    def test_what_the_program_needs_comes_with_the_install(self):
        run = Runner(writes="Program Files/WinRAR/WinRAR.exe")
        rc, _ = self.installed_with_lines(run, self.quiet_program())
        self.assertEqual(rc, 0)
        self.assertEqual(run.prepared, [rsw.RUNNER, "--space", "winrar", "--run",
                                        "C:\\Program Files\\WinRAR\\WinRAR.exe", "--prepare"])

    def test_a_piece_that_could_not_be_fetched_does_not_undo_the_install(self):
        run = Runner(writes="Program Files/WinRAR/WinRAR.exe", prepare_rc=4)
        rc, lines = self.installed_with_lines(run, self.quiet_program())
        self.assertEqual(rc, 0)
        self.assertEqual(lines[-1], "progress 100")

    def test_no_runner_to_prepare_still_installed(self):
        run = Runner(writes="Program Files/WinRAR/WinRAR.exe")
        real = run.popen

        def popen(argv, **kw):
            if argv[1] == "--space":
                raise FileNotFoundError(argv[0])
            return real(argv, **kw)
        lines = []
        old, rsw.say = rsw.say, lines.append
        try:
            rc = rsw.install("winrar", self.quiet_program(), run=run, popen=popen, opener=FakeOpener(PAYLOAD), tick=0)
        finally:
            rsw.say = old
        self.assertEqual(rc, 0)
        self.assertEqual(lines[-1], "progress 100")

    def test_main_program_found_whatever_its_case(self):
        run = Runner(writes="Program Files/WinRAR/winrar.EXE")
        self.installed_with_lines(run, self.quiet_program())
        self.assertEqual(run.prepared[4], "C:\\Program Files\\WinRAR\\winrar.EXE")

    def test_no_main_program_no_extra_step(self):
        run = Runner()
        p = program()
        p["installer"]["silent"] = ["/S"]
        rc, lines = self.installed_with_lines(run, p)
        self.assertEqual(rc, 0)
        self.assertNotIn("phase dependencies", lines)
        self.assertFalse(hasattr(run, "prepared"))

    def test_a_failed_setup_says_what_kind_of_failure(self):
        run = Runner(installs=False, rc=2)
        rc, lines = self.installed_with_lines(run, self.quiet_program())
        self.assertEqual(rc, 1)
        self.assertIn("error setup-stopped", lines)
        run = Runner(installs=False)
        rc, lines = self.installed_with_lines(run, self.quiet_program())
        self.assertIn("error setup-closed", lines)

    def test_error_kinds(self):
        import errno
        import socket
        import urllib.error
        hurt = rsw.Damaged("the download does not match the SHA-256 in the list")
        self.assertIsInstance(hurt, ValueError)
        for exc, kind in ((hurt, "damaged"),
                          (urllib.error.URLError("Name or service not known"), "network"),
                          (urllib.error.HTTPError("https://x", 404, "Not Found", {}, None), "unavailable"),
                          (urllib.error.HTTPError("https://x", 503, "Busy", {}, None), "network"),
                          (socket.timeout("timed out"), "network"),
                          (ConnectionResetError(), "network"),
                          (OSError(errno.ENOSPC, "No space left on device"), "space"),
                          (LookupError("x is not offered by the Store"), "unavailable"),
                          (ValueError("the list has no SHA-256 for x"), "unavailable")):
            self.assertEqual(rsw.error_kind(exc), kind, exc)

    def test_a_damaged_download_is_named(self):
        run = Runner()
        with Quiet(), self.assertRaises(rsw.Damaged):
            rsw.install("winrar", program(size=len(PAYLOAD) + 1), run=run, popen=run.popen,
                        opener=FakeOpener(PAYLOAD + b"!"))

    def test_bad_arguments(self):
        self.assertEqual(rsw.main(["x", "install", "winrar"]), 2)
        self.assertEqual(rsw.main(["x", "install", "windows:../etc"]), 2)
        self.assertEqual(rsw.main(["x", "purge", "windows:winrar"]), 2)



class Sweep(unittest.TestCase):
    """An install cut short (the PC went off, the Store was killed) leaves
    its downloaded installer behind; the next install removes it, unless an
    install still holds it."""

    def test_left_folders_go_held_ones_stay(self):
        import fcntl
        with tempfile.TemporaryDirectory() as tmp:
            cache = pathlib.Path(tmp)
            left = cache / "tmpleft1"
            left.mkdir()
            (left / "flstudio_win64.exe").write_bytes(b"x" * 1000)
            held = cache / "tmpheld1"
            held.mkdir()
            fd = rsw.claim(str(held))
            other = cache / "search-index"
            other.write_text("keep")
            keep_dir = cache / "notmine"
            keep_dir.mkdir()
            try:
                rsw.sweep(str(cache))
                self.assertFalse(left.exists())
                self.assertTrue(held.exists())
                self.assertTrue(other.exists())
                self.assertTrue(keep_dir.exists())
            finally:
                os.close(fd)
            rsw.sweep(str(cache))
            self.assertFalse(held.exists())

    def test_install_sweeps_first_and_hands_the_lock_to_the_setup(self):
        from unittest import mock
        with tempfile.TemporaryDirectory() as tmp, mock.patch.dict(os.environ, {"XDG_CACHE_HOME": tmp}):
            cache = pathlib.Path(tmp) / "raye-store" / "windows"
            cache.mkdir(parents=True)
            (cache / "tmpold").mkdir()
            seen = {}
            def popen(argv, **kw):
                seen["pass_fds"] = kw.get("pass_fds")
                raise OSError("stop here")
            with self.assertRaises(OSError):
                rsw.install("winrar", program(), opener=FakeOpener(PAYLOAD), popen=popen)
            self.assertFalse((cache / "tmpold").exists())
            self.assertEqual(len(seen["pass_fds"]), 1)
            self.assertEqual(list(cache.iterdir()), [])



if __name__ == "__main__":
    unittest.main()
