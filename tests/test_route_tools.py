"""Tests for tools/route_insert.py (routes.tsv notes) and tools/check_route_sql.py (TSV note check)."""
import csv
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from tools import route_sql  # noqa: E402
from tools.check_route_sql import form_problems, sql_files, tsv_note_mismatches  # noqa: E402
from tools import route_insert  # noqa: E402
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


class TsvOnlyRows(unittest.TestCase):
    def test_a_tsv_only_row_before_the_insert_keeps_its_step(self):
        old = ["9\t-\t1\theroic_only\tKolurg\tfor heroic", "9\t-\t2\tboss\tA", "9\t-\t3\tboss\tB"]
        route = [route_row(2, "boss", "A", "", 2), route_row(3, "use", "Sphere", "new", ""), route_row(4, "boss", "B", "", 3)]
        self.assertEqual(tsv_block("9", route, old),
                         ["9\t-\t1\theroic_only\tKolurg\tfor heroic", "9\t-\t2\tboss\tA", "9\t-\t3\tuse\tSphere\tnew",
                          "9\t-\t4\tboss\tB"])

    def test_a_tsv_only_row_after_the_insert_moves_with_the_rows_after_it(self):
        old = ["9\t-\t1\tboss\tA", "9\t-\t2\tboss\tB", "9\t-\t3\tskip\tNot in the csv\twhy"]
        route = [route_row(1, "boss", "A", "", 1), route_row(2, "use", "X", "n1", ""), route_row(3, "use", "Y", "n2", ""),
                 route_row(4, "boss", "B", "", 2)]
        self.assertEqual(tsv_block("9", route, old),
                         ["9\t-\t1\tboss\tA", "9\t-\t2\tuse\tX\tn1", "9\t-\t3\tuse\tY\tn2", "9\t-\t4\tboss\tB",
                          "9\t-\t5\tskip\tNot in the csv\twhy"])


class InsertTool(unittest.TestCase):
    """route_insert.py end to end on a throwaway tree: a heroic id the TSV does not list."""

    CSV = ("lfg_id,lfg_name,map,difficulty,expansion,wing,step,kind,boss,entry,x,y,z,source,note\n"
           "9,Test,5,0,1,-,1,boss,A,10,1,1,1,spawn,\n"
           "9,Test,5,0,1,-,2,boss,B,11,2,2,2,spawn,\n"
           "19,Test,5,1,1,-,1,boss,A,10,1,1,1,spawn,\n"
           "19,Test,5,1,1,-,2,boss,B,11,2,2,2,spawn,\n")
    SQL = ("INSERT INTO `playerbots_dungeon_route` (`lfg_id`) VALUES\n"
           "(9,5,0,'Test','-',1,'boss','A',10,1,1,1,''),\n(9,5,0,'Test','-',2,'boss','B',11,2,2,2,''),\n"
           "(19,5,1,'Test','-',1,'boss','A',10,1,1,1,''),\n(19,5,1,'Test','-',2,'boss','B',11,2,2,2,'');\n")
    TSV = "9\t-\t1\tboss\tA\n9\t-\t2\tboss\tB\n"

    def run_insert(self, lfg):
        with tempfile.TemporaryDirectory() as root:
            for d in ("data", "sql/updates"):
                os.makedirs(os.path.join(root, d))
            open(os.path.join(root, "data", "dungeon_routes.csv"), "w").write(self.CSV)
            open(os.path.join(root, "data", "routes.tsv"), "w").write(self.TSV)
            open(os.path.join(root, "sql", "playerbots_dungeon_route.sql"), "w").write(self.SQL)
            rows = os.path.join(root, "rows.tsv")
            open(rows, "w").write("use\tLever\t500\t3\t3\t3\tpull it\n")
            saved = (route_insert.ROOT, sys.argv)
            route_insert.ROOT, sys.argv = root, ["route_insert.py", lfg, "2", rows, "0001_test", "why"]
            try:
                route_insert.main()
            finally:
                route_insert.ROOT, sys.argv = saved
            read = lambda *p: open(os.path.join(root, *p)).read()
            return (read("data", "dungeon_routes.csv"), read("data", "routes.tsv"), read("sql", "playerbots_dungeon_route.sql"),
                    os.path.exists(os.path.join(root, "sql", "updates", "0001_test.sql")))

    def test_an_id_the_tsv_does_not_list_is_inserted_without_touching_the_tsv(self):
        csv_text, tsv, sql, update = self.run_insert("19")
        self.assertIn("19,Test,5,1,1,-,2,use,Lever,500,3,3,3,spawn,pull it", csv_text)
        self.assertIn("19,Test,5,1,1,-,3,boss,B", csv_text)
        self.assertIn("(19,5,1,'Test','-',3,'boss','B'", sql)
        self.assertEqual(tsv, self.TSV)
        self.assertTrue(update)

    def test_an_id_the_tsv_lists_gets_its_block_rewritten(self):
        _, tsv, _, _ = self.run_insert("9")
        self.assertEqual(tsv, "9\t-\t1\tboss\tA\n9\t-\t2\tuse\tLever\tpull it\n9\t-\t3\tboss\tB\n")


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


