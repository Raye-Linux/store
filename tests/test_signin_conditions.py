"""The Store's sign-in entries start only when they have something to do."""
import pathlib
import runpy
import subprocess
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
ENTRIES = {"raye-store-steam-drives": "only-with-steam.conf", "raye-store-migration-note": "only-with-note.conf"}


class SignInConditions(unittest.TestCase):
    def test_each_condition_reaches_the_unit_of_its_entry(self):
        listed = subprocess.run(["sh", "debian/raye-store.install"], cwd=ROOT, capture_output=True, text=True).stdout
        for entry, conf in ENTRIES.items():
            self.assertTrue((ROOT / "data/autostart" / f"{entry}.desktop").is_file())
            # systemd writes "-" as \x2d in the name of the unit
            unit = "app-" + entry.replace("-", r"\x2d") + "@autostart.service.d"
            self.assertIn(f"data/autostart/{conf} usr/lib/systemd/user/{unit}\n", listed)

    def test_the_conditions_name_the_files_the_programs_read(self):
        steam = (ROOT / "data/autostart/only-with-steam.conf").read_text()
        games = runpy.run_path(str(ROOT / "src/raye-store-games"))
        self.assertIn("ConditionPathIsDirectory=%h/.var/app/" + games["STEAM"] + "\n", steam)
        self.assertIn("ConditionPathExists=!%S/raye-store/games-setup-drives\n", steam)
        note = runpy.run_path(str(ROOT / "src/raye-store-migrate"))["NOTE"]
        self.assertIn(f"ConditionPathExists=%h/{note}\n", (ROOT / "data/autostart/only-with-note.conf").read_text())


if __name__ == "__main__":
    unittest.main()
