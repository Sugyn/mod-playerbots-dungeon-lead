"""Tests for tools/scan_file.py and tools/scan_check.py (the gate), on synthetic scans."""
import contextlib
import io
import json
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from tools import scan_check as C  # noqa: E402
from tools import scan_file as S  # noqa: E402

LFG, MAP = 9, 77


def route_row(step, kind, entry, x, y, z=10.0, note="", boss="row"):
    return {"lfg_id": str(LFG), "lfg_name": "Test", "map": str(MAP), "step": str(step), "kind": kind, "boss": boss,
            "entry": str(entry), "x": str(x), "y": str(y), "z": str(z), "note": note}


def rec(**kw):
    return kw


def block(entry=500, spawn=900, along=40.0, at=(50.0, 0.0, 10.0), name="Door", cover="none", state=1):
    return {"spawn_id": spawn, "entry": entry, "name": name, "type": 0, "state": state, "along": along, "hits": 2,
            "at": list(at), "go_at": list(at), "cover": cover}


def leg(a, b, blocks=(), length=100.0, no_path=False, end_gap=0.0, unnamed=0, aggro=()):
    return rec(record="leg", from_step=a, to_step=b, path_type=1, no_path=no_path, path_calls=1, points=10, length=length,
               end_gap=end_gap, unnamed_hits=unnamed, poly=[], blocks=list(blocks), aggro=list(aggro))


def scan_lines(rows, legs, end="complete", arrives=(), gos=(), extra=()):
    out = [rec(record="scan_start", schema=1, lfg_id=LFG, map_id=MAP, instance_id=1, difficulty=0, bot_level=18,
               aggro_rate=0.7, step_yd=25.0, rows=len(rows))]
    out += [rec(record="row", step=s, kind="x", entry=1, name="r", at=[0, 0, 0]) for s in rows]
    out += list(gos) + list(legs) + list(arrives) + list(extra)
    if end:
        out.append(rec(record="scan_end", end=end, note="", ms=1000, legs=len(legs)))
    return [json.dumps(o) for o in out]


def run(rows, lines, doors=None, routes_rows=None):
    scan = S.loads(lines)
    routes = {LFG: routes_rows or rows_of(rows)}
    return C.check(scan, routes, {MAP: doors or {}})


def rows_of(table):
    return table


BOSS = route_row(1, "boss", 100, 0, 0)
DOOR_ROW = route_row(2, "door", 500, 50, 1, note="by hand")
NEXT = route_row(3, "boss", 101, 100, 0)


def quiet(fn, *a):
    with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
        return fn(*a)


