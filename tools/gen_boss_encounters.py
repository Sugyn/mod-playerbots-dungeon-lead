#!/usr/bin/env python3
"""Writes data/boss_encounters.tsv: the kill-credit encounters of every map the routes use.

  tools/gen_boss_encounters.py --dbc <DungeonEncounter.dbc> --encounters <file> [--routes <csv>] [--out <tsv>]

An encounter is a DungeonEncounter.dbc row (map, difficulty, `encounterIndex` = its bit of the
instance's completed-encounter mask, name) whose id has an `instance_encounters` row of credit type 0
(a creature kill); the credit entry is that row's `creditEntry`. The DBC is the server's
DungeonEncounter.dbc. `--encounters` is either a mysqldump of `instance_encounters` or a tab-separated
export of the live table, one row per line:

  mysql -N -B -e "SELECT entry, creditType, creditEntry FROM instance_encounters" <world database> > encounters.tsv

The validator (tools/validate_routes.py) reads the file, and so does nothing else: the worldserver
resolves the same encounters itself at route load. Regenerate it after the world database or the DBC
changes, or when a route gets a map it did not have.
"""
import argparse
import csv
import re
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CREDIT_KILL_CREATURE = 0


def read_dbc(path):
    """Yields (id, map, difficulty, bit, name) of DungeonEncounter.dbc (3.3.5a layout)."""
    raw = Path(path).read_bytes()
    magic, records, fields, size, _strings = struct.unpack("<4sIIII", raw[:20])
    if magic != b"WDBC" or fields < 6:
        sys.exit(f"{path}: not a DungeonEncounter.dbc")
    data = raw[20:20 + records * size]
    strings = raw[20 + records * size:]
    for i in range(records):
        r = struct.unpack("<" + "I" * fields, data[i * size:(i + 1) * size])
        end = strings.index(b"\0", r[5])
        yield r[0], r[1], r[2], r[4], strings[r[5]:end].decode("utf-8", "replace")


def read_credits(path):
    """encounter id -> credit entry, for the kill-creature rows of an instance_encounters dump or export."""
    text = Path(path).read_text(errors="replace")
    out = {}
    if "INSERT INTO" in text:
        # (entry,creditType,creditEntry,lastEncounterDungeon,'comment')
        for m in re.finditer(r"\((\d+),(\d+),(\d+),\d+,'(?:[^'\\]|\\.)*'\)", text):
            if int(m[2]) == CREDIT_KILL_CREATURE:
                out[int(m[1])] = int(m[3])
        return out
    for line in text.splitlines():
        p = line.split("\t")
        if len(p) >= 3 and all(x.strip().isdigit() for x in p[:3]) and int(p[1]) == CREDIT_KILL_CREATURE:
            out[int(p[0])] = int(p[2])
    return out


def route_maps(path):
    with open(path) as f:
        return {int(r["map"]) for r in csv.DictReader(f)}


def build_rows(dbc, encounters, maps):
    """The sorted (map, difficulty, bit, credit entry, name) rows of the encounters on `maps`."""
    credits = read_credits(encounters)
    return sorted((m, d, b, credits[i], n) for i, m, d, b, n in read_dbc(dbc) if m in maps and i in credits)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dbc", required=True)
    ap.add_argument("--encounters", required=True)
    ap.add_argument("--routes", default=str(ROOT / "data" / "dungeon_routes.csv"))
    ap.add_argument("--out", default=str(ROOT / "data" / "boss_encounters.tsv"))
    a = ap.parse_args()

    maps = route_maps(a.routes)
    rows = build_rows(a.dbc, a.encounters, maps)
    with open(a.out, "w") as f:
        f.write("# Kill-credit encounters of the route maps, written by tools/gen_boss_encounters.py from\n")
        f.write("# DungeonEncounter.dbc and the credit type 0 rows of instance_encounters; bit = the encounter's\n")
        f.write("# bit of the completed-encounter mask. Regenerate it, do not edit it.\n")
        f.write("map\tdifficulty\tbit\tcredit_entry\tname\n")
        for r in rows:
            f.write("%d\t%d\t%d\t%d\t%s\n" % r)
    print(f"{len(rows)} encounters on {len({r[0] for r in rows})} of {len(maps)} route maps")


if __name__ == "__main__":
    main()
