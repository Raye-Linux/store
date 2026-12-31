# SPDX-License-Identifier: GPL-3.0-or-later
"""extras.json and windows-alternatives.json: every download pinned, in
both languages, with its icon; every Windows name pointing at real ids."""
import base64
import hashlib
import json
import pathlib
import re
import struct
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
DATA = ROOT / "data"
APP_ID = re.compile(r"^[A-Za-z0-9_-]+(\.[A-Za-z0-9_-]+)+$")


KEY_SHA256 = "ade9d05820df4c17788e974eaa2103773492155eeebe586b9d002bbc68a605e7"


def extras():
    return json.loads((DATA / "extras.json").read_text(encoding="utf-8"))["apps"]


def alternatives():
    return json.loads((DATA / "windows-alternatives.json").read_text(encoding="utf-8"))["alternatives"]


def png_size(path):
    head = path.read_bytes()[:24]
    assert head[:8] == b"\x89PNG\r\n\x1a\n", path
    return struct.unpack(">II", head[16:24])


class TestExtras(unittest.TestCase):
    def test_enough(self):
        self.assertGreaterEqual(len(extras()), 4)

    def test_downloads_are_pinned(self):
        for app in extras():
            # an app that comes only as its makers' AppImage, or from Raye's repo
            if "url" not in app and ("appimage" in app or "apt" in app or "flatpak" in app):
                continue
            with self.subTest(app["id"]):
                self.assertTrue(app["url"].startswith("https://"))
                self.assertTrue(app["url"].endswith(".deb"))
                self.assertRegex(app["sha256"], r"^[0-9a-f]{64}$")
                self.assertRegex(app["package"], r"^[a-z0-9][a-z0-9+.-]+$")
                # the file of a version, never a "latest" link that moves
                self.assertNotIn("latest", app["url"])
                self.assertIn(app["version"], app["url"])

    def test_repo_apps_are_raye_packages_and_one_is_featured(self):
        repo = [a for a in extras() if "apt" in a]
        self.assertIn("raye-community", [a["apt"] for a in repo])
        for app in repo:
            with self.subTest(app["id"]):
                # only Raye's own repo: anything else comes as a pinned download
                self.assertRegex(app["apt"], r"^raye-[a-z0-9-]+$")
                self.assertNotIn("url", app)
        self.assertEqual([a["id"] for a in extras() if a.get("featured")], ["com.rayelinux.Community"])

    def test_dotnet_desktop_is_listed(self):
        found = [a for a in extras() if a.get("apt") == "raye-dotnet-desktop"]
        self.assertEqual([a["desktop"] for a in found], ["raye-dotnet-desktop.desktop"])

    def test_nightcap_comes_from_its_makers_repository_with_their_key(self):
        app = [a for a in extras() if a["id"] == "io.github.CoderDayton.nightcap"][0]
        self.assertEqual(app["flatpak"], "app/io.github.CoderDayton.nightcap/x86_64/stable")
        self.assertEqual(app["remote"], "nightcap")
        for lang in ("en", "fr", "de", "es", "hu", "it", "pt_BR", "ru", "uk"):
            self.assertIn("Roblox", app["description"][lang], lang)
        repo = (DATA / "nightcap.flatpakrepo").read_text(encoding="utf-8")
        self.assertIn("Url=https://coderdayton.github.io/nightcap/repo/\n", repo)
        key = base64.b64decode(repo.split("GPGKey=", 1)[1].split()[0])
        # the key their .flatpakref carried on 2026-12-22: a new one is looked at first
        self.assertEqual(hashlib.sha256(key).hexdigest(), KEY_SHA256)
        postinst = (ROOT / "debian" / "raye-store.postinst").read_text(encoding="utf-8")
        self.assertRegex(postinst, r"--no-use-for-deps nightcap \\\n +/usr/share/raye-store/nightcap\.flatpakrepo")

    def test_appimages_are_pinned(self):
        for app in extras():
            image = app.get("appimage")
            if image is None:
                continue
            with self.subTest(app["id"]):
                self.assertTrue(image["url"].startswith("https://"))
                self.assertTrue(image["url"].endswith((".AppImage", ".tar.gz")))
                self.assertRegex(image["sha256"], r"^[0-9a-f]{64}$")
                self.assertNotIn("latest", image["url"])
                self.assertIn(app["version"], image["url"])
                for arg in image.get("args", []):
                    self.assertRegex(arg, r"^--[a-z][a-z0-9-]*$")

    def test_heroic_comes_as_deb_and_appimage(self):
        heroic = [a for a in extras() if a["id"] == "com.heroicgameslauncher.hgl"]
        self.assertEqual(len(heroic), 1)
        self.assertEqual(heroic[0]["package"], "heroic")
        self.assertIn("appimage", heroic[0])

    def test_quadra_comes_as_its_appimage_and_leads_roblox(self):
        quadra = [a for a in extras() if a["id"] == "org.quadrahq.Quadra"]
        self.assertEqual(len(quadra), 1)
        self.assertNotIn("package", quadra[0])
        self.assertEqual(quadra[0]["categories"], ["Game"])
        image = quadra[0]["appimage"]
        self.assertTrue(image["url"].startswith("https://github.com/QuadraHQ/Quadra/releases/download/"))
        # the Roblox player's window, a program Quadra starts, has a taskbar entry of its own
        self.assertEqual(image["windows"], [{"id": "com.roblox.RobloxPlayer", "name": "Roblox"}])
        found = {alt["windows"]: alt["apps"] for alt in alternatives()}
        self.assertEqual(found["Roblox"], ["org.quadrahq.Quadra", "org.vinegarhq.Sober", "io.github.CoderDayton.nightcap"])
        collections = (ROOT / "src" / "qml" / "ui" / "Collections.qml").read_text(encoding="utf-8")
        self.assertIn('"org.quadrahq.Quadra", "org.vinegarhq.Sober"', collections)

    def test_rustudio_replaces_vinegar_and_is_found_by_every_name(self):
        found = [a for a in extras() if a["id"] == "org.rustudio.RuStudio"]
        self.assertEqual(len(found), 1)
        app = found[0]
        self.assertEqual(app["categories"], ["Development"])
        self.assertEqual(app["license"], "GPL-3.0-only")
        # Vinegar stays for whoever installed it but is not offered any more
        self.assertEqual(json.loads((DATA / "extras.json").read_text(encoding="utf-8"))["retired"],
                         ["org.vinegarhq.Vinegar"])
        words = {w.lower() for w in app["keywords"]}
        alt = [a for a in alternatives() if "org.rustudio.RuStudio" in a["apps"]]
        self.assertEqual([a["windows"] for a in alt], ["Roblox Studio"])
        words |= {w.lower() for w in alt[0]["words"] + [alt[0]["windows"]]}
        for wanted in ("roblox", "roblox studio", "studio", "vinegar"):
            self.assertIn(wanted, words)
        # always the newest release: the Store follows the maker's GitHub releases
        image = app["appimage"]
        self.assertEqual(image["updates"], {"github": "rustudio-org/rustudio", "asset": "rustudio-linux-x86_64.tar.gz"})
        self.assertTrue(image["url"].startswith("https://github.com/rustudio-org/rustudio/releases/download/v"))
        self.assertRegex(image["sha256"], r"^[0-9a-f]{64}$")
        self.assertEqual(image["archive"], "rustudio")
        self.assertEqual(set(image["env"]), {"RUSTUDIO_API_DUMP", "RUSTUDIO_SUITE_PLUGINS_DIR"})
        self.assertEqual(image["windows"], [{"id": "rustudio", "name": "RuStudio"}])
        self.assertGreaterEqual(png_size(DATA / "icons" / "rustudio.png")[0], 128)
        collections = (ROOT / "src" / "qml" / "ui" / "Collections.qml").read_text(encoding="utf-8")
        self.assertIn('"org.rustudio.RuStudio"', collections)

    def test_opencode_as_its_makers_deb(self):
        # one OpenCode in the Store: the Flathub id, so the .deb (ranked
        # before Flatpak) and the Flatpak are two ways to install one app
        opencode = [a for a in extras() if a.get("package") == "opencode"]
        self.assertEqual(len(opencode), 1)
        app = opencode[0]
        self.assertEqual(app["id"], "ai.opencode.opencode")
        self.assertEqual(app["desktop"], "ai.opencode.desktop.desktop")
        self.assertTrue(app["url"].startswith("https://github.com/anomalyco/opencode/releases/download/v"))
        self.assertEqual(app["updates"], {"github": "anomalyco/opencode",
                                          "asset": "opencode-desktop-linux-amd64.deb"})

    def test_claude_and_chatgpt_are_pinned_official_packages(self):
        apps = {app["id"]: app for app in extras()}
        claude = apps["com.anthropic.Claude"]
        self.assertEqual(claude["package"], "claude-desktop")
        self.assertEqual(claude["version"], "20.10192.1")
        self.assertEqual(claude["desktop"], "com.anthropic.Claude.desktop")
        self.assertTrue(claude["url"].startswith(
            "https://downloads.claude.ai/claude-desktop/apt/stable/pool/"))
        self.assertRegex(claude["sha256"], r"^[0-9a-f]{64}$")

        chatgpt = apps["com.openai.ChatGPT"]
        self.assertEqual(chatgpt["package"], "chatgpt")
        self.assertEqual(chatgpt["version"], "26.1218.102019")
        self.assertEqual(chatgpt["desktop"], "chatgpt.desktop")
        self.assertTrue(chatgpt["url"].startswith(
            "https://persistent.oaistatic.com/codex-app-prod/linux/deb/pool/"))
        self.assertRegex(chatgpt["sha256"], r"^[0-9a-f]{64}$")

    def test_horizon_comes_as_its_appimage(self):
        horizon = [a for a in extras() if a["id"] == "dev.playhorizon.Horizon"]
        self.assertEqual(len(horizon), 1)
        app = horizon[0]
        self.assertNotIn("package", app)
        self.assertNotIn("url", app)
        self.assertEqual(app["categories"], ["Game"])
        self.assertEqual(
            app["appimage"]["url"],
            f"https://github.com/horizon-rust/horizon/releases/download/launcher%40{app['version']}/horizon-launcher-linux-x86_64.AppImage",
        )
        self.assertRegex(app["appimage"]["sha256"], r"^[0-9a-f]{64}$")
        self.assertEqual(app["icon"], "/usr/share/raye-store/icons/horizon.png")
        self.assertTrue((DATA / "icons" / "horizon.png").is_file())

    def test_xylarblox_says_first_what_roblox_can_do(self):
        # the first line of the description stands beside the Install button
        found = [a for a in extras() if a["id"] == "org.xylarblox.XylarBlox"]
        self.assertEqual(len(found), 1)
        words = found[0]["description"]
        first = {code: text.split("</p>")[0] for code, text in words.items()}
        self.assertEqual(first["en"], "<p>Roblox can close an account that uses a modified client.")
        self.assertEqual(first["fr"], "<p>Roblox peut fermer un compte qui utilise un client modifié.")
        for code, text in first.items():
            with self.subTest(code):
                self.assertIn("Roblox", text)
                self.assertNotIn("XylarBlox", text)
                self.assertEqual(words[code].count("<p>"), 3)

    def test_only_known_projects_update_themselves(self):
        # what follows "updates" installs as administrator without anybody at
        # Raye looking at it: only the projects of this list (CONTRIBUTING.md)
        known = {"storytold/craft-launcher", "Heroic-Games-Launcher/HeroicGamesLauncher", "QuadraHQ/Quadra",
                 "anomalyco/opencode", "rustudio-org/rustudio",
                 "XylarBloxHQ/XylarBlox"}

        def followed(node):
            if isinstance(node, dict):
                if isinstance(node.get("updates"), dict):
                    yield node["updates"].get("github")
                node = node.values()
            elif not isinstance(node, list):
                return
            for child in node:
                yield from followed(child)
        self.assertEqual(set(followed(extras())), known)

    def test_foreign_architecture_list(self):
        listed = json.loads((DATA / "apt-foreign.json").read_text(encoding="utf-8"))["packages"]
        self.assertEqual(listed["steam-installer"]["architectures"], ["i386"])
        for name, entry in listed.items():
            self.assertRegex(name, r"^[a-z0-9][a-z0-9+.-]+$")
            self.assertTrue(set(entry["architectures"]) <= {"i386"})

    def test_one_entry_per_package(self):
        packages = [a["package"] for a in extras() if "package" in a]
        self.assertEqual(len(packages), len(set(packages)))
        ids = [a["id"] for a in extras()]
        self.assertEqual(len(ids), len(set(ids)))

    def test_icons(self):
        for app in extras():
            with self.subTest(app["id"]):
                # an app in its makers' repository: we link to their icon, we don't copy it
                if "flatpak" in app:
                    self.assertTrue(app["icon"].startswith("https://"))
                    continue
                self.assertTrue(app["icon"].startswith("/usr/share/raye-store/icons/"))
                path = DATA / "icons" / app["icon"].removeprefix("/usr/share/raye-store/icons/")
                self.assertTrue(path.is_file(), path)
                self.assertGreaterEqual(min(png_size(path)), 128)

    def test_says_what_it_is(self):
        for app in extras():
            with self.subTest(app["id"]):
                self.assertRegex(app["id"], APP_ID)
                self.assertTrue(app["name"].strip())
                self.assertTrue(app["categories"])
                if "desktop" in app:
                    self.assertRegex(app["desktop"], r"^[A-Za-z0-9][A-Za-z0-9._-]*\.desktop$")
                if "homepage" in app:
                    self.assertTrue(app["homepage"].startswith("https://"))

    def test_both_languages(self):
        # ArtCraft came before the file had French
        for app in extras():
            if isinstance(app["summary"], str):
                continue
            for key in ("summary", "description"):
                with self.subTest(app["id"], key=key):
                    self.assertTrue(app[key]["en"].strip())
                    self.assertTrue(app[key]["fr"].strip())
                    self.assertNotEqual(app[key]["en"], app[key]["fr"])