ROW_A = "(6,36,0,'Deadmines','-',1,'boss','Rhahk\\'Zor',644,-192.9,-448.2,54.4,'a; b -- c')"
ROW_B = "(6,36,0,'Deadmines','-',2,'boss','Gilnid',1763,-177.4,-574.5,19.3,'')"
ROW_C = "(24,209,0,'Zul\\'Farrak','-',1,'boss','Theka',7272,1778,859.7,8.9,'')"
BASE_HEAD = ("-- header\nCREATE TABLE IF NOT EXISTS `playerbots_dungeon_route` (\n  `id` INT\n) ENGINE=InnoDB DEFAULT "
             "CHARSET=utf8mb4;\n")


class TransactionForm(unittest.TestCase):
    """Every route SQL file stages its rows and replaces the route in one transaction, so a load that
    fails keeps the previous routes."""

    def update(self, groups=((None, 6, [ROW_A, ROW_B]),)):
        return route_sql.load_script(list(groups))

    def base(self):
        return BASE_HEAD + route_sql.load_script([(None, None, [ROW_A, ROW_C])], whole_table=True)

    def test_every_sql_file_of_the_repository_is_in_the_form(self):
        self.assertGreater(len(sql_files()), 2)
        self.assertEqual(form_problems(), [])

    def test_written_scripts_pass_and_keep_their_rows(self):
        sql = self.update([("first", 6, [ROW_A, ROW_B]), ("second", 24, [ROW_C])])
        self.assertEqual(route_sql.form_problems(sql, False), [])
        self.assertEqual(route_sql.parse_values(sql), route_sql.parse_values("VALUES " + ",".join([ROW_A, ROW_B, ROW_C])))
        self.assertIn("`lfg_id` IN (6,24) AND", sql)
        self.assertIn("= 3;", sql)
        self.assertEqual(route_sql.form_problems(self.base(), True), [])

    def test_the_old_delete_then_insert_form_is_refused(self):
        old = ("DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id`=6;\nINSERT INTO `playerbots_dungeon_route` "
               f"({route_sql.COLUMN_LIST}) VALUES\n{ROW_A};\n")
        self.assertTrue(route_sql.form_problems(old, False))
        self.assertTrue(route_sql.form_problems(BASE_HEAD + "DELETE FROM `playerbots_dungeon_route`;\n" + old, True))

    def test_a_missing_commit_or_start_is_refused(self):
        sql = self.update()
        self.assertTrue(route_sql.form_problems(sql.replace("COMMIT;\n", ""), False))
        self.assertTrue(route_sql.form_problems(sql.replace("START TRANSACTION;\n", ""), False))

    def test_a_guard_that_does_not_count_the_staged_rows_is_refused(self):
        bad = self.update().replace("= 2;", "= 3;")
        self.assertTrue(any("guard counts 3" in p for p in route_sql.form_problems(bad, False)))

    def test_a_dungeon_that_is_not_staged_is_refused(self):
        bad = self.update().replace("`lfg_id`=6 AND", "`lfg_id`=7 AND")
        self.assertTrue(any("lfg_id" in p for p in route_sql.form_problems(bad, False)))

    def test_an_update_may_not_empty_the_whole_table(self):
        whole = route_sql.load_script([(None, 6, [ROW_A, ROW_B])], whole_table=True)
        self.assertTrue(route_sql.form_problems(whole, False))

    def test_a_myisam_table_is_refused(self):
        bad = self.base().replace("InnoDB", "MyISAM")
        self.assertTrue(any("InnoDB" in p for p in route_sql.form_problems(bad, True)))

    def test_a_statement_after_the_script_is_refused(self):
        self.assertTrue(route_sql.form_problems(self.update() + "DELETE FROM `playerbots_dungeon_route`;\n", False))

    def test_semicolons_and_comment_marks_inside_quotes_do_not_split_statements(self):
        self.assertEqual(route_sql.statements("INSERT 'a; -- b'; -- tail 'x\nCOMMIT;"), ["INSERT 'a; -- b'", "COMMIT"])

    def test_guard_count_follows_the_staged_rows(self):
        sql = route_sql.with_guard_count(self.update().replace("= 2;", "= 9;"))
        self.assertEqual(route_sql.form_problems(sql, False), [])

if __name__ == "__main__":
    unittest.main()
