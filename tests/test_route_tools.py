"""Tests for tools/route_insert.py (routes.tsv notes) and tools/check_route_sql.py (TSV note check)."""
import contextlib
import csv
import io
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from tools import route_sql  # noqa: E402
from tools.check_route_sql import form_problems, sql_files, tsv_note_mismatches  # noqa: E402
from tools import heroic_sync, route_insert, route_parity  # noqa: E402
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


class CsvLine(unittest.TestCase):
    def test_a_note_with_a_comma_stays_one_quoted_field(self):
        line = route_insert.csv_line(["6", "optional", "goblin foundry: one by one, or they join him", ""])
        self.assertEqual(line, '6,optional,"goblin foundry: one by one, or they join him",')
        self.assertEqual(next(csv.reader([line]))[2], "goblin foundry: one by one, or they join him")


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
                with contextlib.redirect_stdout(io.StringIO()):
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

def crow(lfg, step, kind, boss, entry="1", x="1", y="1", z="1", note="", diff=None, name="Test", map_id="5"):
    return {"lfg_id": str(lfg), "lfg_name": name, "map": map_id, "difficulty": str(diff if diff is not None else int(lfg > 50)),
            "expansion": "1", "wing": "-", "step": str(step), "kind": kind, "boss": boss, "entry": entry, "x": x, "y": y,
            "z": z, "source": "spawn", "note": note}


