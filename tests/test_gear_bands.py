"""Tests for tools/gearbands and tools/gen_gear_bands.py: the band rule on synthetic items, loot chances, the tiers and
the file written."""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from tools import gen_gear_bands as G  # noqa: E402
from tools.gearbands import rules as R, sources as S  # noqa: E402


def item(entry, slot_kind, quality=2, ilevel=20, req=15, stats=None, subclass=1, item_class=4, source=("loot", "x", "", 0),
         armor=0, dps=0.0, allowable=-1):
    return {"entry": entry, "name": f"item{entry}", "item_class": item_class, "subclass": subclass, "slot_kind": slot_kind,
            "quality": quality, "ilevel": ilevel, "req_level": req, "stats": stats or {"int": 5}, "armor": armor, "dps": dps,
            "allowable_class": allowable, "sources": [source]}


class Rules(unittest.TestCase):
    def outfit(self, items, cid=5, role="healer", level=20, rule=None):
        rule = rule or R.RULE
        by_slot = R.candidates(items, cid, role, level, rule)
        return R.select_outfit(by_slot, cid, role, level, rule)

    def test_best_green_per_slot_and_the_window(self):
        items = [item(1, "head", stats={"int": 5}), item(2, "head", stats={"int": 9}),
                 item(3, "head", stats={"int": 99}, ilevel=40),            # above the window
                 item(4, "head", stats={"int": 99}, req=25),               # above the level
                 item(5, "head", stats={"int": 99}, quality=4),            # epic
                 item(6, "head", stats={"int": 99}, quality=7),            # heirloom
                 item(7, "head", stats={"int": 99}, ilevel=5)]             # outgrown
        out = self.outfit(items)
        self.assertEqual([i["entry"] for i, _ in out["head"]], [2])

    def test_blue_only_in_the_budget_and_where_it_wins(self):
        items = []
        for n, slot in enumerate(("head", "neck", "shoulder", "back", "chest", "wrist")):
            items.append(item(10 + n, slot, stats={"int": 10}))
            items.append(item(20 + n, slot, quality=3, stats={"int": 10 + 2 * (n + 1)}))  # a growing gain
        out = self.outfit(items)
        blue = sorted(s for s, v in out.items() if v[0][0]["quality"] == 3)
        self.assertEqual(len(blue), R.RULE["max_blue"])
        self.assertEqual(blue, sorted(["wrist", "chest", "back", "shoulder"]))  # the biggest gains

    def test_a_small_gain_stays_green_but_a_missing_green_takes_the_blue(self):
        items = [item(1, "head", stats={"int": 10}), item(2, "head", quality=3, stats={"int": 11}),
                 item(3, "neck", quality=3, stats={"int": 4})]
        out = self.outfit(items)
        self.assertEqual(out["head"][0][0]["entry"], 1)
        self.assertEqual(out["neck"][0][0]["entry"], 3)

    def test_the_class_wears_its_armor_and_wields_its_weapons(self):
        plate = item(1, "chest", subclass=R.A_PLATE, stats={"sta": 20})
        mail = item(2, "chest", subclass=R.A_MAIL, stats={"sta": 5})
        cloth = item(3, "chest", subclass=R.A_CLOTH, stats={"sta": 4})
        self.assertEqual(self.outfit([plate, mail, cloth], 1, "tank", 20)["chest"][0][0]["entry"], 2)   # no plate before 40
        self.assertEqual(self.outfit([plate, mail, cloth], 5, "healer", 20)["chest"][0][0]["entry"], 3)  # a priest: cloth only
        sword = item(4, "1h", subclass=R.W_SWORD1, item_class=2, stats={"sta": 5}, dps=10)
        mace = item(5, "1h", subclass=R.W_MACE1, item_class=2, stats={"sta": 5}, dps=5)
        self.assertEqual(self.outfit([sword, mace], 5, "healer", 20)["mainhand"][0][0]["entry"], 5)  # priests: no swords
        self.assertEqual(self.outfit([sword, mace], 1, "tank", 20)["mainhand"][0][0]["entry"], 4)

    def test_class_restricted_items(self):
        only_mage = item(1, "head", allowable=1 << 7, stats={"int": 50})
        other = item(2, "head", stats={"int": 5})
        self.assertEqual(self.outfit([only_mage, other], 5)["head"][0][0]["entry"], 2)
        self.assertEqual(self.outfit([only_mage, other], 8, "caster")["head"][0][0]["entry"], 1)

    def test_a_quest_for_another_class_is_no_source(self):
        quest = item(1, "head", stats={"int": 50}, source=("quest", "q", "", 1 << 0))  # a warrior quest
        self.assertEqual(self.outfit([quest], 5), {})

    def test_tank_gear_and_weapon_choice(self):
        shield = item(1, "shield", subclass=R.A_SHIELD, stats={"sta": 5, "block": 3})
        held = item(2, "held", subclass=R.A_MISC, stats={"int": 9})
        sword = item(3, "1h", subclass=R.W_SWORD1, item_class=2, stats={"sta": 3}, dps=8)
        out = self.outfit([shield, held, sword], 1, "tank", 20)
        self.assertEqual(out["offhand"][0][0]["entry"], 1)
        two = item(4, "2h", subclass=R.W_AXE2, item_class=2, stats={"str": 9}, dps=14)
        out = self.outfit([two, sword], 1, "melee", 20)
        self.assertEqual(out["mainhand"][0][0]["entry"], 4)
        self.assertNotIn("offhand", out)

    def test_the_off_hand_is_never_the_item_of_the_main_hand(self):
        best = item(1, "1h", subclass=R.W_DAGGER, item_class=2, stats={"agi": 9}, dps=12)
        other = item(2, "1h", subclass=R.W_DAGGER, item_class=2, stats={"agi": 5}, dps=6)
        out = self.outfit([best, other], 4, "melee", 20)
        self.assertEqual(out["mainhand"][0][0]["entry"], 1)
        self.assertEqual(out["offhand"][0][0]["entry"], 2)
        out = self.outfit([best], 4, "melee", 20)  # one dagger is one weapon
        self.assertEqual(out["mainhand"][0][0]["entry"], 1)
        self.assertNotIn("offhand", out)

    def test_a_warrior_tank_gets_a_ranged_pull_tool(self):
        bow = item(1, "ranged", subclass=R.W_BOW, item_class=2, stats={"agi": 3}, dps=9)
        wand = item(2, "ranged", subclass=R.W_WAND, item_class=2, stats={"int": 3}, dps=9)
        out = self.outfit([bow, wand], 1, "tank", 20)
        self.assertEqual(out["ranged"][0][0]["entry"], 1)
        self.assertEqual(self.outfit([bow, wand], 5, "healer", 20)["ranged"][0][0]["entry"], 2)

    def test_crafts_come_from_at_most_two_trade_skills(self):
        items = []
        for n, (slot, prof) in enumerate((("head", "tailoring"), ("neck", "blacksmithing"), ("shoulder", "engineering"),
                                          ("back", "tailoring"))):
            items.append(item(10 + n, slot, stats={"int": 10 + n}, source=("craft", "c", prof, 0)))
        out = self.outfit(items)
        profs = {s[2] for pairs in out.values() for _, s in pairs if s[0] == "craft"}
        self.assertLessEqual(len(profs), R.RULE["max_professions"])
        self.assertIn("tailoring", profs)

    def test_a_craft_is_the_last_resort_for_an_item_that_has_other_sources(self):
        it = item(1, "head", source=("craft", "c", "tailoring", 0))
        it["sources"].append(("loot", "boss", "", 0))
        out = self.outfit([it])
        self.assertEqual(out["head"][0][1][0], "loot")

    def test_rings_and_trinkets_come_in_twos(self):
        items = [item(i, "finger", stats={"int": i}) for i in (1, 2, 3)]
        out = self.outfit(items)
        self.assertEqual([i["entry"] for i, _ in out["finger"]], [3, 2])

    def test_items_that_give_the_role_nothing_are_left_out(self):
        self.assertEqual(self.outfit([item(1, "trinket", stats={"str": 9})], 5, "healer"), {})

    def test_stat_scores_follow_the_role(self):
        it = item(1, "chest", stats={"int": 10, "sta": 10, "spi": 10, "def": 10, "heal": 10})
        self.assertGreater(R.score_item(it, 5, "healer", 20), R.score_item(it, 1, "melee", 20))
        self.assertGreater(R.score_item(it, 1, "tank", 20), R.score_item(it, 8, "caster", 20))
        eq = item(2, "chest", stats={"crit_pct": 1})
        self.assertGreater(R.score_item(eq, 8, "caster"), 0)

    def test_the_role_table(self):
        self.assertEqual(set(R.CLASS_ROLES[11]), {"tank", "healer", "melee", "caster"})
        self.assertEqual(R.CLASS_ROLES[3], ("hunter",))
        self.assertEqual(R.best_armor_type(7, 25), R.A_LEATHER)
        self.assertEqual(R.best_armor_type(7, 40), R.A_MAIL)
        self.assertEqual(R.best_armor_type(1, 25), R.A_MAIL)
        self.assertEqual(R.best_armor_type(1, 40), R.A_PLATE)


