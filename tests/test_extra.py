# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for raye-store-extra, without network or root."""
import hashlib
import importlib.machinery
import importlib.util
import io
import json
import os
import pathlib
import tempfile
import unittest

HELPER = pathlib.Path(__file__).resolve().parent.parent / "src" / "raye-store-extra"
loader = importlib.machinery.SourceFileLoader("raye_store_extra", str(HELPER))
spec = importlib.util.spec_from_loader("raye_store_extra", loader)
rse = importlib.util.module_from_spec(spec)
loader.exec_module(rse)

PAYLOAD = b"a pretend deb"
GOOD = hashlib.sha256(PAYLOAD).hexdigest()


class FakeResponse(io.BytesIO):
    def __init__(self, data, length=True):
        super().__init__(data)
        self.headers = {"Content-Length": str(len(data))} if length else {}

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()


class FakeOpener:
    def __init__(self, data, length=True):
        self.data = data
        self.length = length

    def open(self, url, timeout=0):
        return FakeResponse(self.data, self.length)


def catalog(tmp, apps):
    path = os.path.join(tmp, "extras.json")
    with open(path, "w") as f:
        json.dump({"apps": apps}, f)
    return path


class TestExtra(unittest.TestCase):
    def test_only_packages_in_the_catalog(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = catalog(tmp, [{"package": "artcraft-launcher", "url": "https://x/a.deb", "sha256": GOOD}])
            self.assertEqual(rse.entry_for("artcraft-launcher", path)["sha256"], GOOD)
            with self.assertRaises(LookupError):
                rse.entry_for("bash", path)

    def test_refuses_http_and_missing_hash(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = catalog(tmp, [{"package": "a", "url": "http://x/a.deb", "sha256": GOOD},
                                 {"package": "b", "url": "https://x/b.deb", "sha256": "12"}])
            with self.assertRaises(ValueError):
                rse.entry_for("a", path)
            with self.assertRaises(ValueError):
                rse.entry_for("b", path)

    def test_download_kept_when_the_hash_matches(self):
        with tempfile.TemporaryDirectory() as tmp:
            deb = rse.download("https://x/a.deb", GOOD, tmp, FakeOpener(PAYLOAD))
            with open(deb, "rb") as f:
                self.assertEqual(f.read(), PAYLOAD)

    def test_download_thrown_away_when_the_hash_differs(self):
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(ValueError):
                rse.download("https://x/a.deb", GOOD, tmp, FakeOpener(b"something else"))
            self.assertEqual(os.listdir(tmp), [])

    def test_download_reports_progress(self):
        data = b"x" * (5 * 65536)
        lines = []
        with tempfile.TemporaryDirectory() as tmp:
            rse.download("https://x/a.deb", hashlib.sha256(data).hexdigest(), tmp, FakeOpener(data),
                         report=lines.append)
        self.assertIn(f"bytes {len(data)} {len(data)}", lines)
        self.assertEqual(lines[-1], "progress 100")
        percents = [int(l.split()[1]) for l in lines if l.startswith("progress ")]
        self.assertEqual(percents, sorted(percents))
        self.assertEqual(len(percents), len(set(percents)))  # once per value

    def test_download_without_length_reports_bytes_only(self):
        lines = []
        with tempfile.TemporaryDirectory() as tmp:
            rse.download("https://x/a.deb", GOOD, tmp, FakeOpener(PAYLOAD, length=False), report=lines.append)
        self.assertEqual(lines, [f"bytes {len(PAYLOAD)} 0"])

    def test_download_names_the_store(self):
        asked = []

        class Watching(FakeOpener):
            def open(self, request, timeout=0):
                asked.append(request)
                return super().open(request, timeout)
        with tempfile.TemporaryDirectory() as tmp:
            rse.download("https://x/a.deb", GOOD, tmp, Watching(PAYLOAD))
        self.assertEqual(asked[0].full_url, "https://x/a.deb")
        self.assertEqual(asked[0].get_header("User-agent"), "raye-store/1.0")

    def test_every_app_of_the_catalog_fits(self):
        self.assertGreater(rse.MAX_SIZE, 540_888_730)       # ChatGPT 26.1218.102019

    def test_announced_size_too_large(self):
        class Huge(FakeOpener):
            def open(self, url, timeout=0):
                r = FakeResponse(b"x")
                r.headers = {"Content-Length": str(rse.MAX_SIZE + 1)}
                return r
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(ValueError):
                rse.download("https://x/a.deb", GOOD, tmp, Huge(b""))
            self.assertEqual(os.listdir(tmp), [])

    def test_cancel_on_stdin(self):
        read_end, write_end = os.pipe()
        try:
            os.write(write_end, b"cancel\n")
            watch = rse.CancelWatch(read_end)
            with tempfile.TemporaryDirectory() as tmp:
                with self.assertRaises(rse.Cancelled):
                    rse.download("https://x/a.deb", GOOD, tmp, FakeOpener(PAYLOAD), watch=watch)
                self.assertEqual(os.listdir(tmp), [])
        finally:
            os.close(read_end)
            os.close(write_end)

    def test_cancel_watch_ignores_other_words_and_eof(self):
        read_end, write_end = os.pipe()
        watch = rse.CancelWatch(read_end)
        self.assertFalse(watch.requested())
        os.write(write_end, b"hello\ncan")
        self.assertFalse(watch.requested())
        os.write(write_end, b"cel\n")
        self.assertTrue(watch.requested())
        os.close(write_end)
        watch2_read, watch2_write = os.pipe()
        os.close(watch2_write)
        eof = rse.CancelWatch(watch2_read)
        self.assertFalse(eof.requested())  # the Store went away: finish the job
        self.assertFalse(eof.requested())
        os.close(read_end)
        os.close(watch2_read)
        self.assertFalse(rse.CancelWatch(None).requested())

    def test_apt_cache_emptied_after_install(self):
        for code in (0, 100):
            calls = []

            def run(argv, **kwargs):
                calls.append(argv)

                class Done:
                    returncode = code if argv[1] == "install" else 0
                return Done()
            self.assertEqual(rse.install_deb("/var/cache/raye-store/x.deb", {}, run=run), code)
            self.assertEqual(calls[0][:2], ["apt-get", "install"])
            self.assertEqual(calls[-1], ["apt-get", "clean"])

    def test_bad_arguments(self):
        self.assertEqual(rse.main(["x", "install", "rm -rf"]), 2)
        self.assertEqual(rse.main(["x", "explode", "a"]), 2)
        self.assertEqual(rse.main(["x"]), 2)


class TestRepair(unittest.TestCase):
    """Repair packages: finish what dpkg left half done, let apt fix what
    is missing, and drop partial downloads. Clean: the download cache."""

    def setUp(self):
        self.calls = []

    def fake_run(self, cmd, **kw):
        self.calls.append(cmd)

        class R:
            returncode = self.codes.get(cmd[0] if cmd[0] != "apt-get" else " ".join(cmd[:2]), 0)
        return R()

    def test_repair_steps(self):
        self.codes = {}
        with tempfile.TemporaryDirectory() as tmp:
            partial = os.path.join(tmp, "partial")
            os.makedirs(partial)
            open(os.path.join(partial, "half.deb"), "w").close()
            self.assertEqual(rse.repair(run=self.fake_run, partial_dirs=[partial]), 0)
            self.assertEqual(os.listdir(partial), [])
        self.assertEqual(self.calls[0][:3], ["dpkg", "--configure", "-a"])
        self.assertEqual(self.calls[1][:2], ["apt-get", "install"])
        self.assertIn("-f", self.calls[1])
        self.assertIn("-y", self.calls[1])

    def test_repair_says_when_it_failed(self):
        self.codes = {"apt-get install": 100}
        self.assertEqual(rse.repair(run=self.fake_run, partial_dirs=[]), 1)
        # dpkg first, then apt, every time: a failure does not skip the rest
        self.assertEqual([c[0] for c in self.calls], ["dpkg", "apt-get"])

    def test_clean(self):
        self.codes = {}
        self.assertEqual(rse.clean_downloads(run=self.fake_run), 0)
        self.assertEqual(self.calls, [["apt-get", "clean"]])

    def test_only_as_root_for_someone(self):
        self.assertEqual(rse.main(["raye-store-extra", "repair", "extra"]), 2)
        if os.geteuid() != 0:
            self.assertEqual(rse.main(["raye-store-extra", "repair"]), 2)
            self.assertEqual(rse.main(["raye-store-extra", "clean"]), 2)


class FakeRun:
    """subprocess.run that records commands and answers dpkg's questions."""
    def __init__(self, foreign=(), packages=(), fail=()):
        self.calls = []
        self.foreign = list(foreign)
        self.packages = list(packages)
        self.fail = set(fail)

    def __call__(self, cmd, **kw):
        self.calls.append(cmd)
        out = ""
        if cmd[:2] == ["dpkg", "--print-foreign-architectures"]:
            out = "\n".join(self.foreign)
        elif cmd[:2] == ["dpkg", "--add-architecture"]:
            self.foreign.append(cmd[2])
        elif cmd[:2] == ["dpkg", "--remove-architecture"]:
            self.foreign.remove(cmd[2])
        elif cmd[:2] == ["dpkg-query", "-W"]:
            if "${Package}" in cmd[3]:
                out = "\n".join(self.packages)
            else:
                out = "\n".join(" ".join(p.split()[1:2] + p.split()[3:4]) for p in self.packages)
        code = 1 if cmd[0] in self.fail or " ".join(cmd[:2]) in self.fail else 0
        return type("R", (), {"returncode": code, "stdout": out, "stderr": ""})()


class TestForeign(unittest.TestCase):
    def foreign_file(self, tmp):
        path = os.path.join(tmp, "apt-foreign.json")
        with open(path, "w") as f:
            json.dump({"packages": {"steam-installer": {"architectures": ["i386", "armhf"], "nvidia_i386": True}}}, f)
        return path

    def test_only_listed_archive_packages(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = self.foreign_file(tmp)
            entry = rse.foreign_entry("steam-installer", path)
            # only architectures Raye knows how to add
            self.assertEqual(entry, {"architectures": ["i386"], "nvidia_i386": True})
            for name in ("bash", "-oops", "Steam"):
                with self.assertRaises(LookupError):
                    rse.foreign_entry(name, path)

    def test_nvidia_32_bit_parts_at_the_same_version(self):
        lines = ["libnvidia-gl-580 amd64 580.95.05-0ubuntu1 ii", "libnvidia-gl-570-server amd64 570.1-1 ii",
                 "libnvidia-gl-570-server i386 570.1-1 ii", "libnvidia-gl-550 amd64 550.1-1 rc", "libgl1 amd64 1 ii"]
        self.assertEqual(rse.nvidia_i386_parts(lines), ["libnvidia-gl-580:i386=580.95.05-0ubuntu1"])

    def test_adds_i386_then_installs_with_the_nvidia_parts(self):
        run = FakeRun(packages=["libnvidia-gl-580 amd64 580.95.05-0ubuntu1 ii"])
        applied = []
        rc = rse.install_archive("steam-installer", {"architectures": ["i386"], "nvidia_i386": True}, run=run,
                                 apt=lambda cmd, fd: (applied.append(cmd), (0, ""))[1], report=lambda l: None)
        self.assertEqual(rc, 0)
        self.assertIn(["dpkg", "--add-architecture", "i386"], run.calls)
        self.assertIn(["apt-get", "update", "-q"], run.calls)
        self.assertEqual(applied[0][-2:], ["steam-installer", "libnvidia-gl-580:i386=580.95.05-0ubuntu1"])
        self.assertIn("--no-remove", applied[0])
        self.assertEqual(run.foreign, ["i386"])

    def test_a_failed_install_takes_the_architecture_back(self):
        run = FakeRun()
        rc = rse.install_archive("steam-installer", {"architectures": ["i386"], "nvidia_i386": False}, run=run,
                                 apt=lambda cmd, fd: (100, "E: Unable to locate package steam-installer"),
                                 report=lambda l: None)
        self.assertEqual(rc, 1)
        self.assertIn(["dpkg", "--remove-architecture", "i386"], run.calls)
        self.assertEqual(run.foreign, [])

    def test_an_architecture_already_there_is_left_alone(self):
        run = FakeRun(foreign=["i386"], packages=["libc6 i386 2.42 ii"])
        rc = rse.install_archive("steam-installer", {"architectures": ["i386"], "nvidia_i386": False}, run=run,
                                 apt=lambda cmd, fd: (100, "boom"), report=lambda l: None)
        self.assertEqual(rc, 1)
        self.assertNotIn(["dpkg", "--add-architecture", "i386"], run.calls)
        self.assertNotIn(["dpkg", "--remove-architecture", "i386"], run.calls)
        self.assertEqual(run.foreign, ["i386"])


if __name__ == "__main__":
    unittest.main()
