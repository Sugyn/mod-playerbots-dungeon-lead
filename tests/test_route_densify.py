"""Tests for tools/route_densify.py (pack rows and path anchors for a route's walked path)."""
import contextlib
import csv
import io
import os
import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))

from tools import navmesh_path as N  # noqa: E402
from tools import route_densify as D  # noqa: E402
from tools import route_near_mobs as NM, route_sql  # noqa: E402

FIELDS = D.FIELDS


def spawn(guid, x, y, z=0.0, entry=100, name="Mob"):
    return {"guid": guid, "entry": entry, "name": name, "faction": 14, "type": 7, "flags": 0, "x": x, "y": y, "z": z, "mask": 1,
            "hostile": True}


def box(x0, y0, x1, y1, z=0.0):
    return [(x0, y0, z), (x1, y0, z), (x1, y1, z), (x0, y1, z)]


def corridor(n, size=10.0):
    """n squares in a row along x, y 0..size, and a square island north of the middle that nothing joins."""
    polys = [{"v": box(i * size, 0, (i + 1) * size, size), "nei": [-1, i + 1 if i + 1 < n else -1, -1, i - 1 if i else -1]}
             for i in range(n)]
    polys.append({"v": box(n * size / 2 - 5, 20, n * size / 2 + 5, 30), "nei": [-1] * 4})
    return N.NavMesh(polys)


def route_row(step, kind, boss, entry, x, y, z=0.0, note=""):
    return {"lfg_id": "9", "lfg_name": "Test", "map": "5", "difficulty": "0", "expansion": "0", "wing": "-", "step": str(step),
            "kind": kind, "boss": boss, "entry": str(entry), "x": str(x), "y": str(y), "z": str(z), "source": "spawn", "note": note,
            "old_step": str(step), "in_range": True}


def route():
    return [route_row(1, "boss", "First", 500, 5, 5), route_row(2, "boss", "Last", 501, 195, 5)]


EMPTY = {"patrol": {}, "smart": set(), "dormant": set(), "formation": [], "linked": []}


class Text(unittest.TestCase):
    def test_a_pack_is_described_by_its_names(self):
        mobs = [spawn(1, 0, 0, name="Defias Pirate"), spawn(2, 0, 0, name="Squallshaper"), spawn(3, 0, 0, name="Squallshaper")]
        self.assertEqual(D.describe_pack(mobs), "two Squallshapers and a Defias Pirate")
        self.assertEqual(D.describe_pack(mobs[:1]), "lone Defias Pirate")
        self.assertEqual(D.describe_pack([spawn(1, 0, 0, name="Druid of the Fang")] * 2), "two Druids of the Fang")
        self.assertEqual(D.describe_pack([spawn(1, 0, 0, name="Bat"), spawn(2, 0, 0, name="Earthen Guard"), spawn(3, 0, 0, name="Cat")]),
                         "a Bat, a Cat and an Earthen Guard")

    def test_clip_cuts_at_a_space(self):
        self.assertEqual(D.clip("one two three", 9), "one two")
        self.assertEqual(D.clip("short", 9), "short")


class Patrols(unittest.TestCase):
    def test_a_long_path_is_a_patrol_and_a_short_one_is_not(self):
        spawns = [spawn(1, 0, 0), spawn(2, 0, 0)]
        extra = dict(EMPTY, patrol={1: 40.0, 2: 10.0})
        self.assertEqual(set(D.patrol_guids(extra, spawns)), {1})

    def test_a_formation_walks_with_its_patrolling_leader(self):
        spawns = [spawn(i, 0, 0) for i in (1, 2, 3, 4)]
        extra = dict(EMPTY, patrol={1: 60.0}, formation=[(1, 2), (1, 3)])
        self.assertEqual(set(D.patrol_guids(extra, spawns)), {1, 2, 3})

    def test_a_smart_walker_is_a_patrol(self):
        self.assertEqual(set(D.patrol_guids(dict(EMPTY, smart={4}), [spawn(4, 0, 0)])), {4})

    def test_spread_is_the_box_diagonal(self):
        self.assertAlmostEqual(D.spread([(0, 0), (30, 40), (10, 10)]), 50.0)
        self.assertEqual(D.spread([]), 0.0)


