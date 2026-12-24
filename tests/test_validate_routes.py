"""Tests for tools/validate_routes.py's mandatory-row position check.

validate_routes.py mirrors DungeonRouteStep::IsMandatory()/HasPosition() in Python so bad route
data is caught before it ever reaches the (AzerothCore-dependent) C++ loader. A row with no
resolved position hard-errors for every kind DungeonRouteStep::IsMandatory() (derived from
ClassifyRequirement() in DungeonRouteTypes.h) treats as mandatory: boss, required, door, use,
talk. An optional row with no position is not an error.
"""
import csv
import os
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from tools.validate_routes import validate  # noqa: E402

LFG_HEADER = "id\tname\tminL\tmaxL\tmap\tdiff\ttype\texp\tgroup\n"
LFG_ROW = "1\tTest Dungeon\t1\t1\t1\t0\t1\t0\t1\n"

CSV_HEADER = "lfg_id,lfg_name,map,difficulty,expansion,wing,step,kind,boss,entry,x,y,z,source,note\n"


def row(step, kind, boss, entry="", x="", y="", z="", source=""):
    """One data/dungeon_routes.csv row for lfg_id=1 (map=1, difficulty=0, matching LFG_ROW)."""
    return f"1,Test Dungeon,1,0,0,-,{step},{kind},{boss},{entry},{x},{y},{z},{source},\n"


def run_validate(rows, encounters=None):
    """Writes a fixture lfg_dungeons.tsv + dungeon_routes.csv (and boss_encounters.tsv when `encounters`
    is given: "map<TAB>difficulty<TAB>bit<TAB>credit entry<TAB>name" lines) to a temp dir and runs validate()
    against it - same code path as the real data/, just pointed at throwaway fixture files."""
    with tempfile.TemporaryDirectory() as tmp:
        tmp_path = Path(tmp)
        (tmp_path / "lfg_dungeons.tsv").write_text(LFG_HEADER + LFG_ROW)
        (tmp_path / "dungeon_routes.csv").write_text(CSV_HEADER + "".join(rows))
        if encounters is not None:
            (tmp_path / "boss_encounters.tsv").write_text("# comment\nmap\tdifficulty\tbit\tcredit_entry\tname\n" + "".join(encounters))
        return validate(tmp_path)


class TestMandatoryRowsErrorOnNoPosition(unittest.TestCase):
    """required/door/use/talk rows with no resolved position hard-ERROR, like "boss"."""

    def test_required_no_position_errors(self):
        _, errors, _, _, _ = run_validate([row(1, "required", "Trash gate")])
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("mandatory 'required'", errors[0])

    def test_door_no_position_errors(self):
        _, errors, _, _, _ = run_validate([row(1, "door", "Locked door")])
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("mandatory 'door'", errors[0])

    def test_use_no_position_errors(self):
        _, errors, _, _, _ = run_validate([row(1, "use", "Lever")])
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("mandatory 'use'", errors[0])

    def test_talk_no_position_errors(self):
        _, errors, _, _, _ = run_validate([row(1, "talk", "NPC gossip")])
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("mandatory 'talk'", errors[0])

    def test_mandatory_with_resolved_position_is_clean(self):
        """The same kinds, each WITH a resolved position, must not error - this check is about a
        missing position, not about the kind itself."""
        rows = [
            row(1, "required", "Trash gate", entry=100, x=1, y=2, z=3),
            row(2, "door", "Locked door", entry=101, x=4, y=5, z=6),
            row(3, "use", "Lever", entry=102, x=7, y=8, z=9),
            row(4, "talk", "NPC gossip", entry=103, x=10, y=11, z=12),
        ]
        _, errors, _, _, _ = run_validate(rows)
        self.assertEqual(errors, [])


