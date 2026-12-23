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
import re
from collections import defaultdict

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSV = os.path.join(ROOT, "data", "dungeon_routes.csv")
LFG = os.path.join(ROOT, "data", "lfg_dungeons.tsv")
SPAWNS = os.path.join(ROOT, "data", "pack_spawns.tsv")

# (heroic lfg id, "normal" or "heroic", kind, row name) -> why the row exists in one route only.
# The row name "*" stands for every row of that kind that the other route has none of. Keep the reason short; a row that belongs in both routes
# does not go here. The heroic Hellfire Ramparts, Blood Furnace and Underbog routes hold pack rows that the normal
# routes (which hold boss, use and event rows only) do not have: in heroic the walks to the first bosses (and in
# part to Vazruden, Keli'dan and Ghaz'an) are where nearly every wipe happens, and a pack row makes the tank open that pack
# alone; a pack has one to eight units. The normal Ramparts and
# Blood Furnace routes have no `optional` row, so their "*" rows hide no row from the comparison. The normal Underbog
# route has path bridges of that kind, so its heroic pack rows are listed by name and the bridges are compared.
ALLOWED_DIFFERENCES = {
    (188, "heroic", "optional", "*"): "heroic pack rows on the walks to the bosses; the normal route has none",
    # (by name: the second of the two single Raveners is met on his patrol way, 32 yards from his spawn)
    (188, "heroic", "optional", "Bonechewer Ravener"): "heroic pack row on the walk to Gargolmar, a patrol",
    (187, "heroic", "optional", "*"): "heroic pack rows on the walks to the bosses; the normal route has none",
    (186, "heroic", "optional", "Underbat"): "heroic pack row on the walks to the bosses",
    (186, "heroic", "optional", "Underbog Lurker"): "heroic pack row on the walks to the bosses",
    (186, "heroic", "optional", "Bog Giant"): "heroic pack row on the walks to the bosses",
    (186, "heroic", "optional", "Underbog Shambler"): "heroic pack row on the walks to the bosses",
    (186, "heroic", "optional", "Wrathfin Sentry"): "heroic pack row on the walks to the bosses",
    (186, "heroic", "optional", "Murkblood Tribesman"): "heroic pack row on the walks to the bosses",
    (186, "heroic", "optional", "Wrathfin Warrior"): "heroic pack row on the walks to the bosses",
    (226, "heroic", "required", "Alliance Ranger"): "heroic pack row before the Commander, who exists in heroic only",
    (226, "heroic", "required", "Horde Ranger"): "heroic pack row before the Commander, who exists in heroic only",
    (226, "heroic", "required", "Alliance Cleric"): "heroic pack row before the Commander, who exists in heroic only",
    (226, "heroic", "required", "Horde Cleric"): "heroic pack row before the Commander, who exists in heroic only",
}
# Heroic rows that may differ from their normal row by a `stand=` token in the note and in nothing else, for a stand
# spot that only the heroic route needs. The rows stay in the comparison, with the token left out of the heroic note;
# `tools/heroic_sync.py` keeps the token when it rewrites the route. Keyed by (heroic lfg id, row name). Empty now:
# the Azjol-Nerub watcher rows have their stand spots on both routes.
STAND_ONLY_NOTES = set()
STAND_TOKEN = re.compile(r";?\s*(?<![A-Za-z0-9_])stand=[^\s;,)]*")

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


def is_allowed(allowed, heroic_id, side, row, normal_rows=()):
    """True when ALLOWED_DIFFERENCES (or `allowed`) lists `row` of the "normal" or "heroic" route of `heroic_id`.
    A "*" entry covers a kind the normal route has no row of (`normal_rows`): where it has rows of that
    kind, they are compared like any other."""
    if allowed.get((heroic_id, side, row["kind"], row["boss"])) is not None:
        return True
    return (allowed.get((heroic_id, side, row["kind"], "*")) is not None and
            all(r["kind"] != row["kind"] for r in normal_rows))


def _same(r, stand_only=False):
    """The compared columns of a row; `stand_only` leaves a `stand=` token out of the note."""
    vals = tuple(r[c] for c in COMPARED)
    if stand_only:
        vals = vals[:-1] + (STAND_TOKEN.sub("", vals[-1]).strip(),)
    return vals


def pair_problems(normal_rows, heroic_rows, heroic_id, allowed=None, stand_only=None):
    """What differs between a normal route and its heroic route (strings; [] when they agree)."""
    allowed = ALLOWED_DIFFERENCES if allowed is None else allowed
    stand_only = STAND_ONLY_NOTES if stand_only is None else stand_only
    normal = [r for r in normal_rows if not is_allowed(allowed, heroic_id, "normal", r, heroic_rows)]
    heroic = [r for r in heroic_rows if r["kind"] != "heroic_only" and
              not is_allowed(allowed, heroic_id, "heroic", r, normal_rows)]
    normal = [r for r in normal if r["kind"] != "heroic_only"]
    problems = []
    for i in range(max(len(normal), len(heroic))):
        n = normal[i] if i < len(normal) else None
        h = heroic[i] if i < len(heroic) else None
        if n is not None and h is not None and _same(n) == _same(h, (heroic_id, h["boss"]) in stand_only):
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


def load_spawns(path=SPAWNS):
    """{(map, entry): [(x, y, z)]}: every creature spawn of the dungeons that have heroic pack rows."""
    out = defaultdict(list)
    with open(path) as f:
        next(f)
        for line in f:
            p = line.rstrip("\n").split("\t")
            out[(p[0], p[1])].append((float(p[3]), float(p[4]), float(p[5])))
    return out


def pack_row_problems(rows, spawns, allowed=None):
    """Problems of the heroic rows that a "*" entry of ALLOWED_DIFFERENCES lets exist in a heroic route only (the
    pack rows; a row listed by its own name, such as a path anchor, is checked by its reader):
    a pack row names the entry of a spawn (entry 1 is a path anchor, which is not a pack) and stands at that
    spawn's position (to 0.06 yards, the rounding of the data), on the map of its route. `spawns` is load_spawns()."""
    allowed = ALLOWED_DIFFERENCES if allowed is None else allowed
    by_id = routes(rows)
    out = []
    for n, h in pairs(rows):
        for r in by_id[h]:
            if r["kind"] == "heroic_only" or not is_allowed(allowed, h, "heroic", r, by_id[n]):
                continue
            if (h, "heroic", r["kind"], r["boss"]) in allowed:
                continue
            where = f"lfg {h} step {r['step']} {r['boss']!r}"
            if r["entry"] in ("", "1"):
                out.append(f"{where}: a pack row needs the entry of a spawn, not {r['entry'] or 'none'}")
                continue
            try:
                at = (float(r["x"]), float(r["y"]), float(r["z"]))
            except ValueError:
                out.append(f"{where}: a pack row needs a position")
                continue
            if not any(all(abs(a - b) <= 0.06 for a, b in zip(at, s)) for s in spawns.get((r["map"], r["entry"]), [])):
                out.append(f"{where}: no spawn of entry {r['entry']} on map {r['map']} at {at}")
    return out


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
