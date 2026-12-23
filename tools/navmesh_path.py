#!/usr/bin/env python3
"""Offline paths over the server's navigation mesh (mmtile files), pure Python.

  tools/navmesh_path.py <mmaps dir> <map id> <x1> <y1> <z1> <x2> <y2> <z2>
  tools/navmesh_path.py <mmaps dir> <map id> --route <route csv> <lfg id>

The first form prints the path between two points (length, clearance, the points); the second
one checks every leg of a dungeon route (consecutive rows with a position): path length,
the longest stretch with less than `--clearance` yards to the edge of the mesh (a rail, a ledge or
another thin strip: a player client cannot walk those), and the largest height step.

The mesh is read as polygons; a path is a shortest path over points on the shared edges of the
polygons (an A* over five points per edge), which is a little longer than the straight-pulled
path of the pathfinder and a little shorter than one through the edge midpoints. The navigation mesh
does not know the models of game objects.

`NavMesh` is also used by tools/route_near_mobs.py.
"""
import csv
import heapq
import math
import os
import struct
import sys

HEADER = 56  # the tile file's own header, then the Detour tile
SAMPLES = (0.1, 0.3, 0.5, 0.7, 0.9)


def parse_tile(data):
    """One tile: (polys, verts, details) with world (x, y, z) vertices.
    polys: list of (vertex indices, neighbour codes); details: per poly a list of triangles of 3 world points."""
    if struct.unpack_from("<I", data, 0)[0] != 0x4D4D4150:
        raise ValueError("not a navigation mesh tile")
    o = HEADER
    (_magic, _ver, _tx, _ty, _layer, _uid, npoly, nvert, nlink, ndm, ndv, ndt, nbv, noff, _offbase) = \
        struct.unpack_from("<15i", data, o)
    o += 100
    raw = struct.unpack_from("<%df" % (nvert * 3), data, o)
    o += nvert * 12
    verts = [(raw[i * 3 + 2], raw[i * 3], raw[i * 3 + 1]) for i in range(nvert)]
    polys = []
    for i in range(npoly):
        f = struct.unpack_from("<I6H6HHBB", data, o + i * 32)
        vc = f[14]
        polys.append((list(f[1:1 + vc]), list(f[7:7 + vc]), f[15] & 0x3F))
    o += npoly * 32 + nlink * 16
    dm = [struct.unpack_from("<IIBBBB", data, o + i * 12) for i in range(ndm)]
    o += ndm * 12
    draw = struct.unpack_from("<%df" % (ndv * 3), data, o)
    o += ndv * 12
    dverts = [(draw[i * 3 + 2], draw[i * 3], draw[i * 3 + 1]) for i in range(ndv)]
    tris = [struct.unpack_from("<4B", data, o + i * 4) for i in range(ndt)]
    details = []
    for i, (vb, tb, _vc, tc, _p0, _p1) in enumerate(dm):
        pv = [verts[k] for k in polys[i][0]]
        out = []
        for t in tris[tb:tb + tc]:
            out.append(tuple(pv[k] if k < len(pv) else dverts[vb + k - len(pv)] for k in t[:3]))
        details.append(out)
    return polys, verts, details


def _seg_overlap(a0, a1, b0, b1, axis):
    """The common part of two collinear segments (along `axis`), or None."""
    lo = max(min(a0[axis], a1[axis]), min(b0[axis], b1[axis]))
    hi = min(max(a0[axis], a1[axis]), max(b0[axis], b1[axis]))
    if hi - lo < 0.1:
        return None

    def at(p, q, v):
        if abs(q[axis] - p[axis]) < 1e-6:
            return (p[0] + q[0]) / 2, (p[1] + q[1]) / 2, (p[2] + q[2]) / 2
        f = (v - p[axis]) / (q[axis] - p[axis])
        return tuple(p[k] + f * (q[k] - p[k]) for k in range(3))

    return at(a0, a1, lo), at(a0, a1, hi), at(b0, b1, lo), at(b0, b1, hi)


