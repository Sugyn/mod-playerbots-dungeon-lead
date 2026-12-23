"""Tests for tools/route_near_mobs.py (creatures beside the walk that no row names) and tools/navmesh_path.py
(paths over the navigation mesh)."""
import contextlib
import io
import math
import os
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))

from tools import navmesh_path as N  # noqa: E402
from tools import route_near_mobs as R  # noqa: E402


def spawn(guid, x, y, z=0.0, entry=100, hostile=True, type_=7, flags=0, mask=1, name="Mob"):
    return {"guid": guid, "entry": entry, "name": name, "faction": 14, "type": type_, "flags": flags, "x": x, "y": y,
            "z": z, "mask": mask, "hostile": hostile}


def row(step, x, y, z=0.0, entry=0, kind="optional", boss="row"):
    return {"step": step, "kind": kind, "boss": boss, "entry": entry, "x": x, "y": y, "z": z}


class Hostility(unittest.TestCase):
    PLAYERS = [(1, 3), (2, 5)]

    def test_enemy_group_with_the_players_group_is_hostile(self):
        self.assertTrue(R.hostile_to_players(12, [], [], self.PLAYERS))

    def test_neutral_creature_is_not(self):
        self.assertFalse(R.hostile_to_players(0, [], [], self.PLAYERS))

    def test_listed_friend_beats_the_group(self):
        self.assertFalse(R.hostile_to_players(12, [], [1, 2], self.PLAYERS))

    def test_listed_enemy_is_hostile_without_the_group(self):
        self.assertTrue(R.hostile_to_players(0, [2], [], self.PLAYERS))


class Candidates(unittest.TestCase):
    def test_filters(self):
        spawns = [spawn(1, 0, 0), spawn(2, 0, 0, hostile=False), spawn(3, 0, 0, type_=R.CRITTER),
                  spawn(4, 0, 0, type_=R.TOTEM), spawn(5, 0, 0, flags=2), spawn(6, 0, 0, flags=0x100),
                  spawn(7, 0, 0, mask=2), spawn(8, 0, 0, flags=0x8)]
        self.assertEqual([s["guid"] for s in R.candidates(spawns)], [1, 8])
        self.assertEqual([s["guid"] for s in R.candidates(spawns, 2)], [7])


class Coverage(unittest.TestCase):
    ROWS = [row(1, 0, 0, entry=1), row(2, 50, 0, entry=500)]

    def test_a_pack_row_covers_what_stands_within_the_radius(self):
        self.assertTrue(R.covered(spawn(1, 55, 5), self.ROWS))
        self.assertFalse(R.covered(spawn(1, 70, 0), self.ROWS))

    def test_a_path_anchor_covers_nothing(self):
        self.assertFalse(R.covered(spawn(1, 1, 1), self.ROWS))

    def test_a_door_row_covers_nothing(self):
        self.assertFalse(R.covered(spawn(1, 50, 1), [row(1, 50, 0, entry=500, kind="door")]))

    def test_another_floor_is_not_covered(self):
        self.assertFalse(R.covered(spawn(1, 50, 0, z=30), [row(1, 50, 0, 0, entry=500)]))


class Distances(unittest.TestCase):
    def test_near_path_takes_the_nearest_part_and_the_floor_into_account(self):
        pts = [(0, 0, 0), (100, 0, 0)]
        self.assertAlmostEqual(R.near_path(spawn(1, 50, 15), pts), 15)
        self.assertIsNone(R.near_path(spawn(1, 50, 25), pts))
        self.assertIsNone(R.near_path(spawn(1, 50, 5, z=30), pts))

    def test_packs_are_chained_and_listed_nearest_first(self):
        found = [(9, spawn(1, 0, 0)), (3, spawn(2, 10, 0)), (5, spawn(3, 100, 0)), (7, spawn(4, 20, 0))]
        packs = R.group_packs(found)
        self.assertEqual([[s["guid"] for d, s in p] for p in packs], [[2, 4, 1], [3]])


