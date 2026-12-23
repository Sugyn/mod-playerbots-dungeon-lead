#!/usr/bin/env python3
"""Gives a dungeon's route a row for every pack beside its walked path, and path anchors where a leg is long.

  tools/route_densify.py --lfg ID --mmaps DIR (--mysql "CMD" | --spawns FILE [--extra FILE]) [options]
  tools/route_densify.py --lfg ID ... --apply UPDATE --base-rev REV --why "TEXT"

A party that walks a route meets what stands beside the way; a creature that no row names joins the next pull (a chain of
a dozen units). tools/route_near_mobs.py lists those creatures. This tool adds the rows that cover them:

  1. The walked path of every leg (two consecutive rows with a position) is the A* path over the navigation mesh
     (tools/navmesh_path.py, --mmaps).
  2. A hostile spawn within --radius yards (default 20, as the checker) of a path that no pack row covers (12 yards around a
     row with a creature entry) is a candidate. Candidates form packs: within 12 yards of each other (chained), or in one
     creature_formations group, or joined by linked_respawn.
  3. Each pack gets `optional` rows with the creature entry of a member and its spawn position, the fewest that cover every
     member (the first row has the most members; ties go to the nearer to the path). They are inserted in walk order between
     the two rows of the leg, the rows after them are renumbered, and no existing row is changed or moved.
  4. A leg longer than --max-leg yards of path (default 60), or whose straight line leaves the navigation mesh, gets path
     anchors (entry 1) on the A* path, each moved to the most open ground within 3 yards.
  5. Patrols are left out and reported: a spawn that walks a waypoint path that spreads over more than --patrol-yd yards
     (default 25) in the plane (creature_addon path_id or the default path of the guid, waypoint_data), a SmartAI waypoint
     walker, and every member of a formation whose leader or any member is such. A walker with a short path is a pack member.
     Dormant units (a spawn that starts under the Stoned aura, as the statues of Uldaman) are left out too: a script wakes them.
  6. Packs are left out and reported when the way from the path to them is not short: no mesh path to the spawn, a mesh path
     longer than twice the straight distance and more than --wall-extra yards (20) longer than it (a pack behind a wall or on
     a ledge), or a row position more than --max-off yards (default 25) from the path.

  7. A pack that lies beyond the end of the walk to a `door` row is met after the door: it belongs to the next leg.
  8. A new row that makes a segment of the route cross a door that nothing opens (tools/check_route_doors.py, with its
     12 yard band) is taken out again: a pack row (its spawns are left out, "near a closed door") or else an anchor.

The rows and anchors are added until the checker finds nothing but the left-out spawns (the new legs have their own paths).
A spawn that lies off the way (more than 12 yards from the path, or the walk to it is 15 yards longer than the straight
line) is in a side room: players skip those, so it is left out and reported. With --keep-side-rooms its pack gets a row
whose note says "side room".

Without --apply the tool prints what it would add. With --apply UPDATE it writes data/dungeon_routes.csv,
data/routes.tsv and sql/playerbots_dungeon_route.sql (as tools/route_insert.py does) and the update sql/updates/UPDATE.sql with
its rollback, which hold every dungeon whose route differs from the one of git revision --base-rev. --steps FIRST-LAST
limits the work to the legs between rows of those steps (their numbers before the change).

Spawns come from the world database (--mysql CMD runs the mysql client with `-N -B` and the statement on stdin, e.g.
`ssh <db-host> mysql`) or from the files written by --dump FILE (the spawn file of tools/route_near_mobs.py and FILE.extra
with the patrols, formations and linked respawns).
"""
import argparse
import csv
import math
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_route_doors as CD  # noqa: E402
import route_insert  # noqa: E402
import route_near_mobs as NM  # noqa: E402
import route_sql  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROUTES = os.path.join(ROOT, "data", "dungeon_routes.csv")
FIELDS = "lfg_id,lfg_name,map,difficulty,expansion,wing,step,kind,boss,entry,x,y,z,source,note".split(",")
WORDS = {1: "a", 2: "two", 3: "three", 4: "four", 5: "five", 6: "six", 7: "seven", 8: "eight", 9: "nine", 10: "ten"}
NAME_BYTES, NOTE_BYTES = 64, 255
DORMANT_AURAS = {10255, 5384, 29266}   # Stoned (the statues of Uldaman, which wake with their boss's script), Feign Death
DEFAULTS = {"radius": 20.0, "max_dz": 10.0, "pack_radius": 12.0, "spawn_mask": 1, "max_leg": 60.0, "max_off": 25.0,
            "patrol_yd": 25.0, "wall_ratio": 2.0, "wall_extra": 20.0, "max_rounds": 6, "side_off": 12.0, "side_walk": 15.0,
            "keep_side": False}
STOPS = {"boss", "required", "talk", "event"}

PATROL_Q = ("SELECT c.guid, w.position_x, w.position_y FROM `{db}`.creature c LEFT JOIN `{db}`.creature_addon ca ON ca.guid = c.guid "
            "JOIN `{db}`.waypoint_data w ON w.id = COALESCE(NULLIF(ca.path_id, 0), c.guid * 10) "
            "WHERE c.map = {map} AND (c.MovementType = 2 OR ca.path_id <> 0)")