class HeroicParity(unittest.TestCase):
    """A heroic route equals its normal route apart from the heroic_only rows (tools/route_parity.py)."""

    NORMAL = [crow(9, 1, "optional", "Anchor", "1", "5", "5", "5", "path"), crow(9, 2, "boss", "A", "10"),
              crow(9, 3, "boss", "B", "11", "2", "2", "2", "first=7")]

    def heroic(self, *edits):
        rows = [dict(r, lfg_id="59", difficulty="1") for r in self.NORMAL]
        for edit in edits:
            rows = edit(rows)
        return rows

    def problems(self, heroic, allowed=None):
        return route_parity.parity_problems(self.NORMAL + heroic, allowed)

    def test_equal_routes_pass_and_the_pair_is_found_by_map_and_name(self):
        self.assertEqual(route_parity.pairs(self.NORMAL + self.heroic()), [(9, 59)])
        self.assertEqual(self.problems(self.heroic()), [])

    def test_a_heroic_only_row_is_not_a_difference_and_steps_may_differ(self):
        heroic = self.heroic(lambda rs: [crow(59, 9, "heroic_only", "Extra", "30")] + rs)
        for i, r in enumerate(heroic):
            r["step"] = str(i + 1)
        self.assertEqual(self.problems(heroic), [])

    def test_a_missing_row_is_reported(self):
        problems = self.problems(self.heroic(lambda rs: rs[:1] + rs[2:]))
        self.assertTrue(problems and "lfg 59" in problems[0] and "'A'" in problems[0])

    def test_a_moved_position_or_a_changed_note_is_reported(self):
        for field, value in (("x", "9"), ("note", "other")):
            heroic = self.heroic()
            heroic[2][field] = value
            problems = self.problems(heroic)
            self.assertEqual(len(problems), 1, field)
            self.assertIn("the position or the note differs", problems[0])

    def test_an_allowed_difference_is_not_reported_and_only_that_one(self):
        extra = self.heroic(lambda rs: rs + [crow(59, 4, "optional", "Rare", "40")])
        self.assertEqual(len(self.problems(extra)), 1)
        self.assertEqual(self.problems(extra, {(59, "heroic", "optional", "Rare"): "only in heroic"}), [])
        self.assertEqual(len(self.problems(extra, {(59, "heroic", "optional", "Other"): "x"})), 1)

    def test_a_stand_token_alone_is_no_difference_for_a_listed_row_and_for_no_other(self):
        listed = {(59, "A")}
        heroic = self.heroic()
        heroic[1]["note"] = "stand=1/2/3"
        self.assertEqual(route_parity.pair_problems(self.NORMAL, heroic, 59, stand_only=listed), [])
        self.assertEqual(len(route_parity.pair_problems(self.NORMAL, heroic, 59, stand_only=set())), 1)
        # the rest of the note and the position stay compared
        heroic[1]["note"] = "other; stand=1/2/3"
        self.assertEqual(len(route_parity.pair_problems(self.NORMAL, heroic, 59, stand_only=listed)), 1)
        heroic[1]["note"] = "stand=1/2/3"
        heroic[1]["x"] = "9"
        self.assertEqual(len(route_parity.pair_problems(self.NORMAL, heroic, 59, stand_only=listed)), 1)
        # a note with text before the token compares equal to the normal note without it
        normal = [dict(r) for r in self.NORMAL]
        normal[1]["note"] = "group of 3"
        heroic = [dict(r, lfg_id="59", difficulty="1") for r in normal]
        heroic[1]["note"] = "group of 3; stand=1/2/3"
        self.assertEqual(route_parity.pair_problems(normal, heroic, 59, stand_only=listed), [])

    def test_the_listed_stand_only_rows_of_the_repository_carry_a_stand(self):
        rows = route_parity.load()
        by_id = route_parity.routes(rows)
        for lfg, boss in route_parity.STAND_ONLY_NOTES:
            hits = [r for r in by_id[lfg] if r["boss"] == boss]
            self.assertTrue(hits and all(route_parity.STAND_TOKEN.search(r["note"]) for r in hits), (lfg, boss))

    def test_a_wildcard_covers_a_kind_the_normal_route_has_none_of_and_no_other(self):
        normal = [r for r in self.NORMAL if r["kind"] != "optional"]
        heroic = [dict(r, lfg_id="59", difficulty="1") for r in normal]
        heroic.insert(1, crow(59, 9, "optional", "Pack", "40"))
        heroic.insert(1, crow(59, 8, "optional", "Other pack", "41"))
        wild = {(59, "heroic", "optional", "*"): "heroic pack rows"}
        self.assertTrue(route_parity.parity_problems(normal + heroic))
        self.assertEqual(route_parity.parity_problems(normal + heroic, wild), [])
        # the normal route has an optional row: the wildcard does not hide the heroic one
        self.assertEqual(len(self.problems(self.heroic(lambda rs: rs[:1] + [crow(59, 9, "optional", "Pack", "40")] + rs[1:]), wild)), 1)

    def test_the_heroic_pack_rows_of_the_repository_are_listed_with_a_reason_and_are_all_optional(self):
        rows = route_parity.load()
        by_id = route_parity.routes(rows)
        for normal, heroic in ((136, 188), (137, 187), (146, 186)):
            allowed = route_parity.ALLOWED_DIFFERENCES
            shared = {r["boss"] for r in by_id[normal] if r["kind"] == "optional"}
            packs = [r for r in by_id[heroic] if r["kind"] == "optional" and r["boss"] not in shared]
            self.assertGreaterEqual(len(packs), 5)
            for r in packs:
                self.assertTrue(route_parity.is_allowed(allowed, heroic, "heroic", r, by_id[normal]), r)
                self.assertTrue(r["entry"] and r["x"] and r["y"] and r["z"], r)
                self.assertNotRegex(r["note"], r"first=")  # an optional row may name a stand spot, not a kill order
            # the rest of the heroic route is the normal one, the path bridges of the normal route included
            self.assertEqual([r["boss"] for r in by_id[heroic] if r["kind"] != "optional" or r["boss"] in shared],
                             [r["boss"] for r in by_id[normal]])
            for boss in shared:
                self.assertNotIn((heroic, "heroic", "optional", boss), allowed)

    def test_a_heroic_pack_row_must_name_a_spawn_and_stand_at_it(self):
        normal = [r for r in self.NORMAL if r["kind"] != "optional"]
        spawns = {("5", "40"): [(10.0, 20.0, 30.0)], ("5", "41"): [(1.0, 2.0, 3.0), (11.0, 12.0, 13.0)]}
        wild = {(59, "heroic", "optional", "*"): "heroic pack rows"}

        def problems(*extra):
            heroic = [dict(r, lfg_id="59", difficulty="1") for r in normal] + list(extra)
            return route_parity.pack_row_problems(normal + heroic, spawns, wild)

        self.assertEqual(problems(crow(59, 9, "optional", "Pack", "40", "10.0", "20.0", "30.0"),
                                  crow(59, 10, "optional", "Pack", "41", "11.0", "12.0", "13.0")), [])
        self.assertIn("not 1", problems(crow(59, 9, "optional", "Anchor", "1", "10.0", "20.0", "30.0"))[0])
        self.assertIn("needs the entry", problems(crow(59, 9, "optional", "Pack", "", "10.0", "20.0", "30.0"))[0])
        self.assertIn("no spawn of entry 40", problems(crow(59, 9, "optional", "Pack", "40", "10.0", "20.0", "31.0"))[0])
        self.assertIn("no spawn of entry 42", problems(crow(59, 9, "optional", "Pack", "42", "10.0", "20.0", "30.0"))[0])
        self.assertIn("no spawn of entry 41", problems(crow(59, 9, "optional", "Pack", "41", "1.0", "12.0", "3.0"))[0])
        self.assertTrue(problems(crow(59, 9, "optional", "Pack", "40", "", "", "")))
        # rows a rule does not cover are not looked at here (the parity check reports them)
        self.assertEqual(route_parity.pack_row_problems(normal + [dict(r, lfg_id="59", difficulty="1") for r in normal] +
                         [crow(59, 9, "optional", "Pack", "1")], spawns, {}), [])

    def test_every_heroic_pack_row_of_the_repository_stands_at_a_spawn(self):
        rows = route_parity.load()
        self.assertEqual(route_parity.pack_row_problems(rows, route_parity.load_spawns()), [])

    def test_dungeons_without_a_pair_are_not_compared(self):
        self.assertEqual(route_parity.pairs(self.NORMAL), [])
        self.assertEqual(route_parity.parity_problems(self.NORMAL), [])

    def test_a_heroic_route_that_is_in_no_pair_is_reported(self):
        for edit in (lambda r: dict(r, lfg_name="Tset"), lambda r: dict(r, map="6")):  # a typo in the name or the map
            heroic = [edit(r) for r in self.heroic()]
            problems = self.problems(heroic)
            self.assertEqual(len(problems), 1, problems)
            self.assertIn("lfg 59", problems[0])
            self.assertIn("without exactly one normal route", problems[0])

    def test_two_normal_routes_of_one_name_leave_the_heroic_route_unpaired(self):
        twin = [dict(r, lfg_id="10") for r in self.NORMAL]
        self.assertEqual(len(route_parity.parity_problems(self.NORMAL + twin + self.heroic())), 1)

    def test_a_heroic_route_that_is_gone_is_reported_when_the_dungeon_list_has_it(self):
        self.assertEqual(route_parity.parity_problems(self.NORMAL, dungeon_list=[(9, 59)]),
                         ["lfg 59 has no route, its normal dungeon lfg 9 has one"])
        self.assertEqual(route_parity.parity_problems(self.NORMAL + self.heroic(), dungeon_list=[(9, 59)]), [])
        self.assertEqual(route_parity.parity_problems([], dungeon_list=[(9, 59)]), [])

    def test_every_heroic_route_of_the_repository_equals_its_normal_route(self):
        rows = route_parity.load()
        listed = route_parity.lfg_pairs()
        self.assertEqual(len(listed), 32)
        self.assertEqual(route_parity.pairs(rows), listed)
        self.assertEqual(route_parity.parity_problems(rows, dungeon_list=listed), [])

    def test_the_nexus_commander_has_a_row_for_each_faction_at_his_spawn(self):
        by_id = route_parity.routes(route_parity.load())[226]
        commander = {r["entry"]: r for r in by_id if r["kind"] == "heroic_only"}
        self.assertEqual(sorted(commander), ["26796", "26798"])
        self.assertEqual({(r["x"], r["y"], r["z"]) for r in commander.values()}, {("424.5", "186.0", "-34.9")})


