#!/usr/bin/env python3
"""Lists the hostile creatures that stand near the walk of a route and belong to no row's pack.

  tools/route_near_mobs.py --lfg ID [--lfg ID ...] --mysql "CMD" [--mmaps DIR] [options]
  tools/route_near_mobs.py --lfg ID --spawns FILE [--mmaps DIR] [options]

A party that walks the route meets what stands beside the way. A creature that no row names is not pulled on its
own: the tank walks on and the creature joins another pull, or the leader's own attack takes it (a chain of a
dozen units). For every leg (two consecutive rows with a position) the tool takes the walked path - an A* path
over the navigation mesh (tools/navmesh_path.py) when --mmaps names the folder of the map's .mmtile files and
the path is found, else the straight segment - and lists the creature spawns of the map within --radius yards
of it (default 20, in the plane, at most --max-dz yards above or below the path) that no row covers.

Covered: the spawn lies within --pack-radius yards (default 12, the module's pack radius) of a row that has a
creature entry (not a path anchor, a door or a game object) and a position. What is listed is hostile to players
(a faction template that has the players' group among its enemies), no critter, no totem, no creature that
cannot be attacked, and spawned in the difficulty of the route (--spawn-mask, default 1 = normal; 2 for heroic).

Spawns come from the world database (--mysql CMD runs the mysql client with `-N -B` and the statement on
stdin, e.g. `ssh <db-host> mysql`; --world-db names the database, default acore_world) or from a tab-separated
file written by --dump FILE:
  guid entry name faction_template type unit_flags x y z spawn_mask hostile
Several creatures within --pack-radius of each other (in the plane) are written as one pack, nearest to the path
first. Exit code 1 with --strict when any pack is left.
"""
import argparse
import csv
import math
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

ROUTES = os.path.join(ROOT, "data", "dungeon_routes.csv")
PLAYER_TEMPLATES = (1, 2)          # a human and an orc player: the factions that hostility is judged against
NON_ATTACKABLE = 0x2 | 0x100       # UNIT_FLAG_NON_ATTACKABLE, UNIT_FLAG_IMMUNE_TO_PC
CRITTER, TOTEM = 8, 11
ANCHOR_ENTRY = 1                   # a path anchor row (the waypoint template that never spawns)
PACK_KINDS_NOT = {"door", "use", "skip"}

QUERY = (
    "SELECT c.guid, c.id, t.name, t.faction, t.type, t.unit_flags, c.position_x, c.position_y, c.position_z, c.spawnMask, "
    "f.EnemyGroup, f.FactionGroup, f.Enemies_1, f.Enemies_2, f.Enemies_3, f.Enemies_4, "
    "f.Friend_1, f.Friend_2, f.Friend_3, f.Friend_4 "
    "FROM `{db}`.creature c JOIN `{db}`.creature_template t ON t.entry = c.id "
    "JOIN `{db}`.factiontemplate_dbc f ON f.ID = t.faction WHERE c.map = {map} ORDER BY c.guid"
)
PLAYER_QUERY = "SELECT ID, Faction, FactionGroup FROM `{db}`.factiontemplate_dbc WHERE ID IN (%s)" % ",".join(map(str, PLAYER_TEMPLATES))


def run_mysql(cmd, sql):
    p = subprocess.run(cmd, shell=True, input=sql, capture_output=True, text=True)
    if p.returncode != 0:
        raise SystemExit("mysql failed: " + p.stderr.strip())
    return [line.split("\t") for line in p.stdout.splitlines() if line.strip()]


def hostile_to_players(enemy_group, enemies, friends, players):
    """Whether a faction template (its enemy group mask, enemy and friend faction lists) is hostile to a player
    of one of `players` [(faction id, faction group mask)]: a listed enemy, else not a listed friend and the
    enemy group holds the player's group."""
    for faction, group in players:
        if faction in enemies:
            return True
        if faction in friends:
            continue
        if enemy_group & group:
            return True
    return False


