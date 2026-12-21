# SPDX-License-Identifier: GPL-3.0-or-later
"""The words raye-store-migrate keeps itself (the note after the move from
Flatpak) exist in every language Raye offers."""
import importlib.machinery
import importlib.util
import pathlib
import sys
import unittest

sys.dont_write_bytecode = True
HELPER = pathlib.Path(__file__).resolve().parent.parent / "src" / "raye-store-migrate"
loader = importlib.machinery.SourceFileLoader("raye_store_migrate_words", str(HELPER))
rsm = importlib.util.module_from_spec(importlib.util.spec_from_loader(loader.name, loader))
loader.exec_module(rsm)

SPOKEN = ["fr", "es", "de", "pt", "it", "hu", "ru", "uk"]


class Words(unittest.TestCase):
    def test_every_language_has_every_key(self):
        for lang in SPOKEN:
            with self.subTest(lang=lang):
                self.assertEqual(set(rsm.WORDS.get(lang, {})), set(rsm.WORDS["en"]))
                for key, text in rsm.WORDS[lang].items():
                    self.assertTrue(text and text != rsm.WORDS["en"][key], key)

    def test_the_session_language_picks_the_words(self):
        for lang in SPOKEN:
            with self.subTest(lang=lang):
                self.assertEqual(rsm.language({"LANG": lang + "_XX.UTF-8"}), lang)
                self.assertEqual(rsm.language({"LANG": "en_US.UTF-8", "LANGUAGE": lang + ":en"}), lang)
        self.assertEqual(rsm.language({"LANG": "ja_JP.UTF-8"}), "en")
        self.assertEqual(rsm.language({}), "en")


if __name__ == "__main__":
    unittest.main()