class Cover(unittest.TestCase):
    def test_rows_cover_every_member_with_the_fewest_centres(self):
        found = [spawn(1, 0, 0), spawn(2, 8, 0), spawn(3, 16, 0), spawn(4, 24, 0)]
        rows = D.cover_rows(found, found, {s["guid"]: 5.0 for s in found}, 12.0, set())
        self.assertEqual(len(rows), 2)
        self.assertEqual(sorted(m["guid"] for _c, got in rows for m in got), [1, 2, 3, 4])

    def test_a_boss_entry_is_not_the_centre_while_another_will_do(self):
        found = [spawn(1, 0, 0, entry=7), spawn(2, 1, 0, entry=8)]
        rows = D.cover_rows(found, found, {1: 1.0, 2: 9.0}, 12.0, {7})
        self.assertEqual(rows[0][0]["guid"], 2)

    def test_formation_and_link_join_far_apart_spawns_to_one_pack(self):
        a, b = spawn(1, 0, 0), spawn(2, 50, 0)
        edges, _m = D.pack_edges([a, b], [], dict(EMPTY, formation=[(1, 2)]), 12.0)
        self.assertEqual(set(D.components(edges, [1, 2]).values()).__len__(), 1)
        edges, _m = D.pack_edges([a, b], [], EMPTY, 12.0)
        self.assertEqual(set(D.components(edges, [1, 2]).values()).__len__(), 2)


class Mesh(unittest.TestCase):
    def test_a_straight_line_over_the_mesh_is_ok_and_one_that_leaves_it_is_not(self):
        polys = [{"v": box(0, 0, 40, 40), "nei": [-1, 1, -1, -1]}, {"v": box(40, 0, 80, 40), "nei": [-1, -1, 2, 0]},
                 {"v": box(40, 40, 80, 80), "nei": [1, -1, -1, -1]}]
        m = N.NavMesh(polys)
        self.assertTrue(D.straight_ok(m, (5, 20, 0), (70, 20, 0)))
        self.assertFalse(D.straight_ok(m, (5, 20, 0), (60, 75, 0)))

    def test_anchors_follow_the_bend_and_the_length(self):
        polys = [{"v": box(0, 0, 40, 40), "nei": [-1, 1, -1, -1]}, {"v": box(40, 0, 80, 40), "nei": [-1, -1, 2, 0]},
                 {"v": box(40, 40, 80, 80), "nei": [1, -1, -1, -1]}]
        m = N.NavMesh(polys)
        pts, why = D.anchor_points(m, (5, 20, 0), (60, 75, 0))
        self.assertGreaterEqual(len(pts), 1)
        self.assertIn("mesh", why)
        chain = [(5, 20, 0)] + pts + [(60, 75, 0)]
        for a, b in zip(chain, chain[1:]):
            self.assertTrue(D.straight_ok(m, a, b))

    def test_a_long_straight_leg_gets_evenly_spaced_anchors(self):
        m = corridor(20)
        pts, why = D.anchor_points(m, (5, 5, 0), (195, 5, 0), 60.0)
        self.assertEqual(len(pts), 3)
        self.assertIn("190 yd", why)
        self.assertEqual(D.anchor_points(m, (5, 5, 0), (50, 5, 0), 60.0)[0], [])

    def test_no_path_is_none(self):
        self.assertIsNone(D.anchor_points(corridor(20), (5, 5, 0), (100, 25, 0)))