class Gate(unittest.TestCase):
    def kinds(self, fails):
        return sorted(f["kind"] for f in fails)

    def test_a_route_with_no_blocker_passes(self):
        fails, warns = run([BOSS, NEXT], scan_lines([1, 3], [leg(0, 1), leg(1, 3)]), routes_rows=[BOSS, NEXT])
        self.assertEqual(fails, [])

    def test_a_blocker_with_no_door_row_fails(self):
        fails, _ = run(None, scan_lines([1, 3], [leg(0, 1), leg(1, 3, [block()])]), routes_rows=[BOSS, NEXT])
        self.assertEqual(self.kinds(fails), ["blocked"])
        self.assertIn("guid 900", fails[0]["text"])

    def test_a_door_row_walked_before_the_leg_opens_it(self):
        rows = [BOSS, DOOR_ROW, NEXT]
        fails, _ = run(None, scan_lines([1, 2, 3], [leg(0, 1), leg(1, 2), leg(2, 3, [block()])]), routes_rows=rows)
        self.assertEqual(fails, [])

    def test_the_leg_that_ends_at_the_door_row_is_covered_near_its_end(self):
        rows = [BOSS, DOOR_ROW, NEXT]
        legs = [leg(0, 1), leg(1, 2, [block(along=95.0)]), leg(2, 3)]
        fails, _ = run(None, scan_lines([1, 2, 3], legs), routes_rows=rows)
        self.assertEqual(fails, [])

    def test_the_leg_that_ends_at_the_door_row_is_not_covered_far_from_its_end(self):
        rows = [BOSS, DOOR_ROW, NEXT]
        legs = [leg(0, 1), leg(1, 2, [block(along=40.0)]), leg(2, 3)]
        fails, _ = run(None, scan_lines([1, 2, 3], legs), routes_rows=rows)
        self.assertEqual(self.kinds(fails), ["blocked"])

    def test_a_door_row_of_another_door_does_not_open_it(self):
        rows = [BOSS, DOOR_ROW, NEXT]
        far = block(at=(90.0, 40.0, 10.0))
        fails, _ = run(None, scan_lines([1, 2, 3], [leg(0, 1), leg(1, 2), leg(2, 3, [far])]), routes_rows=rows)
        self.assertEqual(self.kinds(fails), ["blocked"])

    def test_a_door_row_of_another_entry_does_not_open_it(self):
        rows = [BOSS, DOOR_ROW, NEXT]
        fails, _ = run(None, scan_lines([1, 2, 3], [leg(0, 1), leg(1, 2), leg(2, 3, [block(entry=501)])]), routes_rows=rows)
        self.assertEqual(self.kinds(fails), ["blocked"])

    def test_a_door_row_after_the_leg_is_too_late(self):
        rows = [BOSS, DOOR_ROW, NEXT]
        fails, _ = run(None, scan_lines([1, 2, 3], [leg(0, 1, [block(along=10.0)]), leg(1, 2), leg(2, 3)]), routes_rows=rows)
        self.assertEqual(self.kinds(fails), ["blocked"])

    def test_the_object_of_a_use_row_is_no_blocker_beside_that_row(self):
        rows = [BOSS, route_row(2, "use", 500, 50, 1), NEXT]
        beside = [leg(0, 1), leg(1, 2, [block(along=95.0)]), leg(2, 3, [block(along=2.0)])]
        fails, _ = run(None, scan_lines([1, 2, 3], beside), routes_rows=rows)
        self.assertEqual(fails, [])
        far = [leg(0, 1, [block(along=10.0)]), leg(1, 2, [block(along=40.0)]), leg(2, 3, [block(along=60.0)])]
        fails, _ = run(None, scan_lines([1, 2, 3], far), routes_rows=rows)
        self.assertEqual(self.kinds(fails), ["blocked"] * 3)

    def door_data(self, why):
        return {900: {"guid": 900, "entry": 500, "name": "Door", "x": 50.0, "y": 0.0, "z": 10.0, "state": 1,
                      "opened_by": why}}

    def test_a_door_that_a_boss_death_opens_is_covered_after_the_boss_row(self):
        rows = [BOSS, NEXT]
        fails, _ = run(None, scan_lines([1, 3], [leg(0, 1), leg(1, 3, [block()])]), doors=self.door_data(["smart:0/100/2"]),
                       routes_rows=rows)
        self.assertEqual(fails, [])

    def test_a_boss_death_that_comes_after_the_leg_is_too_late(self):
        rows = [BOSS, NEXT]
        fails, _ = run(None, scan_lines([1, 3], [leg(0, 1, [block(along=10.0)]), leg(1, 3)]),
                       doors=self.door_data(["smart:0/100/2"]), routes_rows=rows)
        self.assertEqual(self.kinds(fails), ["blocked"])

    def test_the_unit_a_boss_row_names_with_encounter_counts(self):
        boss = route_row(1, "boss", 100, 0, 0, note="a pops out; encounter=643")
        fails, _ = run(None, scan_lines([1, 3], [leg(0, 1), leg(1, 3, [block()])]), doors=self.door_data(["smart:0/643/1"]),
                       routes_rows=[boss, NEXT])
        self.assertEqual(fails, [])

    def test_a_lever_or_an_instance_script_alone_does_not_open_it(self):
        rows = [BOSS, NEXT]
        for why in (["smart:1/101831/0"], ["script:instance_x"], []):
            fails, _ = run(None, scan_lines([1, 3], [leg(0, 1), leg(1, 3, [block()])]), doors=self.door_data(why),
                           routes_rows=rows)
            self.assertEqual(self.kinds(fails), ["blocked"], why)

    def test_an_incomplete_scan_fails(self):
        fails, _ = run(None, scan_lines([1, 3], [leg(0, 1)], end=None), routes_rows=[BOSS, NEXT])
        self.assertIn("scan_incomplete", self.kinds(fails))
        fails, _ = run(None, scan_lines([1, 3], [leg(0, 1)], end="hop_failed"), routes_rows=[BOSS, NEXT])
        self.assertIn("scan_incomplete", self.kinds(fails))

    def test_a_scan_of_another_route_fails(self):
        fails, _ = run(None, scan_lines([1, 2], [leg(0, 1), leg(1, 2)]), routes_rows=[BOSS, NEXT])
        self.assertIn("route_changed", self.kinds(fails))

    def test_a_missing_leg_fails(self):
        fails, _ = run(None, scan_lines([1, 3], [leg(0, 1)]), routes_rows=[BOSS, NEXT])
        self.assertIn("leg_missing", self.kinds(fails))

    def test_an_unnamed_blocker_fails(self):
        fails, _ = run(None, scan_lines([1, 3], [leg(0, 1), leg(1, 3, unnamed=1)]), routes_rows=[BOSS, NEXT])
        self.assertEqual(self.kinds(fails), ["unnamed_blocker"])

    def test_no_path_and_a_far_end_fail(self):
        fails, _ = run(None, scan_lines([1, 3], [leg(0, 1, no_path=True), leg(1, 3, end_gap=30.0)]), routes_rows=[BOSS, NEXT])
        self.assertEqual(sorted(self.kinds(fails)), ["end_gap", "no_path"])
        fails, _ = run(None, scan_lines([1, 3], [leg(0, 1), leg(1, 3, end_gap=10.0)]), routes_rows=[BOSS, NEXT])
        self.assertEqual(fails, [], "10 yd is the edge, not over it")

    def test_a_far_bot_and_an_open_door_are_warnings(self):
        door = {900: {"guid": 900, "entry": 500, "name": "Door", "x": 0.0, "y": 0.0, "z": 0.0, "state": 1, "opened_by": []}}
        go = rec(record="go", spawn_id=900, entry=500, present=True, type=0, state=0, name="Door")
        arrive = rec(record="arrive", step=1, bot_off=12.0, go_states=[])
        fails, warns = run(None, scan_lines([1, 3], [leg(0, 1), leg(1, 3)], arrives=[arrive], gos=[go]), doors=door,
                           routes_rows=[BOSS, NEXT])
        self.assertEqual(fails, [])
        self.assertEqual(sorted(w["kind"] for w in warns), ["bot_off", "door_state"])

    def test_an_accepted_blocker_passes_and_a_stale_entry_fails(self):
        C.ACCEPTED[(LFG, 900)] = "a prop the route walks around"
        try:
            fails, _ = run(None, scan_lines([1, 3], [leg(0, 1), leg(1, 3, [block()])]), routes_rows=[BOSS, NEXT])
            self.assertEqual(fails, [])
            fails, _ = run(None, scan_lines([1, 3], [leg(0, 1), leg(1, 3)]), routes_rows=[BOSS, NEXT])
            self.assertEqual(self.kinds(fails), ["stale_accept"])
        finally:
            del C.ACCEPTED[(LFG, 900)]

    def test_a_file_without_a_start_fails(self):
        fails, _ = C.check(S.loads(["not json", "{}"]), {}, {})
        self.assertEqual(self.kinds(fails), ["bad_file"])


