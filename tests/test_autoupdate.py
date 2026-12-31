# SPDX-License-Identifier: GPL-3.0-or-later
"""Store apps update by themselves: newest release lookup, AppImage swap, the daily run."""
import hashlib
import io
import json
import os
import pathlib
import runpy
import subprocess
import tempfile
import unittest
import unittest.mock

SRC = pathlib.Path(__file__).resolve().parent.parent / "src"
latest = runpy.run_path(str(SRC / "raye-store-latest"))
appimage = runpy.run_path(str(SRC / "raye-store-appimage"))
auto = runpy.run_path(str(SRC / "raye-store-autoupdate"))

NEW = b"new AppImage"
NEW_SHA = hashlib.sha256(NEW).hexdigest()
APP = "com.example.app"


def release(tag="v2.0.0", name="App-v{version}.AppImage", sha=NEW_SHA):
    version = tag.lstrip("v")
    asset = {"name": name.format(version=version), "browser_download_url": "https://example.org/a"}
    if sha:
        asset["digest"] = "sha256:" + sha
    return {"tag_name": tag, "assets": [asset]}


class Resp(io.BytesIO):
    def __init__(self, data):
        super().__init__(data)
        self.headers = {"Content-Length": str(len(data))}

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()


class Opener:
    def __init__(self, data):
        self.data = data

    def open(self, url, timeout=0):
        return Resp(self.data)


class TestLatest(unittest.TestCase):
    def test_finds_the_asset_named_from_the_version_with_its_digest(self):
        self.assertEqual(latest["pick"](release(), "App-v{version}.AppImage"),
                         ("2.0.0", "https://example.org/a", NEW_SHA))

    def test_nothing_when_the_asset_is_missing_or_a_prerelease(self):
        self.assertIsNone(latest["pick"](release(name="other-{version}"), "App-v{version}.AppImage"))
        pre = dict(release(), prerelease=True)
        self.assertIsNone(latest["pick"](pre, "App-v{version}.AppImage"))

    def test_no_digest_gives_none_for_it(self):
        self.assertIsNone(latest["pick"](release(sha=None), "App-v{version}.AppImage")[2])

    def test_newer_compares_numbers_not_text(self):
        self.assertTrue(latest["newer"]("0.20.9", "0.9.0"))
        self.assertFalse(latest["newer"]("0.9.0", "0.9.0"))


