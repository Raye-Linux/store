# SPDX-License-Identifier: GPL-3.0-or-later
"""Every word the Store takes from its data files comes in all the
languages Raye offers, and each reader picks the user's."""
import json
import os
import pathlib
import runpy
import sys
import unittest
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parent.parent
LANGUAGES = ["en", "fr", "de", "es", "hu", "it", "pt_BR", "ru", "uk"]


class TestDataLanguages(unittest.TestCase):
    def test_json_words(self):
        for name, key in (("extras.json", "apps"), ("windows-programs.json", "programs")):
            data = json.loads((ROOT / "data" / name).read_text(encoding="utf-8"))
            for entry in data[key]:
                for field in ("summary", "description"):
                    words = entry.get(field)
                    if not isinstance(words, dict):
                        continue
                    with self.subTest(name, entry=entry["name"], field=field):
                        self.assertEqual(sorted(words), sorted(LANGUAGES))
                        for code in LANGUAGES[2:]:
                            self.assertTrue(words[code].strip(), code)
                            self.assertNotEqual(words[code], words["en"], code)
                            self.assertEqual(words[code].count("<p>"), words["en"].count("<p>"), code)

    def test_appimage_comment(self):
        reader = runpy.run_path(str(ROOT / "src" / "raye-store-appimage"))
        entry = {"key": "k", "name": "K", "args": [], "icon": "", "categories": [],
                 "summary": {"en": "Play", "fr": "Jouer", "hu": "Játék", "pt_BR": "Jogar"}}
        for locale, comment in (("hu_HU.UTF-8", "Játék"), ("pt_PT.UTF-8", "Jogar"),
                                ("fr_FR.UTF-8", "Jouer"), ("de_DE.UTF-8", "Play"), ("C", "Play")):
            with self.subTest(locale), mock.patch.dict(os.environ, {"LANGUAGE": "", "LC_ALL": "", "LC_MESSAGES": "", "LANG": locale}):
                text = reader["desktop_text"](entry, "/x.AppImage")
                self.assertIn("Comment=Play\n", text)
                if comment != "Play":
                    lang = {"hu": "hu", "pt": "pt_BR", "fr": "fr"}[locale[:2]]
                    self.assertIn("Comment[%s]=%s\n" % (lang, comment), text)

    def test_notifications(self):
        groups = (ROOT / "data" / "raye-store.notifyrc").read_text(encoding="utf-8").split("\n[")
        for group in groups:
            keys = {line.split("=", 1)[0] for line in group.splitlines() if "=" in line}
            for key in ("Name", "Comment"):
                if key + "[fr]" in keys:
                    with self.subTest(group.split("]")[0], key=key):
                        for code in LANGUAGES[1:]:
                            self.assertIn("%s[%s]" % (key, code), keys)


if __name__ == "__main__":
    sys.dont_write_bytecode = True
    unittest.main()