def load_spawns_db(cmd, db, map_id):
    """Spawn dicts of one map from the world database."""
    players = [(int(r[1]), int(r[2])) for r in run_mysql(cmd, PLAYER_QUERY.format(db=db))]
    out = []
    for r in run_mysql(cmd, QUERY.format(db=db, map=map_id)):
        v = r
        enemies = [int(x) for x in v[12:16] if int(x)]
        friends = [int(x) for x in v[16:20] if int(x)]
        out.append({"guid": int(v[0]), "entry": int(v[1]), "name": v[2], "faction": int(v[3]), "type": int(v[4]),
                    "flags": int(v[5]), "x": float(v[6]), "y": float(v[7]), "z": float(v[8]), "mask": int(v[9]),
                    "hostile": hostile_to_players(int(v[10]), enemies, friends, players)})
    return out


def dump_spawns(spawns, path):
    with open(path, "w") as f:
        for s in spawns:
            f.write("\t".join(str(v) for v in (s["guid"], s["entry"], s["name"], s["faction"], s["type"], s["flags"], s["x"],
                                                s["y"], s["z"], s["mask"], 1 if s["hostile"] else 0)) + "\n")


def load_spawns_file(path):
    out = []
    with open(path) as f:
        for line in f:
            if not line.strip() or line.startswith("#"):
                continue
            v = line.rstrip("\n").split("\t")
            out.append({"guid": int(v[0]), "entry": int(v[1]), "name": v[2], "faction": int(v[3]), "type": int(v[4]),
                        "flags": int(v[5]), "x": float(v[6]), "y": float(v[7]), "z": float(v[8]), "mask": int(v[9]),
                        "hostile": v[10] == "1"})
    return out


def candidates(spawns, spawn_mask=1):
    """The spawns that count: hostile, no critter or totem, attackable, present in the difficulty."""
    return [s for s in spawns if s["hostile"] and s["type"] not in (CRITTER, TOTEM) and not s["flags"] & NON_ATTACKABLE
            and s["mask"] & spawn_mask]


def load_route(path, lfg):
    """(map id, name, rows with a position in step order); a row is a dict with step, kind, boss, entry, x, y, z."""
    rows, map_id, name = [], None, ""
    with open(path, newline="") as f:
        for r in csv.DictReader(f):
            if int(r["lfg_id"]) != lfg:
                continue
            map_id, name = int(r["map"]), r["lfg_name"]
            if r["kind"] == "skip" or any(r[k] in ("", "NULL") for k in "xyz"):
                continue
            rows.append({"step": int(r["step"]), "kind": r["kind"], "boss": r["boss"],
                         "entry": int(r["entry"]) if r["entry"] not in ("", "NULL") else 0,
                         "x": float(r["x"]), "y": float(r["y"]), "z": float(r["z"])})
    rows.sort(key=lambda r: r["step"])
    if map_id is None:
        raise SystemExit(f"lfg {lfg}: no route in {path}")
    return map_id, name, rows


def pack_rows(rows):
    """The rows whose entry names creatures of a pack."""
    return [r for r in rows if r["entry"] not in (0, ANCHOR_ENTRY) and r["kind"] not in PACK_KINDS_NOT]


def covered(spawn, rows, pack_radius=12.0, max_dz=8.0):
    for r in pack_rows(rows):
        if math.hypot(spawn["x"] - r["x"], spawn["y"] - r["y"]) <= pack_radius and abs(spawn["z"] - r["z"]) <= max_dz:
            return True
    return False


def seg_distance(px, py, pz, a, b):
    """(plane distance from the point to the segment a-b, height of the segment at the nearest point)."""
    dx, dy = b[0] - a[0], b[1] - a[1]
    n = dx * dx + dy * dy
    t = 0.0 if n == 0 else max(0.0, min(1.0, ((px - a[0]) * dx + (py - a[1]) * dy) / n))
    return math.hypot(px - (a[0] + t * dx), py - (a[1] + t * dy)), a[2] + t * (b[2] - a[2])


def near_path(spawn, points, radius=20.0, max_dz=10.0):
    """The nearest plane distance from the spawn to the polyline `points` among its parts within `max_dz` in
    height of the spawn, or None when no part comes within `radius`."""
    best = None
    for a, b in zip(points, points[1:]):
        d, z = seg_distance(spawn["x"], spawn["y"], spawn["z"], a, b)
        if abs(z - spawn["z"]) <= max_dz and d <= radius and (best is None or d < best):
            best = d
    return best


