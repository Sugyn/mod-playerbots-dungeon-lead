#!/usr/bin/env python3
"""Finds route segments that cross a door nobody opens.

  tools/check_route_doors.py [--half-width YD] [--z-tolerance YD] [--routes CSV] [--doors TSV] [--list]

Bots pass a closed door on the navigation mesh, which has no door collision; a player does not. A route whose
row pair lies on both sides of a door that stays closed leaves the player behind it.

For every route, every pair of consecutive rows that have a position (rows of kind `skip` have none that counts)
is a segment. A door of data/route_doors.tsv (written by tools/gen_route_doors.py) with spawn state 1 is on the
segment when its distance to the segment in the plane is at most the half-width (default 12 yd) and the segment's
height at the nearest point is within the z tolerance (default 6 yd) of the door. The half-width is wide because
the segment is the straight line between two rows and a bot walks the navigation mesh: a door the walk goes through
can lie 10 yd beside the line (the first Deadmines door does).

A door counts as

  closed    nothing in the data opens it (opened_by empty): a hit, exit 1
  unknown   the only thing that may open it is code that is not decided offline (an instance script, a game object
            script or a script of the door's own): listed with --unknown, no failure
  opened    a SmartAI action or a script row opens it: not listed
  routed    the route has a `door` row of the door's entry within 10 yd of the door: the party opens it on purpose

A hit that is meant stays out of the exit code through ACCEPTED below, with its reason. --list prints the doors
of every route map instead.
"""
import argparse
import csv
import math
import os
import sys
from collections import defaultdict

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROUTES = os.path.join(ROOT, "data", "dungeon_routes.csv")
DOORS = os.path.join(ROOT, "data", "route_doors.tsv")

HALF_WIDTH = 12.0
Z_TOLERANCE = 6.0
ROUTED_RANGE = 10.0

# (lfg id, door guid) -> why the route may cross the door although nothing opens it.
ACCEPTED = {
    (36, 29751): "the Crescent Key door that opens the wing: step 1 of the route names it and is not walked past",
    (137, 22292): "a cell door in an alcove beside the corridor; the walk stays in the corridor",
}


def load_doors(path=DOORS):
    doors = defaultdict(list)
    with open(path) as f:
        for line in f:
            if line.startswith("#") or not line.strip():
                continue
            m, guid, entry, name, x, y, z, state, why = (line.rstrip("\n").split("\t") + [""])[:9]
            doors[int(m)].append({"guid": int(guid), "entry": int(entry), "name": name, "x": float(x), "y": float(y),
                                  "z": float(z), "state": int(state), "opened_by": why})
    return doors


def load_routes(path=ROUTES):
    routes = defaultdict(list)
    with open(path, newline="") as f:
        for r in csv.DictReader(f):
            routes[int(r["lfg_id"])].append(r)
    for rows in routes.values():
        rows.sort(key=lambda r: int(r["step"]))
    return routes


def status(door):
    """closed, unknown or opened (a door that is open at spawn is not asked)."""
    why = door["opened_by"].split("+") if door["opened_by"] else []
    if any(w.startswith(("smart:", "dbscript:")) for w in why):
        return "opened"
    return "unknown" if why else "closed"


def point_segment(px, py, ax, ay, bx, by):
    """(distance in the plane from the point to the segment, parameter of the nearest point on it)."""
    dx, dy = bx - ax, by - ay
    n = dx * dx + dy * dy
    t = 0.0 if n == 0 else max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / n))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy)), t


def positioned(rows):
    out = []
    for r in rows:
        if r["kind"] == "skip" or any(r[k] in ("", "NULL") for k in "xyz"):
            continue
        out.append(r)
    return out


def crossings(rows, doors, half_width=HALF_WIDTH, z_tolerance=Z_TOLERANCE):
    """[(row a, row b, door, distance, status)] for the closed and unknown doors on the segments of one route."""
    pts = positioned(rows)
    routed = [(int(r["entry"]), float(r["x"]), float(r["y"])) for r in rows if r["kind"] == "door" and r["entry"] != ""]
    out = []
    for door in doors:
        if door["state"] != 1:
            continue
        st = status(door)
        if st == "opened":
            continue
        if any(e == door["entry"] and math.hypot(x - door["x"], y - door["y"]) <= ROUTED_RANGE for e, x, y in routed):
            continue
        for a, b in zip(pts, pts[1:]):
            ax, ay, az, bx, by, bz = (float(v) for v in (a["x"], a["y"], a["z"], b["x"], b["y"], b["z"]))
            d, t = point_segment(door["x"], door["y"], ax, ay, bx, by)
            if d <= half_width and abs(az + t * (bz - az) - door["z"]) <= z_tolerance:
                out.append((a, b, door, d, st))
    return out


def check(routes, doors, half_width=HALF_WIDTH, z_tolerance=Z_TOLERANCE):
    """(hits, unknowns), each a list of (lfg id, dungeon name, row a, row b, door, distance)."""
    hits, unknowns = [], []
    for lfg, rows in sorted(routes.items()):
        for a, b, door, d, st in crossings(rows, doors.get(int(rows[0]["map"]), []), half_width, z_tolerance):
            entry = (lfg, rows[0]["lfg_name"], a, b, door, d)
            (hits if st == "closed" else unknowns).append(entry)
    return hits, unknowns


def describe(e):
    lfg, name, a, b, door, d = e
    return (f"{name} (lfg {lfg}) steps {a['step']} -> {b['step']} ({a['boss']} -> {b['boss']}): {door['name']} "
            f"entry {door['entry']} guid {door['guid']} at {door['x']:.1f}/{door['y']:.1f}/{door['z']:.1f}, "
            f"{d:.1f} yd from the segment" + (f"; opened_by {door['opened_by']}" if door["opened_by"] else ""))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--half-width", type=float, default=HALF_WIDTH)
    ap.add_argument("--z-tolerance", type=float, default=Z_TOLERANCE)
    ap.add_argument("--routes", default=ROUTES)
    ap.add_argument("--doors", default=DOORS)
    ap.add_argument("--unknown", action="store_true", help="also print the doors whose opening is decided in code")
    ap.add_argument("--list", action="store_true", help="print the closed doors of every route map and exit")
    args = ap.parse_args()
    doors = load_doors(args.doors)
    routes = load_routes(args.routes)
    if args.list:
        for m in sorted(doors):
            for d in doors[m]:
                if d["state"] == 1:
                    print(f"map {m} {status(d):7s} {d['name']} entry {d['entry']} guid {d['guid']} "
                          f"{d['x']:.1f}/{d['y']:.1f}/{d['z']:.1f} {d['opened_by']}")
        return 0
    hits, unknowns = check(routes, doors, args.half_width, args.z_tolerance)
    if args.unknown:
        shown = set()
        for e in unknowns:
            if (e[0], e[4]["guid"]) not in shown:    # one line per route and door, at its first segment
                shown.add((e[0], e[4]["guid"]))
                print("unknown: " + describe(e))
    failed = False
    for e in hits:
        accepted = ACCEPTED.get((e[0], e[4]["guid"]))
        print(("accepted (%s): " % accepted if accepted else "closed door: ") + describe(e))
        failed = failed or not accepted
    stale = [k for k in ACCEPTED if not any((e[0], e[4]["guid"]) == k for e in hits)]
    for k in stale:
        print(f"ACCEPTED entry {k} matches no segment any more")
    if failed or stale:
        return 1
    print(f"ok: {len(hits)} closed-door crossings (all accepted), "
          f"{len({(e[0], e[4]['guid']) for e in unknowns})} doors left to code (--unknown lists them)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