class Sources(unittest.TestCase):
    def test_loot_chances(self):
        templates = {1: [(100, 0, 20.0, 0, 0, 1, 1, 1), (101, 0, 0.0, 1, 0, 1, 1, 1), (102, 0, 0.0, 1, 0, 1, 1, 1),
                         (103, 0, 0.0, 2, 0, 1, 1, 1), (104, 0, 50.0, 0, 1, 1, 1, 1),   # a quest item
                         (105, 0, 30.0, 0, 0, 2, 1, 1),                                   # a hard mode drop
                         (0, 77, 100.0, 0, 0, 1, 1, 1)]}
        refs = {77: [(200, 0, 0.0, 1, 0, 1, 1, 1), (201, 0, 0.0, 1, 0, 1, 1, 1), (202, 0, 0.0, 1, 0, 1, 1, 1),
                     (203, 0, 0.0, 1, 0, 1, 1, 1)]}
        p = S.expand_loot(1, templates, refs)
        self.assertAlmostEqual(p[100], 0.2)
        self.assertAlmostEqual(p[101], 0.5)   # a group shares its chance
        self.assertAlmostEqual(p[103], 1.0)
        self.assertAlmostEqual(p[200], 0.25)
        self.assertNotIn(104, p)
        self.assertNotIn(105, p)

    def test_explicit_chances_of_a_group_come_first(self):
        templates = {1: [(1, 0, 40.0, 1, 0, 1, 1, 1), (2, 0, 0.0, 1, 0, 1, 1, 1), (3, 0, 0.0, 1, 0, 1, 1, 1)]}
        p = S.expand_loot(1, templates, {})
        self.assertAlmostEqual(p[1], 0.4)
        self.assertAlmostEqual(p[2], 0.3)

    def test_max_skill(self):
        self.assertEqual([S.max_skill(l) for l in (5, 15, 20, 25, 40)], [50, 150, 200, 225, 300])

    def test_item_ok_leaves_out_what_a_player_cannot_get(self):
        base = dict(quality=2, slot_kind="head", item_class=4, name="A Hood", flags=0, flags_extra=0, holiday=0, honor=0,
                    rep=0, scaling=0, random=0, area=0, req_spell=0, req_skill=0, allowable_race=-1)
        self.assertTrue(S.item_ok(dict(base)))
        for key, value in (("quality", 4), ("quality", 7), ("honor", 1), ("rep", 5), ("holiday", 1), ("random", 3),
                           ("scaling", 2), ("flags_extra", 1), ("flags_extra", 2), ("req_skill", 164),
                           ("name", "Monster - Staff"), ("allowable_race", 1), ("flags", 0x10)):
            self.assertFalse(S.item_ok(dict(base, **{key: value})), (key, value))


