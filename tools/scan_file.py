"""Reader for the file a dungeon scan writes (docs/scan.md) and the rules its tools share.

The file is JSON Lines, one record per line, `record` names the kind: scan_start, row, go, creature, probe, leg,
arrive, sample, scan_end. load() sorts them into a Scan. The route and door tables are the repository's own
(data/dungeon_routes.csv, data/route_doors.tsv).
"""
import csv
import json
import math
import os
import re
from collections import defaultdict

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROUTES = os.path.join(ROOT, "data", "dungeon_routes.csv")
DOORS = os.path.join(ROOT, "data", "route_doors.tsv")

# A door row belongs to a blocker of its entry within this many yards of the row's spot, and a leg that ends at the
# row is covered for hits within ARRIVAL_YD of its end. Both are the rules of the module's own scan
# (DungeonScanKernels.h), which writes the same verdict as `cover` into every block.
DOOR_ROW_RANGE = 10.0
ARRIVAL_YD = 8.0

ROW_KINDS_WALKED = ("boss", "optional", "required", "heroic_only", "event", "door", "use", "talk")


class Scan:
    def __init__(self):
        self.start = None
        self.end = None
        self.rows = []
        self.gos = []
        self.creatures = []
        self.probes = []
        self.legs = []
        self.arrives = []
        self.samples = []
        self.bad_lines = 0


def loads(lines):
    scan = Scan()
    bucket = {"row": scan.rows, "go": scan.gos, "creature": scan.creatures, "probe": scan.probes, "leg": scan.legs,
              "arrive": scan.arrives, "sample": scan.samples}
    for line in lines:
        line = line.strip()
        if not line:
            continue
        try:
            rec = json.loads(line)
        except ValueError:
            scan.bad_lines += 1
            continue
        kind = rec.get("record")
        if kind == "scan_start":
            scan.start = rec
        elif kind == "scan_end":
            scan.end = rec
        elif kind in bucket:
            bucket[kind].append(rec)
        else:
            scan.bad_lines += 1
    return scan


def load(path):
    with open(path) as f:
        return loads(f)


def load_routes(path=ROUTES):
    routes = defaultdict(list)
    with open(path, newline="") as f:
        for r in csv.DictReader(f):
            routes[int(r["lfg_id"])].append(r)
    for rows in routes.values():
        rows.sort(key=lambda r: int(r["step"]))
    return routes


def load_doors(path=DOORS):
    """{map: {spawn guid: door}}, door = guid, entry, name, x, y, z, state, opened_by (a list of what opens it)."""
    doors = defaultdict(dict)
    with open(path) as f:
        for line in f:
            if line.startswith("#") or not line.strip():
                continue
            m, guid, entry, name, x, y, z, state, why = (line.rstrip("\n").split("\t") + [""])[:9]
            doors[int(m)][int(guid)] = {"guid": int(guid), "entry": int(entry), "name": name, "x": float(x),
                                        "y": float(y), "z": float(z), "state": int(state),
                                        "opened_by": why.split("+") if why else []}
    return doors


def has_position(row):
    return row["kind"] != "skip" and all(row[k] not in ("", "NULL") for k in "xyz") and \
        not (float(row["x"]) == 0 and float(row["y"]) == 0 and float(row["z"]) == 0) and row["entry"] not in ("", "0")


def walked_steps(rows, heroic=False):
    """The steps of a route the scan walks: the rows with a position that the leader goes to."""
    out = []
    for r in rows:
        if r["kind"] not in ROW_KINDS_WALKED or not has_position(r):
            continue
        if r["kind"] == "heroic_only" and not heroic:
            continue
        out.append(int(r["step"]))
    return out


def boss_entries(entry, note):
    """The creature entries a boss row stands for: its own and those of `encounter=<entry>[/<entry>...]` in its note."""
    out = [int(entry)]
    m = re.search(r"encounter=(\d+(?:/\d+)*)", note or "")
    if m:
        out += [int(v) for v in m.group(1).split("/")]
    return out


def creature_openers(door):
    """The creature entries whose death a SmartAI row of the door's data lists as opening it (`smart:0/<entry>/<id>`)."""
    out = []
    for w in (door or {}).get("opened_by", []):
        m = re.fullmatch(r"smart:0/(\d+)/\d+", w)
        if m:
            out.append(int(m.group(1)))
    return out


def judge_block(block, leg, rows, door):
    """Why a player may pass the blocker, or None when nothing on the route opens it first.

    block: a block record of a leg; leg: its leg record; rows: the route's CSV rows; door: the door table's entry
    of the blocker (or None). Returns one of use_row_object, door_row_before, door_row_at_arrival, boss_row_before, or None.
    """
    at = block.get("go_at") or block.get("at")
    from_step, to_step = int(leg["from_step"]), int(leg["to_step"])
    if block.get("entry") and at:
        for r in rows:
            if r["kind"] not in ("door", "use") or r["entry"] in ("", "NULL") or int(r["entry"]) != block["entry"]:
                continue
            if math.hypot(float(r["x"]) - at[0], float(r["y"]) - at[1]) > DOOR_ROW_RANGE:
                continue
            step = int(r["step"])
            if r["kind"] == "use":
                # the object itself, such as an altar: the leader stops beside it and walks on around it
                if (step == to_step and leg["length"] - block["along"] <= ARRIVAL_YD) or \
                        (step == from_step and block["along"] <= ARRIVAL_YD):
                    return "use_row_object"
                continue
            if step <= from_step:
                return "door_row_before"
            if step == to_step and leg["length"] - block["along"] <= ARRIVAL_YD:
                return "door_row_at_arrival"
    openers = creature_openers(door)
    if openers:
        for r in rows:
            if r["kind"] not in ("boss", "heroic_only") or not has_position(r) or int(r["step"]) > from_step:
                continue
            if set(boss_entries(r["entry"], r.get("note", ""))) & set(openers):
                return "boss_row_before"
    return None