class TestOptionalRowsUnaffected(unittest.TestCase):
    """An optional row with no position is not an error (not even a warning:
    any_unresolved-and-not-has_position passes for optional/event rows with no other flag set)."""

    def test_optional_no_position_does_not_error(self):
        _, errors, _, _, _ = run_validate([row(1, "optional", "Optional trash")])
        self.assertEqual(errors, [])

    def test_event_no_position_does_not_error(self):
        _, errors, _, _, _ = run_validate([row(1, "event", "Scripted event")])
        self.assertEqual(errors, [])

    def test_heroic_only_no_position_still_only_warns(self):
        """heroic_only is deliberately excluded from the hard-error set (see MANDATORY_KINDS'
        comment) - it keeps its own warning instead of becoming an error."""
        _, errors, warnings, _, _ = run_validate([row(1, "heroic_only", "Heroic add")])
        self.assertEqual(errors, [])
        self.assertEqual(len(warnings), 1, warnings)
        self.assertIn("heroic_only step has no resolved position", warnings[0])


class TestBossRowCheckUnaffected(unittest.TestCase):
    """The boss-mandatory check."""

    def test_boss_no_position_still_errors(self):
        _, errors, _, _, _ = run_validate([row(1, "boss", "End boss")])
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("mandatory 'boss'", errors[0])

    def test_boss_with_position_is_clean(self):
        _, errors, _, _, _ = run_validate([row(1, "boss", "End boss", entry=999, x=1, y=1, z=1)])
        self.assertEqual(errors, [])


class TestMixedRoute(unittest.TestCase):
    """A realistic route mixing a resolved boss with an unresolved required door (the boss alone
    must not let the run report Complete without the door) - exactly one error, naming the door,
    not the boss."""

    def test_resolved_boss_plus_unresolved_required_door(self):
        rows = [
            row(1, "boss", "First boss", entry=1, x=1, y=1, z=1),
            row(2, "required", "Broken door", entry="", x="", y="", z=""),
        ]
        _, errors, _, _, _ = run_validate(rows)
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("Broken door", errors[0])
        self.assertIn("mandatory 'required'", errors[0])



class RouteScopeTest(unittest.TestCase):
    """The validator's scope rule matches DungeonRouteScope (C++)."""

    def test_scopes(self):
        from tools import validate_routes as v
        def r(lfg, kind, boss, entry="100", x="1.0"):
            return {"lfg_id": lfg, "lfg_name": "D" + lfg, "kind": kind, "boss": boss, "entry": entry,
                    "x": x, "y": "2.0", "z": "3.0"}
        rows = [r("1", "boss", "A"), r("1", "optional", "trash"), r("1", "optional", "anchor", entry="1"),
                r("2", "boss", "B"), r("2", "skip", "Elevator", entry="", x=""),
                r("3", "event", "Waves", entry="", x=""),
                r("4", "boss", "C"), r("4", "heroic_only", "D", entry="", x="")]
        got = v.route_scopes(rows)
        self.assertEqual(got["1"][1], "full")
        self.assertEqual(got["2"][1:], ("partial_model", ["Elevator"]))
        self.assertEqual(got["3"][1], "no_mandatory")
        self.assertEqual(got["4"][1:], ("partial_model", ["D"]))


class DoorOpenerTest(unittest.TestCase):
    """A door row's `opener=<entry>` names a talk row of the same route."""

    @staticmethod
    def door(note):
        return f"1,Test Dungeon,1,0,0,-,3,door,Gate,500,1,2,3,gameobject,{note}\n"

    def test_opener_naming_a_talk_row_is_fine(self):
        rows = [row(1, "talk", "Prisoner", entry="100", x="1", y="1", z="1"), self.door("opened by him (opener=100)")]
        _, errors, _, _, _ = run_validate(rows)
        self.assertEqual(errors, [])

    def test_several_openers(self):
        rows = [row(1, "talk", "A", entry="100", x="1", y="1", z="1"),
                row(2, "talk", "B", entry="101", x="1", y="1", z="1"), self.door("either (opener=100/101)")]
        _, errors, _, _, _ = run_validate(rows)
        self.assertEqual(errors, [])

    def test_opener_on_a_row_that_is_not_a_door_errors(self):
        rows = [row(1, "talk", "A", entry="100", x="1", y="1", z="1") .replace(",\n", ",opener=100\n")]
        _, errors, _, _, _ = run_validate(rows)
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("opener= is for door rows", errors[0])

    def test_opener_without_a_talk_row_errors(self):
        rows = [row(1, "talk", "A", entry="100", x="1", y="1", z="1"), self.door("opener=999")]
        _, errors, _, _, _ = run_validate(rows)
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("does not name a talk row", errors[0])