class Legs(unittest.TestCase):
    ROWS = [row(1, 0, 0), row(2, 100, 0, entry=500, boss="Boss"), row(3, 200, 0)]

    def test_uncovered_packs_are_reported_per_leg_once(self):
        spawns = [spawn(1, 30, 10), spawn(2, 105, 5), spawn(3, 150, 40), spawn(4, 160, 12), spawn(5, 100, 0, hostile=False)]
        out = R.check_route(self.ROWS, spawns)
        self.assertEqual([(a["step"], b["step"], [[s["guid"] for d, s in p] for p in packs]) for a, b, how, packs in out],
                         [(1, 2, [[1]]), (2, 3, [[4]])])

    def test_a_spawn_near_two_legs_is_listed_with_the_first(self):
        rows = [row(1, 0, 0), row(2, 50, 0), row(3, 50, 50)]
        out = R.check_route(rows, [spawn(1, 48, 4)])
        self.assertEqual([(a["step"], b["step"]) for a, b, how, packs in out], [(1, 2)])

    def test_the_walked_path_replaces_the_segment(self):
        orig = R.leg_points
        R.leg_points = lambda mesh, a, b: ([(a["x"], a["y"], a["z"]), (a["x"], a["y"] + 60, a["z"]), (b["x"], b["y"], b["z"])],
                                           "path 160 yd")
        try:
            out = R.check_route([row(1, 0, 0), row(2, 100, 0)], [spawn(1, 2, 55)], mesh=object())
        finally:
            R.leg_points = orig
        self.assertEqual(len(out), 1)
        self.assertTrue(out[0][2].startswith("path"))
        self.assertEqual(R.check_route([row(1, 0, 0), row(2, 100, 0)], [spawn(1, 2, 55)]), [])


class Files(unittest.TestCase):
    def test_spawn_file_round_trip(self):
        spawns = [spawn(1, 1.5, 2.5, 3.5, entry=7, name="A Mob")]
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "s.tsv")
            R.dump_spawns(spawns, path)
            self.assertEqual(R.load_spawns_file(path), spawns)

    def test_main_reports_and_strict_fails(self):
        with tempfile.TemporaryDirectory() as d:
            routes = os.path.join(d, "r.csv")
            with open(routes, "w") as f:
                f.write("lfg_id,lfg_name,map,difficulty,expansion,wing,step,kind,boss,entry,x,y,z,source,note\n"
                        "9,Test,7,0,0,-,1,optional,a,1,0,0,0,spawn,\n"
                        "9,Test,7,0,0,-,2,boss,b,500,100,0,0,spawn,\n")
            sp = os.path.join(d, "s.tsv")
            R.dump_spawns([spawn(1, 50, 10, name="Beside")], sp)
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                code = R.main(["--lfg", "9", "--routes", routes, "--spawns", sp, "--strict"])
                ok = R.main(["--lfg", "9", "--routes", routes, "--spawns", sp])
            self.assertEqual((code, ok), (1, 0))
            self.assertIn("Beside (100) 10 yd at 50/10/0", out.getvalue())
            self.assertIn("1 uncovered pack(s) of 1 hostile spawn(s)", out.getvalue())


def box(x0, y0, x1, y1, z=0.0):
    return [(x0, y0, z), (x1, y0, z), (x1, y1, z), (x0, y1, z)]