class Generator(unittest.TestCase):
    def test_tiers_of_a_dungeon(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "lfg.tsv")
            open(path, "w").write("id\tname\tminL\tmaxL\tmap\tdiff\ttype\texp\tgroup\n6\tDeadmines\t15\t25\t36\t0\t1\t0\t1\n"
                                  "8\tShadowfang Keep\t16\t26\t33\t0\t1\t0\t1\n")
            self.assertEqual(G.tiers_of({6}, None, path), [15, 20, 25])
            self.assertEqual(G.tiers_of({6, 8}, None, path), [15, 16, 20, 21, 25, 26])
            self.assertEqual(G.tiers_of({6}, [25, 15], path), [15, 25])
            self.assertEqual(G.finder_dungeons(path), {36: (15, "Deadmines"), 33: (16, "Shadowfang Keep")})

    def test_the_file_has_the_rule_and_rows_the_module_reads(self):
        items = {20: [item(1, "head", stats={"int": 9}), item(2, "chest", quality=3, stats={"int": 9}, ilevel=22)]}
        rows, cov = G.build(items, [20], R.RULE)
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "bands.tsv")
            G.write_file(path, rows, [20], cov, R.RULE, 1.0)
            text = open(path).read()
        self.assertIn("#tier\t20\t12\t26\t4\t", text)
        self.assertIn("The rule", text)
        data = [l.split("\t") for l in text.splitlines() if not l.startswith("#")]
        self.assertEqual(data[0][:6], ["class", "role", "tier", "slot", "rank", "pick"])
        priest = [r for r in data[1:] if r[0] == "priest" and r[1] == "healer"]
        self.assertEqual({(r[3], r[6]) for r in priest if r[5] == "1"}, {("head", "1"), ("chest", "2")})
        self.assertTrue(all(len(r) == 14 for r in data))

    def test_a_class_below_its_first_level_has_no_rows(self):
        rows, cov = G.build({20: [item(1, "head")]}, [20], R.RULE)
        self.assertFalse([r for r in rows if r[0] == "death_knight"])
        self.assertNotIn((6, "tank", 20), cov)