class BossEncounterTest(unittest.TestCase):
    """A boss row resolves to an instance encounter or names its credit creature with
    `encounter=<entry>`; `encounter=-` says it has none (DungeonLeadKernel::ParseEncounterNote)."""

    ENCOUNTERS = ["1\t0\t0\t100\tFirst\n", "1\t0\t1\t201\tSecond\n", "1\t1\t0\t300\tHeroic only\n"]

    @staticmethod
    def boss(step, entry, note="", kind="boss"):
        return f"1,Test Dungeon,1,0,0,-,{step},{kind},B{step},{entry},1,2,3,spawn,{note}\n"

    def check(self, rows, encounters=None):
        _, errors, warnings, _, _ = run_validate(rows, self.ENCOUNTERS if encounters is None else encounters)
        return errors, [w for w in warnings if "encounter" in w]

    def test_a_boss_with_an_encounter_is_fine(self):
        self.assertEqual(self.check([self.boss(1, 100)]), ([], []))

    def test_a_boss_without_one_warns(self):
        errors, warnings = self.check([self.boss(1, 400)])
        self.assertEqual(errors, [])
        self.assertEqual(len(warnings), 1, warnings)
        self.assertIn("no instance encounter has creature 400", warnings[0])

    def test_the_difficulty_is_the_rows(self):
        errors, warnings = self.check([self.boss(1, 300)])
        self.assertEqual((errors, len(warnings)), ([], 1))

    def test_a_named_credit_creature(self):
        self.assertEqual(self.check([self.boss(1, 200, "pops out (encounter=201)")]), ([], []))

    def test_a_named_credit_creature_that_is_no_encounter_errors(self):
        errors, _ = self.check([self.boss(1, 200, "encounter=999")])
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("creature 999", errors[0])

    def test_encounter_minus_is_not_reported(self):
        self.assertEqual(self.check([self.boss(1, 400, "no state; encounter=-")]), ([], []))

    def test_a_malformed_token_errors(self):
        errors, _ = self.check([self.boss(1, 100, "encounter=abc")])
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("neither a creature entry nor '-'", errors[0])

    def test_a_token_of_non_ascii_digits_errors_and_does_not_crash(self):
        # str.isdigit() takes these, int() does not, and the kernel's parser reads ASCII only
        for token in ("\u0663", "\u0661\u0662", "\u00b2"):
            errors, _ = self.check([self.boss(1, 100, f"encounter={token}")])
            self.assertEqual(len(errors), 1, (token, errors))
            self.assertIn("neither a creature entry nor '-'", errors[0])

    def test_the_token_belongs_to_boss_rows(self):
        errors, _ = self.check([self.boss(1, 100, "encounter=-", kind="optional")])
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("encounter= is for boss rows", errors[0])

    def test_a_map_without_encounter_data_is_not_checked(self):
        row = "1,Test Dungeon,2,0,0,-,1,boss,B,400,1,2,3,spawn,\n"
        _, errors, warnings, _, _ = run_validate([row], self.ENCOUNTERS)
        self.assertFalse([e for e in errors + warnings if "encounter" in e], errors + warnings)

    def test_without_the_data_file_nothing_is_checked(self):
        _, errors, warnings, _, _ = run_validate([self.boss(1, 400)])
        self.assertFalse([e for e in errors + warnings if "encounter" in e])