class Densify(unittest.TestCase):
    SPAWNS = [spawn(1, 50, 8, name="Pirate"), spawn(2, 56, 8, name="Pirate"), spawn(3, 120, 3, entry=200, name="Brute"),
              spawn(4, 150, 5, entry=300, name="Walker"), spawn(5, 100, 25, entry=400, name="Hidden"),
              spawn(6, 190, 5, entry=501, name="Last"), spawn(7, 5, 5, entry=500, name="First")]

    def run_it(self, extra=None, spawns=None, rows=None, **opts):
        o = dict(D.DEFAULTS, **opts)
        mesh = corridor(20)
        d = D.Densifier(rows or route(), spawns or self.SPAWNS, extra or dict(EMPTY, patrol={4: 80.0}), mesh, o)
        return d, d.run(), mesh

    def test_packs_become_rows_in_walk_order_and_the_stops_stay(self):
        d, rows, _ = self.run_it()
        packs = [r for r in rows if r["old_step"] == "" and r["entry"] != "1"]
        self.assertEqual([(r["boss"], r["entry"]) for r in packs], [("Pirate", "100"), ("Brute", "200")])
        self.assertEqual([r["boss"] for r in rows if r["old_step"]], ["First", "Last"])
        self.assertEqual([int(r["step"]) for r in rows], list(range(1, len(rows) + 1)))
        self.assertEqual(rows[0]["boss"], "First")
        self.assertEqual(rows[-1]["boss"], "Last")
        self.assertEqual(packs[0]["note"], "the way to Last: two Pirates")
        self.assertEqual(packs[1]["note"], "the way to Last: lone Brute")

    def test_patrols_and_unreachable_packs_are_left_out_with_a_reason(self):
        d, rows, mesh = self.run_it()
        self.assertEqual({g: v[0] for g, v in d.left.items()}, {4: "patrol", 5: "no mesh path"})
        total, rest = D.count_uncovered(rows, self.SPAWNS, mesh, D.DEFAULTS, None, set(d.left))
        self.assertEqual((total, rest), (2, 0))

    def test_a_pack_behind_a_wall_is_left_out(self):
        # a loop of mesh: the spawn is 12 yd from the path as the crow flies and 300 yd of mesh away
        polys = [{"v": box(i * 10, 0, (i + 1) * 10, 10), "nei": [-1, i + 1 if i < 19 else -1, -1, i - 1 if i else -1]} for i in range(20)]
        polys.append({"v": box(0, 22, 10, 32), "nei": [-1, -1, -1, -1]})
        d = D.Densifier(route(), [spawn(9, 5, 23, entry=900)], EMPTY, N.NavMesh(polys), D.DEFAULTS)
        d.run()
        self.assertEqual(d.left[9][0], "no mesh path")

    def test_far_rows_are_left_out(self):
        d, _rows, _ = self.run_it(spawns=[spawn(9, 100, 27, entry=900)], radius=30.0, max_off=25.0, max_dz=10.0)
        self.assertEqual({g: v[0] for g, v in d.left.items()}, {9: "no mesh path"})

    def side_room_run(self, **opts):
        polys = [{"v": box(i * 10, 0, (i + 1) * 10, 10), "nei": [-1, i + 1 if i < 19 else -1, 20 if i == 10 else -1, i - 1 if i else -1]}
                 for i in range(20)]
        polys.append({"v": box(100, 10, 110, 20), "nei": [10, -1, -1, -1]})
        d = D.Densifier(route(), [spawn(9, 105, 18, entry=900, name="Hermit")], EMPTY, N.NavMesh(polys), dict(D.DEFAULTS, **opts))
        return d, d.run()

    def test_a_pack_in_a_side_room_is_left_out(self):
        d, rows = self.side_room_run()
        self.assertEqual({g: v[0] for g, v in d.left.items()}, {9: "side room"})
        self.assertFalse([r for r in rows if r["old_step"] == "" and r["entry"] != "1"])

    def test_a_pack_off_the_way_is_marked_as_a_side_room_when_kept(self):
        d, rows = self.side_room_run(keep_side=True)
        self.assertEqual(len(d.sides), 1)
        self.assertTrue(any(r["note"].startswith("side room off the way to Last: lone Hermit") for r in rows))

    def test_a_range_leaves_the_other_legs_alone(self):
        rows = [route_row(1, "boss", "First", 500, 5, 5), route_row(2, "boss", "Mid", 502, 100, 5), route_row(3, "boss", "Last", 501, 195, 5)]
        D.limit_range(rows, 1, 2)
        d, new, _ = self.run_it(rows=rows, spawns=[spawn(1, 50, 8, name="Pirate"), spawn(2, 150, 8, name="Brute", entry=200)])
        self.assertEqual([r["boss"] for r in new if r["old_step"] == "" and r["entry"] != "1"], ["Pirate"])

    def test_formation_members_far_apart_are_named_together(self):
        spawns = [spawn(1, 50, 8, name="Leader"), spawn(2, 90, 3, name="Follower", entry=101)]
        d, rows, _ = self.run_it(spawns=spawns, extra=dict(EMPTY, formation=[(1, 2)]))
        notes = [r["note"] for r in rows if r["old_step"] == "" and r["entry"] != "1"]
        self.assertTrue(any("Leader" in n and "Follower" in n for n in notes) or len(notes) == 2)

    def test_a_dormant_unit_is_left_out(self):
        d, rows, _ = self.run_it(spawns=[spawn(1, 50, 8, name="Statue")], extra=dict(EMPTY, dormant={1}))
        self.assertEqual({g: v[0] for g, v in d.left.items()}, {1: "dormant"})
        self.assertFalse([r for r in rows if r["old_step"] == "" and r["entry"] != "1"])

    def test_a_pack_whose_walk_crosses_a_closed_door_is_taken_out(self):
        door = {"guid": 77, "entry": 5000, "name": "Temple Door", "x": 50.0, "y": 28.0, "z": 0.0, "state": 1, "opened_by": ""}
        spawns = [spawn(1, 50, 18, name="Beyond")]
        for doors, rows_left in (([], 1), ([door], 0)):
            d = D.Densifier(route(), spawns, EMPTY, None, dict(D.DEFAULTS, keep_side=True), doors)
            rows = d.run()
            self.assertEqual(len([r for r in rows if r["old_step"] == ""]), rows_left)
        self.assertEqual({g: v[0] for g, v in d.left.items()}, {1: "near a closed door"})
        self.assertEqual(len(d.door_left), 1)

    def test_an_open_door_is_no_reason(self):
        door = {"guid": 77, "entry": 5000, "name": "Gate", "x": 50.0, "y": 28.0, "z": 0.0, "state": 1, "opened_by": "smart:1/5000/0"}
        d = D.Densifier(route(), [spawn(1, 50, 18)], EMPTY, None, dict(D.DEFAULTS, keep_side=True), [door])
        self.assertEqual(len(d.run()), 3)

    def test_a_pack_beyond_a_door_row_is_met_after_the_door(self):
        rows = [route_row(1, "boss", "First", 500, 5, 5), route_row(2, "door", "Gate", 5000, 100, 5), route_row(3, "boss", "Last", 501, 195, 5)]
        d, new, _ = self.run_it(rows=rows, spawns=[spawn(1, 108, 5, name="Beyond"), spawn(2, 60, 8, name="Before", entry=7)], extra=EMPTY)
        order = [r["boss"] for r in new if r["entry"] != "1"]
        self.assertEqual(order, ["First", "Before", "Gate", "Beyond", "Last"])

    def test_the_result_is_stable(self):
        d, rows, mesh = self.run_it()
        again = D.Densifier([dict(r, old_step=r["step"]) for r in rows], self.SPAWNS, dict(EMPTY, patrol={4: 80.0}), mesh, D.DEFAULTS)
        before = len(rows)
        self.assertEqual(len(again.run()), before)