DATA = os.path.join(os.path.dirname(__file__), "..", "data")


def committed(name):
    with open(os.path.join(DATA, name)) as f:
        lines = f.read().splitlines()
    tiers = [l.split("\t") for l in lines if l.startswith("#tier")]
    rows = [l.split("\t") for l in lines if l.strip() and not l.startswith("#")][1:]
    return tiers, rows


class CommittedFile(unittest.TestCase):
    def test_no_item_is_twice_in_one_outfit(self):
        for name in ("gear_bands.tsv", "gear_bands_t17.tsv"):
            seen = {}
            for r in committed(name)[1]:
                if r[5] != "1":
                    continue
                key = (r[0], r[1], r[2], r[6])
                self.assertNotIn(key, seen, f"{name}: {r[7]} is picked for {seen.get(key)} and {r[3]}")
                seen[key] = r[3]

    def test_the_tier_17_file_differs_from_the_main_file_in_its_lowest_tier_only(self):
        (tiers15, rows15), (tiers17, rows17) = committed("gear_bands.tsv"), committed("gear_bands_t17.tsv")
        self.assertEqual([t[1] for t in tiers15], ["15", "20", "25"])
        self.assertEqual([t[1] for t in tiers17], ["17", "20", "25"])
        self.assertEqual(tiers15[1:], tiers17[1:])
        self.assertEqual([r for r in rows15 if r[2] in ("20", "25")], [r for r in rows17 if r[2] in ("20", "25")])
        self.assertTrue([r for r in rows17 if r[2] == "17"] and not [r for r in rows17 if r[2] == "15"])
        # the window of the item levels of a tier is [tier - 8, tier + 6] (the rule)
        self.assertEqual(tuple(tiers17[0][1:4]), ("17", "9", "23"))
        for r in rows17:
            if r[2] == "17":
                self.assertLessEqual(int(r[9]), 17)  # required level
                self.assertTrue(9 <= int(r[8]) <= 23, r)


if __name__ == "__main__":
    unittest.main()
