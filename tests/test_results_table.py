"""Tests for tools/results_table.py: the results table of README.md and docs/dungeons.md.

tests/fixtures/results_table/summary_a.json is a synthetic summary.json (made-up ids, revisions and
numbers) with only the fields the tool reads: three dungeons, one campaign, 18 runs.
"""
import copy
import io
import json
import os
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from tools import results_table  # noqa: E402
from tools.results_table import BEGIN, END, ResultsError  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "results_table" / "summary_a.json"


def fixture():
    return json.loads(FIXTURE.read_text(encoding="utf-8"))


def run(run_id, dungeon="Deadmines", result="FULL_ROUTE", minutes=30, wipes=0, deaths=0, cc=None, **extra):
    base = {"run_id": run_id, "campaign_id": "camp-x", "dungeon": dungeon, "lfg_id": 6, "result": result,
            "duration_ms": int(minutes * 60000), "wipes": wipes, "deaths": deaths, "cc": cc,
            "context": {"core_sha": "0123456789ab", "playerbots_sha": "ba9876543210", "incomplete": False},
            "module_sha": "abc1234", "profile": "bot5-wtank-phealer-wmr-dps-lfg-target-level"}
    base.update(extra)
    return base


def summary(runs, **campaign):
    c = {"campaign_id": "camp-x", "module_version": "0.17.0-alpha", "parallelism": 4,
         "validation_profile": "bot5-wtank-phealer-wmr-dps-lfg-target-level"}
    c.update(campaign)
    return {"summary_version": 1, "campaigns": [c], "runs": runs}


def flat(text):
    """The text on one line: the generated paragraphs are wrapped."""
    return " ".join(text.split())


def figures(s):
    rows, _ = results_table.collect([s])
    return {f["dungeon"]: f for f in results_table.per_dungeon(rows)}


class FiguresTest(unittest.TestCase):
    def test_fixture_rows(self):
        f = figures(fixture())
        self.assertEqual(sorted(f), ["Deadmines", "Ragefire Chasm", "Shadowfang Keep"])
        dm = f["Deadmines"]
        self.assertEqual((dm["started"], dm["full"]), (6, 4))
        self.assertAlmostEqual(dm["minutes"], 37.0)               # median of 9, 35, 36, 38, 41.5, 45
        self.assertAlmostEqual(dm["wipes"], 7 / 6)
        self.assertAlmostEqual(dm["deaths"], 29 / 6)
        self.assertAlmostEqual(dm["cc"], 28 / 48)                 # landed / marked over the runs with marks

    def test_unknown_result_is_started_and_not_full(self):
        sfk = figures(fixture())["Shadowfang Keep"]
        self.assertEqual((sfk["started"], sfk["full"]), (6, 3))   # two of the six are unknown
        # minutes, wipes and deaths leave the two unknown runs out: four runs with a result
        self.assertAlmostEqual(sfk["wipes"], (0 + 1 + 3 + 0) / 4)

    def test_only_unknown_runs_have_no_figures(self):
        f = figures(summary([run("1", result="UNKNOWN"), run("2", result="UNKNOWN")]))["Deadmines"]
        self.assertEqual((f["started"], f["full"], f["minutes"], f["wipes"], f["deaths"], f["cc"]),
                         (2, 0, None, None, None, None))
        text = results_table.render([summary([run("1", result="UNKNOWN")])])
        self.assertIn("| Deadmines | 1 | 0 | 0% | - | - | - | - |", text)

    def test_an_excluded_run_is_not_a_run_of_the_table(self):
        # ended by the server: not started, not full, no minutes - and the text says so
        f = figures(summary([run("1"), run("2", result="EXCLUDED", minutes=3, wipes=5, deaths=5)]))["Deadmines"]
        self.assertEqual((f["started"], f["full"], f["wipes"], f["deaths"]), (1, 1, 0, 0))
        self.assertAlmostEqual(f["minutes"], 30.0)
        text = flat(results_table.render([summary([run("1"), run("2", result="EXCLUDED")])]))
        self.assertIn("| Deadmines | 1 | 1 | 100% |", text)
        self.assertIn("1 run was ended by the server", text)
        # a dungeon with nothing but excluded runs has no row
        only = results_table.per_dungeon(results_table.collect([summary([run("1", result="EXCLUDED")])])[0])
        self.assertEqual(only, [])
        # no excluded run: the text is the one it always was
        self.assertNotIn("ended by the server", flat(results_table.render([summary([run("1")])])))

    def test_no_crowd_control_marks_is_a_dash(self):
        f = figures(summary([run("1", cc=None), run("2", cc={"landed": 0, "moons": 0})]))["Deadmines"]
        self.assertIsNone(f["cc"])

    def test_median_of_even_count_and_dungeon_order(self):
        s = summary([run("1", minutes=10), run("2", minutes=20), run("3", dungeon="deadmines too", minutes=5),
                     run("4", dungeon="Blackfathom Deeps")])
        f = results_table.per_dungeon(results_table.collect([s])[0])
        self.assertEqual([x["dungeon"] for x in f], ["Blackfathom Deeps", "Deadmines", "deadmines too"])
        self.assertAlmostEqual(f[1]["minutes"], 15.0)

    def test_summaries_are_combined_and_a_run_counts_once(self):
        a = summary([run("1"), run("2", result="PARTIAL")])
        b = summary([run("2", result="PARTIAL"), run("3")], campaign_id="camp-y")
        rows, campaigns = results_table.collect([a, b])
        self.assertEqual([r["run_id"] for r in rows], ["1", "2", "3"])
        self.assertEqual(len(campaigns), 2)
        self.assertEqual(results_table.collect([a, a])[0], results_table.collect([a])[0])

    def test_no_runs_is_an_error(self):
        with self.assertRaises(ResultsError):
            results_table.render([summary([])])