class TestAppImageUpdate(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.env = {"HOME": self.tmp.name, "XDG_DATA_HOME": os.path.join(self.tmp.name, "data")}
        self.image, _ = appimage["paths"](APP, self.env)
        os.makedirs(os.path.dirname(self.image))
        pathlib.Path(self.image).write_bytes(b"old")
        os.chmod(self.image, 0o755)
        self.catalog = os.path.join(self.tmp.name, "extras.json")
        json.dump({"apps": [{"id": APP, "name": "App", "version": "1.0.0", "appimage": {
            "url": "https://x/a", "sha256": "0" * 64,
            "updates": {"github": "o/r", "asset": "App-v{version}.AppImage"}}}]},
            open(self.catalog, "w"))
        self.noproc = os.path.join(self.tmp.name, "proc")
        os.makedirs(self.noproc)

    def run_update(self, rel, data=NEW, proc=None):
        return appimage["update_all"](catalog=self.catalog, env=self.env, opener=Opener(data),
                                      releases=lambda repo: rel, proc=proc or self.noproc)

    def test_preview_never_downloads(self):
        result = appimage["update_all"](catalog=self.catalog, env=self.env, releases=lambda repo: release(), preview=True)
        self.assertEqual(result, [(APP, "1.0.0", "2.0.0")])
        self.assertEqual(pathlib.Path(self.image).read_bytes(), b"old")

    def test_swaps_to_the_new_file_and_keeps_the_old_as_fallback(self):
        out = self.run_update(release())
        self.assertEqual(pathlib.Path(self.image).read_bytes(), NEW)
        self.assertEqual(pathlib.Path(self.image + ".previous").read_bytes(), b"old")
        self.assertEqual(out, [(APP, "updated", "2.0.0")])

    def test_second_run_finds_nothing_to_do(self):
        self.run_update(release())
        self.assertEqual(self.run_update(release()), [])

    def test_wrong_checksum_keeps_the_old_file_and_says_so(self):
        out = self.run_update(release(), data=b"tampered")
        self.assertEqual(pathlib.Path(self.image).read_bytes(), b"old")
        self.assertEqual(out[0][:2], (APP, "failed"))

    def test_a_running_app_is_left_alone(self):
        pid = os.path.join(self.noproc, "42")
        os.makedirs(pid)
        pathlib.Path(pid, "cmdline").write_bytes(self.image.encode() + b"\0--x\0")
        out = self.run_update(release(), proc=self.noproc)
        self.assertEqual(pathlib.Path(self.image).read_bytes(), b"old")
        self.assertEqual(out, [(APP, "busy", "2.0.0")])


class TestRun(unittest.TestCase):
    def test_game_waits_and_nothing_runs(self):
        calls = []
        r = auto["run_all"](steps=[("x", lambda: calls.append(1) or [])], gaming=lambda: True, metered=lambda: False)
        self.assertEqual((r["state"], calls), ("waiting-game", []))

    def test_metered_waits(self):
        r = auto["run_all"](steps=[("x", lambda: [])], gaming=lambda: False, metered=lambda: True)
        self.assertEqual(r["state"], "waiting-metered")

    def test_failures_are_recorded_not_silent(self):
        def boom():
            raise OSError("no network")
        r = auto["run_all"](steps=[("flatpak", boom), ("appimage", lambda: [("a", "updated", "2")])],
                            gaming=lambda: False, metered=lambda: False)
        self.assertEqual(r["state"], "failed")
        self.assertIn("no network", json.dumps(r))
        self.assertIn("updated", json.dumps(r))

    def debs_as(self, answer):
        """the .deb step with polkit's answer (0 allowed, 2 needs a password)"""
        calls = []

        def run(cmd, **_):
            calls.append(os.path.basename(cmd[0]))
            if calls[-1] == "pkcheck":
                return subprocess.CompletedProcess(cmd, answer, "", "")
            return subprocess.CompletedProcess(cmd, 0, "updated app 1 2\n", "")

        with unittest.mock.patch.object(subprocess, "run", run):
            return list(auto["debs"]()), calls

    def test_never_asks_a_standard_account_for_a_password(self):
        for answer in (1, 2, 127):
            steps, calls = self.debs_as(answer)
            self.assertNotIn("pkexec", calls)
            self.assertEqual([s[1] for s in steps], ["skipped"])

    def test_an_administrators_account_updates_the_debs(self):
        steps, calls = self.debs_as(0)
        self.assertEqual(calls, ["pkcheck", "pkexec"])
        self.assertEqual(steps, [("app", "updated", "2")])

    def test_status_is_written_atomically_with_the_time(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "s", "autoupdate.json")
            auto["write_status"]({"state": "ok", "steps": []}, path, now=100)
            self.assertEqual(json.load(open(path))["time"], 100)


class TestCatalog(unittest.TestCase):
    def test_artcraft_follows_its_github_releases(self):
        apps = json.load(open(SRC.parent / "data" / "extras.json"))["apps"]
        art = next(a for a in apps if a["id"] == "ai.storyteller.artcraft-launcher")
        self.assertEqual(art["updates"]["github"], "storytold/craft-launcher")
        self.assertIn("{version}", art["updates"]["asset"])


if __name__ == "__main__":
    unittest.main()


class TestDebFollowsGithub(unittest.TestCase):
    extra = runpy.run_path(str(SRC / "raye-store-extra"))

    def app(self):
        return {"package": "artcraft-launcher", "version": "0.9.0", "url": "https://x/old.deb", "sha256": "1" * 64,
                "updates": {"github": "o/r", "asset": "a-{version}.deb"}}

    def test_newer_release_with_a_digest_becomes_the_target(self):
        rel = {"tag_name": "v0.20.9", "assets": [{"name": "a-0.20.9.deb", "browser_download_url": "https://x/n.deb",
                                                   "digest": "sha256:" + "2" * 64}]}
        t = self.extra["github_newest"](self.app(), self.app(), releases=lambda repo: rel)
        self.assertEqual((t["version"], t["url"], t["sha256"]), ("0.20.9", "https://x/n.deb", "2" * 64))

    def test_a_release_without_a_digest_is_not_installed_as_root(self):
        rel = {"tag_name": "v0.20.9", "assets": [{"name": "a-0.20.9.deb", "browser_download_url": "https://x/n.deb"}]}
        self.assertEqual(self.extra["github_newest"](self.app(), self.app(), releases=lambda repo: rel)["version"], "0.9.0")


class TestDebRevision(unittest.TestCase):
    extra = runpy.run_path(str(SRC / "raye-store-extra"))

    def check(self, found):
        class R:
            returncode, stdout = 0, f"artcraft-launcher\n{found}\n"
        self.extra["check_deb"]("x.deb", "artcraft-launcher", "0.20.9", run=lambda *a, **k: R)

    def test_a_packaging_revision_after_the_release_number_is_the_same_release(self):
        self.check("0.20.9-1")

    def test_another_version_is_refused(self):
        with self.assertRaises(ValueError):
            self.check("0.20.10-1")

class WindowsUpdates(unittest.TestCase):
    def test_only_the_product_not_its_driver_or_plugins(self):
        win = runpy.run_path(str(SRC / "raye-store-windows"))
        p = win["entry_for"]("fl-studio", SRC.parent / "data/windows-programs.json")
        driver = dict(name="FL Studio ASIO", version="1.3")
        app = dict(name="FL Studio 2026", version="25.0")
        self.assertEqual(win["product"](p, [driver, app]), app)
        self.assertIsNone(win["product"](p, [driver]))
        self.assertTrue(win["outdated"](p, app))
        for version in ("26.2.2.5885", "27.0", "", None):
            self.assertFalse(win["outdated"](p, dict(app, version=version)))
        # Image-Line took 26.1.7 off its server (404 on 2026-12-16): the
        # Store fetches 26.2.2, and a space still on 26.1.7 gets the update
        self.assertTrue(win["outdated"](p, dict(app, version="26.1.7.5654")))
        self.assertEqual(p["installer"]["sha256"],
                         "b10d147436825f7d8d4142dfb95e1b9b7f5c497153854d5377ad13f951d80328")
        self.assertIn("windows", dict(auto["STEPS"]))

    def test_app_page_offers_pending_update(self):
        page = (SRC / "qml/AppPage.qml").read_text()
        self.assertIn("installer.hasUpdate", page)
        self.assertIn("installer.update(page.target)", page)

    def test_running_program_and_non_silent_setup_wait(self):
        from unittest.mock import patch
        win = runpy.run_path(str(SRC / "raye-store-windows"))
        update = win["update"]
        with patch.dict(update.__globals__, entry_for=lambda s: {"installer": {"silent": ["/S"]}},
                        active=lambda s: True):
            self.assertEqual(update("fl-studio", automatic=True), "busy")
        with patch.dict(update.__globals__, entry_for=lambda s: {"installer": {}}, active=lambda s: False):
            self.assertEqual(update("manual", automatic=True), "manual")

    def test_store_apps_from_raye_update_are_listed_and_installed(self):
        from unittest.mock import patch
        helper = runpy.run_path(str(SRC / "raye-store-extra"))["update_all"]
        calls = []

        class Done:
            returncode = 0
            stdout = "Inst chatgpt [1.0] (1.1 x)\n"
            stderr = ""

        def fake_run(cmd, env=None, **kw):
            calls.append(cmd)
            return Done()

        versions = {"chatgpt": "1.0", "heroic": "2.0", "raye-base": "1", "gone": ""}
        state = [{"name": "chatgpt", "from": "1.0", "to": "1.1", "origin": "x"},
                 {"name": "heroic", "from": "2.0", "to": "2.0", "origin": "x"},
                 {"name": "raye-base", "from": "1", "to": "2", "origin": "x"},
                 {"name": "gone", "from": "1", "to": "2", "origin": "x"},
                 {"name": "Bad Name; rm", "from": "1", "to": "2", "origin": "x"}]
        with tempfile.TemporaryDirectory() as tmp:
            cat = pathlib.Path(tmp, "catalog")
            cat.write_text(json.dumps({"apps": []}))
            st = pathlib.Path(tmp, "state.json")
            st.write_text(json.dumps({"storeApps": state}))
            with patch.dict(helper.__globals__, signed_updates=lambda: {},
                            installed_version=lambda p: versions.get(p, ""),
                            compare_versions=lambda a, b: (a > b) - (a < b),
                            protected_package=lambda p: p.startswith("raye-"),
                            STORE_STATE=str(st), store_run=fake_run):
                preview = []
                helper(cat, preview=preview)
                self.assertEqual(preview, [("chatgpt", "1.0", "1.1")])
                self.assertEqual(calls, [])
                self.assertEqual(helper(cat, only="heroic"), 0)
                self.assertEqual(calls, [])
                self.assertEqual(helper(cat, only="chatgpt"), 0)
                self.assertTrue(any("-y" in c and c[-1] == "chatgpt" for c in calls))
                st.write_text("not json")
                preview = []
                helper(cat, preview=preview)
                self.assertEqual(preview, [])
                st.unlink()
                helper(cat, preview=preview)
                self.assertEqual(preview, [])

    def test_an_app_of_the_catalog_still_updates_from_its_makers_repository(self):
        from unittest.mock import patch
        helper = runpy.run_path(str(SRC / "raye-store-extra"))["update_all"]
        app = dict(package="chatgpt", version="1.0", sha256="a" * 64, url="https://example.org/a")
        with tempfile.TemporaryDirectory() as tmp:
            cat = pathlib.Path(tmp, "catalog")
            st = pathlib.Path(tmp, "state.json")
            st.write_text(json.dumps({"storeApps": [{"name": "chatgpt", "from": "1.0", "to": "1.1"}]}))
            for installed, entry, expected in (
                    ("1.0", app, [("chatgpt", "1.0", "1.1")]),                      # the maker has a newer one
                    ("0.9", app, [("chatgpt", "0.9", "1.0")]),                      # the catalog has one: once, not twice
                    ("1.0", dict(app, updates={"github": "a/b", "asset": "c"}), []),    # follows its releases instead
                    ("1.1", app, [])):
                cat.write_text(json.dumps({"apps": [entry]}))
                with self.subTest(installed=installed, entry=entry), \
                        patch.dict(helper.__globals__, signed_updates=lambda: {}, installed_version=lambda p: installed,
                                   compare_versions=lambda a, b: (a > b) - (a < b), github_newest=lambda a, t, r: t,
                                   protected_package=lambda p: False, STORE_STATE=str(st)):
                    preview = []
                    helper(cat, preview=preview)
                    self.assertEqual(preview, expected)

    def test_store_app_install_refused_when_it_would_remove_something(self):
        from unittest.mock import patch
        helper = runpy.run_path(str(SRC / "raye-store-extra"))["update_all"]
        calls = []

        class Plan:
            returncode = 0
            stdout = "Remv libfoo [1]\nInst chatgpt [1.0] (1.1 x)\n"
            stderr = ""

        def fake_run(cmd, env=None, **kw):
            calls.append(cmd)
            return Plan()

        with tempfile.TemporaryDirectory() as tmp:
            cat = pathlib.Path(tmp, "catalog")
            cat.write_text(json.dumps({"apps": []}))
            st = pathlib.Path(tmp, "state.json")
            st.write_text(json.dumps({"storeApps": [{"name": "chatgpt", "from": "1.0", "to": "1.1"}]}))
            with patch.dict(helper.__globals__, signed_updates=lambda: {},
                            installed_version=lambda p: "1.0",
                            compare_versions=lambda a, b: (a > b) - (a < b),
                            protected_package=lambda p: False,
                            STORE_STATE=str(st), store_run=fake_run):
                self.assertEqual(helper(cat), 1)
                self.assertFalse(any("-y" in c for c in calls))

    def test_deb_preview_and_selected_update(self):
        from unittest.mock import patch
        helper = runpy.run_path(str(SRC / "raye-store-extra"))["update_all"]
        seen = []
        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp, "catalog")
            path.write_text(json.dumps({"apps": [dict(package=name, version="2.0", sha256="a"*64,
                                                     url="https://example.org/a") for name in ("app-one", "app-two")]}))
            with patch.dict(helper.__globals__, signed_updates=lambda: {}, installed_version=lambda p: "1.0",
                            install_checked=lambda app, *a, **kw: seen.append(app["package"])):
                preview = []
                helper(path, preview=preview)
                self.assertEqual(preview, [("app-one", "1.0", "2.0"), ("app-two", "1.0", "2.0")])
                self.assertEqual(seen, [])
                helper(path, only="app-two")
                self.assertEqual(seen, ["app-two"])
