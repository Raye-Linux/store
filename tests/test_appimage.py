# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for raye-store-appimage, without network."""
import hashlib
import importlib.machinery
import importlib.util
import io
import json
import os
import pathlib
import stat
import tempfile
import unittest

HELPER = pathlib.Path(__file__).resolve().parent.parent / "src" / "raye-store-appimage"
loader = importlib.machinery.SourceFileLoader("raye_store_appimage", str(HELPER))
spec = importlib.util.spec_from_loader("raye_store_appimage", loader)
rsa = importlib.util.module_from_spec(spec)
loader.exec_module(rsa)

PAYLOAD = b"\x7fELF pretend AppImage"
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

    def open(self, url, timeout=0):
        return FakeResponse(self.data)


def catalog(tmp, image):
    path = os.path.join(tmp, "extras.json")
    with open(path, "w") as f:
        json.dump({"apps": [{"id": "com.heroicgameslauncher.hgl", "name": "Heroic", "summary": {"en": "Games"},
                             "icon": "/usr/share/raye-store/icons/heroic.png", "categories": ["Game", "bad;x"],
                             "package": "heroic", "url": "https://x/h.deb", "sha256": GOOD, "appimage": image}]}, f)
    return path


class TestAppImage(unittest.TestCase):
    def test_installs_the_checked_file_and_a_launcher(self):
        with tempfile.TemporaryDirectory() as tmp:
            cat = catalog(tmp, {"url": "https://x/h.AppImage", "sha256": GOOD, "args": ["--no-sandbox", "; rm"]})
            env = {"HOME": tmp, "XDG_DATA_HOME": os.path.join(tmp, "data")}
            lines = []
            rsa.install("appimage:com.heroicgameslauncher.hgl", catalog=cat, env=env, opener=FakeOpener(PAYLOAD),
                        report=lines.append)
            image, desktop = rsa.paths("com.heroicgameslauncher.hgl", env)
            with open(image, "rb") as f:
                self.assertEqual(f.read(), PAYLOAD)
            self.assertTrue(os.stat(image).st_mode & stat.S_IXUSR)
            text = pathlib.Path(desktop).read_text()
            self.assertIn('Exec="%s" --no-sandbox %%U' % image, text)
            self.assertEqual(text.split("Exec=")[1].split("\n")[0], '"%s" --no-sandbox %%U' % image)
            self.assertIn("Icon=/usr/share/raye-store/icons/heroic.png", text)
            self.assertIn("Categories=Game;\n", text)
            self.assertIn("launcher raye-appimage-com.heroicgameslauncher.hgl.desktop", lines)
            # no partial file left
            self.assertEqual(sorted(os.listdir(os.path.dirname(image))), ["com.heroicgameslauncher.hgl.AppImage", "com.heroicgameslauncher.hgl.AppImage.version"])
            rsa.remove("appimage:com.heroicgameslauncher.hgl", env=env, report=lines.append)
            self.assertFalse(os.path.exists(image))
            self.assertFalse(os.path.exists(desktop))

    def test_wrong_hash_installs_nothing(self):
        with tempfile.TemporaryDirectory() as tmp:
            cat = catalog(tmp, {"url": "https://x/h.AppImage", "sha256": GOOD})
            env = {"HOME": tmp, "XDG_DATA_HOME": os.path.join(tmp, "data")}
            with self.assertRaises(ValueError):
                rsa.install("appimage:com.heroicgameslauncher.hgl", catalog=cat, env=env,
                            opener=FakeOpener(b"something else"), report=lambda l: None)
            image, desktop = rsa.paths("com.heroicgameslauncher.hgl", env)
            self.assertFalse(os.path.exists(image))
            self.assertFalse(os.path.exists(desktop))
            self.assertEqual(os.listdir(os.path.dirname(image)), [])

    def test_only_catalog_entries_over_https(self):
        with tempfile.TemporaryDirectory() as tmp:
            cat = catalog(tmp, {"url": "http://x/h.AppImage", "sha256": GOOD})
            with self.assertRaises(LookupError):
                rsa.entry_for("appimage:com.heroicgameslauncher.hgl", cat)
            cat = catalog(tmp, {"url": "https://x/h.AppImage", "sha256": GOOD})
            for ref in ("appimage:../etc", "appimage:org.other.App", "heroic", "appimage:"):
                with self.assertRaises(LookupError):
                    rsa.entry_for(ref, cat)

    def test_remove_leaves_a_launcher_it_did_not_write(self):
        with tempfile.TemporaryDirectory() as tmp:
            env = {"HOME": tmp, "XDG_DATA_HOME": os.path.join(tmp, "data")}
            image, desktop = rsa.paths("org.x.Y", env)
            os.makedirs(os.path.dirname(desktop))
            pathlib.Path(desktop).write_text("[Desktop Entry]\nName=Mine\n")
            rsa.remove("appimage:org.x.Y", env=env, report=lambda l: None)
            self.assertTrue(os.path.exists(desktop))

    def test_the_app_window_matches_its_launcher(self):
        # the window names itself by the app id: without StartupWMClass the
        # taskbar cannot tie it to raye-appimage-<id>.desktop
        with tempfile.TemporaryDirectory() as tmp:
            cat = catalog(tmp, {"url": "https://x/h.AppImage", "sha256": GOOD})
            env = {"HOME": tmp, "XDG_DATA_HOME": os.path.join(tmp, "data")}
            rsa.install("appimage:com.heroicgameslauncher.hgl", catalog=cat, env=env, opener=FakeOpener(PAYLOAD),
                        report=lambda l: None)
            _, desktop = rsa.paths("com.heroicgameslauncher.hgl", env)
            self.assertIn("StartupWMClass=com.heroicgameslauncher.hgl\n", pathlib.Path(desktop).read_text())

    def test_a_window_the_app_starts_gets_its_own_taskbar_entry(self):
        # Quadra starts the Roblox player, whose window is com.roblox.RobloxPlayer:
        # with no entry of its own, the taskbar folds it into Quadra's button
        with tempfile.TemporaryDirectory() as tmp:
            cat = catalog(tmp, {"url": "https://x/h.AppImage", "sha256": GOOD,
                                "windows": [{"id": "com.roblox.RobloxPlayer", "name": "Roblox"},
                                            {"id": "../evil", "name": "x"}, {"id": "org.y.Z"}, "junk"]})
            env = {"HOME": tmp, "XDG_DATA_HOME": os.path.join(tmp, "data")}
            apps = os.path.join(tmp, "data", "applications")
            os.makedirs(apps)
            # somebody's own entry with that name is left alone
            mine = os.path.join(apps, "org.y.Z.desktop")
            pathlib.Path(mine).write_text("[Desktop Entry]\nName=Mine\n")
            lines = []
            rsa.install("appimage:com.heroicgameslauncher.hgl", catalog=cat, env=env, opener=FakeOpener(PAYLOAD),
                        report=lines.append)
            image, desktop = rsa.paths("com.heroicgameslauncher.hgl", env)
            win = os.path.join(apps, "com.roblox.RobloxPlayer.desktop")
            text = pathlib.Path(win).read_text()
            self.assertIn("Name=Roblox\n", text)
            self.assertIn("StartupWMClass=com.roblox.RobloxPlayer\n", text)
            self.assertIn("NoDisplay=true\n", text)
            self.assertIn('Exec="%s" %%U' % image, text)
            self.assertIn("Icon=/usr/share/raye-store/icons/heroic.png", text)
            self.assertIn("X-Raye-Store-AppImage=com.heroicgameslauncher.hgl\n", text)
            self.assertEqual(pathlib.Path(mine).read_text(), "[Desktop Entry]\nName=Mine\n")
            self.assertEqual(sorted(os.listdir(apps)),
                             ["com.roblox.RobloxPlayer.desktop", "org.y.Z.desktop",
                              "raye-appimage-com.heroicgameslauncher.hgl.desktop"])
            rsa.remove("appimage:com.heroicgameslauncher.hgl", env=env, report=lambda l: None)
            self.assertEqual(os.listdir(apps), ["org.y.Z.desktop"])

    def test_never_as_root(self):
        if os.geteuid() != 0:
            self.skipTest("only meaningful as root")
        self.assertEqual(rsa.main(["x", "install", "appimage:org.x.Y"]), 2)


if __name__ == "__main__":
    unittest.main()
