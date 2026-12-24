# SPDX-License-Identifier: GPL-3.0-or-later
"""The generator of the Store's copy for "Does this game work?", and the
copy that is shipped."""

import datetime
import importlib.util
import json
import pathlib
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location("make_game_data", ROOT / "tools" / "make-game-data.py")
gen = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gen)

DAY = datetime.date(2026, 11, 1)
NEW = datetime.datetime(2026, 10, 1, tzinfo=datetime.timezone.utc).timestamp()
OLD = datetime.datetime(2024, 1, 1, tzinfo=datetime.timezone.utc).timestamp()


def report(appid, when=NEW, **said):
    return {"app": {"steam": {"appId": appid}, "title": "Game " + appid}, "timestamp": when, "responses": said}


class Generator(unittest.TestCase):
    def test_counts_the_past_year_and_names_the_shared_change(self):
        reports = [report("1", verdict="yes", verdictOob="no", variant="ge") for _ in range(4)]
        reports += [report("1", verdict="no", verdictOob="no"), report("1", OLD, verdict="no")]
        reports += [report("2", verdict="yes") for _ in range(4)]  # too few
        out = gen.build(reports, [], DAY, DAY)
        self.assertEqual(out["reports"], {"1": ["Game 1", 5, 4, 0, 5, "ge", ""]})

    def test_changes_that_differ_are_not_named(self):
        reports = [report("1", verdict="yes", verdictOob="no", variant="official", launchOptions=f"-x{i}")
                   for i in range(8)]
        self.assertEqual(gen.build(reports, [], DAY, DAY)["reports"]["1"][5:], ["", ""])

    def test_a_cut_export_is_an_error(self):
        with tempfile.TemporaryDirectory() as d:
            path = pathlib.Path(d, "r.json")
            path.write_text("[" + json.dumps(report("1")) + ',{"app":')
            with self.assertRaises(ValueError):
                list(gen.stream(path))


class Shipped(unittest.TestCase):
    def test_the_shipped_copy_has_its_sources_and_the_blocked_games(self):
        data = json.loads((ROOT / "data" / "games-check.json").read_text(encoding="utf-8"))
        self.assertEqual(data["format"], 1)
        self.assertEqual(data["sources"]["protondb"]["licence"], "ODbL 1.0")
        self.assertEqual(data["sources"]["awacy"]["licence"], "MIT")
        self.assertIn("Fortnite", [x["n"] for x in data["raye"]["blocked"]])
        self.assertGreater(len(data["reports"]), 1500)
        self.assertGreater(len(data["anticheat"]), 500)


if __name__ == "__main__":
    unittest.main()