class Mesh(unittest.TestCase):
    def corridor(self):
        # three 10 x 10 squares in a row; the neighbour of an edge is named by its index (edge i runs vertex i -> i+1)
        polys = [{"v": box(0, 0, 10, 10), "nei": [-1, 1, -1, -1]},
                 {"v": box(10, 0, 20, 10), "nei": [-1, 2, -1, 0]},
                 {"v": box(20, 0, 30, 10), "nei": [-1, -1, -1, 1]}]
        return N.NavMesh(polys)

    def test_locate_and_path_in_a_corridor(self):
        m = self.corridor()
        self.assertEqual(m.locate(15, 5, 0)[0], 1)
        self.assertIsNone(m.locate(15, 25, 0))
        pts = m.path((2, 5, 0), (28, 5, 0))
        self.assertAlmostEqual(N.path_length(pts), 26, delta=0.5)

    def test_clearance_is_the_distance_to_the_edge_of_the_mesh(self):
        m = self.corridor()
        self.assertAlmostEqual(m.clearance((15, 5, 0)), 5.0)
        self.assertAlmostEqual(m.clearance((15, 1, 0)), 1.0)
        self.assertGreater(m.clearance((15, 5, 20)), 50)  # another floor

    def test_a_bend_is_followed_not_cut(self):
        polys = [{"v": box(0, 0, 10, 10), "nei": [-1, 1, -1, -1]},
                 {"v": box(10, 0, 20, 10), "nei": [-1, -1, 2, 0]},
                 {"v": box(10, 10, 20, 20), "nei": [1, -1, -1, -1]}]
        m = N.NavMesh(polys)
        pts = m.path((2, 5, 0), (15, 18, 0))
        self.assertAlmostEqual(N.path_length(pts), math.dist((2, 5), (15, 18)), delta=3)

    def test_no_path_between_islands(self):
        m = N.NavMesh([{"v": box(0, 0, 10, 10), "nei": [-1] * 4}, {"v": box(50, 0, 60, 10), "nei": [-1] * 4}])
        self.assertIsNone(m.path((5, 5, 0), (55, 5, 0)))

    def test_leg_report_flags_a_thin_strip(self):
        polys = [{"v": box(0, 0, 10, 10), "nei": [-1, 1, -1, -1]}, {"v": box(10, 4.7, 40, 5.3), "nei": [-1, 2, -1, 0]},
                 {"v": box(40, 0, 50, 10), "nei": [-1, -1, -1, 1]}]
        r = N.leg_report(N.NavMesh(polys), (2, 5, 0), (48, 5, 0))
        self.assertGreaterEqual(r["thin"], 25)
        wide = N.leg_report(self.corridor(), (2, 5, 0), (28, 5, 0))
        self.assertEqual(wide["thin"], 0)

    def test_resample_keeps_the_end_and_the_length(self):
        pts = N.resample([(0, 0, 0), (10, 0, 0), (20, 0, 0)], 3.0)
        self.assertEqual(pts[-1], (20, 0, 0))
        self.assertAlmostEqual(N.path_length(pts), 20, delta=0.01)
        self.assertEqual(len(pts), 8)


def tile_bytes(polys_world):
    """A minimal tile of unit-height squares with neighbour codes, in the file's layout (Detour coordinates are
    wow y, z, x)."""
    verts = []
    polys = []
    for quad, nei in polys_world:
        idx = []
        for (x, y, z) in quad:
            verts.append((y, z, x))
            idx.append(len(verts) - 1)
        polys.append((idx, nei))
    head = struct.pack("<IIIIB3x", 0x4D4D4150, 1, 1, 0, 0) + b"\0" * (56 - 20)
    ndm, ndt = len(polys), 2 * len(polys)
    ints = struct.pack("<15i", 0, 7, 27, 28, 0, 0, len(polys), len(verts), 0, ndm, 0, ndt, 0, 0, 0)
    floats = struct.pack("<10f", 2, 0.5, 1.5, 0, 0, 0, 1, 1, 1, 1)
    body = b"".join(struct.pack("<3f", *v) for v in verts)
    for idx, nei in polys:
        body += struct.pack("<I6H6HHBB", 0, *(idx + [0] * 2), *(nei + [0] * 2), 1, 4, 1)
    for i in range(len(polys)):
        body += struct.pack("<IIBBBB", 0, 2 * i, 0, 2, 0, 0)
    for i in range(len(polys)):
        body += bytes([0, 1, 2, 0, 0, 2, 3, 0])
    return head + ints + floats + body


class Tiles(unittest.TestCase):
    def test_parse_and_load(self):
        data = tile_bytes([(box(2400, 2200, 2410, 2210, 5.0), [0, 2, 0, 0]), (box(2410, 2200, 2420, 2210, 5.0), [0, 0, 0, 1])])
        polys, verts, details = N.parse_tile(data)
        self.assertEqual(len(polys), 2)
        self.assertEqual(verts[0], (2400.0, 2200.0, 5.0))
        self.assertEqual(len(details[0]), 2)
        with tempfile.TemporaryDirectory() as d:
            with open(os.path.join(d, "0472728.mmtile"), "wb") as f:
                f.write(data)
            m = N.NavMesh.load(d, 47)
            self.assertEqual(len(m.polys), 2)
            self.assertEqual(m.locate(2415, 2205, 5.0)[0], 1)
            pts = m.path((2402, 2205, 5.0), (2418, 2205, 5.0))
            self.assertAlmostEqual(N.path_length(pts), 16, delta=0.5)

    def test_a_file_that_is_no_tile_is_refused(self):
        with self.assertRaises(ValueError):
            N.parse_tile(b"\0" * 200)


if __name__ == "__main__":
    unittest.main()
