# SPDX-License-Identifier: GPL-3.0-or-later
"""Each command of raye-store-extra has one polkit action of its own."""
import pathlib
import re
import unittest
import xml.etree.ElementTree as ET

REPO = pathlib.Path(__file__).resolve().parent.parent
HELPER = "/usr/libexec/raye-store-extra"
KEY = "org.freedesktop.policykit.exec."
ASKS = {"install-file", "repair", "clean"}      # always with the password


class HelperRules(unittest.TestCase):
    def setUp(self):
        self.actions = {}
        for action in ET.parse(REPO / "data/org.raye.store.extra.policy").getroot().iter("action"):
            notes = {a.get("key"): a.text for a in action.iter("annotate")}
            self.assertEqual(notes.get(KEY + "path"), HELPER)
            command = notes.get(KEY + "argv1")
            self.assertTrue(command, action.get("id") + " fits every command")
            self.assertNotIn(command, self.actions)
            self.actions[command] = action.get("id")

    def test_every_command_has_its_action(self):
        self.assertEqual(set(self.actions), {"install", "remove", "update", "update-all"} | ASKS)

    def test_every_command_the_store_sends_has_its_action(self):
        code = (REPO / "src/installer.cpp").read_text(encoding="utf-8")
        line = next(x for x in code.splitlines() if 'QLatin1String("raye") && (verb' in x)
        sent = set(re.findall(r'verb == QLatin1String\("([a-z-]+)"\)', line))
        self.assertEqual(sent, {"install", "remove", "update"})
        self.assertLessEqual(sent, set(self.actions))

    def test_the_rules_let_only_the_others_through(self):
        rules = (REPO / "data/51-raye-store.rules").read_text(encoding="utf-8")
        for command, action in self.actions.items():
            self.assertEqual('"%s"' % action in rules, command not in ASKS, command)


if __name__ == "__main__":
    unittest.main()