class Files(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)

    def write(self, name, text):
        p = os.path.join(self.dir.name, name)
        with open(p, "w") as f:
            f.write(text)
        return p

    def routes(self, rows):
        head = "lfg_id,lfg_name,map,difficulty,expansion,wing,step,kind,boss,entry,x,y,z,source,note"
        lines = [head]
        for r in rows:
            lines.append(",".join([r["lfg_id"], "Test", r["map"], "0", "0", "-", r["step"], r["kind"], r["boss"], r["entry"],
                                   r["x"], r["y"], r["z"], "spawn", r["note"]]))
        return self.write("routes.csv", "\n".join(lines) + "\n")

    def doors(self):
        return self.write("doors.tsv", "# c\n%d\t900\t500\tDoor\t50\t0\t10\t1\t\n" % MAP)

    def test_main_exit_codes(self):
        routes = self.routes([BOSS, NEXT])
        doors = self.doors()
        good = self.write("good.jsonl", "\n".join(scan_lines([1, 3], [leg(0, 1), leg(1, 3)])))
        bad = self.write("bad.jsonl", "\n".join(scan_lines([1, 3], [leg(0, 1), leg(1, 3, [block()])])))
        part = self.write("part.jsonl", "\n".join(scan_lines([1, 3], [leg(0, 1)], end=None)))
        self.assertEqual(quiet(C.main, [good, "--routes", routes, "--doors", doors]), 0)
        self.assertEqual(quiet(C.main, [bad, "--routes", routes, "--doors", doors]), 1)
        self.assertEqual(quiet(C.main, [part, "--routes", routes, "--doors", doors]), 1)
        # with the end waived only the legs that were walked are judged
        self.assertEqual(quiet(C.main, [part, "--routes", routes, "--doors", doors, "--allow-incomplete"]), 0)
        self.assertEqual(quiet(C.main, [os.path.join(self.dir.name, "none.jsonl"), "--routes", routes, "--doors", doors]), 2)

    def test_unjudged_legs_fail_unless_allowed(self):
        routes = self.routes([BOSS, NEXT])
        doors = self.doors()
        nopath = self.write("np.jsonl", "\n".join(scan_lines([1, 3], [leg(0, 1), leg(1, 3, no_path=True, end_gap=40.0)])))
        self.assertEqual(quiet(C.main, [nopath, "--routes", routes, "--doors", doors]), 1)
        self.assertEqual(quiet(C.main, [nopath, "--routes", routes, "--doors", doors, "--allow-incomplete"]), 0)
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            C.main([nopath, "--routes", routes, "--doors", doors])
        self.assertIn("1 with no path", buf.getvalue())
        self.assertIn("1 ending more than 10 yd", buf.getvalue())

    def test_a_missing_key_is_exit_2_with_a_message(self):
        routes = self.routes([BOSS, NEXT])
        doors = self.doors()
        lines = scan_lines([1, 3], [leg(0, 1), leg(1, 3)])
        broken = [l.replace('"lfg_id"', '"lfg_x"') for l in lines]
        path = self.write("broken.jsonl", "\n".join(broken))
        err = io.StringIO()
        with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
            code = C.main([path, "--routes", routes, "--doors", doors])
        self.assertEqual(code, 2)
        self.assertIn("lacks something", err.getvalue())

    def test_the_real_route_tables_load(self):
        routes = S.load_routes()
        self.assertTrue(routes)
        self.assertTrue(S.load_doors())
        for lfg, rows in routes.items():
            steps = S.walked_steps(rows)
            self.assertEqual(steps, sorted(steps), lfg)



if __name__ == "__main__":
    unittest.main()