def group_packs(found, pack_radius=12.0):
    """`found` [(distance, spawn)] as packs: spawns within pack_radius in the plane of one another (chained)."""
    left = sorted(found, key=lambda f: f[0])
    packs = []
    while left:
        group = [left.pop(0)]
        grown = True
        while grown:
            grown = False
            for f in list(left):
                if any(math.hypot(f[1]["x"] - g[1]["x"], f[1]["y"] - g[1]["y"]) <= pack_radius and abs(f[1]["z"] - g[1]["z"]) <= 8
                       for g in group):
                    group.append(f)
                    left.remove(f)
                    grown = True
        packs.append(group)
    return packs


def leg_points(mesh, a, b):
    """(points, kind) of the walked path of a leg: the mesh path when there is one, else the straight segment."""
    if mesh is not None:
        import navmesh_path
        r = navmesh_path.leg_report(mesh, (a["x"], a["y"], a["z"]), (b["x"], b["y"], b["z"]))
        if r:
            return r["points"], "path %.0f yd" % r["length"]
    return [(a["x"], a["y"], a["z"]), (b["x"], b["y"], b["z"])], "straight %.0f yd" % math.dist((a["x"], a["y"], a["z"]), (b["x"], b["y"], b["z"]))


def check_route(rows, spawns, mesh=None, radius=20.0, max_dz=10.0, pack_radius=12.0, spawn_mask=1):
    """[(row a, row b, how the leg was walked, packs)] for every leg that has uncovered packs; a pack is a list of
    (distance, spawn). A spawn near two legs is listed with the first one only."""
    pool = [s for s in candidates(spawns, spawn_mask) if not covered(s, rows, pack_radius)]
    seen = set()
    out = []
    for a, b in zip(rows, rows[1:]):
        pts, how = leg_points(mesh, a, b)
        found = []
        for s in pool:
            if s["guid"] in seen:
                continue
            d = near_path(s, pts, radius, max_dz)
            if d is not None:
                found.append((d, s))
                seen.add(s["guid"])
        if found:
            out.append((a, b, how, group_packs(found, pack_radius)))
    return out


def describe(pack):
    return ", ".join("%s (%d) %.0f yd at %.0f/%.0f/%.0f" % (s["name"], s["entry"], d, s["x"], s["y"], s["z"]) for d, s in pack)


def report(name, lfg, rows, result, total):
    lines = [f"{name} (lfg {lfg}): {len(rows)} positioned rows"]
    n = 0
    for a, b, how, packs in result:
        lines.append(f"  leg {a['step']} -> {b['step']} ({a['boss']} -> {b['boss']}), {how}: {len(packs)} uncovered")
        for p in packs:
            n += 1
            lines.append("    - " + describe(p))
    lines.append(f"  {n} uncovered pack(s) of {total} hostile spawn(s) of the map")
    return "\n".join(lines), n


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--lfg", type=int, action="append", required=True)
    ap.add_argument("--routes", default=ROUTES)
    ap.add_argument("--mysql")
    ap.add_argument("--world-db", default="acore_world")
    ap.add_argument("--spawns", help="tab-separated spawn file (see --dump)")
    ap.add_argument("--dump", help="write the spawns read from the database to this file")
    ap.add_argument("--mmaps", help="folder of the .mmtile files for A* paths")
    ap.add_argument("--radius", type=float, default=20.0)
    ap.add_argument("--max-dz", type=float, default=10.0)
    ap.add_argument("--pack-radius", type=float, default=12.0)
    ap.add_argument("--spawn-mask", type=int, default=1)
    ap.add_argument("--strict", action="store_true")
    args = ap.parse_args(argv)
    if not args.mysql and not args.spawns:
        ap.error("--mysql or --spawns is needed")
    left = 0
    for lfg in args.lfg:
        map_id, name, rows = load_route(args.routes, lfg)
        spawns = load_spawns_db(args.mysql, args.world_db, map_id) if args.mysql else load_spawns_file(args.spawns)
        if args.dump:
            dump_spawns(spawns, args.dump)
        mesh = None
        if args.mmaps:
            import navmesh_path
            mesh = navmesh_path.NavMesh.load(args.mmaps, map_id)
        result = check_route(rows, spawns, mesh, args.radius, args.max_dz, args.pack_radius, args.spawn_mask)
        text, n = report(name, lfg, rows, result, len(candidates(spawns, args.spawn_mask)))
        print(text)
        left += n
    return 1 if args.strict and left else 0


if __name__ == "__main__":
    sys.exit(main())