class TextTest(unittest.TestCase):
    def test_fixture_text(self):
        raw = results_table.render([fixture()])
        text = flat(raw)
        self.assertTrue(raw.startswith(BEGIN + "\n") and raw.endswith(END + "\n"))
        self.assertIn("| Deadmines | 6 | 4 | 67% | 37.0 | 1.17 | 4.83 | 58% |", text)
        self.assertIn("AzerothCore `012345678`", text)
        self.assertIn("mod-playerbots `ba9876543`", text)
        self.assertIn("Dungeon Lead 0.17.0-alpha", text)
        self.assertIn("warrior tank, priest healer", text)
        self.assertIn("Up to 12 parties ran at the same time.", text)
        # one line of the table per dungeon, in name order
        names = [line.split("|")[1].strip() for line in raw.splitlines() if line.startswith("| ")][1:]
        self.assertEqual(names, ["Deadmines", "Ragefire Chasm", "Shadowfang Keep"])

    def test_no_ids_in_the_text(self):
        s = fixture()
        s["inputs"] = ["campaigns/camp-a"]
        text = results_table.render([s])
        for needle in ("camp-a", "run-0", "ctx-a", "abc1234", "campaigns/", "bot5-wtank", "2000", "2026"):
            self.assertNotIn(needle, text)

    def test_unrecorded_facts_are_said_so(self):
        s = summary([run("1", context=None, profile=None)], module_version=None, parallelism=None,
                    validation_profile=None)
        text = flat(results_table.render([s]))
        self.assertIn("AzerothCore (revision not recorded)", text)
        self.assertIn("mod-playerbots (revision not recorded)", text)
        self.assertIn("Dungeon Lead (version not recorded)", text)
        self.assertIn("How many parties ran at the same time is not recorded.", text)
        self.assertIn("a party that the summaries do not name", text)

    def test_incomplete_context_is_not_stated(self):
        ctx = {"core_sha": "ffffffffffff", "playerbots_sha": "eeeeeeeeeeee", "incomplete": True}
        text = results_table.render([summary([run("1", context=ctx)])])
        self.assertNotIn("ffffffffffff", text)
        self.assertIn("(revision not recorded)", text)

    def test_unknown_profile_is_named_as_it_is(self):
        text = flat(results_table.render([summary([run("1", profile="p-one")], validation_profile="p-one")]))
        self.assertIn("the party `p-one`", text)

    def test_a_party_set_is_described(self):
        s = summary([run("r1", profile="bot5-party-set-lfg-target-level", party="P2")],
                    validation_profile="bot5-party-set-lfg-target-level")
        text = flat(results_table.render([s]))
        self.assertIn("from a set of parties that take turns", text)
        self.assertNotIn("the party `bot5-party-set", text)

    def test_a_party_set_names_only_the_parties_that_ran(self):
        prof = "bot5-party-set-lfg-target-level"
        s = summary([run("r1", profile=prof, party="P3"), run("r2", profile=prof, party="P1")],
                    validation_profile=prof)
        text = flat(results_table.render([s]))
        self.assertIn("(P1 warrior and priest with warrior, mage and rogue; P3 druid and paladin with druid, "
                      "rogue and priest)", text)
        for absent in ("P2", "P4", "P5", "death knight"):
            self.assertNotIn(absent, text)

    def test_parallelism_of_several_campaigns(self):
        s = summary([run("1")])
        s["campaigns"].append(dict(s["campaigns"][0], campaign_id="camp-y", parallelism=10))
        self.assertIn("Between 4 and 10 parties ran at the same time.", flat(results_table.render([s])))

    def test_mixed_revisions_versions_and_parties_are_refused(self):
        other_ctx = {"core_sha": "aaaaaaaaaaaa", "playerbots_sha": "ba9876543210", "incomplete": False}
        for what, s in (
                ("AzerothCore", summary([run("1"), run("2", context=other_ctx)])),
                ("module version", summary([run("1")], module_version="0.16.0-alpha")),
                ("party", summary([run("1"), run("2", profile="p-two")]))):
            if what == "module version":
                s["campaigns"].append(dict(s["campaigns"][0], module_version="0.17.0-alpha"))
            with self.subTest(what), self.assertRaises(ResultsError) as cm:
                results_table.render([s])
            self.assertIn(what, str(cm.exception))


