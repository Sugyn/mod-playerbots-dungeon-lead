#!/usr/bin/env python3
"""Writes data/route_needs.tsv: what each step of a route asks of the party, as categories of the capability table.

  tools/gen_route_needs.py --lfg 6 [--mysql "<cmd>"] [--cache <dir>] [--dbc-dir <dir>] [--out <file>]

For every step of the dungeon's route (data/dungeon_routes.csv) it looks at the creatures that stand around the step (the
world database) and reads their facts from data/threat_table.tsv. The rules:

  taunt:single       every step with a creature of rank 1 or above or a boss: the tank holds it (must)
  cc:<type>          two or more creatures of one creature type around the step that the threat table lets the party hold (a
                     control mask, not weak, not a boss): a user of that type's control takes one of them (want)
  interrupt:ranged   a creature around the step with a spell that is worth an interrupt (the threat table's flag, or the
                     letter I on a spell): (want)
  ranged_pull:any    a caster or ranged creature, or a group of three or more, around the step: the tank pulls it from afar,
                     with a spell or a ranged weapon, out of the others' sight (want)
  dispel:<type>      a creature's spell puts a harmful aura of a dispel type on a friend (with --dbc-dir) (want)
  heal:direct, resurrection:any   the whole route, as step 0 (heal must, resurrection want)

`severity` is must or want. `fallback` is what the plan does with no tool for the need: kill_order (the creature that matters
dies first), line_of_sight (pull around a corner, fight out of the caster's sight), tank_positioning (the tank holds the
group where it stands), none. The file is regenerated, not edited.
"""
import argparse
import csv
import math
import sys
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from tools.threat.source import Runner  # noqa: E402

RADIUS = 25.0           # yards around a step that belong to it (flat)
MAX_DZ = 15.0
CTYPE = {1: "beast", 2: "dragonkin", 3: "demon", 4: "elemental", 5: "giant", 6: "undead", 7: "humanoid", 9: "mechanical"}
FLAG_DANGEROUS_INTERRUPTIBLE, FLAG_CASTER, FLAG_BOSS, FLAG_NON_COMBAT, FLAG_WEAK = 1 << 7, 1 << 10, 1 << 11, 1 << 12, 1 << 14
FLAG_RANGED = 1 << 17
DISPEL_NAMES = {1: "magic", 2: "curse", 3: "disease", 4: "poison"}
FALLBACK = {"taunt": "tank_positioning", "cc": "kill_order", "interrupt": "line_of_sight", "ranged_pull": "line_of_sight",
            "dispel": "kill_order", "heal": "none", "resurrection": "none"}
PATH_ANCHOR_ENTRY = "1"  # the dummy creature entry of a navigation anchor row (DungeonRouteStep::IsPathAnchor)
COLUMNS = ("lfg_id", "map", "step", "kind", "boss", "category", "subtype", "severity", "fallback", "because")
HEADER = """\
# Route needs: what each step of a route asks of the party, as categories of the capability table (data/capabilities.tsv).
# Written by tools/gen_route_needs.py from the route (data/dungeon_routes.csv), the creatures around each step (the world
# database) and data/threat_table.tsv. Regenerate it, do not edit it. The rules are in the generator's header.
#   step 0         the whole route (the group needs a healer, and a way back from a death)
#   severity       must: the step cannot be played without it; want: the step is easier with it
#   fallback       what the plan does when the party has no tool for the need (logged as no_tool): kill_order, line_of_sight,
#                  tank_positioning, none
#   because        the creatures (entry and name) the need comes from
"""


def route_steps(lfg_id):
    with open(ROOT / "data" / "dungeon_routes.csv", encoding="utf-8", newline="") as f:
        return [r for r in csv.DictReader(f) if int(r["lfg_id"]) == lfg_id]