class TestAlternatives(unittest.TestCase):
    def test_no_wallpaper_app_that_covers_the_desktop(self):
        # Hidamari opens a normal window over the whole desktop on KDE Wayland
        every = [app for alt in alternatives() for app in alt["apps"]]
        self.assertNotIn("io.github.jeffshee.Hidamari", every)

    def test_enough(self):
        self.assertGreaterEqual(len(alternatives()), 50)

    def test_entries(self):
        names = set()
        for alt in alternatives():
            with self.subTest(alt.get("windows")):
                self.assertTrue(alt["windows"].strip())
                self.assertNotIn(alt["windows"].lower(), names)
                names.add(alt["windows"].lower())
                self.assertTrue(alt["apps"])
                self.assertEqual(len(alt["apps"]), len(set(alt["apps"])))
                for app in alt["apps"]:
                    self.assertRegex(app, APP_ID)
                for word in alt.get("words", []):
                    self.assertTrue(word.strip())

    def test_raye_entries_exist(self):
        # an id that is not on Flathub must be one Raye offers itself
        offered = {a["id"] for a in extras()}
        for alt in alternatives():
            for app in alt["apps"]:
                if app.startswith(("io.balena.", "com.teamviewer.", "net.mullvad.")):
                    self.assertIn(app, offered)

    def test_game_stores_lead_to_launchers(self):
        found = {alt["windows"]: alt["apps"] for alt in alternatives()}
        self.assertEqual(found["GOG Galaxy"][0], "com.heroicgameslauncher.hgl")
        self.assertEqual(found["Amazon Games"][0], "com.heroicgameslauncher.hgl")
        for store in ("Battle.net", "EA app", "Ubisoft Connect"):
            self.assertEqual(found[store][0], "net.lutris.Lutris")

    def test_spice_leads_to_remote_viewer(self):
        spice = next(alt for alt in alternatives() if alt["windows"] == "SPICE")
        self.assertEqual(spice["apps"], ["remote-viewer.desktop"])
        self.assertCountEqual(spice["words"], ["virt-viewer for Windows", "remote viewer"])

    def test_dj_software_leads_to_mixxx(self):
        found = {alt["windows"]: alt for alt in alternatives()}
        for name in ("rekordbox", "Serato DJ", "Virtual DJ", "Traktor"):
            with self.subTest(name):
                self.assertEqual(found[name]["apps"][0], "org.mixxx.Mixxx")
        words = {w.lower() for name in found for w in [name] + found[name].get("words", [])
                 if found[name]["apps"][0] == "org.mixxx.Mixxx"}
        for typed in ("rekordbox", "serato", "virtual dj", "virtualdj", "traktor"):
            self.assertIn(typed, words)