SMART_Q = ("SELECT DISTINCT c.guid FROM `{db}`.creature c JOIN `{db}`.smart_scripts s ON s.source_type = 0 AND s.action_type = 53 "
           "AND (s.entryorguid = c.id OR s.entryorguid = -c.guid) WHERE c.map = {map}")
FORMATION_Q = ("SELECT f.leaderGUID, f.memberGUID FROM `{db}`.creature_formations f JOIN `{db}`.creature c ON c.guid = f.memberGUID "
               "WHERE c.map = {map}")
DORMANT_Q = ("SELECT c.guid, ca.auras, cta.auras FROM `{db}`.creature c LEFT JOIN `{db}`.creature_addon ca ON ca.guid = c.guid "
             "LEFT JOIN `{db}`.creature_template_addon cta ON cta.entry = c.id WHERE c.map = {map} AND "
             "(IFNULL(ca.auras, '') <> '' OR IFNULL(cta.auras, '') <> '')")
LINKED_Q = ("SELECT l.guid, l.linkedGuid FROM `{db}`.linked_respawn l JOIN `{db}`.creature c ON c.guid = l.guid "
            "WHERE c.map = {map} AND l.linkType = 0")


# ---- spawn facts that the checker does not read ----------------------------------------------------------------------
def spread(points):
    """The diagonal of the bounding box of the waypoints in the plane."""
    xs, ys = [p[0] for p in points], [p[1] for p in points]
    return math.hypot(max(xs) - min(xs), max(ys) - min(ys)) if points else 0.0


def load_extra_db(cmd, db, map_id):
    """{"patrol": {guid: spread of its path}, "dormant": {guid of a spawn that starts under a dormant aura}, "smart": {guid},
    "formation": [(leader, member)], "linked": [(guid, linked)]}."""
    paths = {}
    for r in NM.run_mysql(cmd, PATROL_Q.format(db=db, map=map_id)):
        paths.setdefault(int(r[0]), []).append((float(r[1]), float(r[2])))
    dormant = set()
    for r in NM.run_mysql(cmd, DORMANT_Q.format(db=db, map=map_id)):
        auras = set()
        for text in r[1:]:
            auras |= {int(a) for a in text.split() if a.isdigit()}
        if auras & DORMANT_AURAS:
            dormant.add(int(r[0]))
    return {"patrol": {g: spread(p) for g, p in paths.items()}, "dormant": dormant,
            "smart": {int(r[0]) for r in NM.run_mysql(cmd, SMART_Q.format(db=db, map=map_id))},
            "formation": [(int(r[0]), int(r[1])) for r in NM.run_mysql(cmd, FORMATION_Q.format(db=db, map=map_id))],
            "linked": [(int(r[0]), int(r[1])) for r in NM.run_mysql(cmd, LINKED_Q.format(db=db, map=map_id))]}


def dump_extra(extra, path):
    with open(path, "w") as f:
        for g, d in sorted(extra["patrol"].items()):
            f.write(f"patrol\t{g}\t{d:.1f}\n")
        for g in sorted(extra["smart"]):
            f.write(f"smart\t{g}\n")
        for g in sorted(extra["dormant"]):
            f.write(f"dormant\t{g}\n")
        for a, b in extra["formation"]:
            f.write(f"formation\t{a}\t{b}\n")
        for a, b in extra["linked"]:
            f.write(f"linked\t{a}\t{b}\n")


def load_extra_file(path):
    extra = {"patrol": {}, "smart": set(), "dormant": set(), "formation": [], "linked": []}
    if path and os.path.exists(path):
        with open(path) as f:
            for line in f:
                v = line.rstrip("\n").split("\t")
                if v[0] == "patrol":
                    extra["patrol"][int(v[1])] = float(v[2])
                elif v[0] in ("smart", "dormant"):
                    extra[v[0]].add(int(v[1]))
                elif v[0] in ("formation", "linked"):
                    extra[v[0]].append((int(v[1]), int(v[2])))
    return extra


def components(edges, nodes):
    """Connected components of the graph (nodes, edges) as {node: component id}."""
    parent = {n: n for n in nodes}

    def find(n):
        while parent[n] != n:
            parent[n] = parent[parent[n]]
            n = parent[n]
        return n

    for a, b in edges:
        if a in parent and b in parent:
            parent[find(a)] = find(b)
    return {n: find(n) for n in nodes}


def patrol_guids(extra, spawns, patrol_yd=25.0):
    """{guid: why} for the spawns that walk a long path, and for every member of a formation that has one."""
    walking = {g for g, d in extra["patrol"].items() if d > patrol_yd}
    why = {g: "waypoint path of %.0f yd" % extra["patrol"][g] for g in walking}
    for g in extra["smart"]:
        walking.add(g)
        why.setdefault(g, "SmartAI waypoints")
    guids = {s["guid"] for s in spawns}
    nodes = guids | {a for a, _ in extra["formation"]} | {b for _, b in extra["formation"]}
    comp = components(extra["formation"], nodes)
    bad = {comp[g] for g in walking if g in comp}
    for g in nodes:
        if comp[g] in bad and g not in why:
            why[g] = "member of a patrolling formation"
    return {g: w for g, w in why.items() if g in guids}