def threat_rows():
    out = {}
    header = None
    with open(ROOT / "data" / "threat_table.tsv", encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            fields = line.split("\t")
            if header is None:
                header = fields
                continue
            row = dict(zip(header, fields))
            out[int(row["entry"])] = row
    return out


def spawns(runner, map_id):
    rows = runner.rows("SELECT id, position_x, position_y, position_z FROM creature WHERE map = %d" % map_id)
    return [(int(r[0]), float(r[1]), float(r[2]), float(r[3])) for r in rows]


def harmful_dispel_types(sdb, spell_id):
    """The dispel types of the harmful auras a creature's spell puts on a friend of it (the party), none for a spell that
    only damages."""
    f = sdb.get(spell_id) if sdb else None
    if not f or not f["dispel"] or f["dispel"] not in DISPEL_NAMES:
        return set()
    for e in f["effects"]:
        if e["effect"] in (6, 27, 129, 128) and e["aura"]:
            return {DISPEL_NAMES[f["dispel"]]}
    return set()


def needs_of_step(step, around, rows, sdb):
    """[(category, subtype, severity, because)] of one step: `around` is [(entry, row)] of the creatures near it."""
    out = []
    units = [(e, r) for e, r in around if not int(r["flags"]) & FLAG_NON_COMBAT]
    fighters = [(e, r) for e, r in units if int(r["rank"]) < 4]

    def names(items):
        return ",".join("%d %s" % (e, r["name"]) for e, r in items)

    elite = [(e, r) for e, r in fighters if int(r["rank"]) >= 1 or int(r["flags"]) & FLAG_BOSS]
    if elite or step["kind"] == "boss":
        out.append(("taunt", "single", "must", names(elite)))
    by_type = defaultdict(list)
    for e, r in fighters:
        flags = int(r["flags"])
        if int(r["cc_mask"]) and not flags & (FLAG_WEAK | FLAG_BOSS):
            by_type[CTYPE.get(int(r["ctype"]), "any")].append((e, r))
    for ctype, items in sorted(by_type.items()):
        if len(items) >= 2:
            out.append(("cc", ctype, "want", names(items)))
    interruptible = []
    for e, r in fighters:
        spells = [s for s in r["spells"].split(",") if s]
        if int(r["flags"]) & FLAG_DANGEROUS_INTERRUPTIBLE or any(":" in s and "I" in s.split(":")[1] for s in spells):
            interruptible.append((e, r))
    if interruptible:
        out.append(("interrupt", "ranged", "want", names(interruptible)))
    casters = [(e, r) for e, r in fighters if int(r["flags"]) & (FLAG_CASTER | FLAG_RANGED)]
    if casters or len(fighters) >= 3:
        out.append(("ranged_pull", "any", "want", names(casters or fighters)))
    seen = {}
    for e, r in fighters:
        for s in (x for x in r["spells"].split(",") if x):
            for t in harmful_dispel_types(sdb, int(s.split(":")[0])):
                seen.setdefault(t, []).append((e, r))
    for t, items in sorted(seen.items()):
        out.append(("dispel", t, "want", names(items)))
    return out


def build(lfg_id, runner, sdb=None):
    steps = route_steps(lfg_id)
    if not steps:
        raise SystemExit("no route for lfg id %d" % lfg_id)
    rows = threat_rows()
    map_id = int(steps[0]["map"])
    placed = spawns(runner, map_id)
    out = []
    first = steps[0]
    out.append((lfg_id, map_id, 0, "route", "", "heal", "direct", "must", FALLBACK["heal"], "a party gets hurt"))
    out.append((lfg_id, map_id, 0, "route", "", "resurrection", "any", "want", FALLBACK["resurrection"], "a death in the run"))
    for st in steps:
        x, y, z = float(st["x"]), float(st["y"]), float(st["z"])
        around = {}
        for entry, px, py, pz in placed:
            if entry in rows and math.hypot(px - x, py - y) <= RADIUS and abs(pz - z) <= MAX_DZ:
                around[entry] = rows[entry]
        if st["kind"] in ("use", "door") or st["entry"] == PATH_ANCHOR_ENTRY:
            continue  # nothing to fight there: an object to use, a door, or a navigation anchor
        for category, subtype, severity, because in needs_of_step(st, sorted(around.items()), rows, sdb):
            out.append((lfg_id, map_id, int(st["step"]), st["kind"], st["boss"], category, subtype, severity,
                        FALLBACK[category], because))
    return out


def write_file(path, rows):
    with open(path, "w", newline="") as f:
        f.write(HEADER)
        f.write("\t".join(COLUMNS) + "\n")
        for r in rows:
            f.write("\t".join(str(x) for x in r) + "\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--lfg", type=int, action="append", required=True)
    ap.add_argument("--mysql")
    ap.add_argument("--cache")
    ap.add_argument("--dbc-dir")
    ap.add_argument("--out", default=str(ROOT / "data" / "route_needs.tsv"))
    args = ap.parse_args()
    runner = Runner(args.mysql, args.cache)
    sdb = None
    if args.dbc_dir:
        from tools.capabilities import spelldb
        sdb = spelldb.SpellDb(args.dbc_dir)
    rows = []
    for lfg in args.lfg:
        rows += build(lfg, runner, sdb)
    write_file(args.out, rows)
    print("%d rows written to %s" % (len(rows), args.out))


if __name__ == "__main__":
    main()