class TestAgeRatings(unittest.TestCase):
    def test_nightcap_has_the_rating_of_sober(self):
        # Sober's own store data on Flathub: 15
        app = next(a for a in extras() if a["name"] == "Nightcap")
        self.assertEqual(app.get("minimumAge"), 15)

    def test_page_says_not_rated_when_unknown(self):
        page = (ROOT / "src/qml/AppPage.qml").read_text()
        self.assertEqual(page.count('"Not rated"'), 2)


class TestRobloxLinks(unittest.TestCase):
    def test_sober_keeps_them_when_it_is_installed(self):
        # a default whose app is absent is skipped: Nightcap alone still gets them
        lines = (DATA / "mimeapps.list").read_text().splitlines()
        for scheme in ("roblox", "roblox-player"):
            with self.subTest(scheme):
                self.assertIn(f"x-scheme-handler/{scheme}=org.vinegarhq.Sober.desktop", lines)

    def test_nightcaps_page_says_so(self):
        app = next(a for a in extras() if a["name"] == "Nightcap")
        for lang, text in app["description"].items():
            with self.subTest(lang):
                self.assertIn("Sober", text)

class TestAutoUpdateUnits(unittest.TestCase):
    def test_never_for_system_accounts(self):
        # the sign-in screen's own account has no home to update: exit 127
        for unit in ("raye-store-autoupdate.service", "raye-store-autoupdate.timer"):
            with self.subTest(unit):
                head = (DATA / unit).read_text().split("\n[", 1)[0]
                self.assertIn("\nConditionUser=!@system\n", head + "\n")


if __name__ == "__main__":
    unittest.main()