class ConfirmStateTest(unittest.TestCase):
    """`confirm=state` belongs on use rows and is the only value of `confirm=`."""

    @staticmethod
    def with_note(kind, note):
        return f"1,Test Dungeon,1,0,0,-,1,{kind},Sphere,500,1,2,3,gameobject,{note}\n"

    def test_use_row_with_the_token_is_fine(self):
        _, errors, _, _, _ = run_validate([self.with_note("use", "frees the boss; confirm=state")])
        self.assertEqual(errors, [])

    def test_token_on_another_kind_errors(self):
        _, errors, _, _, _ = run_validate([self.with_note("boss", "confirm=state")])
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("confirm=state is for use rows", errors[0])

    def test_unknown_value_errors(self):
        _, errors, _, _, _ = run_validate([self.with_note("use", "confirm=door")])
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("not a known value", errors[0])


class NearZoneTest(unittest.TestCase):
    """`near=<x>/<y>/<z>/<r>` names the one place a path anchor row is walked from
    (DungeonLeadKernel::ParseNearNote)."""

    @staticmethod
    def row(note, entry="1", kind="optional"):
        return f"1,Test Dungeon,1,0,0,-,1,{kind},Bridge,{entry},-98.4,-305.6,26.8,derived,{note}\n"

    def check(self, note, **kw):
        _, errors, _, _, _ = run_validate([self.row(note, **kw)])
        return [e for e in errors if "near" in e]

    def test_a_path_anchor_takes_the_token(self):
        self.assertEqual(self.check("path bridge; near=233/-464/81/70"), [])
        self.assertEqual(self.check("near=-213.3/-375.25/50.5/5"), [])
        self.assertEqual(self.check("near=1/2/3/300 (more)"), [])

    def test_other_rows_error(self):
        errors = self.check("near=233/-464/81/70", entry="17723")
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("near= is for path anchor rows", errors[0])

    def test_malformed_tokens_error(self):
        for token in ("near=1/2/3", "near=1,2,3,4", "near=a/b/c/d", "near=", "near=1/2/3/", "near=1/2/3/4/5",
                      "near=5./2/3/40", "near=12345678/2/3/40"):
            errors = self.check(token)
            self.assertEqual(len(errors), 1, (token, errors))

    def test_second_token_and_limits_error(self):
        self.assertEqual(len(self.check("near=1/2/3/40; near=1/2/3/50")), 1)
        self.assertEqual(len(self.check("near=1/2/3/4.9")), 1)
        self.assertEqual(len(self.check("near=1/2/3/300.5")), 1)
        self.assertEqual(len(self.check("near=20000/2/3/40")), 1)

    def test_a_word_ending_in_near_is_no_token(self):
        self.assertEqual(self.check("nearby=1/2", entry="17723"), [])
        self.assertEqual(self.check("linear=1/2/3/40", entry="17723"), [])