# ---- rows --------------------------------------------------------------------------------------------------------------
def positioned(r):
    """Whether a route row (CSV field dict) has a position the walk uses (the rule of tools/route_near_mobs.py)."""
    return r["kind"] != "skip" and all(r[k] not in ("", "NULL") for k in "xyz")


def nm_row(r):
    return {"step": int(r["step"]), "kind": r["kind"], "boss": r["boss"],
            "entry": int(r["entry"]) if r["entry"] not in ("", "NULL") else 0, "x": float(r["x"]), "y": float(r["y"]), "z": float(r["z"])}


def fmt(v):
    s = "%.1f" % v
    return s[:-2] if s.endswith(".0") else s


def load_route(path, lfg):
    """The route's rows as field dicts in step order, with `old_step` (the step now) and `in_range` set."""
    rows = []
    with open(path, newline="") as f:
        for r in csv.DictReader(f):
            if int(r["lfg_id"]) == lfg:
                r["old_step"] = r["step"]
                r["in_range"] = True
                rows.append(r)
    rows.sort(key=lambda r: int(r["step"]))
    if not rows:
        raise SystemExit(f"lfg {lfg}: no route in {path}")
    return rows


def limit_range(rows, first, last):
    for r in rows:
        r["in_range"] = first <= int(r["step"]) <= last


def plural(name):
    """The plural of a creature name: the word before "of" ("Druids of the Fang") or the last word."""
    head, sep, tail = name.partition(" of ")
    head = head if head.endswith("s") else head + "s"
    return head + sep + tail if sep else head


def article(name):
    return "an" if name[:1] in "AEIOU" else "a"


def describe_pack(members):
    """"a Pirate and two Squallshapers" from the creature names of a pack."""
    counts = {}
    for s in members:
        counts[s["name"]] = counts.get(s["name"], 0) + 1
    parts = []
    for name, n in sorted(counts.items(), key=lambda kv: (-kv[1], kv[0])):
        if n == 1:
            parts.append("lone " + name if len(counts) == 1 else article(name) + " " + name)
        else:
            parts.append("%s %s" % (WORDS.get(n, str(n)), plural(name)))
    return parts[0] if len(parts) == 1 else ", ".join(parts[:-1]) + " and " + parts[-1]


def clip(text, limit):
    """`text` cut to `limit` bytes at a space."""
    if len(text.encode()) <= limit:
        return text
    cut = text.encode()[:limit].decode(errors="ignore")
    return cut.rsplit(" ", 1)[0] if " " in cut else cut


# ---- the walked path ---------------------------------------------------------------------------------------------------
class Walker:
    """Leg paths over the mesh, cached by their end points."""

    def __init__(self, mesh):
        self.mesh = mesh
        self.cache = {}

    def points(self, a, b):
        key = (a["x"], a["y"], a["z"], b["x"], b["y"], b["z"])
        if key not in self.cache:
            self.cache[key] = NM.leg_points(self.mesh, a, b)[0]
        return self.cache[key]

    def length(self, a, b):
        """Mesh path length from a to b (3-tuples) or None."""
        if self.mesh is None:
            return math.dist(a, b)
        import navmesh_path
        r = navmesh_path.leg_report(self.mesh, a, b)
        return r["length"] if r else None


def nearest_on_path(s, pts, radius, max_dz):
    """(plane distance, arc length from the start, point) of the spawn's nearest point on the polyline within max_dz in
    height, or None when none lies within `radius`."""
    best, run = None, 0.0
    for a, b in zip(pts, pts[1:]):
        dx, dy = b[0] - a[0], b[1] - a[1]
        n = dx * dx + dy * dy
        t = 0.0 if n == 0 else max(0.0, min(1.0, ((s["x"] - a[0]) * dx + (s["y"] - a[1]) * dy) / n))
        q = (a[0] + t * dx, a[1] + t * dy, a[2] + t * (b[2] - a[2]))
        d = math.hypot(s["x"] - q[0], s["y"] - q[1])
        if abs(q[2] - s["z"]) <= max_dz and d <= radius and (best is None or d < best[0]):
            best = (d, run + t * math.dist(a, b), q)
        run += math.dist(a, b)
    return best


def straight_ok(mesh, a, b, step=1.5, max_dz=3.0, slack=0.8):
    """Whether the straight line from a to b stays on the navigation mesh (sampled every `step` yards; the first and last
    yard are skipped; a sample may lie `slack` yards beside the mesh, where a walk cuts a corner)."""
    n = int(math.hypot(b[0] - a[0], b[1] - a[1]) / step)
    for i in range(1, n):
        t = i / n
        if math.hypot((b[0] - a[0]) * t, (b[1] - a[1]) * t) < 1.0 or math.hypot((b[0] - a[0]) * (1 - t), (b[1] - a[1]) * (1 - t)) < 1.0:
            continue
        p = tuple(a[k] + t * (b[k] - a[k]) for k in range(3))
        if not any(mesh.locate(p[0] + dx, p[1] + dy, p[2], max_dz) for dx, dy in ((0, 0), (slack, 0), (-slack, 0), (0, slack), (0, -slack))):
            return False
    return True


