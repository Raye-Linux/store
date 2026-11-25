"""Apps the Store opens are started with their standard streams on
/dev/null. QProcess::startDetached passes the parent's on as they are, and
a closed one stops an Electron app at launch (open EBADF, process.getStderr).
"""

from pathlib import Path

SRC = Path(__file__).resolve().parent.parent / "src"


def test_opening_an_app_goes_through_the_guard():
    for name in ("installer.cpp", "debfile.cpp"):
        text = (SRC / name).read_text()
        assert '#include "stdioguard.h"' in text, name
    installer = (SRC / "installer.cpp").read_text()
    body = installer[installer.index("bool Installer::open(") :]
    body = body[: body.index("\n}")]
    assert "RayeStdio::startDetached(" in body and "QProcess::startDetached" not in body
    deb = (SRC / "debfile.cpp").read_text()
    for fn in ("bool DebFile::open()", "bool DebFile::openInStore()"):
        part = deb[deb.index(fn) :]
        part = part[: part.index("\n}")]
        assert "RayeStdio::startDetached(" in part and "QProcess::startDetached" not in part, fn


def test_the_guard_puts_all_three_streams_on_the_null_device():
    text = (SRC / "stdioguard.h").read_text()
    for call in ("setStandardInputFile", "setStandardOutputFile", "setStandardErrorFile"):
        assert call + "(QProcess::nullDevice())" in text