class StandSpotTest(unittest.TestCase):
    """`stand=<x>/<y>/<z>` names where the party holds a boss, required, optional, event or heroic_only fight
    (DungeonLeadKernel::ParseStandNote, CheckStandPlacement)."""

    @staticmethod
    def with_note(kind, note, x="-379.3", y="-737.7", z="27.3", entry="26631"):
        return f"1,Test Dungeon,1,0,0,-,1,{kind},Novos,{entry},{x},{y},{z},spawn,{note}\n"

    def check(self, kind, note, **kw):
        _, errors, warnings, _, _ = run_validate([self.with_note(kind, note, **kw)])
        return [e for e in errors if "stand" in e], [w for w in warnings if "stand" in w]

    def test_rows_with_a_fight_take_the_token(self):
        for kind in ("event", "boss", "required", "optional", "heroic_only"):
            self.assertEqual(self.check(kind, "waves; stand=-379/-761/28.5"), ([], []), kind)

    def test_other_kinds_error(self):
        for kind, entry in (("door", "26631"), ("use", "26631"), ("talk", "26631"), ("skip", "26631"), ("optional", "1")):
            errors, _ = self.check(kind, "stand=-379/-761/28.5", entry=entry)
            self.assertEqual(len(errors), 1, (kind, errors))
            self.assertIn("stand= is for boss, required, optional (not path anchors), event and heroic_only rows", errors[0])

    def test_malformed_token_errors(self):
        for token in ("stand=1/2", "stand=1,2,3", "stand=a/b/c", "stand=", "stand=-379/-761/", "stand=1/2/3/4",
                      "stand=5./2/3", "stand=.5/2/3", "stand=12345678/2/3"):
            errors, _ = self.check("event", token)
            self.assertEqual(len(errors), 1, (token, errors))
            self.assertIn("is not three numbers", errors[0])

    def test_a_second_token_errors(self):
        errors, _ = self.check("event", "stand=-379/-761/28.5; stand=-379/-760/28.5")
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("appears 2 times", errors[0])

    def test_a_word_that_only_ends_in_it_is_no_token(self):
        self.assertEqual(self.check("optional", "outstand=1/2"), ([], []))

    def test_out_of_the_world_errors(self):
        errors, _ = self.check("event", "stand=20000/-761/28.5")
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("outside the world", errors[0])

    def test_far_from_the_row_errors(self):
        errors, _ = self.check("event", "stand=-379/-800/27.3")  # 62 yd
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("more than any pull reaches", errors[0])

    def test_another_floor_errors(self):
        errors, _ = self.check("event", "stand=-379/-761/43.5")  # 16.2 yd higher
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("another floor", errors[0])

    def test_beyond_the_default_pull_range_warns(self):
        errors, warnings = self.check("event", "stand=-379/-775/27.3")  # 37 yd
        self.assertEqual(errors, [])
        self.assertEqual(len(warnings), 1, warnings)
        self.assertIn("beyond the default PullRange", warnings[0])

    def test_a_row_without_a_position_errors(self):
        _, errors, _, _, _ = run_validate([self.with_note("event", "stand=-379/-761/28.5", x="", y="", z="")])
        self.assertTrue(any("needs the row's own position" in e for e in errors), errors)

    def test_limits_are_the_kernels(self):
        import re
        from tools import validate_routes as v
        header = (Path(__file__).resolve().parents[1] / "src" / "DungeonLead" / "DungeonLeadKernels.h").read_text()
        const = lambda name: float(re.search(rf"constexpr float {name} = ([0-9.]+)f;", header).group(1))
        self.assertEqual(const("kWorldLimitYd"), v.WORLD_LIMIT_YD)
        self.assertEqual(const("kStandMaxFromRowYd"), v.STAND_MAX_FROM_ROW_YD)
        self.assertEqual(const("kStandMaxFloorDiffYd"), v.STAND_MAX_FLOOR_DIFF_YD)

    def test_negative_and_decimal_numbers_parse(self):
        self.assertEqual(self.check("event", "stand=-379.25/-761.5/28.5"), ([], []))


class DropLandingTest(unittest.TestCase):
    """`drop=<x>/<y>/<z>` names the landing of an authored jump on a path anchor row
    (DungeonLeadKernel::ParseDropNote, CheckDropPlacement)."""

    @staticmethod
    def with_note(note, entry="1", x="525", y="553", z="645.6"):
        return f"1,Test Dungeon,1,0,0,-,1,optional,Jump,{entry},{x},{y},{z},spawn,{note}\n"

    def check(self, note, **kw):
        _, errors, _, _, _ = run_validate([self.with_note(note, **kw)])
        return [e for e in errors if "drop" in e]

    def test_a_path_anchor_takes_the_token(self):
        self.assertEqual(self.check("jump; drop=530/553/288.5"), [])

    def test_other_rows_error(self):
        errors = self.check("drop=530/553/288.5", entry="28921")
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("drop= is for path anchor rows", errors[0])

    def test_malformed_token_errors(self):
        for token in ("drop=1/2", "drop=a/b/c", "drop=", "drop=530,553,288"):
            errors = self.check(token)
            self.assertEqual(len(errors), 1, (token, errors))
            self.assertIn("is not three numbers", errors[0])

    def test_a_second_token_errors(self):
        errors = self.check("drop=530/553/288.5; drop=530/553/280")
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("appears 2 times", errors[0])

    def test_a_short_fall_is_the_staged_drops(self):
        errors = self.check("drop=530/553/600")
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("a shorter fall is the staged drop's", errors[0])

    def test_a_landing_far_to_the_side_errors(self):
        errors = self.check("drop=600/553/288.5")
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("sideways", errors[0])

    def test_a_row_without_a_position_errors(self):
        errors = self.check("drop=530/553/288.5", x="0", y="0", z="0")
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("needs the row's own position", errors[0])


