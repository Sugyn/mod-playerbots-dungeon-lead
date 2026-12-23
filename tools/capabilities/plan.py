"""The plan check on the table, without a server: which spell of a test party fills each need of a route, from the table and
the spellbook a pool bot of the seat has (the table's `pool` column), or `no_tool` with its fallback. The same rules as
src/DungeonLead/DungeonCapability.h; tests/fixtures/capability_plan.tsv is written from here and read by the C++ tests.

  python3 -m tools.capabilities.plan --lfg 6 --levels 15,17,20,25 [--party 1,2,3,4] [--matrix]
"""
import argparse
import csv
import re
import sys
from pathlib import Path

from tools.capabilities import table as T

ROOT = Path(__file__).resolve().parents[2]
CLASS_ID = {"warrior": 1, "paladin": 2, "hunter": 3, "rogue": 4, "priest": 5, "death_knight": 6, "shaman": 7, "mage": 8,
            "warlock": 9, "druid": 11}
CLASS_NAME = {v: k for k, v in CLASS_ID.items()}
PARTY_MIN_LEVEL = {1: 0, 2: 16, 3: 16, 4: 0, 5: 55}
KEEP_SPEC = -1


def party_seats(kernels=ROOT / "src" / "DungeonLead" / "DungeonLeadKernels.h"):
    """{party: [(role, class id, spec index or KEEP_SPEC)]} read from PartySeats() of the kernels."""
    text = Path(kernels).read_text(encoding="utf-8")
    body = text[text.index("inline std::vector<PartySeat> PartySeats(int party)"):]
    body = body[:body.index("default:")]
    ids = dict(re.findall(r"(\w+) = (\d+)", body[:body.index("switch")]))
    out = {}
    for party, seats in re.findall(r"case (\d+):\s*return \{(.*?)\};", body, re.S):
        out[int(party)] = [({"T": "tank", "H": "healer", "D": "dps"}[r], int(ids[c]), KEEP_SPEC if s == "kKeepSpec" else int(s))
                           for r, c, s in re.findall(r"\{(\w), (\w+), (\w+)\}", seats)]
    return out


def load_needs(lfg, path=ROOT / "data" / "route_needs.tsv"):
    with open(path, encoding="utf-8", newline="") as f:
        lines = [l for l in f if not l.startswith("#")]
    return [r for r in csv.DictReader(lines, delimiter="\t") if int(r["lfg_id"]) == lfg]


def serves(need, row):
    cat = need["category"]
    if row.category != cat:
        return False
    if cat == "cc":
        return row.subtype in (need["subtype"], "any")
    if cat == "dispel":
        return row.subtype == need["subtype"] and row.tag == "friend"
    if cat == "taunt":
        return row.subtype == "single"
    if cat == "heal":
        return row.subtype in ("direct", "group")
    if cat == "interrupt":
        return True
    return True


def role_fits(category, role):
    if category in ("taunt", "ranged_pull"):
        return role == "tank"     # the tank holds and pulls
    return role == "healer" if category == "heal" else True


def preference(row):
    """Which of two spells that serve a need is the pick: not the weak kind (a root for a control need, a taunt for a pull),
    not a taunt that needs a melee weapon and a stance of its own (Mocking Blow next to Taunt), then the one learned
    latest (the newest spell of the class), then the higher rank."""
    weak = row.tag in ("roots", "taunt")
    melee_taunt = row.category == "taunt" and "melee_weapon" in row.needs.split(";")
    first = min([lo for lo, _hi in T.parse_ranges(row.player) + T.parse_ranges(row.pool_any)] or [0])
    return (not weak, not melee_taunt, first, row.rank)


def pick(table, cls, tab, level, need):
    """The highest rank of a spell that serves the need, that the table lists for the class and tree at the level and that a
    pool bot of the tree has (the spellbook of the test)."""
    pool = {r.spell for r in table.available(CLASS_NAME[cls], tab, level, "pool")}
    best = None
    for r in table.rows:
        if r.cls != CLASS_NAME[cls] or r.spec not in ("*", str(tab)) or not serves(need, r):
            continue
        if not (T.in_ranges(T.parse_ranges(r.player), level) or T.in_ranges(T.parse_ranges(r.pool_any), level)):
            continue
        if r.spell not in pool:
            continue
        if best is None or preference(r) > preference(best):
            best = r
    return best


def seat_pick(table, seat, level, need):
    """The seat's pick: a seat that keeps the randomizer's spec fills a need only if every spec it can roll does."""
    _role, cls, spec = seat
    tabs = [0, 1, 2] if spec == KEEP_SPEC else [spec]
    picks = [pick(table, cls, tab, level, need) for tab in tabs]
    if any(p is None for p in picks):
        return None
    return max(picks, key=lambda p: p.rank) if len(picks) == 1 else min(picks, key=lambda p: p.rank)


def resolve(table, needs, seats, level):
    """[(need, seat index or -1, row or None)]: the first seat that fills each need."""
    out = []
    for n in needs:
        found = (-1, None)
        for i, seat in enumerate(seats):
            if not role_fits(n["category"], seat[0]):
                continue
            p = seat_pick(table, seat, level, n)
            if p:
                found = (i, p)
                break
        out.append((n, found[0], found[1]))
    return out


def lines(table, needs, party, seats, level):
    rows = []
    for n, i, row in resolve(table, needs, seats, level):
        who = "%s:%d" % (CLASS_NAME[seats[i][1]], seats[i][2]) if i >= 0 else "-"
        res = "%d" % row.spell if row else "no_tool:" + n["fallback"]
        rows.append((party, level, n["step"], n["category"], n["subtype"], n["severity"], who, res))
    return rows


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--lfg", type=int, default=6)
    ap.add_argument("--levels", default="15,20,25")
    ap.add_argument("--party", default="1,2,3,4")
    ap.add_argument("--out", help="write the lines as a TSV file")
    ap.add_argument("--matrix", action="store_true", help="print the distinct needs against the parties and levels")
    args = ap.parse_args()
    table = T.load()
    needs = load_needs(args.lfg)
    seats = party_seats()
    allrows = []
    for party in [int(p) for p in args.party.split(",")]:
        for level in [int(x) for x in args.levels.split(",")]:
            if level < PARTY_MIN_LEVEL[party]:
                continue
            allrows += lines(table, needs, party, seats[party], level)
    if args.out:
        with open(args.out, "w", newline="") as f:
            f.write("# party, level, step, category, subtype, severity, seat (class:spec), spell or no_tool:fallback\n")
            for r in allrows:
                f.write("\t".join(str(x) for x in r) + "\n")
    if args.matrix:
        names = {r.spell: r.name for r in table.rows}
        seen = {}
        for party, level, _step, cat, sub, sev, who, res in allrows:
            cell = names.get(int(res), res) + " (" + res + ", " + who + ")" if res.isdigit() else res
            seen.setdefault((cat, sub, sev), {})[(party, level)] = cell
        for key, cells in seen.items():
            print(" / ".join(key))
            for (party, level), cell in sorted(cells.items()):
                print("   P%d L%d  %s" % (party, level, cell))
    return 0


if __name__ == "__main__":
    sys.exit(main())