class RobustnessTest(unittest.TestCase):
    def test_unexpected_result_counts_as_unknown(self):
        f = figures(summary([run("1"), run("2", result="RUNNING", duration_ms=None, wipes=None, deaths=None),
                             run("3", result="")]))["Deadmines"]
        self.assertEqual((f["started"], f["full"]), (3, 1))
        self.assertAlmostEqual(f["minutes"], 30.0)                 # only run 1 has a known result

    def test_dungeons_are_grouped_by_lfg_id_and_name(self):
        s = summary([run("1", lfg_id=6), run("2", lfg_id=7), run("3", lfg_id=7)])
        f = results_table.per_dungeon(results_table.collect([s])[0])
        self.assertEqual([(x["dungeon"], x["started"]) for x in f],
                         [("Deadmines (LFG 6)", 1), ("Deadmines (LFG 7)", 2)])

    def test_different_module_builds_are_refused(self):
        s = summary([run("1"), run("2", module_sha="def5678")])
        with self.assertRaises(ResultsError) as cm:
            results_table.render([s])
        self.assertIn("module build", str(cm.exception))

    def test_module_build_may_come_from_the_context(self):
        ctx = {"core_sha": "0123456789ab", "playerbots_sha": "ba9876543210", "incomplete": False,
               "module_sha": "def5678"}
        s = summary([run("1"), run("2", module_sha=None, context=ctx)])
        with self.assertRaises(ResultsError):
            results_table.render([s])

    def test_malformed_summaries_are_errors_not_crashes(self):
        good = run("1")
        cases = {
            "no run_id": {k: v for k, v in good.items() if k != "run_id"},
            "no result": {k: v for k, v in good.items() if k != "result"},
            "no duration": {k: v for k, v in good.items() if k != "duration_ms"},
            "no wipes": {k: v for k, v in good.items() if k != "wipes"},
            "no deaths": dict(good, deaths=None),
            "text wipes": dict(good, wipes="2"),
            "cc without moons": dict(good, cc={"landed": 1}),
            "a run that is no object": "run",
        }
        for name, bad in cases.items():
            with self.subTest(name), self.assertRaises(ResultsError):
                results_table.load_summary(self.write(summary([bad])))
        for bad_parallel in ("4", 4.5, True):
            with self.subTest(bad_parallel), self.assertRaises(ResultsError):
                results_table.load_summary(self.write(summary([good], parallelism=bad_parallel)))
        # a run with an unknown result needs no figures
        results_table.load_summary(self.write(summary([{"run_id": "9", "result": "UNKNOWN"}])))

    def write(self, s):
        d = tempfile.mkdtemp()
        self.addCleanup(lambda: __import__("shutil").rmtree(d, ignore_errors=True))
        path = os.path.join(d, "summary.json")
        with open(path, "w", encoding="utf-8") as f:
            json.dump(s, f)
        return path

    def test_main_exits_2_on_malformed_input_also_with_check(self):
        bad = self.write(summary([dict(run("1"), wipes=None)]))
        with tempfile.TemporaryDirectory() as d:
            target = Path(d, "t.md")
            target.write_text(f"{BEGIN}\n{END}\n", encoding="utf-8")
            for extra in ((), ("--check",)):
                out, err = io.StringIO(), io.StringIO()
                with redirect_stdout(out), redirect_stderr(err):
                    code = results_table.main([bad, "--target", str(target), *extra])
                self.assertEqual(code, 2)
                self.assertIn("wipes", err.getvalue())

    def test_nothing_is_written_when_a_later_target_fails(self):
        good = self.write(summary([run("1")]))
        with tempfile.TemporaryDirectory() as d:
            first, second = Path(d, "a.md"), Path(d, "b.md")
            first.write_text(f"{BEGIN}\n{END}\n", encoding="utf-8")
            second.write_text("no markers\n", encoding="utf-8")
            out, err = io.StringIO(), io.StringIO()
            with redirect_stdout(out), redirect_stderr(err):
                code = results_table.main([good, "--target", str(first), "--target", str(second)])
            self.assertEqual(code, 2)
            self.assertEqual(first.read_text(encoding="utf-8"), f"{BEGIN}\n{END}\n")