class KillFirstTest(unittest.TestCase):
    """`first=<entry>[/<entry>...]` names creatures the party kills before a boss, required or event
    row's own unit (DungeonLeadKernel::ParseFirstNote)."""

    @staticmethod
    def with_note(kind, note):
        return f"1,Test Dungeon,1,0,0,-,1,{kind},Anomalus,26763,652.6,-273.5,-9.0,spawn,{note}\n"

    def check(self, kind, note):
        _, errors, _, _, _ = run_validate([self.with_note(kind, note)])
        return [e for e in errors if "first" in e]

    def test_boss_required_and_event_rows_take_the_token(self):
        for kind in ("boss", "required", "event"):
            self.assertEqual(self.check(kind, "rifts; first=26918"), [], kind)
            self.assertEqual(self.check(kind, "first=26918/5/4294967295; encounter=-"), [], kind)

    def test_other_kinds_error(self):
        for kind in ("optional", "door", "use", "talk", "skip", "heroic_only"):
            errors = self.check(kind, "first=26918")
            self.assertEqual(len(errors), 1, (kind, errors))
            self.assertIn("first= is for boss, required and event rows", errors[0])

    def test_malformed_token_errors(self):
        for token in ("first=", "first=/5", "first=5/", "first=5//6", "first=a", "first=-5", "first=5x", "first=1.5",
                      "first=12345678901"):
            errors = self.check("boss", token)
            self.assertEqual(len(errors), 1, (token, errors))
            self.assertIn("not creature entries separated by slashes", errors[0])

    def test_entry_zero_or_beyond_32_bits_errors(self):
        for token in ("first=0", "first=26918/0", "first=4294967296"):
            errors = self.check("boss", token)
            self.assertEqual(len(errors), 1, (token, errors))
            self.assertIn("not a creature entry", errors[0])

    def test_more_than_eight_entries_error(self):
        self.assertEqual(self.check("boss", "first=1/2/3/4/5/6/7/8"), [])
        errors = self.check("boss", "first=1/2/3/4/5/6/7/8/9")
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("at most 8", errors[0])

    def test_a_repeated_entry_errors(self):
        errors = self.check("boss", "first=26918/5/26918")
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("names an entry twice", errors[0])

    def test_a_second_token_errors(self):
        errors = self.check("boss", "first=26918; first=5")
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("appears 2 times", errors[0])

    def test_a_word_that_only_ends_in_it_is_no_token(self):
        self.assertEqual(self.check("optional", "unfirst=1/2"), [])

    def test_limit_is_the_kernels(self):
        import re
        from tools import validate_routes as v
        header = (Path(__file__).resolve().parents[1] / "src" / "DungeonLead" / "DungeonLeadKernels.h").read_text()
        self.assertEqual(int(re.search(r"constexpr size_t kFirstMaxEntries = ([0-9]+);", header).group(1)),
                         v.FIRST_MAX_ENTRIES)


class RouteSqlTest(unittest.TestCase):
    """The base SQL parser reads quoted values with commas, escaped quotes and NULLs."""

    def test_parse_values(self):
        from tools import check_route_sql as c
        sql = ("INSERT INTO `t` (`a`) VALUES\n"
               "(1,43,0,'Wailing, Caverns','-',3,'optional','Cobrahn\\'s approach',1,-104.533,1,NULL,''),\n"
               "(2,43,0,'X','-',4,'boss','Y',NULL,NULL,NULL,NULL,'note (with) parens');\n")
        got = c.parse_values(sql)
        self.assertEqual(len(got), 2)
        self.assertEqual(got[0][3], "Wailing, Caverns")
        self.assertEqual(got[0][7], "Cobrahn's approach")
        self.assertIsNone(got[0][11])
        self.assertEqual(got[1][12], "note (with) parens")
        self.assertIsNone(got[1][8])

    def test_repository_csv_matches_base_sql(self):
        from tools import check_route_sql as c
        self.assertEqual(c.csv_rows(), c.sql_rows())