class HeroicSync(unittest.TestCase):
    """tools/heroic_sync.py: the heroic route becomes the normal route, the heroic_only rows stay in place."""

    NORMAL = HeroicParity.NORMAL

    def heroic_old(self, *rows):
        return [crow(59, i + 1, *r) for i, r in enumerate(rows)]

    def test_the_heroic_only_rows_follow_the_row_they_follow_now(self):
        old = self.heroic_old(("heroic_only", "First"), ("boss", "A", "10"), ("heroic_only", "Yor", ""), ("boss", "B", "11"))
        new = heroic_sync.sync_route(self.NORMAL, old, 59)
        self.assertEqual([(r["step"], r["boss"]) for r in new],
                         [("1", "First"), ("2", "Anchor"), ("3", "A"), ("4", "Yor"), ("5", "B")])
        self.assertEqual({(r["lfg_id"], r["difficulty"], r["map"]) for r in new}, {("59", "1", "5")})

    def test_a_repeated_predecessor_gets_the_heroic_only_row_once_after_the_right_repeat(self):
        normal = [crow(9, 1, "optional", "Pack", "20"), crow(9, 2, "boss", "A", "10"), crow(9, 3, "optional", "Pack", "20")]
        old = self.heroic_old(("optional", "Pack", "20"), ("heroic_only", "X", "30"), ("boss", "A", "10"),
                              ("optional", "Pack", "20"))
        new = heroic_sync.sync_route(normal, old, 59)
        self.assertEqual([r["boss"] for r in new], ["Pack", "X", "A", "Pack"])
        old = self.heroic_old(("optional", "Pack", "20"), ("boss", "A", "10"), ("optional", "Pack", "20"),
                              ("heroic_only", "X", "30"))
        self.assertEqual([r["boss"] for r in heroic_sync.sync_route(normal, old, 59)], ["Pack", "A", "Pack", "X"])

    def test_an_allowed_heroic_row_stays_where_it_is_and_the_other_rows_follow_the_normal_route(self):
        normal = [crow(9, 1, "boss", "A", "10"), crow(9, 2, "boss", "B", "11")]
        old = self.heroic_old(("optional", "Pack 1", "20"), ("optional", "Pack 2", "21"), ("boss", "A", "10"),
                              ("optional", "Pack 3", "22"), ("boss", "B", "11"))
        wild = {(59, "heroic", "optional", "*"): "heroic pack rows"}
        new = heroic_sync.sync_route(normal, old, 59, wild)
        self.assertEqual([r["boss"] for r in new], ["Pack 1", "Pack 2", "A", "Pack 3", "B"])
        self.assertEqual([r["step"] for r in new], ["1", "2", "3", "4", "5"])
        # without the permission the packs are not in the normal route and the tool stops
        with self.assertRaises(SystemExit):
            heroic_sync.sync_route(normal, old, 59, {})

    def test_a_stand_token_of_a_listed_row_survives_the_sync(self):
        normal = [crow(9, 1, "boss", "A", "10", note="group of 3"), crow(9, 2, "boss", "B", "11")]
        old = self.heroic_old(("boss", "A", "10", "1", "1", "1", "group of 3; stand=4/5/6"), ("boss", "B", "11"))
        new = heroic_sync.sync_route(normal, old, 59, stand_only={(59, "A")})
        self.assertEqual([r["note"] for r in new], ["group of 3; stand=4/5/6", ""])
        # a row that is not listed takes the normal note
        new = heroic_sync.sync_route(normal, old, 59, stand_only=set())
        self.assertEqual([r["note"] for r in new], ["group of 3", ""])

    def test_a_row_after_a_heroic_only_row_that_the_normal_route_lacks_stops_the_tool(self):
        old = self.heroic_old(("boss", "Gone", "99"), ("heroic_only", "Yor", ""))
        with self.assertRaises(SystemExit):
            heroic_sync.sync_route(self.NORMAL, old, 59)

    def test_end_to_end_the_update_pair_and_the_data_agree(self):
        header = "lfg_id,lfg_name,map,difficulty,expansion,wing,step,kind,boss,entry,x,y,z,source,note"
        old = self.heroic_old(("boss", "A", "10"), ("heroic_only", "Yor", ""), ("boss", "B", "11", "2", "2", "2", "first=7"))
        other = '7,Other,6,0,1,-,1,boss,"Quoted, name",12,1,1,1,spawn,"a, b"'  # a row of another dungeon stays as written
        lines = [header] + [",".join(r[c] for c in header.split(",")) for r in self.NORMAL + old] + [other]
        with tempfile.TemporaryDirectory() as root:
            for d in ("data", "sql/updates"):
                os.makedirs(os.path.join(root, d))
            csv_path = os.path.join(root, "data", "dungeon_routes.csv")
            open(csv_path, "w").write("\n".join(lines) + "\n")
            values = [heroic_sync.value_line(r) for r in self.NORMAL + old]
            open(os.path.join(root, "sql", "playerbots_dungeon_route.sql"), "w").write(
                "CREATE TABLE x;\nINSERT INTO t VALUES\n" + ",\n".join(values) + ";\n")
            heroic_sync.main(["0001_test", "why", "9:59"], root)
            read = lambda *p: open(os.path.join(root, *p)).read()
            self.assertIn(other, read("data", "dungeon_routes.csv").split("\n"))
            rows = route_parity.load(csv_path)
            self.assertEqual([r["boss"] for r in rows if r["lfg_id"] == "59"], ["Anchor", "A", "Yor", "B"])
            self.assertEqual(route_parity.parity_problems(rows), [])
            update, rollback = read("sql", "updates", "0001_test.sql"), read("sql", "updates", "0001_test.rollback.sql")
            self.assertEqual(route_sql.form_problems(update, False), [])
            self.assertEqual(route_sql.form_problems(rollback, False), [])
            self.assertEqual(len(route_sql.parse_values(update)), 4)
            self.assertEqual(len(route_sql.parse_values(rollback)), 3)
            self.assertIn("`lfg_id`=59 AND", update)

    def test_a_base_sql_that_cannot_be_rewritten_leaves_every_file_as_it_was(self):
        header = "lfg_id,lfg_name,map,difficulty,expansion,wing,step,kind,boss,entry,x,y,z,source,note"
        old = self.heroic_old(("boss", "A", "10"), ("boss", "B", "11", "2", "2", "2", "first=7"))
        csv_lines = [header] + [",".join(r[c] for c in header.split(",")) for r in self.NORMAL + old]
        values = [heroic_sync.value_line(r) for r in self.NORMAL + old]
        values.insert(4, values[0].replace("(9,", "(8,"))  # another id between the heroic rows
        with tempfile.TemporaryDirectory() as root:
            for d in ("data", "sql/updates"):
                os.makedirs(os.path.join(root, d))
            paths = [os.path.join(root, "data", "dungeon_routes.csv"), os.path.join(root, "sql", "playerbots_dungeon_route.sql")]
            texts = ["\n".join(csv_lines) + "\n", "CREATE TABLE x;\nINSERT INTO t VALUES\n" + ",\n".join(values) + ";\n"]
            for path, text in zip(paths, texts):
                open(path, "w").write(text)
            with self.assertRaises(SystemExit):
                heroic_sync.main(["0001_test", "why", "9:59"], root)
            self.assertEqual([open(p).read() for p in paths], texts)
            self.assertEqual(os.listdir(os.path.join(root, "sql", "updates")), [])


if __name__ == "__main__":
    unittest.main()
