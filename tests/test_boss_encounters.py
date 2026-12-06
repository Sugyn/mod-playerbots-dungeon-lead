"""Tests for tools/gen_boss_encounters.py: DungeonEncounter.dbc joined with instance_encounters."""
import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from tools import gen_boss_encounters as g  # noqa: E402

FIELDS = 23
RECORD = FIELDS * 4


def write_dbc(path, encounters):
    """encounters: (id, map, difficulty, bit, name) tuples, in the 3.3.5a record layout."""
    strings = b"\0"
    records = b""
    for eid, map_id, diff, bit, name in encounters:
        offset = len(strings)
        strings += name.encode() + b"\0"
        fields = [0] * FIELDS
        fields[0], fields[1], fields[2], fields[4], fields[5] = eid, map_id, diff, bit, offset
        records += struct.pack("<" + "I" * FIELDS, *fields)
    path.write_bytes(b"WDBC" + struct.pack("<IIII", len(encounters), FIELDS, RECORD, len(strings)) + records + strings)


class GenBossEncountersTest(unittest.TestCase):
    ENCOUNTERS = [(1, 33, 0, 0, "First"), (2, 33, 0, 1, "Second"), (3, 34, 0, 0, "Other map"),
                  (4, 33, 1, 0, "Heroic"), (5, 33, 0, 2, "Spell credit")]

    def build(self, encounters_file, text):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            write_dbc(tmp / "e.dbc", self.ENCOUNTERS)
            (tmp / "ie").write_text(text)
            return g.build_rows(tmp / "e.dbc", tmp / "ie", {33})

    EXPECTED = [(33, 0, 0, 3914, "First"), (33, 0, 1, 3886, "Second"), (33, 1, 0, 777, "Heroic")]

    def test_a_table_export(self):
        text = "1\t0\t3914\n2\t0\t3886\n3\t0\t1696\n4\t0\t777\n5\t1\t12345\n"
        self.assertEqual(self.build(None, text), self.EXPECTED)

    def test_a_dump(self):
        text = ("INSERT INTO `instance_encounters` VALUES\n(1,0,3914,0,'First'),\n(2,0,3886,0,'Second \\'x\\''),\n"
                "(3,0,1696,0,'o'),\n(4,0,777,8,'Heroic'),\n(5,1,12345,0,'Spell');\n")
        self.assertEqual(self.build(None, text), self.EXPECTED)

    def test_only_the_route_maps(self):
        self.assertTrue(all(r[0] == 33 for r in self.build(None, "3\t0\t1696\n1\t0\t3914\n")))

    def test_the_shipped_file_has_every_focus_boss_bit(self):
        rows = [l.split("\t") for l in Path(g.ROOT, "data", "boss_encounters.tsv").read_text().splitlines()
                if l and not l.startswith("#")][1:]
        known = {(int(r[0]), int(r[1]), int(r[3])): int(r[2]) for r in rows}
        self.assertEqual(known[(36, 0, 646)], 3)    # Mr. Smite
        self.assertEqual(known[(36, 0, 643)], 1)    # Sneed, the credit of Sneed's Shredder
        self.assertEqual(known[(189, 0, 3977)], 6)  # Whitemane
        self.assertNotIn((189, 0, 3976), known)     # Mograine has no encounter
        self.assertEqual(len({k for k in known if k[0] in (33, 34, 36, 43, 47, 129, 189, 209, 389) and k[1] == 0}), 57)


if __name__ == "__main__":
    unittest.main()