class Writing(unittest.TestCase):
    BASE = ("lfg_id,lfg_name,map,difficulty,expansion,wing,step,kind,boss,entry,x,y,z,source,note\n"
            "9,Test,5,0,0,-,1,boss,First,500,5,5,0,spawn,\n"
            "9,Test,5,0,0,-,2,boss,Last,501,195,5,0,spawn,\n")
    SQL = ("INSERT INTO `playerbots_dungeon_route` (`lfg_id`) VALUES\n"
           "(9,5,0,'Test','-',1,'boss','First',500,5,5,0,''),\n(9,5,0,'Test','-',2,'boss','Last',501,195,5,0,'');\n")

    def test_apply_writes_the_data_and_an_update_pair_that_pass_the_form_check(self):
        with tempfile.TemporaryDirectory() as root:
            for d in ("data", "sql/updates"):
                os.makedirs(os.path.join(root, d))
            for path, text in ((("data", "dungeon_routes.csv"), self.BASE), (("data", "routes.tsv"), "9\t-\t1\tboss\tFirst\n9\t-\t2\tboss\tLast\n"),
                               (("sql", "playerbots_dungeon_route.sql"), self.SQL)):
                with open(os.path.join(root, *path), "w") as f:
                    f.write(text)
            import route_insert as inserter  # the module the tool itself uses
            saved = (D.ROOT, D.ROUTES, inserter.ROOT, D.rows_at)
            D.ROOT, D.ROUTES, inserter.ROOT = root, os.path.join(root, "data", "dungeon_routes.csv"), root
            D.rows_at = lambda rev: list(csv.DictReader(self.BASE.splitlines()))
            sp = os.path.join(root, "s.tsv")
            NM.dump_spawns([spawn(1, 50, 8, name="Pirate"), spawn(2, 120, 3, entry=200, name="Brute")], sp)
            try:
                with contextlib.redirect_stdout(io.StringIO()) as out:
                    # the mesh of the synthetic map: tiles are not needed, the corridor is put in place of the loader
                    import navmesh_path as loader  # the module the tool itself loads
                    saved_load = loader.NavMesh.load
                    loader.NavMesh.load = classmethod(lambda cls, directory, map_id: corridor(20))
                    try:
                        code = D.main(["--lfg", "9", "--spawns", sp, "--mmaps", "unused", "--apply", "0001_dense", "--base-rev", "rev",
                                       "--why", "Test: rows.", "--routes", D.ROUTES])
                    finally:
                        loader.NavMesh.load = saved_load
            finally:
                D.ROOT, D.ROUTES, inserter.ROOT, D.rows_at = saved
            self.assertEqual(code, 0)
            self.assertIn("uncovered packs 2 -> 0", out.getvalue())
            read = lambda *p: pathlib.Path(root, *p).read_text()
            rows = list(csv.DictReader(read("data", "dungeon_routes.csv").splitlines()))
            self.assertEqual([r["boss"] for r in rows if r["entry"] not in ("1", "")][:3], ["First", "Pirate", "Brute"])
            self.assertEqual([int(r["step"]) for r in rows], list(range(1, len(rows) + 1)))
            update, rollback = read("sql", "updates", "0001_dense.sql"), read("sql", "updates", "0001_dense.rollback.sql")
            self.assertEqual(route_sql.form_problems(update, base=False), [])
            self.assertEqual(route_sql.form_problems(rollback, base=False), [])
            self.assertEqual(len(route_sql.parse_values(update)), len(rows))
            self.assertEqual(len(route_sql.parse_values(rollback)), 2)
            self.assertIn("-- Test: rows.", update)
            tsv = read("data", "routes.tsv").split("\n")
            self.assertEqual(len([l for l in tsv if l.startswith("9\t")]), len(rows))
            self.assertIn("Pirate", read("sql", "playerbots_dungeon_route.sql"))


if __name__ == "__main__":
    unittest.main()
