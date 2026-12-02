# SPDX-License-Identifier: GPL-3.0-or-later
import io
import json
from pathlib import Path
import runpy
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
refresh = runpy.run_path(str(ROOT / "tools/refresh-extra-updates"))
feeds = runpy.run_path(str(ROOT / "src/raye-store-feeds"))
extra = runpy.run_path(str(ROOT / "src/raye-store-extra"))


class TestUpdates(unittest.TestCase):
    def test_highest_stable_release_with_asset(self):
        def release(version, **flags):
            return dict(tag_name=f"v{version}", assets=[{"name": "opencode.deb"}], **flags)

        releases = [release("1.19.6"), release("2.4.3"), release("2.4.2"),
                    release("9.0.0", prerelease=True), release("8.0.0", draft=True)]
        self.assertEqual(refresh["pick"](releases, "opencode.deb")[0], "2.4.3")

    @unittest.skipUnless(all(map(shutil.which, ("gpg", "gpgv", "gpgconf"))), "GnuPG required")
    def test_publish_and_read_a_real_signature(self):
        folder = Path(self.enterContext(tempfile.TemporaryDirectory(prefix="raye-key-", dir="/tmp")))
        home = folder / "gpg"
        home.mkdir(mode=0o700)
        self.addCleanup(subprocess.run, ["gpgconf", "--homedir", home, "--kill", "gpg-agent"],
                        capture_output=True)
        key = "Raye Test <test@example.invalid>"
        gpg = ["gpg", "--batch", "--homedir", home]
        subprocess.run([*gpg, "--passphrase", "", "--quick-generate-key", key,
                        "ed25519", "sign", "never"], check=True, capture_output=True)
        keyring = folder / "ring.gpg"
        keyring.write_bytes(subprocess.check_output([*gpg, "--export"]))
        fingerprint = subprocess.check_output([*gpg, "--with-colons", "--fingerprint"],
                                              text=True).split("fpr:::::::::")[1].split(":")[0]
        app = {"package": "opencode", "version": "2.5.0",
               "url": "https://example.invalid/opencode.deb", "sha256": "a" * 64}
        feed = {"format": 1, "generated": 2, "apps": [app]}
        stage, dst = folder / "stage", folder / "public"
        refresh["write_signed"](feed, stage, str(home), fingerprint, str(keyring))
        self.assertEqual(feeds["publish"](stage, dst, str(keyring)), 1)
        self.assertEqual(extra["signed_updates"](dst, str(keyring)), {"opencode": app})

        name = feeds["UPDATES"]
        (stage / name).write_text(json.dumps(dict(feed, generated=3)))
        self.assertEqual(feeds["publish"](stage, dst, str(keyring)), 0)
        self.assertEqual(json.loads((dst / name).read_bytes()), feed)

        (dst / name).write_bytes((stage / name).read_bytes())
        self.assertEqual(extra["signed_updates"](dst, str(keyring)), {})

    def test_update_all_rejects_a_sha256_mismatch(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            app = {"package": "opencode", "version": "2.5.0",
                   "url": "https://example.invalid/opencode.deb", "sha256": "a" * 64}
            catalog = folder / "catalog.json"
            catalog.write_text(json.dumps({"apps": [dict(app, version="2.4.3")]}))
            update, download = extra["update_all"], extra["download"]
            with patch.dict(update.__globals__, {
                "signed_updates": lambda: {"opencode": app},
                "installed_version": lambda _: "2.4.3",
                "download": lambda url, sha, **_: download(url, sha, folder, opener=self),
                "install_deb": lambda *_: self.fail("unverified payload reached APT"),
            }):
                self.assertEqual(update(catalog), 1)

    def test_missing_signature_blocks_a_feed(self):
        with tempfile.TemporaryDirectory() as tmp:
            stage = Path(tmp)
            (stage / feeds["UPDATES"]).write_text('{"format":1,"generated":1,"apps":[]}')
            self.assertEqual(extra["signed_updates"](stage), {})
            self.assertEqual(feeds["publish"](stage, stage / "public"), 0)

    def open(self, *_args, **_kwargs):
        response = io.BytesIO(b"wrong .deb content")
        response.headers = {}
        return response


if __name__ == "__main__":
    unittest.main()
