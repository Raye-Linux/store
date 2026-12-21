#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fail when a language present in the source is missing from the packages.

Run from the source root once dh_install has filled debian/<package>/.
Every po/<language>/<name>.po with at least one translation must have a
compiled <domain>.mo for that language in one of the packages.

usage: check_built_languages.py [package folder ...]   (default: debian/*/)
"""
import pathlib
import subprocess
import sys

SKIP = {"tests", "autotests", "debian", "build", "vendor", "fixtures"}
# Not catalogues of their own: merged into each app (chrome), or a domain of
# upstream KDE that its language packs carry (portal).
MERGED = {"chrome", "portal"}


def has_translation(path):
    """True or False, and True for a file msgfmt rejects: it must not pass."""
    run = subprocess.run(["msgfmt", "--statistics", "-o", "/dev/null", str(path)],
                         capture_output=True, text=True, env={"LC_ALL": "C", "PATH": "/usr/bin:/bin"})
    if run.returncode:
        print(f"BROKEN {path}: {run.stderr.splitlines()[0]}")
        return True
    return not run.stderr.startswith("0 translated")


def domain_of(path, root, per_app):
    """The .mo a catalogue ends up in, or None when another test covers it."""
    if per_app:
        app = path.relative_to(root).parts[0]
        return None if app in MERGED else "raye-" + app
    return path.stem


def main():
    root = pathlib.Path.cwd()
    packages = [pathlib.Path(p) for p in sys.argv[1:]] or [p for p in (root / "debian").iterdir() if p.is_dir()]
    # apps: one folder per app, each merging its fragments into raye-<folder>
    per_app = (root / "cmake" / "RayeTranslations.cmake").exists()
    built = {(mo.parent.parent.name, mo.stem) for p in packages for mo in p.rglob("*.mo")}
    wanted = {}
    for path in root.rglob("po/*/*.po"):
        if SKIP & set(path.relative_to(root).parts):
            continue
        domain = domain_of(path, root, per_app)
        if domain and has_translation(path):
            wanted.setdefault((path.parent.name, domain), path.relative_to(root))
    missing = sorted(k for k in wanted if k not in built)
    for language, domain in missing:
        print(f"MISSING {language} {domain}.mo (source: {wanted[(language, domain)]})")
    print(f"{len(wanted) - len(missing)} of {len(wanted)} catalogues are in the packages")
    return 1 if missing or not wanted else 0


if __name__ == "__main__":
    sys.exit(main())
