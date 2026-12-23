"""Tests for tools/check_route_doors.py (segments against closed doors) and the instance script reading of
tools/gen_route_doors.py."""
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from tools import check_route_doors as C  # noqa: E402
from tools.gen_route_doors import InstanceScripts  # noqa: E402


def row(step, kind, x, y, z, entry="", boss="row"):
    return {"lfg_id": "1", "lfg_name": "Test", "map": "9", "step": str(step), "kind": kind, "boss": boss,
            "entry": str(entry), "x": str(x), "y": str(y), "z": str(z)}


def door(guid, x, y, z, state=1, why="", entry=500):
    return {"guid": guid, "entry": entry, "name": "Door", "x": x, "y": y, "z": z, "state": state, "opened_by": why}


class Segments(unittest.TestCase):
    ROUTE = [row(1, "boss", 0, 0, 10), row(2, "boss", 100, 0, 10)]

    def hits(self, doors, route=None):
        found = C.crossings(route or self.ROUTE, doors)
        return [(d["guid"], st) for _, _, d, _, st in found]

    def test_a_closed_door_on_the_segment_is_a_hit(self):
        self.assertEqual(self.hits([door(1, 50, 3, 10)]), [(1, "closed")])

    def test_a_door_beside_the_segment_is_not(self):
        self.assertEqual(self.hits([door(1, 50, 20, 10)]), [])

    def test_a_door_past_the_end_of_the_segment_is_not(self):
        self.assertEqual(self.hits([door(1, 130, 0, 10)]), [])

    def test_a_door_on_another_floor_is_not(self):
        self.assertEqual(self.hits([door(1, 50, 0, 30)]), [])

    def test_an_open_door_is_not_asked(self):
        self.assertEqual(self.hits([door(1, 50, 0, 10, state=0)]), [])

    def test_a_door_that_a_script_row_opens_is_not_listed(self):
        self.assertEqual(self.hits([door(1, 50, 0, 10, why="smart:0/7/1")]), [])
        self.assertEqual(self.hits([door(1, 50, 0, 10, why="dbscript:event_scripts/9")]), [])

    def test_a_door_left_to_code_is_unknown(self):
        self.assertEqual(self.hits([door(1, 50, 0, 10, why="script:instance_x")]), [(1, "unknown")])
        self.assertEqual(self.hits([door(1, 50, 0, 10, why="goai")]), [(1, "unknown")])

    def test_a_door_row_of_the_route_handles_the_door(self):
        route = [row(1, "boss", 0, 0, 10), row(2, "door", 48, 0, 10, entry=500), row(3, "boss", 100, 0, 10)]
        self.assertEqual(self.hits([door(1, 50, 0, 10)], route), [])
        route[1] = row(2, "door", 48, 0, 10, entry=501)
        self.assertEqual(self.hits([door(1, 50, 0, 10)], route), [(1, "closed"), (1, "closed")])

    def test_a_row_without_a_position_does_not_split_the_walk(self):
        route = [row(1, "boss", 0, 0, 10), row(2, "skip", "", "", ""), row(3, "boss", 100, 0, 10)]
        self.assertEqual(self.hits([door(1, 50, 0, 10)], route), [(1, "closed")])

    def test_the_height_of_the_segment_at_the_nearest_point_counts(self):
        route = [row(1, "boss", 0, 0, 0), row(2, "boss", 100, 0, 100)]
        self.assertEqual(self.hits([door(1, 50, 0, 50)], route), [(1, "closed")])
        self.assertEqual(self.hits([door(1, 50, 0, 0)], route), [])


class InstanceScriptReading(unittest.TestCase):
    def test_a_bare_case_label_that_only_saves_the_state_is_no_use(self):
        text = """enum { GO_A = 100, GO_B = 101, GO_C = 102 };
        switch (go->GetEntry()) {
            case GO_A:
            case GO_B:
                go->AllowSaveToDB(true);
                break;
            case GO_C:
                go->SetGoState(GO_STATE_ACTIVE);
                break;
        }"""
        self.assertFalse(InstanceScripts.active_use(text, 100))
        self.assertFalse(InstanceScripts.active_use(text, 101))
        self.assertTrue(InstanceScripts.active_use(text, 102))

    def test_a_door_table_entry_is_a_use(self):
        text = "enum { GO_A = 100 };\nDoorData const doors[] = { { GO_A, DATA_BOSS, DOOR_TYPE_ROOM } };"
        self.assertTrue(InstanceScripts.active_use(text, 100))

    def test_a_number_in_code_is_a_use_and_a_number_in_a_comment_is_not(self):
        self.assertTrue(InstanceScripts.active_use("go = FindGameObject(100);", 100))
        self.assertFalse(InstanceScripts.active_use("// door 100 stays shut\nint x = 1;", 100))


if __name__ == "__main__":
    unittest.main()
