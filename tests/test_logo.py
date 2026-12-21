#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The eye was Raye's logo until 16 December 2026. A page with nothing to show
still drew one; only the "who can see this" line keeps an eye, as a plain sign."""

import re
from pathlib import Path

QML = Path(__file__).resolve().parent.parent / "src" / "qml"


def test_no_page_draws_the_old_eye():
    users = {f.name for f in QML.rglob("*.qml") if re.search(r'"eye"', f.read_text())}
    assert users == {"ReviewDialog.qml"}
