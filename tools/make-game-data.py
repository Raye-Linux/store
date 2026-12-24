#!/usr/bin/python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes the Store's small copy for "Does this game work?".

    tools/make-game-data.py --reports reports_piiremoved.json --reports-date 2026-11-01 \\
        --anticheat games.json --checked 2026-12-23 > data/games-check.json

reports: ProtonDB's monthly export (github.com/bdefore/protondb-data),
Open Database License 1.0. The copy made here is under the same licence.
anticheat: games.json of Are We Anti-Cheat Yet
(github.com/AreWeAntiCheatYet/AreWeAntiCheatYet), MIT.
"""

import argparse
import collections
import datetime
import json
import sys

# too few people for an answer: not worth shipping
MIN_REPORTS = 5
# the same rule as GameData: a change is named when this many share it
SHARE, AT_LEAST = 0.3, 3

# games Raye knows do not run, whatever a list says; dated by --checked
RAYE_BLOCKED = [
    {"n": "Fortnite", "url": "https://onlineservices.epicgames.com/news/eac-linux-v2-brings-fortnite-to-linux-in-beta"},
    {"n": "VALORANT", "url": "https://playvalorant.com/en-gb/specs/"},
    {"n": "League of Legends", "url": "https://areweanticheatyet.com"},
]


def stream(path):
    """One report at a time: the export is far larger than memory allows."""
    decoder, text = json.JSONDecoder(), ""
    with open(path, encoding="utf-8") as f:
        while True:
            chunk = f.read(1 << 20)
            text += chunk
            at = 0
            while True:
                while at < len(text) and text[at] in "[], \r\n\t":
                    at += 1
                try:
                    report, at = decoder.raw_decode(text, at)
                except ValueError:
                    break
                yield report
            text = text[at:]
            if not chunk:
                if text.strip(" \r\n\t]"):
                    raise ValueError("the export ends in the middle of a report")
                return


def count(reports, since):
    games = {}
    for report in reports:
        if report["timestamp"] < since:
            continue
        app, said = report["app"], report["responses"]
        appid = app["steam"]["appId"]
        g = games.setdefault(appid, {"title": app["title"], "n": 0, "yes": 0, "oob": collections.Counter(),
                                     "needed": 0, "change": collections.Counter()})
        g["n"] += 1
        g["oob"][said.get("verdictOob")] += 1
        if said.get("verdict") != "yes":
            continue
        g["yes"] += 1
        # it ran, but not as it comes: what did they change?
        if said.get("verdictOob") == "no":
            g["needed"] += 1
            if said.get("variant") in ("ge", "experimental"):
                g["change"][(said["variant"], "")] += 1
            option = (said.get("launchOptions") or "").strip()
            if option:
                g["change"][("option", option)] += 1
    return games


def row(g):
    kind, value = "", ""
    if g["change"]:
        (best, text), n = g["change"].most_common(1)[0]
        if n >= AT_LEAST and n >= SHARE * g["needed"]:
            kind, value = best, text
    return [g["title"], g["n"], g["yes"], g["oob"]["yes"], g["oob"]["no"], kind, value]


def build(reports, anticheat, reports_date, checked):
    day = datetime.datetime.combine(reports_date, datetime.time(), datetime.timezone.utc)
    games = count(reports, (day - datetime.timedelta(days=365)).timestamp())
    return {
        "format": 1,
        "sources": {
            "awacy": {"name": "Are We Anti-Cheat Yet", "url": "https://areweanticheatyet.com",
                      "licence": "MIT", "checked": checked.isoformat()},
            "protondb": {"name": "ProtonDB player reports", "url": "https://www.protondb.com",
                         "licence": "ODbL 1.0", "checked": reports_date.isoformat()},
        },
        "raye": {"checked": checked.isoformat(), "blocked": RAYE_BLOCKED},
        "anticheat": [{"n": x["name"], "s": str((x.get("storeIds") or {}).get("steam", "")),
                       "st": x["status"], "ac": x.get("anticheats", [])} for x in anticheat],
        "reports": {appid: row(g) for appid, g in sorted(games.items()) if g["n"] >= MIN_REPORTS},
    }


def main(argv):
    p = argparse.ArgumentParser()
    for name in ("--reports", "--anticheat"):
        p.add_argument(name, required=True)
    for name in ("--reports-date", "--checked"):
        p.add_argument(name, required=True, type=datetime.date.fromisoformat)
    a = p.parse_args(argv)
    with open(a.anticheat, encoding="utf-8") as f:
        anticheat = json.load(f)
    json.dump(build(stream(a.reports), anticheat, a.reports_date, a.checked),
              sys.stdout, ensure_ascii=False, separators=(",", ":"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