class TestColumnLengths(unittest.TestCase):
    """A value longer than its column makes the route SQL fail to load."""

    def test_note_over_255_bytes_errors(self):
        long_row = "1,Test Dungeon,1,0,0,-,1,boss,Boss,100,1,2,3,spawn," + "n" * 256 + "\n"
        _, errors, _, _, _ = run_validate([long_row])
        self.assertTrue(any("note is 256 bytes" in e for e in errors), errors)

    def test_note_of_255_bytes_is_clean(self):
        ok_row = "1,Test Dungeon,1,0,0,-,1,boss,Boss,100,1,2,3,spawn," + "n" * 255 + "\n"
        _, errors, _, _, _ = run_validate([ok_row])
        self.assertEqual(errors, [])

    def test_boss_name_over_64_bytes_errors(self):
        _, errors, _, _, _ = run_validate([row(1, "boss", "B" * 65, entry=100, x=1, y=2, z=3)])
        self.assertTrue(any("boss is 65 bytes" in e for e in errors), errors)

if __name__ == "__main__":
    unittest.main()


class TeamRowTest(unittest.TestCase):
    """`team=alliance` / `team=horde` makes a row one faction's only (DungeonLeadKernel::ParseTeamNote)."""

    @staticmethod
    def with_note(note, entry="26796", kind="heroic_only"):
        return f"1,Test Dungeon,1,0,0,-,1,{kind},Commander,{entry},424.5,186.0,-34.9,spawn,{note}\n"

    def check(self, note, **kw):
        _, errors, _, _, _ = run_validate([self.with_note(note, **kw)])
        return [e for e in errors if "team" in e]

    def test_both_factions_are_accepted(self):
        self.assertEqual(self.check("heroic only; stand=404/173.8/-34.9; team=horde"), [])
        self.assertEqual(self.check("team=alliance"), [])
        self.assertEqual(self.check("(team=alliance), more"), [])

    def test_other_values_error(self):
        for token in ("team=", "team=Horde", "team=both", "team=hordes", "team=alliance_"):
            errors = self.check(token)
            self.assertEqual(len(errors), 1, (token, errors))
            self.assertIn("not 'alliance' or 'horde'", errors[0])

    def test_a_second_token_errors(self):
        errors = self.check("team=horde; team=alliance")
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("appears 2 times", errors[0])

    def test_a_path_anchor_has_no_unit(self):
        errors = self.check("team=horde", entry="1", kind="optional")
        self.assertEqual(len(errors), 1, errors)
        self.assertIn("unit or object of their own", errors[0])

    def test_a_word_that_only_ends_in_it_is_no_token(self):
        self.assertEqual(self.check("steam=horde"), [])


class FightRowTest(unittest.TestCase):
    """`fight=spot` keeps the fight at the row's stand spot (DungeonLeadKernel::ParseFightNote)."""

    def check(self, note):
        row = f"1,Test Dungeon,1,0,0,-,1,required,Archer,26796,424.5,186.0,-34.9,spawn,{note}\n"
        _, errors, _, _, _ = run_validate([row])
        return [e for e in errors if "fight" in e]

    def test_with_a_stand_spot(self):
        self.assertEqual(self.check("stand=404/173.8/-34.9; fight=spot"), [])
        self.assertEqual(self.check("prefight=here"), [])

    def test_errors(self):
        for note, text in (("fight=spot", "needs a stand="), ("stand=404/173.8/-34.9; fight=here", "is not 'spot'"),
                           ("stand=404/173.8/-34.9; fight=spot; fight=spot", "appears 2 times")):
            errors = self.check(note)
            self.assertEqual(len(errors), 1, (note, errors))
            self.assertIn(text, errors[0])
