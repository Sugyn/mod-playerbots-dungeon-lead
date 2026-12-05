"""Tests for tools/route_insert.py (routes.tsv notes) and tools/check_route_sql.py (TSV note check)."""
import csv
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from tools.check_route_sql import tsv_note_mismatches  # noqa: E402
from tools.route_insert import tsv_block  # noqa: E402


def route_row(step, kind, boss, note, old_step):
    return {"wing": "-", "step": str(step), "kind": kind, "boss": boss, "note": note, "old_step": str(old_step)}


class TsvBlock(unittest.TestCase):
    def test_rows_with_the_same_name_keep_their_own_notes(self):
        old = ["6\t-\t1\toptional\tGoblin\tramp 1", "6\t-\t2\toptional\tGoblin\tramp 2", "6\t-\t3\tboss\tGilnid"]
        route = [route_row(1, "optional", "Goblin", "csv 1", 1), route_row(2, "optional", "Pirate", "new row", ""),
                 route_row(3, "optional", "Goblin", "csv 2", 2), route_row(4, "boss", "Gilnid", "", 3)]
        self.assertEqual(tsv_block("6", route, old),
                         ["6\t-\t1\toptional\tGoblin\tramp 1", "6\t-\t2\toptional\tPirate\tnew row",
                          "6\t-\t3\toptional\tGoblin\tramp 2", "6\t-\t4\tboss\tGilnid"])

    def test_a_row_the_tsv_lacked_takes_the_csv_note(self):
        old = ["6\t-\t1\tboss\tA"]
        route = [route_row(1, "boss", "A", "", 1), route_row(2, "optional", "B", "from csv", 2)]
        self.assertEqual(tsv_block("6", route, old), ["6\t-\t1\tboss\tA", "6\t-\t2\toptional\tB\tfrom csv"])


class TsvNoteCheck(unittest.TestCase):
    def check(self, tsv_lines):
        with tempfile.TemporaryDirectory() as d:
            c, t = os.path.join(d, "r.csv"), os.path.join(d, "r.tsv")
            with open(c, "w", newline="") as f:
                w = csv.writer(f)
                w.writerow(["lfg_id", "step", "kind", "boss", "note"])
                w.writerow(["6", "1", "optional", "Goblin", "ramp 1"])
                w.writerow(["6", "2", "optional", "Goblin", "ramp 2"])
            open(t, "w").write("# comment\n" + "\n".join(tsv_lines) + "\n")
            return tsv_note_mismatches(c, t)

    def test_equal_notes_pass(self):
        self.assertEqual(self.check(["6\t-\t1\toptional\tGoblin\tramp 1", "6\t-\t2\toptional\tGoblin\tramp 2"]), [])

    def test_a_collapsed_note_is_reported(self):
        bad = self.check(["6\t-\t1\toptional\tGoblin\tramp 2", "6\t-\t2\toptional\tGoblin\tramp 2"])
        self.assertEqual([b[:2] for b in bad], [("6", "1")])

    def test_a_line_without_a_csv_row_is_not_compared(self):
        self.assertEqual(self.check(["7\t-\t1\toptional\tGoblin\tanything"]), [])


if __name__ == "__main__":
    unittest.main()