class NavMesh:
    def __init__(self, polys):
        """`polys`: list of dicts with `v` (list of world points), `nei` (list of poly ids or -1 per edge) and
        optional `tris` (detail triangles). Used directly by the tests; `load` reads tile files."""
        self.polys = polys
        self.portal = {}
        for i, p in enumerate(polys):
            n = len(p["v"])
            for e, j in enumerate(p["nei"]):
                if j is not None and j >= 0:
                    self.portal[(i, j)] = (p["v"][e], p["v"][(e + 1) % n])
        self.nbr = {}
        for (a, b) in self.portal:
            self.nbr.setdefault(a, []).append(b)
        self._grid = {}
        for i, p in enumerate(polys):
            xs = [v[0] for v in p["v"]]
            ys = [v[1] for v in p["v"]]
            for gx in range(int(min(xs) // 16), int(max(xs) // 16) + 1):
                for gy in range(int(min(ys) // 16), int(max(ys) // 16) + 1):
                    self._grid.setdefault((gx, gy), []).append(i)
        self._edges = {}
        for i, p in enumerate(polys):
            n = len(p["v"])
            for e in range(n):
                if p["nei"][e] is None or p["nei"][e] == -1:
                    a, b = p["v"][e], p["v"][(e + 1) % n]
                    for gx in range(int(min(a[0], b[0]) // 16) - 1, int(max(a[0], b[0]) // 16) + 2):
                        for gy in range(int(min(a[1], b[1]) // 16) - 1, int(max(a[1], b[1]) // 16) + 2):
                            self._edges.setdefault((gx, gy), []).append((a, b))

    @classmethod
    def load(cls, directory, map_id):
        tiles = {}
        prefix = "%03d" % map_id
        for name in sorted(os.listdir(directory)):
            if name.startswith(prefix) and name.endswith(".mmtile") and len(name) == 14:
                with open(os.path.join(directory, name), "rb") as f:
                    tiles[name] = parse_tile(f.read())
        polys, base, ext = [], {}, []
        for name, (tp, tv, td) in tiles.items():
            base[name] = len(polys)
            for k, (idx, neis, _area) in enumerate(tp):
                v = [tv[j] for j in idx]
                nei = []
                for e, c in enumerate(neis):
                    if c == 0:
                        nei.append(-1)
                    elif c & 0x8000:
                        nei.append(-1)
                        ext.append((len(polys), e, v[e], v[(e + 1) % len(v)]))
                    else:
                        nei.append(base[name] + c - 1)
                # an off-mesh link is a polygon of two points without detail triangles
                polys.append({"v": v, "nei": nei, "tris": td[k] if k < len(td) else []})
        # tile borders: edges on one line, opposite sides, overlapping and at about the same height
        lines = {}
        for gid, e, a, b in ext:
            if abs(a[0] - b[0]) < 0.02:
                lines.setdefault(("x", round(a[0], 1)), []).append((gid, e, a, b, 1))
            elif abs(a[1] - b[1]) < 0.02:
                lines.setdefault(("y", round(a[1], 1)), []).append((gid, e, a, b, 0))
        extra = {}
        for lst in lines.values():
            for i in range(len(lst)):
                for j in range(i + 1, len(lst)):
                    g1, e1, a1, b1, ax = lst[i]
                    g2, e2, a2, b2, _ = lst[j]
                    ov = _seg_overlap(a1, b1, a2, b2, ax)
                    if not ov or abs((ov[0][2] + ov[1][2]) / 2 - (ov[2][2] + ov[3][2]) / 2) > 2.0:
                        continue
                    p, q = ov[0], ov[1]
                    extra[(g1, g2)] = (p, q)
                    extra[(g2, g1)] = (p, q)
                    polys[g1]["nei"][e1] = -2  # joined, not an edge of the mesh
                    polys[g2]["nei"][e2] = -2
        mesh = cls(polys)
        for (a, b), seg in extra.items():
            mesh.portal[(a, b)] = seg
            mesh.nbr.setdefault(a, []).append(b)
        return mesh

    # ---- points -----------------------------------------------------------------------------------------
    @staticmethod
    def _inside(p, x, y):
        v = p["v"]
        n = len(v)
        sign = 0
        for i in range(n):
            ax, ay = v[i][0], v[i][1]
            bx, by = v[(i + 1) % n][0], v[(i + 1) % n][1]
            c = (bx - ax) * (y - ay) - (by - ay) * (x - ax)
            if abs(c) < 1e-9:
                continue
            s = 1 if c > 0 else -1
            if sign and s != sign:
                return False
            sign = s
        return True

    @staticmethod
    def _height(p, x, y):
        """Height of the poly at x, y from its detail triangles, or None when no triangle holds the point."""
        best = None
        for t in p.get("tris") or ():
            (ax, ay, az), (bx, by, bz), (cx, cy, cz) = t
            d = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
            if abs(d) < 1e-12:
                continue
            u = ((by - cy) * (x - cx) + (cx - bx) * (y - cy)) / d
            v = ((cy - ay) * (x - cx) + (ax - cx) * (y - cy)) / d
            w = 1 - u - v
            if u >= -1e-4 and v >= -1e-4 and w >= -1e-4:
                best = u * az + v * bz + w * cz
                break
        if best is None:
            vs = p["v"]
            best = sum(v[2] for v in vs) / len(vs)
        return best

    def locate(self, x, y, z, max_dz=4.0):
        """(poly id, z of the poly at x, y) for a point: the polygon over it nearest in height, or None."""
        best = None
        for i in self._grid.get((int(x // 16), int(y // 16)), ()):
            p = self.polys[i]
            if self._inside(p, x, y):
                h = self._height(p, x, y)
                if best is None or abs(h - z) < abs(best[1] - z):
                    best = (i, h)
        if best and abs(best[1] - z) <= max_dz:
            return best
        return None

    def nearest(self, x, y, z, radius=6.0):
        """Like `locate`, else the polygon with a vertex nearest to the point within `radius` yards: (id, z, snap distance)."""
        hit = self.locate(x, y, z)
        if hit:
            return hit[0], hit[1], 0.0
        best = None
        for gx in range(int((x - radius) // 16), int((x + radius) // 16) + 1):
            for gy in range(int((y - radius) // 16), int((y + radius) // 16) + 1):
                for i in self._grid.get((gx, gy), ()):
                    for v in self.polys[i]["v"]:
                        d = math.sqrt((v[0] - x) ** 2 + (v[1] - y) ** 2 + (v[2] - z) ** 2)
                        if d <= radius and (best is None or d < best[2]):
                            best = (i, v[2], d)
        return best

    # ---- path -------------------------------------------------------------------------------------------
    def _node_point(self, key):
        a, b, k = key
        p, q = self.portal[(a, b)]
        w = math.dist(p, q)
        inset = min(0.5, w / 4) / w if w > 0 else 0
        t = inset + (1 - 2 * inset) * SAMPLES[k]
        return tuple(p[i] + t * (q[i] - p[i]) for i in range(3))

    def path(self, start, goal, start_poly=None, goal_poly=None):
        """Points of the shortest path (list of (x, y, z)) from `start` to `goal`, or None. Polys may be given."""
        if start_poly is None:
            hit = self.nearest(*start)
            if not hit:
                return None
            start_poly = hit[0]
        if goal_poly is None:
            hit = self.nearest(*goal)
            if not hit:
                return None
            goal_poly = hit[0]
        if start_poly == goal_poly:
            return [tuple(start), tuple(goal)]
        gx, gy, gz = goal
        h = lambda p: math.sqrt((p[0] - gx) ** 2 + (p[1] - gy) ** 2 + (p[2] - gz) ** 2)
        START, GOAL = "s", "g"
        dist = {START: 0.0}
        prev = {}
        heap = [(h(start), 0, START)]
        counter = 1
        closed = set()
        pos = lambda n: tuple(start) if n == START else (tuple(goal) if n == GOAL else self._node_point(n))
        poly_of = lambda n: start_poly if n == START else n[1]
        while heap:
            _f, _c, node = heapq.heappop(heap)
            if node in closed:
                continue
            closed.add(node)
            if node == GOAL:
                out = [pos(node)]
                while node in prev:
                    node = prev[node]
                    out.append(pos(node))
                return out[::-1]
            here = pos(node)
            cur = poly_of(node)
            came = node[0] if node not in (START, GOAL) else None
            succ = []
            if cur == goal_poly:
                succ.append(GOAL)
            for nb in self.nbr.get(cur, ()):
                if nb == came:
                    continue
                for k in range(len(SAMPLES)):
                    succ.append((cur, nb, k))
            for s in succ:
                q = pos(s)
                nd = dist[node] + math.dist(here, q)
                if nd < dist.get(s, 1e18):
                    dist[s] = nd
                    prev[s] = node
                    heapq.heappush(heap, (nd + (0 if s == GOAL else h(q)), counter, s))
                    counter += 1
        return None

    # ---- clearance --------------------------------------------------------------------------------------
    def clearance(self, point, max_dz=2.5):
        """Distance in the plane from `point` to the nearest edge of the mesh (an edge without a neighbour) at about its height."""
        x, y, z = point
        best = 99.0
        for a, b in self._edges.get((int(x // 16), int(y // 16)), ()):
            dx, dy = b[0] - a[0], b[1] - a[1]
            l2 = dx * dx + dy * dy
            t = 0 if l2 == 0 else max(0, min(1, ((x - a[0]) * dx + (y - a[1]) * dy) / l2))
            px, py, pz = a[0] + t * dx, a[1] + t * dy, a[2] + t * (b[2] - a[2])
            if abs(pz - z) > max_dz:
                continue
            d = math.hypot(x - px, y - py)
            if d < best:
                best = d
        return best


def resample(points, step=1.0):
    """The polyline `points` as points `step` yards apart (with the end point)."""
    out = [tuple(points[0])]
    carry = 0.0
    for a, b in zip(points, points[1:]):
        seg = math.dist(a, b)
        d = step - carry
        while d <= seg:
            f = d / seg
            out.append(tuple(a[i] + f * (b[i] - a[i]) for i in range(3)))
            d += step
        carry = seg - (d - step)
    if math.dist(out[-1], points[-1]) > 1e-6:
        out.append(tuple(points[-1]))
    return out


def path_length(points):
    return sum(math.dist(a, b) for a, b in zip(points, points[1:]))


def leg_report(mesh, a, b, min_clearance=1.0):
    """Facts of the path from a to b: dict(length, straight, snap, thin, max_step, points) or None when there is none.
    `thin`: the longest stretch (yards) of the path with less than `min_clearance` yards to an edge of the mesh."""
    sa, sb = mesh.nearest(*a), mesh.nearest(*b)
    if not sa or not sb:
        return None
    pts = mesh.path((a[0], a[1], sa[1]), (b[0], b[1], sb[1]), sa[0], sb[0])
    if not pts:
        return None
    fine = resample(pts, 1.0)
    thin = run = 0.0
    for p in fine:
        if mesh.clearance(p) < min_clearance:
            run += 1.0
            thin = max(thin, run)
        else:
            run = 0.0
    max_step = max((abs(q[2] - p[2]) for p, q in zip(fine, fine[1:])), default=0.0)
    return {"length": path_length(pts), "straight": math.dist(a, b), "snap": max(sa[2], sb[2]), "thin": thin,
            "max_step": max_step, "points": pts}


def route_legs(csv_path, lfg_id):
    """(map id, [(row step, kind, name, (x, y, z))...]) of the rows of a route that have a position, in step order."""
    rows = []
    map_id = None
    with open(csv_path) as f:
        for r in csv.DictReader(f):
            if r["lfg_id"] != str(lfg_id) or r["x"] in ("", "NULL"):
                continue
            map_id = int(r["map"])
            rows.append((int(r["step"]), r["kind"], r["boss"], (float(r["x"]), float(r["y"]), float(r["z"]))))
    rows.sort()
    return map_id, rows


def main(argv):
    clearance = 1.0
    if "--clearance" in argv:
        i = argv.index("--clearance")
        clearance = float(argv[i + 1])
        del argv[i:i + 2]
    if len(argv) < 4:
        print(__doc__)
        return 2
    mesh = NavMesh.load(argv[1], int(argv[2]))
    if argv[3] == "--route":
        map_id, rows = route_legs(argv[4], argv[5])
        bad = 0
        for (s1, k1, n1, p1), (s2, k2, n2, p2) in zip(rows, rows[1:]):
            r = leg_report(mesh, p1, p2, clearance)
            if not r:
                print("%3d -> %3d  NO PATH   %s -> %s" % (s1, s2, n1, n2))
                bad += 1
                continue
            flag = "  THIN %.0f yd" % r["thin"] if r["thin"] >= 3 else ""
            print("%3d -> %3d  %6.1f yd (straight %6.1f)  max step %.1f%s%s   %s -> %s" % (
                s1, s2, r["length"], r["straight"], r["max_step"],
                "  snap %.1f" % r["snap"] if r["snap"] > 0.5 else "", flag, n1, n2))
            bad += 1 if flag else 0
        return 1 if bad else 0
    x1, y1, z1, x2, y2, z2 = map(float, argv[3:9])
    r = leg_report(mesh, (x1, y1, z1), (x2, y2, z2), clearance)
    if not r:
        print("no path")
        return 1
    print("length %.1f yd, straight %.1f, longest thin stretch %.0f yd, max height step %.1f" % (
        r["length"], r["straight"], r["thin"], r["max_step"]))
    for p in resample(r["points"], 5.0):
        print("%.1f %.1f %.1f  clearance %.1f" % (p[0], p[1], p[2], mesh.clearance(p)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