def open_ground(mesh, p, radius=3.0):
    """The point within `radius` of p (3-tuple on the mesh) with the most room to the edge of the mesh, up to 3 yards of it;
    the nearest such point wins a tie. p itself when nothing is better."""
    best = (min(mesh.clearance(p), 3.0), 0.0, p)
    r = int(radius)
    for dx in range(-r, r + 1):
        for dy in range(-r, r + 1):
            d = math.hypot(dx, dy)
            if d > radius:
                continue
            hit = mesh.locate(p[0] + dx, p[1] + dy, p[2], 2.0)
            if not hit:
                continue
            q = (p[0] + dx, p[1] + dy, hit[1])
            c = min(mesh.clearance(q), 3.0)
            if c > best[0] + 1e-6 or (abs(c - best[0]) <= 1e-6 and d < best[1]):
                best = (c, d, q)
    return best[2]


def anchor_points(mesh, a, b, max_leg=60.0):
    """(anchors, why) for the walk from a to b (3-tuples): points to walk through so that every part is at most `max_leg`
    yards of path and the straight line between neighbours stays on the mesh; None when there is no mesh path."""
    import navmesh_path
    r = navmesh_path.leg_report(mesh, a, b)
    if not r:
        return None
    pts = navmesh_path.resample(r["points"], 1.0)
    cum = [0.0]
    for p, q in zip(pts, pts[1:]):
        cum.append(cum[-1] + math.dist(p, q))
    picked = []
    cut = []

    def deviation(k, i, j):
        pa, pb, p = pts[i], pts[j], pts[k]
        d = math.dist(pa, pb)
        if d < 1e-6:
            return math.dist(pa, p)
        t = max(0.0, min(1.0, sum((p[m] - pa[m]) * (pb[m] - pa[m]) for m in range(3)) / (d * d)))
        return math.dist(p, tuple(pa[m] + t * (pb[m] - pa[m]) for m in range(3)))

    def rec(i, j, depth=0):
        if j - i <= 8 or depth > 12:
            return
        arc = cum[j] - cum[i]
        off = not straight_ok(mesh, pts[i], pts[j])
        if not off and arc <= max_leg:
            return
        cut.append(off)
        inner = range(i + 4, j - 3)
        parts = max(2, math.ceil(arc / max_leg))
        k = min(inner, key=lambda m: abs(cum[m] - cum[i] - arc * (parts // 2) / parts))
        if off:
            far = max(inner, key=lambda m: deviation(m, i, j))
            if deviation(far, i, j) >= 1.0:
                k = far
        rec(i, k, depth + 1)
        picked.append(k)
        rec(k, j, depth + 1)

    rec(0, len(pts) - 1)
    chain = [tuple(a)] + [pts[k] for k in picked] + [tuple(b)]
    for n in range(1, len(chain) - 1):
        moved = open_ground(mesh, chain[n])
        if straight_ok(mesh, chain[n - 1], moved) and straight_ok(mesh, moved, chain[n + 1]):
            chain[n] = moved
    why = " and ".join(([("a leg of %.0f yd of path" % cum[-1])] if cum[-1] > max_leg else []) +
                       (["the straight line leaves the mesh"] if any(cut) else []))
    return chain[1:-1], why


# ---- packs -------------------------------------------------------------------------------------------------------------
def pack_edges(found, partners, extra, pack_radius):
    """(pairs of spawn guids that belong to one pack: near each other, in one formation or linked; the spawns taken)."""
    allm = list(found) + [p for p in partners if p["guid"] not in {s["guid"] for s in found}]
    edges = []
    for i, s in enumerate(allm):
        for t in allm[i + 1:]:
            if math.hypot(s["x"] - t["x"], s["y"] - t["y"]) <= pack_radius and abs(s["z"] - t["z"]) <= 8:
                edges.append((s["guid"], t["guid"]))
    return edges + extra["formation"] + extra["linked"], allm


def cover_rows(found, members, near, pack_radius, boss_entries):
    """The fewest spawns of `found` whose pack radius covers all of `found`, taken greedily, most covered first, then the
    nearest to the path: [(center, the `members` it names)]; a member is named once."""
    def cov(c, group):
        return [m for m in group if math.hypot(m["x"] - c["x"], m["y"] - c["y"]) <= pack_radius and abs(m["z"] - c["z"]) <= 8]

    left, named, out = list(found), set(), []
    while left:
        pool = [c for c in left if c["entry"] not in boss_entries] or left
        best = max(pool, key=lambda c: (len(cov(c, left)), -near[c["guid"]], -c["guid"]))
        got = cov(best, left)
        mine = [m for m in cov(best, members) if m["guid"] not in named]
        named |= {m["guid"] for m in mine}
        out.append((best, mine))
        left = [m for m in left if m not in got]
    return out


class Densifier:
    def __init__(self, route, spawns, extra, mesh, opts, doors=()):
        self.route, self.spawns, self.extra, self.mesh, self.o = route, spawns, extra, mesh, opts
        self.doors = list(doors)       # the doors of the map (tools/check_route_doors.py)
        routed = [(int(r["entry"]), float(r["x"]), float(r["y"])) for r in route if r["kind"] == "door" and r["entry"] not in ("", "NULL")]
        self.shut = [d for d in self.doors if d["state"] == 1 and CD.status(d) == "closed"
                     and not any(e == d["entry"] and math.hypot(x - d["x"], y - d["y"]) <= CD.ROUTED_RANGE for e, x, y in routed)]
        self.door_left = []
        self.door_legs = []
        self.walker = Walker(mesh)
        self.by_guid = {s["guid"]: s for s in spawns}
        self.walkers = patrol_guids(extra, spawns, opts["patrol_yd"])
        self.left = {}                 # guid -> (reason, detail)
        self.sides = []                # (row, how far)
        self.no_path = []
        self.anchored = set()          # (id a, id b) of the legs that have had their anchors
        self.n_anchor = {}
        self.cands = NM.candidates(spawns, opts["spawn_mask"])
        self.boss_entries = {int(r["entry"]) for r in route if r["kind"] == "boss" and r["entry"] not in ("", "NULL")}

    # -- rows
    def legs(self):
        idx = [i for i, r in enumerate(self.route) if positioned(r)]
        return [(i, j) for i, j in zip(idx, idx[1:]) if self.route[i]["in_range"] and self.route[j]["in_range"]]

    def stop_after(self, i):
        for r in self.route[i:]:
            if r["kind"] in STOPS and r["entry"] != "1":
                return r["boss"]
        return None

    def stop_before(self, i):
        for r in reversed(self.route[:i + 1]):
            if r["kind"] in STOPS and r["entry"] != "1":
                return r["boss"]
        return None

    def new_row(self, tmpl, kind, boss, entry, x, y, z, note):
        return dict(tmpl, step="0", kind=kind, boss=clip(boss, NAME_BYTES), entry=str(entry), x=fmt(x), y=fmt(y), z=fmt(z),
                    source="spawn", note=clip(note, NOTE_BYTES), old_step="", in_range=True)

    def pack_pass(self):
        """One pass over the legs: new pack rows. Returns the number of rows added."""
        o = self.o
        added = 0
        for i, j in self.legs():
            a, b = self.route[i], self.route[j]
            rows = [nm_row(r) for r in self.route if positioned(r)]
            seen_rows = NM.pack_rows(rows)
            pts = self.walker.points(nm_row(a), nm_row(b))
            cands = [s for s in self.cands if s["guid"] not in self.left
                     and not any(math.hypot(s["x"] - r["x"], s["y"] - r["y"]) <= o["pack_radius"] and abs(s["z"] - r["z"]) <= 8
                                 for r in seen_rows)]
            cand_guids = {s["guid"] for s in cands}
            found = []
            for s in cands:
                n = nearest_on_path(s, pts, o["radius"], o["max_dz"])
                if n:
                    found.append((s, n))
            if not found:
                continue
            usable = []
            shut = self.door_arc(pts)
            total = sum(math.dist(p, q) for p, q in zip(pts, pts[1:]))
            for s, (d, arc, q) in found:
                if b["kind"] == "door" and arc >= total - 0.5:
                    continue            # beyond the end of the walk to a door: it is met after the door is open (the next leg)
                if shut and arc > shut[0] + 1.0:
                    self.left[s["guid"]] = ("behind a closed door", shut[1]["name"])
                    continue
                if s["guid"] in self.walkers:
                    self.left[s["guid"]] = ("patrol", self.walkers[s["guid"]])
                    continue
                if s["guid"] in self.extra.get("dormant", ()):
                    self.left[s["guid"]] = ("dormant", "starts stoned and wakes by script")
                    continue
                walk = self.walker.length(q, (s["x"], s["y"], s["z"]))
                straight = math.dist(q, (s["x"], s["y"], s["z"]))
                if walk is None:
                    self.left[s["guid"]] = ("no mesh path", "")
                elif walk > o["wall_ratio"] * straight and walk - straight > o["wall_extra"]:
                    self.left[s["guid"]] = ("behind a wall", "%.0f yd of path for %.0f yd" % (walk, straight))
                elif d > o["max_off"]:
                    self.left[s["guid"]] = ("far", "%.0f yd" % d)
                elif not o["keep_side"] and (d >= o["side_off"] or walk - straight > o["side_walk"]):
                    self.left[s["guid"]] = ("side room", "%.0f yd off the path, %.0f yd to walk" % (d, walk))
                else:
                    usable.append((s, d, arc, q, walk, straight))
            if not usable:
                continue
            info = {s["guid"]: (d, arc, q, walk, straight) for s, d, arc, q, walk, straight in usable}
            fs = [u[0] for u in usable]
            adj = {}
            for x, y in self.extra["formation"] + self.extra["linked"]:
                adj.setdefault(x, set()).add(y)
                adj.setdefault(y, set()).add(x)
            fg = {f["guid"] for f in fs}
            partners = [self.by_guid[g] for f in fg for g in adj.get(f, ()) if g in cand_guids and g not in fg and g not in self.walkers]
            edges, members = pack_edges(fs, partners, self.extra, o["pack_radius"])
            comp = components(edges, [m["guid"] for m in members])
            batch = []
            for c in sorted(set(comp.values())):
                cf = [s for s in fs if comp[s["guid"]] == c]
                if not cf:
                    continue
                cm = [m for m in members if comp[m["guid"]] == c]
                for center, covered in cover_rows(cf, cm, {g: v[0] for g, v in info.items()}, o["pack_radius"], self.boss_entries):
                    d, arc, q, walk, straight = info[center["guid"]]
                    batch.append((arc, d, center, covered, walk, straight))
            batch.sort(key=lambda t: (t[0], t[1]))
            label = self.stop_after(j)
            new = []
            for arc, d, center, covered, walk, straight in batch:
                side = d >= o["side_off"] or walk - straight > o["side_walk"]
                where = f"the way to {label}" if label else "the way"
                note = ("side room off " if side else "") + where + ": " + describe_pack(covered)
                new.append(self.new_row(a, "optional", center["name"].replace(",", ""), center["entry"], center["x"], center["y"], center["z"], note))
                if side:
                    self.sides.append((new[-1], d, walk))
            self.route[j:j] = new
            added += len(new)
            # the rows inserted shift every later index: restart with the legs of the new route
            return added
        return added

    # -- anchors
    def anchor_pass(self):
        """Anchors on every leg that has none yet. Returns the number of anchors added."""
        if self.mesh is None:
            return 0
        added = 0
        for i, j in self.legs():
            a, b = self.route[i], self.route[j]
            if (id(a), id(b)) in self.anchored:
                continue
            self.anchored.add((id(a), id(b)))
            shut = self.door_arc(self.walker.points(nm_row(a), nm_row(b)))
            if shut:
                self.door_legs.append((a, b, shut[1]))
                continue
            res = anchor_points(self.mesh, (float(a["x"]), float(a["y"]), float(a["z"])), (float(b["x"]), float(b["y"]), float(b["z"])),
                                self.o["max_leg"])
            if res is None:
                self.no_path.append((a["boss"], b["boss"]))
                continue
            pts, why = res
            if not pts:
                continue
            frm, to = self.stop_before(i) or a["boss"], self.stop_after(j) or b["boss"]
            new = []
            for p in pts:
                key = (frm, to)
                self.n_anchor[key] = self.n_anchor.get(key, 0) + 1
                name = self.anchor_name(frm, to, self.n_anchor[key], a["lfg_name"])
                new.append(self.new_row(a, "optional", name, 1, p[0], p[1], p[2], f"path anchor: the way from {frm} to {to} ({why})"))
            chain = [a] + new + [b]
            for u, v in zip(chain, chain[1:]):
                self.anchored.add((id(u), id(v)))
            self.route[j:j] = new
            added += len(new)
            return added
        return added

    def anchor_name(self, frm, to, n, dungeon):
        taken = {r["boss"] for r in self.route}
        for text in (f"{dungeon} path {frm} to {to} {n}", f"path {frm} to {to} {n}"):
            if len(text.encode()) <= NAME_BYTES and text not in taken:
                return text
        k = 14
        while True:
            text = f"path {frm[:k].strip()} to {to[:k].strip()} {n}"
            if len(text.encode()) <= NAME_BYTES and text not in taken:
                return text
            k -= 1
            if k < 3:
                return f"path anchor {len(taken)}"

    # -- doors
    def door_arc(self, pts, reach=4.0):
        """The arc length at which the walked path `pts` first comes within `reach` yards of a door that nothing opens, with
        that door, or None."""
        import navmesh_path
        run = 0.0
        for p in navmesh_path.resample(pts, 1.0) if len(pts) > 1 else pts:
            for door in self.shut:
                if math.hypot(p[0] - door["x"], p[1] - door["y"]) <= reach and abs(p[2] - door["z"]) <= 4.0:
                    return run, door
            run += 1.0
        return None

    def repair_doors(self):
        """Takes out a new row that makes a segment of the route cross a door that nothing opens (tools/check_route_doors.py):
        a pack row (its spawns are left out) or else an anchor (its leg keeps no anchor). Returns the number of rows taken out."""
        if not self.doors:
            return 0
        for a, b, door, dist, st in CD.crossings(self.route, self.doors):
            lfg = int(self.route[0]["lfg_id"])
            if st != "closed" or (lfg, door["guid"]) in CD.ACCEPTED:
                continue
            new = [r for r in (a, b) if r["old_step"] == ""]
            if not new:
                continue
            packs = [r for r in new if r["entry"] != "1"]
            victim = min(packs or new, key=lambda r: math.hypot(float(r["x"]) - door["x"], float(r["y"]) - door["y"]))
            i = next(k for k, r in enumerate(self.route) if r is victim)
            if victim["entry"] != "1":
                for s in self.cands:
                    if math.hypot(s["x"] - float(victim["x"]), s["y"] - float(victim["y"])) <= self.o["pack_radius"] \
                            and abs(s["z"] - float(victim["z"])) <= 8 and s["guid"] not in self.left:
                        self.left[s["guid"]] = ("near a closed door", door["name"])
                self.sides = [t for t in self.sides if t[0] is not victim]
            del self.route[i]
            before = [r for r in self.route[:i] if positioned(r)]
            after = [r for r in self.route[i:] if positioned(r)]
            if before and after:
                self.anchored.add((id(before[-1]), id(after[0])))
            self.door_left.append((victim, door))
            return 1
        return 0

    def run(self):
        kept = [id(r) for r in self.route]
        for _ in range(self.o["max_rounds"] * 200):
            if self.pack_pass():
                continue
            if self.anchor_pass():
                continue
            if self.repair_doors():
                continue
            break
        else:
            raise SystemExit("no end: the passes keep adding rows")
        if [id(r) for r in self.route if id(r) in set(kept)] != kept:
            raise SystemExit("the order of the existing rows changed")
        for n, r in enumerate(self.route, start=1):
            r["step"] = str(n)
        return self.route


def count_uncovered(route, spawns, mesh, o, last_step=None, left=()):
    """(uncovered packs by the checker, the same without the spawns of `left`) over the legs of the route up to the row of `last_step`."""
    rows = [nm_row(r) for r in route if positioned(r) and (last_step is None or int(r["step"]) <= last_step)]
    result = NM.check_route(rows, spawns, mesh, o["radius"], o["max_dz"], o["pack_radius"], o["spawn_mask"])
    total = sum(len(p) for _a, _b, _h, p in result)
    rest = sum(1 for _a, _b, _h, packs in result for p in packs if any(s["guid"] not in left for _d, s in p))
    return total, rest


# ---- writing -----------------------------------------------------------------------------------------------------------
def rows_at(rev, path="data/dungeon_routes.csv"):
    text = subprocess.run(["git", "-C", ROOT, "show", f"{rev}:{path}"], capture_output=True, text=True, check=True).stdout
    return list(csv.DictReader(text.splitlines()))


def write_update(update, why, base_rev):
    """The update pair `update` for every dungeon whose route differs from the one of `base_rev` (rows compared on all fields)."""
    before = {}
    for r in rows_at(base_rev):
        before.setdefault(int(r["lfg_id"]), []).append(r)
    now = {}
    with open(ROUTES, newline="") as f:
        for r in csv.DictReader(f):
            now.setdefault(int(r["lfg_id"]), []).append(r)
    changed = [g for g in sorted(now) if g in before and now[g] != before[g]]
    if not changed:
        raise SystemExit("no route differs from " + base_rev)
    names = [now[g][0]["lfg_name"] for g in changed]
    groups = [(now[g][0]["lfg_name"], g, route_insert.route_values(now[g])) for g in changed]
    back = [(now[g][0]["lfg_name"], g, route_insert.route_values(before[g])) for g in changed]
    listed = ", ".join(names[:-1]) + " and " + names[-1] if len(names) > 1 else names[0]
    head = "".join(f"-- {ln}\n" for ln in why.splitlines())
    with open(os.path.join(ROOT, "sql", "updates", update + ".sql"), "w") as f:
        f.write(head + f"-- Replaces the {listed} route{'s' if len(names) > 1 else ''}.\n" + route_insert.script(groups))
    with open(os.path.join(ROOT, "sql", "updates", update + ".rollback.sql"), "w") as f:
        f.write(f"-- Rollback of {update}: puts the previous {listed} route{'s' if len(names) > 1 else ''} back.\n" + route_insert.script(back))
    return names


def apply_route(lfg, route):
    """Writes the dungeon's new route to the CSV, the TSV and the base SQL."""
    out = [{k: r[k] for k in FIELDS + ["old_step"]} for r in route]
    route_insert.write_csv(lfg, out)
    route_insert.write_base_sql(lfg, route_insert.route_values(out))
    route_insert.write_tsv(lfg, out)


def report(d, before, after, lfg, name):
    lines = [f"{name} (lfg {lfg}): uncovered packs {before[0]} -> {after[0]} "
             f"({after[1]} left that the tool does not cover)"]
    packs = sum(1 for r in d.route if r["old_step"] == "" and r["entry"] != "1")
    anchors = sum(1 for r in d.route if r["old_step"] == "" and r["entry"] == "1")
    lines.append(f"  rows added: {packs} pack rows, {anchors} path anchors; the route has {len(d.route)} steps")
    reasons = {}
    for g, (why, detail) in d.left.items():
        reasons.setdefault(why, []).append((g, detail))
    for why, items in sorted(reasons.items()):
        lines.append(f"  left out ({why}): {len(items)} spawn(s)")
        for g, detail in items:
            s = d.by_guid[g]
            lines.append("    - %s (%d) at %.0f/%.0f/%.0f %s" % (s["name"], s["entry"], s["x"], s["y"], s["z"], detail))
    if d.sides:
        lines.append(f"  side rooms ({len(d.sides)}): rows more than 12 yd off the way or reached by a detour")
        for r, off, walk in d.sides:
            lines.append("    - step %s %s at %s/%s/%s: %.0f yd off the path, %.0f yd to walk: %s" % (
                r["step"], r["boss"], r["x"], r["y"], r["z"], off, walk, r["note"]))
    for a, b, door in d.door_legs:
        lines.append(f"  the way from {a['boss']} to {b['boss']} runs through the closed {door['name']}: no anchors there")
    for r, door in d.door_left:
        lines.append(f"  taken out: {r['boss']} at {r['x']}/{r['y']}/{r['z']} (a segment crossed the closed {door['name']})")
    for a, b in d.no_path:
        lines.append(f"  no mesh path between {a} and {b}: no anchors there")
    return "\n".join(lines)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--lfg", type=int, required=True)
    ap.add_argument("--routes", default=ROUTES)
    ap.add_argument("--mysql")
    ap.add_argument("--world-db", default="acore_world")
    ap.add_argument("--spawns", help="spawn file (see tools/route_near_mobs.py --dump)")
    ap.add_argument("--extra", help="patrols, formations, linked respawns (default: SPAWNS.extra)")
    ap.add_argument("--dump", help="write the spawns and their extra facts read from the database to this file and FILE.extra")
    ap.add_argument("--mmaps", help="folder of the .mmtile files")
    ap.add_argument("--steps", help="FIRST-LAST: only the legs between rows of these steps")
    ap.add_argument("--radius", type=float, default=20.0)
    ap.add_argument("--max-dz", type=float, default=10.0)
    ap.add_argument("--pack-radius", type=float, default=12.0)
    ap.add_argument("--spawn-mask", type=int, default=1)
    ap.add_argument("--keep-side-rooms", action="store_true", help="give a pack in a side room a row too (its note says so)")
    ap.add_argument("--max-leg", type=float, default=60.0)
    ap.add_argument("--max-off", type=float, default=25.0)
    ap.add_argument("--patrol-yd", type=float, default=25.0)
    ap.add_argument("--wall-ratio", type=float, default=2.0)
    ap.add_argument("--wall-extra", type=float, default=20.0)
    ap.add_argument("--list", action="store_true", help="print the whole new route")
    ap.add_argument("--apply", metavar="UPDATE", help="write the route and the update pair of this name")
    ap.add_argument("--base-rev", help="git revision whose routes the update replaces (with --apply)")
    ap.add_argument("--why", help="header of the update file (with --apply)")
    args = ap.parse_args(argv)
    if not args.mysql and not args.spawns:
        ap.error("--mysql or --spawns is needed")
    if args.apply and not (args.base_rev and args.why):
        ap.error("--apply needs --base-rev and --why")
    o = dict(DEFAULTS, radius=args.radius, max_dz=args.max_dz, pack_radius=args.pack_radius, spawn_mask=args.spawn_mask,
             max_leg=args.max_leg, max_off=args.max_off, patrol_yd=args.patrol_yd, wall_ratio=args.wall_ratio,
             wall_extra=args.wall_extra, keep_side=args.keep_side_rooms)
    route = load_route(args.routes, args.lfg)
    map_id, name = int(route[0]["map"]), route[0]["lfg_name"]
    if args.mysql:
        spawns = NM.load_spawns_db(args.mysql, args.world_db, map_id)
        extra = load_extra_db(args.mysql, args.world_db, map_id)
        if args.dump:
            NM.dump_spawns(spawns, args.dump)
            dump_extra(extra, args.dump + ".extra")
    else:
        spawns = NM.load_spawns_file(args.spawns)
        extra = load_extra_file(args.extra or args.spawns + ".extra")
    mesh = None
    if args.mmaps:
        import navmesh_path
        mesh = navmesh_path.NavMesh.load(args.mmaps, map_id)
    last = None
    if args.steps:
        first, last = (int(v) for v in args.steps.split("-"))
        limit_range(route, first, last)
    before = count_uncovered(route, spawns, mesh, o, last)
    d = Densifier(route, spawns, extra, mesh, o, CD.load_doors().get(map_id, []) if os.path.exists(CD.DOORS) else [])
    new_route = d.run()
    new_last = None
    if last is not None:
        new_last = max(int(r["step"]) for r in new_route if r["in_range"])
    final = [nm_row(r) for r in new_route if positioned(r)]
    d.left = {g: v for g, v in d.left.items() if not NM.covered(d.by_guid[g], final, o["pack_radius"])}
    after = count_uncovered(new_route, spawns, mesh, o, new_last, set(d.left))
    print(report(d, before, after, args.lfg, name))
    if args.list:
        for r in new_route:
            print("%4s %-9s %-40s %8s %8s %7s  %s%s" % (r["step"], r["kind"], r["boss"], r["x"], r["y"], r["z"],
                                                      "+ " if r["old_step"] == "" else "", r["note"]))
    if args.apply:
        apply_route(args.lfg, new_route)
        names = write_update(args.apply, args.why, args.base_rev)
        print("wrote the route and the update " + args.apply + " (" + ", ".join(names) + ")")
    return 0


if __name__ == "__main__":
    sys.exit(main())