class RegionTest(unittest.TestCase):
    TEXT = f"# Title\n\nintro\n\n{BEGIN}\nold\n{END}\n\n## After\n"

    def test_replaces_only_the_region(self):
        region = f"{BEGIN}\nnew\n{END}\n"
        out = results_table.replace_region(self.TEXT, region, "f")
        self.assertEqual(out, f"# Title\n\nintro\n\n{BEGIN}\nnew\n{END}\n\n## After\n")
        self.assertEqual(results_table.replace_region(out, region, "f"), out)

    def test_markers_must_be_there_once_and_in_order(self):
        region = f"{BEGIN}\nnew\n{END}\n"
        for text in ("no markers\n", f"{BEGIN}\n", f"{BEGIN}\n{END}\n{BEGIN}\n{END}\n", f"{END}\n{BEGIN}\n"):
            with self.subTest(text), self.assertRaises(ResultsError):
                results_table.replace_region(text, region, "f")


class CommandTest(unittest.TestCase):
    def run_main(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            code = results_table.main([str(a) for a in args])
        return code, out.getvalue(), err.getvalue()

    def test_update_then_check(self):
        with tempfile.TemporaryDirectory() as d:
            a, b = Path(d, "a.md"), Path(d, "b.md")
            a.write_text(f"# A\n\n{BEGIN}\n{END}\n\ntail\n", encoding="utf-8")
            b.write_text(f"# B\n{BEGIN}\nstale\n{END}\n", encoding="utf-8")
            before = a.read_text(encoding="utf-8")
            args = (FIXTURE, "--target", a, "--target", b)
            code, _, err = self.run_main(*args, "--check")
            self.assertEqual(code, 1)
            self.assertIn("out of date", err)
            self.assertEqual(a.read_text(encoding="utf-8"), before)          # --check changes nothing
            code, out, _ = self.run_main(*args)
            self.assertEqual(code, 0)
            self.assertEqual(out.count("updated"), 2)
            self.assertEqual(self.run_main(*args, "--check")[0], 0)
            self.assertEqual(self.run_main(*args)[1], "")                      # nothing to update
            text = a.read_text(encoding="utf-8")
            self.assertTrue(text.startswith("# A\n\n") and text.endswith(f"{END}\n\ntail\n"))
            self.assertIn("| Deadmines |", text)
            self.assertEqual(results_table.render([fixture()]).strip(), text[text.index(BEGIN):text.index(END) + len(END)])

    def test_errors_exit_2(self):
        with tempfile.TemporaryDirectory() as d:
            plain = Path(d, "plain.md")
            plain.write_text("no markers\n", encoding="utf-8")
            bad = Path(d, "bad.json")
            bad.write_text(json.dumps({"summary_version": 9}), encoding="utf-8")
            code, _, err = self.run_main(FIXTURE, "--target", plain)
            self.assertEqual(code, 2)
            self.assertIn("results:begin", err)
            self.assertEqual(self.run_main(bad, "--target", plain)[0], 2)
            self.assertEqual(self.run_main(Path(d, "missing.json"), "--target", plain)[0], 2)

    def test_fixture_is_not_changed_by_reading(self):
        before = copy.deepcopy(fixture())
        results_table.render([fixture()])
        self.assertEqual(fixture(), before)


class RepositoryTest(unittest.TestCase):
    def test_both_documents_carry_the_same_region(self):
        regions = []
        for name in results_table.DEFAULT_TARGETS:
            text = (ROOT / name).read_text(encoding="utf-8")
            self.assertEqual((text.count(BEGIN), text.count(END)), (1, 1), name)
            regions.append(text[text.index(BEGIN):text.index(END) + len(END)])
        self.assertEqual(regions[0], regions[1])


class SummaryParallelismTest(unittest.TestCase):
    def test_summary_carries_the_campaign_parallelism(self):
        from tools.run_replay import summary
        with tempfile.TemporaryDirectory() as d:
            cdir = os.path.join(d, "campaigns", "camp-a")
            os.makedirs(os.path.join(cdir, "runs"))
            with open(os.path.join(cdir, "index.json"), "w", encoding="utf-8") as f:
                json.dump({"campaign_id": "camp-a", "parallelism": 7, "module_version": "0.17.0-alpha"}, f)
            (c,) = summary.build([cdir])["campaigns"]
            self.assertEqual((c["parallelism"], c["module_version"]), (7, "0.17.0-alpha"))


if __name__ == "__main__":
    unittest.main()
