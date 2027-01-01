# SPDX-License-Identifier: GPL-3.0-or-later
"""The loading picture and the page it stands for are never seen together.

Apps, Games, Library and Settings are made in slices (an asynchronous
Loader). Qt puts such a page on the screen with its first slice, long before
the Loader is Ready: "Loading" and its grey boxes lay under the real page,
and scrolling asked for more rows and kept them there (Raye 4.0). The page
stays hidden and takes no wheel or click until it is whole.
"""
import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
MAIN = (ROOT / "src" / "qml" / "Main.qml").read_text(encoding="utf-8")
CODE = "\n".join(line.split("//", 1)[0] for line in MAIN.splitlines())


def block(start):
    """The { } block that opens at or after `start`, without its braces."""
    first = CODE.index("{", start)
    depth = 0
    for i in range(first, len(CODE)):
        depth += {"{": 1, "}": -1}.get(CODE[i], 0)
        if depth == 0:
            return CODE[first + 1:i]
    raise AssertionError("a block of Main.qml is not closed")


def own_lines(text):
    """What a block says itself, not what the blocks in it say."""
    kept, depth = [], 0
    for line in text.splitlines():
        if depth == 0:
            kept.append(line.strip())
        depth += line.count("{") - line.count("}")
    return kept


class LoadingPage(unittest.TestCase):
    def setUp(self):
        self.pages = {}
        for found in re.finditer(r"^\s*(\w+) \{\s*id: (\w+Loader)\b", CODE, re.M):
            self.pages[found.group(2)] = (found.group(1), own_lines(block(found.start())))
        part = re.search(r"component SlicedPage: Loader \{", CODE)
        self.sliced = own_lines(block(part.start())) if part else []

    def lines(self, name):
        kind, own = self.pages[name]
        return own + (self.sliced if kind == "SlicedPage" else [])

    def test_the_loading_picture_follows_the_pages_made_in_slices(self):
        shown = re.search(r"PageLoading \{.*?visible: \[([^\]]*)\]", CODE, re.S)
        self.assertIsNotNone(shown)
        named = {n.strip() for n in shown.group(1).split(",")}
        made = {n for n in self.pages if "asynchronous: true" in self.lines(n)}
        self.assertEqual(named, made)
        self.assertEqual(named, {"appsLoader", "gamesLoader", "libraryLoader", "settingsLoader"})

    def test_a_page_is_neither_seen_nor_reached_before_it_is_whole(self):
        for name in self.pages:
            own = self.lines(name)
            if "asynchronous: true" not in own:
                continue
            with self.subTest(name):
                self.assertIn("opacity: status === Loader.Ready ? 1 : 0", own)
                self.assertIn("enabled: status === Loader.Ready", own)


if __name__ == "__main__":
    unittest.main()
