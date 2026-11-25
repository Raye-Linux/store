# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for raye-store-migrate: the one-time move of the Store's Flatpaks
to their packages, in throwaway homes, without root, network or apt."""
import importlib.machinery
import importlib.util
import json
import os
import pathlib
import tempfile
import unittest
from unittest import mock

HELPER = pathlib.Path(__file__).resolve().parent.parent / "src" / "raye-store-migrate"
loader = importlib.machinery.SourceFileLoader("raye_store_migrate", str(HELPER))
spec = importlib.util.spec_from_loader("raye_store_migrate", loader)
rsm = importlib.util.module_from_spec(spec)
loader.exec_module(rsm)

STEAM = "com.valvesoftware.Steam"
STEAM_REF = "app/com.valvesoftware.Steam/x86_64/stable"
HEROIC = "com.heroicgameslauncher.hgl"
GAME = b"\x00game data that must survive\xff" * 100


class FakeSystem:
    def __init__(self, homes, flatpaks, archive=None, raye=None, foreign=None, candidates=None,
                 install_ok=True, running=()):
        self.homes = homes
        self._flatpaks = list(flatpaks)
        self._archive = archive or {}
        self._raye = raye or {}
        self._foreign = foreign if foreign is not None else {"steam-installer": STEAM}
        self._candidates = candidates or {}
        self.install_ok = install_ok
        self._running = set(running)
        self.installed_pkgs = set()
        self.installs, self.removals, self.uninstalled, self.told = [], [], [], []

    def flatpaks(self):
        return [f for f in self._flatpaks if f[1] not in self.uninstalled]

    def archive(self):
        return self._archive

    def raye(self):
        return self._raye

    def foreign(self):
        return self._foreign

    def candidate(self, package):
        return self._candidates.get(package, ("1.0", False))

    def installed(self, package):
        return package in self.installed_pkgs

    def install(self, package, through):
        self.installs.append((package, through))
        if self.install_ok:
            self.installed_pkgs.add(package)
        return self.install_ok

    def remove(self, package):
        self.removals.append(package)
        self.installed_pkgs.discard(package)
        return True

    def uninstall_flatpak(self, ref):
        self.uninstalled.append(ref)
        return True

    def people(self):
        return [(os.path.basename(h), 1000 + i, 1000 + i, h) for i, h in enumerate(self.homes)]

    def running(self, app_id):
        return app_id in self._running

    def as_person(self, uid, gid, home, work):
        return bool(work())

    def tell(self, name, uid, gid, home, entries):
        self.told.append((home, entries))
        rsm.write_note(uid, gid, home, entries, self)


def write(path, data=b"x"):
    path = pathlib.Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return path


def steam_home(home):
    """A home where Flatpak Steam keeps a game, its links and some cache."""
    root = pathlib.Path(home, ".var/app", STEAM)
    write(root / ".local/share/Steam/steamapps/common/Game/game.bin", GAME)
    write(root / ".local/share/Steam/steamapps/libraryfolders.vdf",
          b'"libraryfolders"\n{\n "0"\n {\n  "path" "%s/.local/share/Steam"\n }\n "1" { "path" "/media/games/SteamLibrary" }\n}\n'
          % home.encode())
    (root / ".steam").mkdir(parents=True)
    # Flatpak Steam keeps the whole home: inside it, its links name the home's paths
    os.symlink(f"{home}/.local/share/Steam", root / ".steam/root")
    write(root / "config/kdeglobals", b"[General]\n")
    write(root / "config/unity3d/prefs", b"ok")
    write(root / "cache/thumbs", b"c" * 10)
    return root


class TestMigrate(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.state = os.path.join(self.tmp.name, "state.json")
        self.pending = os.path.join(self.tmp.name, "pending")
        pathlib.Path(self.pending).touch()
        self.home = os.path.join(self.tmp.name, "home", "alex")
        os.makedirs(self.home)

    def tearDown(self):
        self.tmp.cleanup()

    def run_once(self, system):
        return rsm.run(system, state_path=self.state, pending=self.pending, now=lambda: 1)

    def test_steam_moves_with_its_games_and_settings(self):
        root = steam_home(self.home)
        game_inode = os.stat(root / ".local/share/Steam/steamapps/common/Game/game.bin").st_ino
        system = FakeSystem([self.home], [(STEAM, STEAM_REF, "1.0.0.85")])
        self.run_once(system)
        game = pathlib.Path(self.home, ".local/share/Steam/steamapps/common/Game/game.bin")
        self.assertEqual(game.read_bytes(), GAME)
        # renamed, never copied
        self.assertEqual(os.stat(game).st_ino, game_inode)
        self.assertEqual(os.readlink(pathlib.Path(self.home, ".steam/root")), f"{self.home}/.local/share/Steam")
        self.assertIn(b"/media/games/SteamLibrary",
                      pathlib.Path(self.home, ".local/share/Steam/steamapps/libraryfolders.vdf").read_bytes())
        self.assertEqual(pathlib.Path(self.home, ".config/unity3d/prefs").read_bytes(), b"ok")
        # the person's own desktop settings are never replaced by the Flatpak's copy
        self.assertFalse(pathlib.Path(self.home, ".config/kdeglobals").exists())
        self.assertTrue((root / "config/kdeglobals").exists())
        self.assertTrue((root / "cache/thumbs").exists())
        # 32-bit Steam goes through Raye's helper
        self.assertEqual(system.installs, [("steam-installer", True)])
        self.assertEqual(system.uninstalled, [STEAM_REF])
        state = json.loads(pathlib.Path(self.state).read_text())
        self.assertTrue(state["done"])
        self.assertEqual(state["apps"][STEAM]["result"], "moved")
        self.assertFalse(os.path.exists(self.pending))
        note = json.loads(pathlib.Path(self.home, rsm.NOTE).read_text())
        self.assertEqual(note["apps"][0]["id"], STEAM)
        self.assertFalse(note["shown"])

    def test_once_only(self):
        steam_home(self.home)
        system = FakeSystem([self.home], [(STEAM, STEAM_REF, "1")])
        self.run_once(system)
        # a Flatpak installed later stays one: the run never comes back
        later = FakeSystem([self.home], [("org.gimp.GIMP", "app/org.gimp.GIMP/x86_64/stable", "3.0")],
                           archive={"org.gimp.GIMP": "gimp"})
        self.run_once(later)
        self.assertEqual(later.installs, [])
        self.assertEqual(later.uninstalled, [])

    def test_a_taken_place_keeps_the_flatpak_and_touches_nothing(self):
        root = steam_home(self.home)
        write(pathlib.Path(self.home, ".local/share/Steam/mine"), b"native steam was here")
        system = FakeSystem([self.home], [(STEAM, STEAM_REF, "1")])
        self.run_once(system)
        self.assertEqual(system.installs, [])
        self.assertEqual(system.uninstalled, [])
        self.assertTrue((root / ".local/share/Steam/steamapps/common/Game/game.bin").exists())
        self.assertFalse(pathlib.Path(self.home, ".steam").exists())
        state = json.loads(pathlib.Path(self.state).read_text())
        self.assertEqual(state["apps"][STEAM], {"result": "kept", "why": "taken", "package": "steam-installer",
                                                "attempts": 0, "at": 1})
        self.assertTrue(state["done"])

    def test_a_failed_install_keeps_the_flatpak_and_tries_again(self):
        root = steam_home(self.home)
        system = FakeSystem([self.home], [(STEAM, STEAM_REF, "1")], install_ok=False)
        for attempt in range(1, rsm.MAX_ATTEMPTS + 1):
            self.run_once(system)
            state = json.loads(pathlib.Path(self.state).read_text())
            self.assertEqual(state["apps"][STEAM]["attempts"], attempt)
            self.assertTrue((root / ".local/share/Steam/steamapps/common/Game/game.bin").exists())
            self.assertEqual(system.uninstalled, [])
        # after the last try it stays a Flatpak for good
        self.assertEqual(state["apps"][STEAM]["result"], "kept")
        self.assertTrue(state["done"])

    def test_a_failed_move_puts_everything_back(self):
        root = steam_home(self.home)
        before = sorted(str(p.relative_to(root)) for p in root.rglob("*"))
        system = FakeSystem([self.home], [(STEAM, STEAM_REF, "1")])
        real = os.rename
        calls = []

        def flaky(src, dst):
            calls.append(src)
            if len(calls) == 2:
                raise PermissionError("disk said no")
            return real(src, dst)

        with mock.patch.object(rsm.os, "rename", flaky):
            self.run_once(system)
        after = sorted(str(p.relative_to(root)) for p in root.rglob("*"))
        self.assertEqual(before, after)
        self.assertEqual((root / ".local/share/Steam/steamapps/common/Game/game.bin").read_bytes(), GAME)
        self.assertEqual(system.removals, ["steam-installer"])
        self.assertEqual(system.uninstalled, [])
        state = json.loads(pathlib.Path(self.state).read_text())
        self.assertEqual(state["apps"][STEAM]["result"], "kept")
        self.assertEqual(state["apps"][STEAM]["why"], "move")

    def test_a_running_app_waits_for_the_next_start(self):
        steam_home(self.home)
        system = FakeSystem([self.home], [(STEAM, STEAM_REF, "1")], running={STEAM})
        self.run_once(system)
        self.assertEqual(system.installs, [])
        state = json.loads(pathlib.Path(self.state).read_text())
        self.assertFalse(state["done"])
        self.assertTrue(os.path.exists(self.pending))
        self.assertEqual(state["apps"][STEAM]["result"], "later")

    def test_flatpak_only_apps_stay(self):
        write(pathlib.Path(self.home, ".var/app/org.only.Flatpak/config/app.conf"))
        system = FakeSystem([self.home], [("org.only.Flatpak", "app/org.only.Flatpak/x86_64/stable", "2")])
        self.run_once(system)
        self.assertEqual(system.installs, [])
        self.assertEqual(system.uninstalled, [])
        self.assertTrue(pathlib.Path(self.home, ".var/app/org.only.Flatpak/config/app.conf").exists())
        self.assertEqual(system.told, [])

    def test_older_package_or_snap_wrapper_stays(self):
        flatpaks = [("org.gimp.GIMP", "app/org.gimp.GIMP/x86_64/stable", "3.0.4"),
                    ("org.mozilla.Thunderbird", "app/org.mozilla.Thunderbird/x86_64/stable", "140")]
        system = FakeSystem([self.home], flatpaks, archive={"org.gimp.GIMP": "gimp", "org.mozilla.Thunderbird": "thunderbird"},
                            candidates={"gimp": ("2.10.38-1", False), "thunderbird": ("2:1snap1", True)})
        self.run_once(system)
        state = json.loads(pathlib.Path(self.state).read_text())
        self.assertEqual(state["apps"]["org.gimp.GIMP"]["why"], "older")
        self.assertEqual(state["apps"]["org.mozilla.Thunderbird"]["why"], "flatpak-only")
        self.assertEqual(system.installs, [])

    def test_gnome_settings_database_keeps_the_flatpak(self):
        write(pathlib.Path(self.home, ".var/app/org.gnome.Gimp/config/dconf/user"), b"GVariant")
        system = FakeSystem([self.home], [("org.gnome.Gimp", "app/org.gnome.Gimp/x86_64/stable", "1")],
                            archive={"org.gnome.Gimp": "gimp"})
        self.run_once(system)
        state = json.loads(pathlib.Path(self.state).read_text())
        self.assertEqual(state["apps"]["org.gnome.Gimp"]["why"], "settings")
        self.assertEqual(system.installs, [])

    def test_a_generic_app_keeps_its_settings(self):
        write(pathlib.Path(self.home, ".var/app/org.kde.kdenlive/config/kdenliverc"), b"[x]\n")
        write(pathlib.Path(self.home, ".var/app/org.kde.kdenlive/data/kdenlive/effects.xml"), b"<e/>")
        write(pathlib.Path(self.home, ".var/app/org.kde.kdenlive/.local/state/kdenlive/last"), b"1")
        system = FakeSystem([self.home], [("org.kde.kdenlive", "app/org.kde.kdenlive/x86_64/stable", "25.12.3")],
                            archive={"org.kde.kdenlive": "kdenlive"}, candidates={"kdenlive": ("4:25.12.3-0ubuntu1", False)})
        self.run_once(system)
        self.assertEqual(system.installs, [("kdenlive", False)])
        self.assertEqual(pathlib.Path(self.home, ".config/kdenliverc").read_bytes(), b"[x]\n")
        self.assertEqual(pathlib.Path(self.home, ".local/share/kdenlive/effects.xml").read_bytes(), b"<e/>")
        self.assertEqual(pathlib.Path(self.home, ".local/state/kdenlive/last").read_bytes(), b"1")

    def test_heroic_paths_follow_its_settings(self):
        old = f"{self.home}/.var/app/{HEROIC}"
        write(pathlib.Path(old, "config/heroic/config.json"),
              json.dumps({"defaultSettings": {"wineVersion": {"bin": f"{old}/config/heroic/tools/proton/GE/proton"},
                                              "defaultInstallPath": f"{self.home}/Games/Heroic"}}).encode())
        write(pathlib.Path(old, "config/heroic/tools/proton/GE/proton"), b"#!/bin/sh\n")
        system = FakeSystem([self.home], [(HEROIC, f"app/{HEROIC}/x86_64/stable", "2.22.4")], raye={HEROIC: "heroic"})
        self.run_once(system)
        self.assertEqual(system.installs, [("heroic", True)])
        config = json.loads(pathlib.Path(self.home, ".config/heroic/config.json").read_text())
        self.assertEqual(config["defaultSettings"]["wineVersion"]["bin"],
                         f"{self.home}/.config/heroic/tools/proton/GE/proton")
        self.assertEqual(config["defaultSettings"]["defaultInstallPath"], f"{self.home}/Games/Heroic")
        self.assertTrue(pathlib.Path(self.home, ".config/heroic/tools/proton/GE/proton").exists())

    def test_every_home_or_none(self):
        other = os.path.join(self.tmp.name, "home", "sam")
        os.makedirs(other)
        steam_home(self.home)
        steam_home(other)
        write(pathlib.Path(other, ".steam/registry.vdf"), b"sam's own")
        system = FakeSystem([self.home, other], [(STEAM, STEAM_REF, "1")])
        self.run_once(system)
        # sam has a native Steam already: nobody's Steam moves
        self.assertEqual(system.installs, [])
        self.assertTrue(pathlib.Path(self.home, f".var/app/{STEAM}/.local/share/Steam").exists())

    def test_note_is_shown_once(self):
        steam_home(self.home)
        self.run_once(FakeSystem([self.home], [(STEAM, STEAM_REF, "1")]))
        sent = []
        env = {"HOME": self.home, "LANG": "en_US.UTF-8"}
        rsm.note(env, notify=lambda t, b: sent.append((t, b)) or True)
        rsm.note(env, notify=lambda t, b: sent.append((t, b)) or True)
        self.assertEqual(len(sent), 1)
        self.assertIn("Steam", sent[0][1])
        self.assertIn("settings, files and games", sent[0][1])
        french = rsm.note_text([{"id": STEAM, "result": "moved"}, {"id": "org.x.Y", "result": "kept"}], french=True)
        self.assertIn("restent des Flatpak", french)

    def test_archive_catalog_is_read(self):
        folder = os.path.join(self.tmp.name, "yaml")
        os.makedirs(folder)
        import gzip
        with gzip.open(os.path.join(folder, "multiverse.yml.gz"), "wt") as f:
            f.write("---\nFile: DEP-11\n---\nType: desktop-application\nID: com.valvesoftware.Steam.desktop\n"
                    "Package: steam-installer\n---\nType: console-application\nID: org.tool\nPackage: tool\n"
                    "---\nType: desktop-application\nID: org.kde.krita\nPackage: krita\n")
        self.assertEqual(rsm.archive_packages([folder]), {"com.valvesoftware.Steam": "steam-installer",
                                                          "org.kde.krita": "krita"})

    @unittest.skipUnless(os.geteuid() == 0, "needs root to become someone else")
    def test_moves_run_as_the_person(self):
        self.assertTrue(rsm.as_person(65534, 65534, "/nonexistent", lambda: os.getuid() == 65534))
        # root's files are out of the person's reach
        secret = write(os.path.join(self.tmp.name, "root-only"))
        os.chmod(self.tmp.name, 0o700)
        self.assertFalse(rsm.as_person(65534, 65534, "/nonexistent", lambda: os.rename(secret, str(secret) + "x") or True))
        self.assertTrue(secret.exists())


if __name__ == "__main__":
    unittest.main()
