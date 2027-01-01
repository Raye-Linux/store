# SPDX-License-Identifier: GPL-3.0-or-later
"""An app page shows the state of the app it shows, not of the one before.

AppPage is reused when an app opens from a link (raye-store --open, an
appstream:// link): only its `app` changes. `target` is a binding on app
and format, and onAppChanged may run before that binding has followed the
new app. refresh() used to read `target`, so a page opened over Steam (on
this PC) showed KMines, not installed, with Open and Uninstall and
"Installed on this PC" (VM 130, 2026-11-25). refresh() works the ref out
of app and format itself.
"""
import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
PAGE = (ROOT / "src" / "qml" / "AppPage.qml").read_text(encoding="utf-8")


def function_body(text, name):
    start = re.search(r"function %s\s*\([^)]*\)\s*\{" % re.escape(name), text)
    assert start, name
    depth, i = 1, start.end()
    while depth:
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        i += 1
    return text[start.end():i - 1]


def code_only(text):
    return "\n".join(line.split("//", 1)[0] for line in text.splitlines())


class AppPageState(unittest.TestCase):
    def test_refresh_does_not_read_the_target_binding(self):
        body = code_only(function_body(PAGE, "refresh"))
        self.assertIsNone(re.search(r"\btarget\b", body),
                          "refresh() reads `target`, which can still be the previous app")

    def test_a_new_app_is_refreshed(self):
        handler = re.search(r"onAppChanged:\s*\{(.*?)\n    \}", PAGE, re.S)
        self.assertIsNotNone(handler)
        self.assertIn("refresh()", handler.group(1))

    def test_an_app_that_covers_the_desktop_says_so_beside_install(self):
        """Hidamari hid a person's whole desktop on KDE, and its page said nothing."""
        code = code_only(PAGE)
        bar = re.search(r"InfoBar \{[^{}]*visible: page\.coversDesktop\b[^{}]*\}", code, re.S)
        self.assertIsNotNone(bar, "the page of such an app shows no warning")
        self.assertIn('severity: "warning"', bar.group(0))
        self.assertIn("closable: false", bar.group(0))
        self.assertIn("catalog.coversDesktop(", code)
        # read before the click, so above the progress of the install
        self.assertLess(code.index("id: installButton"), bar.start())
        self.assertLess(bar.start(), code.index("JobStatus {"))


if __name__ == "__main__":
    unittest.main()
