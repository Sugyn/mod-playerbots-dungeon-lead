#!/usr/bin/env python3
"""Normal/heroic parity of the route data.

A heroic run takes its route by the heroic dungeon id alone (the module has no fallback to the normal
id), so every row, anchor and token of a normal route that a heroic run needs must be stored under the
heroic id too. Each dungeon that has both modes is a pair: the same map and the same dungeon name, one id
with difficulty 0 and one with difficulty 1. The heroic rows must equal the normal rows (kind, name,
entry, position and note, in the same order) except

  - `heroic_only` rows, which exist in the heroic route only, and
  - the differences listed in ALLOWED_DIFFERENCES below, each with the reason it is meant.

Two more things fail the check, so that the comparison cannot silently skip a dungeon: a heroic route that
is not in exactly one pair (the name or the map of one of the two differs), and a heroic dungeon of
data/lfg_dungeons.tsv (type 5) whose normal dungeon has a route but that has none itself.

`tools/check_route_sql.py` runs the check on data/dungeon_routes.csv; `tools/heroic_sync.py` rewrites a heroic
route from its normal route.
"""
import csv
import os
from collections import defaultdict

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSV = os.path.join(ROOT, "data", "dungeon_routes.csv")
LFG = os.path.join(ROOT, "data", "lfg_dungeons.tsv")

# (heroic lfg id, "normal" or "heroic", kind, row name) -> why the row exists in one route only.
# Keep it short; a row that belongs in both routes does not go here.
ALLOWED_DIFFERENCES = {
    (226, "heroic", "optional", "The Nexus path to the Commander"):
        "leads to the stand spot of the Commander, who exists in heroic only",
}

COMPARED = ("kind", "boss", "entry", "x", "y", "z", "note")


def load(path=CSV):
    with open(path, newline="") as f:
        return list(csv.DictReader(f))


def routes(rows):
    """lfg_id -> its rows in step order."""
    out = defaultdict(list)
    for r in rows:
        out[int(r["lfg_id"])].append(r)
    for rs in out.values():
        rs.sort(key=lambda r: int(r["step"]))
    return out


def pairs(rows):
    """[(normal id, heroic id)]: the ids of one map and dungeon name, difficulty 0 and difficulty 1,
    where exactly one id of each difficulty has that map and name."""
    return _grouped(rows)[0]


def _grouped(rows):
    by_name = defaultdict(lambda: ([], []))
    names = {}
    for lfg, rs in routes(rows).items():
        by_name[(rs[0]["map"], rs[0]["lfg_name"])][int(rs[0]["difficulty"])].append(lfg)
        names[lfg] = (rs[0]["lfg_name"], rs[0]["map"])
    paired, unpaired = [], []
    for normal, heroic in by_name.values():
        if len(normal) == len(heroic) == 1:
            paired.append((normal[0], heroic[0]))
        else:
            unpaired += [(h, names[h]) for h in heroic]
    return sorted(paired), sorted(unpaired)


def lfg_pairs(path=LFG):
    """[(normal id, heroic id)] of the dungeon list: a heroic dungeon (type 5) and the one normal dungeon
    (type 1) of the same map and name."""
    entries = []
    with open(path) as f:
        next(f)
        for line in f:
            p = line.rstrip("\n").split("\t")
            entries.append((int(p[0]), p[1], p[4], p[6]))
    out = []
    for hid, name, map_id, kind in entries:
        if kind == "5":
            normal = [i for i, n, m, k in entries if k == "1" and m == map_id and n == name]
            if len(normal) == 1:
                out.append((normal[0], hid))
    return sorted(out)


def _same(r):
    return tuple(r[c] for c in COMPARED)


def pair_problems(normal_rows, heroic_rows, heroic_id, allowed=None):
    """What differs between a normal route and its heroic route (strings; [] when they agree)."""
    allowed = ALLOWED_DIFFERENCES if allowed is None else allowed
    normal = [r for r in normal_rows if allowed.get((heroic_id, "normal", r["kind"], r["boss"])) is None]
    heroic = [r for r in heroic_rows if r["kind"] != "heroic_only" and
              allowed.get((heroic_id, "heroic", r["kind"], r["boss"])) is None]
    normal = [r for r in normal if r["kind"] != "heroic_only"]
    problems = []
    for i in range(max(len(normal), len(heroic))):
        n = normal[i] if i < len(normal) else None
        h = heroic[i] if i < len(heroic) else None
        if n is not None and h is not None and _same(n) == _same(h):
            continue
        name = lambda r: "nothing" if r is None else f"{r['kind']} {r['boss']!r} entry {r['entry'] or '-'}"
        problems.append(f"lfg {heroic_id}: row {i + 1} of the heroic route is {name(h)}, "
                        f"the normal route has {name(n)}" +
                        (" (the position or the note differs)" if n is not None and h is not None and
                         name(n) == name(h) else ""))
        if len(problems) >= 5:
            problems.append(f"lfg {heroic_id}: more differences follow")
            break
    return problems


def parity_problems(rows, allowed=None, dungeon_list=None):
    """Every problem of every normal/heroic pair of `rows` (the CSV's rows). `dungeon_list` is the
    [(normal id, heroic id)] of lfg_pairs(): a heroic id of it without a route, whose normal id has one,
    is a problem; None leaves that check out."""
    by_id = routes(rows)
    paired, unpaired = _grouped(rows)
    out = [f"lfg {h} ({name}, map {m}) is a heroic route without exactly one normal route of the same map and name"
           for h, (name, m) in unpaired]
    for n, h in paired:
        out += pair_problems(by_id[n], by_id[h], h, allowed)
    for n, h in dungeon_list or []:
        if n in by_id and h not in by_id:
            out.append(f"lfg {h} has no route, its normal dungeon lfg {n} has one")
    return out
