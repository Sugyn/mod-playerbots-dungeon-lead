"""The capability table (data/capabilities.tsv): its shape, the rules it was built by, and the edge cases a plan must not
get wrong. No server needed: the table is the reviewable output of tools/gen_capabilities.py."""
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from tools.capabilities import plan as PLAN, table as T  # noqa: E402

TABLE = T.load()
CLASSES = ("warrior", "paladin", "hunter", "rogue", "priest", "death_knight", "shaman", "mage", "warlock", "druid")
CATEGORIES = {"cc", "interrupt", "silence", "stun", "fear", "root_snare", "ranged_pull", "taunt", "dispel", "aoe", "heal",
              "resurrection"}
CC_TYPES = {"humanoid", "beast", "undead", "demon", "elemental", "dragonkin", "any"}


def levels(ranges):
    return {lv for lo, hi in T.parse_ranges(ranges) for lv in range(lo, hi + 1)}


def rows_of(cls, spell):
    return [r for r in TABLE.rows if r.cls == cls and r.spell == spell]


class Shape(unittest.TestCase):
    def test_every_class_and_category(self):
        for cls in CLASSES:
            have = {r.category for r in TABLE.rows if r.cls == cls}
            self.assertTrue(have <= CATEGORIES, (cls, have - CATEGORIES))
            self.assertTrue({"ranged_pull", "aoe"} <= have, cls)
            if cls in ("paladin", "priest", "shaman", "druid"):
                self.assertTrue({"heal", "resurrection", "dispel"} <= have, cls)

    def test_ranges_are_well_formed(self):
        for r in TABLE.rows:
            for scope in T.SCOPES:
                text = getattr(r, scope)
                for lo, hi in T.parse_ranges(text):
                    self.assertTrue(1 <= lo <= hi <= 80, (r.name, scope, text))
            self.assertTrue(r.spec in ("*", "0", "1", "2"), r.spec)

    def test_pool_is_within_pool_any(self):
        for r in TABLE.rows:
            self.assertLessEqual(levels(r.pool), levels(r.pool_any), (r.cls, r.name, r.spell))

    def test_cc_names_a_creature_type_and_a_kind(self):
        for r in TABLE.rows:
            if r.category == "cc":
                self.assertTrue(r.subtype in CC_TYPES or r.subtype in ("giant", "mechanical"), (r.name, r.subtype))
                self.assertTrue(r.tag, (r.name, "no kind"))

    def test_every_rank_is_a_row_of_its_chain(self):
        ranks = {}
        for r in TABLE.rows:
            ranks.setdefault((r.cls, r.chain), set()).add(r.rank)
        for (cls, chain), got in ranks.items():
            self.assertEqual(min(got) >= 1, True, (cls, chain))

    def test_no_rows_for_a_spell_twice(self):
        keys = [(r.cls, r.spec, r.category, r.subtype, r.tag, r.spell) for r in TABLE.rows]
        self.assertEqual(len(keys), len(set(keys)))


class EdgeCases(unittest.TestCase):
    """Levels read from the trainer, talent and quest data by the generator; the table says where each came from."""

    def test_no_freezing_trap_before_20(self):
        # Freezing Trap (1499): the hunter trainer's required level is 20, the trap is a CC of any creature type
        for scope in T.SCOPES:
            for tab in range(3):
                for lv in (10, 15, 19):
                    traps = [r for r in TABLE.available("hunter", tab, lv, scope, "cc") if r.tag == "trap"]
                    self.assertEqual(traps, [], (scope, tab, lv))
                self.assertTrue([r for r in TABLE.available("hunter", tab, 20, scope, "cc") if r.spell == 1499], (scope, tab))
        rows = rows_of("hunter", 1499)
        self.assertTrue(rows)
        self.assertTrue(all(r.player_source.startswith("trainer:") and r.player_source.endswith("@20") for r in rows),
                        [r.player_source for r in rows])

    def test_no_banish_before_28(self):
        for scope in T.SCOPES:
            for tab in range(3):
                for lv in (10, 20, 27):
                    self.assertEqual([r for r in TABLE.available("warlock", tab, lv, scope, "cc") if r.tag == "banish"], [])
                self.assertTrue([r for r in TABLE.available("warlock", tab, 28, scope, "cc") if r.tag == "banish"])
        banish = [r for r in TABLE.rows if r.cls == "warlock" and r.spell == 710]
        self.assertEqual({r.subtype for r in banish}, {"demon", "elemental"})
        self.assertTrue(all(r.player_source.endswith("@28") for r in banish))

    def test_bear_faerie_fire_feral_only_from_18(self):
        for lv in range(10, 18):
            for scope in T.SCOPES:
                self.assertFalse([r for r in TABLE.available("druid", 1, lv, scope) if r.spell == 16857], (lv, scope))
        for lv in (18, 19, 25):
            got = [r for r in TABLE.available("druid", 1, lv, "pool") if r.spell == 16857]
            self.assertTrue(got, lv)
            self.assertIn("form:", got[0].needs)
            self.assertIn("bear_form", got[0].needs)
        self.assertEqual(TABLE.first_level("druid", 1, 16857), 18)

    def test_hand_of_reckoning_from_16(self):
        for tab in range(3):
            self.assertEqual(TABLE.first_level("paladin", tab, 62124), 16)
            self.assertFalse([r for r in TABLE.available("paladin", tab, 15, "pool", "taunt")])
            self.assertTrue([r for r in TABLE.available("paladin", tab, 16, "pool", "taunt")])

    def test_taunts_the_factory_gives_at_10(self):
        # a pool warrior and a pool bear get Taunt and Growl from the factory; a player's comes from a class quest
        for lv, have in ((9, False), (10, True)):
            self.assertEqual(bool([r for r in TABLE.available("warrior", 2, lv, "pool", "taunt") if r.spell == 355]), have)
            self.assertEqual(bool([r for r in TABLE.available("druid", 1, lv, "pool", "taunt") if r.spell == 6795]), have)
        row = [r for r in rows_of("warrior", 355) if r.category == "taunt"][0]
        self.assertTrue(row.player_source.startswith("quest:"), row.player_source)
        self.assertEqual(row.pool_source, "factory")

    def test_the_warrior_taunts_with_taunt_not_mocking_blow(self):
        need = {"category": "taunt", "subtype": "single"}
        for lv in (16, 40, 80):
            self.assertEqual(PLAN.pick(TABLE, 1, 2, lv, need).spell, 355)
        # a taunt that wants a melee weapon is the weaker pick, nothing more
        mocking = [r for r in rows_of("warrior", 694) if r.category == "taunt"][0]
        self.assertIn("melee_weapon", mocking.needs)

    def test_death_grip_is_a_taunt_from_55(self):
        rows = [r for r in rows_of("death_knight", 49576) if r.category == "taunt"]
        self.assertEqual(len(rows), 1)
        self.assertEqual(rows[0].subtype, "single")
        for scope in (rows[0].player, rows[0].pool, rows[0].pool_any):
            self.assertEqual(levels(scope), set(range(55, 81)))

    def test_the_level_up_module_gives_spells_only_to_pool_any(self):
        # the module learns a spell at its base level, which a trainer teaches a level later: possible, never guaranteed
        row = [r for r in rows_of("hunter", 25294) if r.category == "aoe"][0]
        self.assertEqual(levels(row.pool), set(range(61, 81)))
        self.assertEqual(levels(row.pool_any), set(range(60, 81)))
        self.assertIn("learn_spells", row.pool_source)
        cure = [r for r in TABLE.rows if r.cls == "druid" and r.name == "Cure Poison"][0]
        self.assertEqual(cure.pool_source, "learn_spells")
        self.assertEqual(cure.pool, "-")
        self.assertEqual(levels(cure.pool_any), set(range(14, 81)))
        for r in TABLE.rows:
            if "learn_spells" in r.pool_source:
                self.assertTrue(levels(r.pool_any) - levels(r.pool), r.name)

    def test_quest_only_spells_are_not_in_the_pool(self):
        # Cure Poison is a druid quest reward: a player has it, no pool bot does
        rows = [r for r in TABLE.rows if r.cls == "druid" and r.name == "Cure Poison"]
        self.assertTrue(rows)
        for r in rows:
            self.assertTrue(r.player_source.startswith("quest:"), r.player_source)
            self.assertEqual(r.pool, "-")

    def test_polymorph_and_sap_levels(self):
        poly = [r for r in TABLE.rows if r.cls == "mage" and r.tag == "polymorph" and r.subtype == "humanoid"]
        self.assertEqual(min(min(levels(r.pool)) for r in poly if r.pool != "-"), 8)
        sap = [r for r in TABLE.rows if r.cls == "rogue" and r.tag == "sap"]
        self.assertTrue(sap)
        self.assertEqual(min(min(levels(r.player)) for r in sap), 10)

    def test_a_talent_comes_no_earlier_than_its_row_allows(self):
        # a talent of row n needs 5n points in the tree, and the first point comes at 10: row 4 not before 10 + 20
        for r in TABLE.rows:
            for source in (r.player_source, r.pool_source):
                if source.startswith("talent:"):
                    tab, row, _col = source[len("talent:"):].split(".")
                    scope = r.player if source == r.player_source else r.pool_any
                    if scope == "-":
                        continue
                    self.assertGreaterEqual(min(levels(scope)), 10 + 5 * int(row), (r.cls, r.name, source, scope))

    def test_pool_talents_follow_the_level_points(self):
        # Silencing Shot is a Marksmanship talent six rows down: no pool hunter has it before level 50
        rows = [r for r in TABLE.rows if r.cls == "hunter" and r.spell == 34490]
        self.assertTrue(rows)
        for r in rows:
            if r.pool_any != "-":
                self.assertGreaterEqual(min(levels(r.pool_any)), 50)

    def test_traps_and_scare_beast(self):
        scare = [r for r in TABLE.rows if r.cls == "hunter" and r.tag == "scare_beast"]
        self.assertTrue(scare and all(r.subtype == "beast" for r in scare if r.category == "cc"))
        self.assertEqual(TABLE.first_level("hunter", 0, 1513), 14)

    def test_cc_by_type_at_deadmines_levels(self):
        # at 15, 20 and 25 the humanoid control a party can have: polymorph, sap, trap (20), shackle is undead only
        def kinds(cls, tab, lv, scope="player"):
            return {r.tag for r in TABLE.available(cls, tab, lv, scope, "cc") if r.subtype in ("humanoid", "any")}
        self.assertIn("polymorph", kinds("mage", 0, 15))
        self.assertIn("sap", kinds("rogue", 0, 15))
        self.assertNotIn("trap", kinds("hunter", 0, 15))
        self.assertIn("trap", kinds("hunter", 0, 20))
        self.assertNotIn("shackle", kinds("priest", 1, 25))


# ---- the generator's own rules, on synthetic spells and talents (no game data needed) -----------------------------------
from tools.capabilities import categories as CAT, config as CFG, spelldb as D, talents as TAL  # noqa: E402
from tools import gen_capabilities as GEN  # noqa: E402


def spell(spell_id, effects, **kw):
    f = {"id": spell_id, "name": "s%d" % spell_id, "rank": "", "dispel": 0, "mechanic": 0, "attr0": 0, "attr1": 0, "attr2": 0,
         "stances": 0, "stances_not": 0, "creature_types": 0, "cast_ms": 0, "cooldown_ms": 0, "category_cooldown_ms": 0,
         "aura_interrupt": 0, "base_level": 1, "spell_level": 1, "max_level": 0, "power": 0, "range_hostile": 30.0,
         "range_min": 0.0, "totem_items": [], "reagents": [], "equip_class": -1, "equip_subclass": 0, "family": 0,
         "school": 0, "effects": effects}
    f.update(kw)
    return f


def effect(kind, aura=0, target_a=6, target_b=0, mechanic=0, misc=0, trigger=0, chain=0, points=0):
    return {"effect": kind, "aura": aura, "mechanic": mechanic, "target_a": target_a, "target_b": target_b, "misc": misc,
            "trigger": trigger, "chain": chain, "points": points}


class FakeSpells:
    forms = {}

    def __init__(self, spells):
        self.spells = {s["id"]: s for s in spells}

    def get(self, spell_id):
        return self.spells.get(spell_id)

    def stance_names(self, f):
        return []


def kinds(spells, spell_id, cls=8):
    sdb = FakeSpells(spells)
    return {(e.category, e.subtype, e.tag) for e in CAT.classify(sdb, CAT.Expander(sdb), spell_id, cls)}


class Classification(unittest.TestCase):
    def test_stun_interrupt_taunt_root(self):
        stun = spell(1, [effect(D.E_APPLY_AURA, D.A_MOD_STUN, mechanic=D.M_STUN)])
        self.assertIn(("stun", "any", ""), kinds([stun], 1))
        kick = spell(2, [effect(D.E_INTERRUPT_CAST)], range_hostile=5.0)
        self.assertIn(("interrupt", "melee", ""), kinds([kick], 2))
        growl = spell(3, [effect(D.E_APPLY_AURA, D.A_MOD_TAUNT)])
        self.assertIn(("taunt", "single", ""), kinds([growl], 3))
        root = spell(4, [effect(D.E_APPLY_AURA, D.A_MOD_ROOT, mechanic=D.M_ROOT)])
        self.assertIn(("root_snare", "root", ""), kinds([root], 4))

    def test_a_passive_spell_is_nothing(self):
        passive = spell(5, [effect(D.E_APPLY_AURA, D.A_MOD_STUN, mechanic=D.M_STUN)], attr0=D.ATTR0_PASSIVE)
        self.assertEqual(kinds([passive], 5), set())

    def test_the_effect_of_a_triggered_spell_counts(self):
        stun = spell(11, [effect(D.E_APPLY_AURA, D.A_MOD_STUN, mechanic=D.M_STUN)])
        outer = spell(10, [effect(D.E_TRIGGER_SPELL, trigger=11)])
        self.assertIn(("stun", "any", ""), kinds([outer, stun], 10))

    def test_a_ground_area_is_aoe_ground(self):
        tick = spell(21, [effect(D.E_SCHOOL_DAMAGE, target_a=28)])
        rain = spell(20, [effect(D.E_PERSISTENT_AREA_AURA, 23, target_a=18, target_b=28, trigger=21)])
        got = kinds([rain, tick], 20)
        self.assertIn(("aoe", "ground", ""), got)

    def test_a_dispel_names_its_type(self):
        cure = spell(30, [effect(D.E_DISPEL, target_a=21, misc=4)])
        self.assertIn(("dispel", "poison", "friend"), kinds([cure], 30))

    def test_a_heal_over_time_on_a_friend(self):
        hot = spell(40, [effect(D.E_APPLY_AURA, D.A_PERIODIC_HEAL, target_a=21)])
        self.assertIn(("heal", "over_time", ""), kinds([hot], 40))

    def test_a_script_cast_the_dbc_does_not_name_counts(self):
        (cast, (target,)), = CAT.SCRIPT_TRIGGERS.items()
        pull = spell(cast, [effect(D.E_DUMMY)])
        taunt = spell(target, [effect(D.E_APPLY_AURA, D.A_MOD_TAUNT)])
        self.assertIn(("taunt", "single", ""), kinds([pull, taunt], pull["id"], 6))

    def test_a_negative_threat_is_no_taunt(self):
        feint = spell(50, [effect(D.E_THREAT, target_a=6, points=-100)])
        self.assertEqual({k for k in kinds([feint], 50) if k[0] == "taunt"}, set())


class LearnSpellsSource(unittest.TestCase):
    SOURCE = """
    std::set<uint32> m_ignoreSpells = { 1, 2, // a comment 3
        4 };
    std::map<uint32, std::vector<AddSpell>> m_additionalSpells = {
        {16,
            {SPELLFAMILY_SHAMAN, AddSpell{2645}}},
        {60,
            {SPELLFAMILY_DRUID, AddSpell{9}, AddSpell{10}}},
        {70,
            {SPELLFAMILY_SHAMAN, AddSpell{2825, TeamId::TEAM_HORDE}, AddSpell{ 32182 , TeamId::TEAM_ALLIANCE }}},
    };
    """

    def test_the_ignore_list_and_the_added_spells_are_read(self):
        from tools.capabilities import learnspells as LS
        ignored, added = LS.parse_source(self.SOURCE)
        self.assertEqual(ignored, {1, 2, 4})
        self.assertEqual(added, {16: {"SHAMAN": [2645]}, 60: {"DRUID": [9, 10]}, 70: {"SHAMAN": [2825, 32182]}})


class Rules(unittest.TestCase):
    def test_ranges(self):
        self.assertEqual(GEN.ranges({1, 2, 3, 7, 8}), "1-3,7-8")
        self.assertEqual(GEN.ranges(set()), "-")
        self.assertEqual(GEN.ranges({5}), "5")
        self.assertEqual(T.parse_ranges("12-80,63-80"), [(12, 80), (63, 80)])
        self.assertEqual(T.parse_ranges("-"), [])
        self.assertTrue(T.in_ranges(T.parse_ranges("3,10-12"), 11))
        self.assertFalse(T.in_ranges(T.parse_ranges("3,10-12"), 4))

    def test_conf_prefix_and_quotes(self):
        import tempfile
        with tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False) as f:
            f.write('# comment\nPlayerbots.X = 1\nPlayerbots.PremadeSpecLink.1.2.60 = -0-1\nAiPlayerbot.Name = "a b"\n')
        conf = CFG.read_conf(f.name)
        self.assertEqual(conf["PremadeSpecLink.1.2.60"], "-0-1")
        self.assertEqual(conf["Name"], "a b")

    def test_a_talent_row_needs_points_in_its_tree(self):
        tal = TAL.Talents.__new__(TAL.Talents)
        tal.by_id, tal.by_class, tal.tab_class, tal.tab_name = {}, {}, {1: (1, 0)}, {1: "t"}

        def add(tid, row, col, depends=0):
            rec = [tid, 1, row, col, 100 + tid, 0, 0, 0, 0, 0, 0, 0, 0, depends, 0, 0, 0, 0, 0, 1]
            t = TAL.Talent(rec, 0)
            tal.by_id[tid] = t
            tal.by_class.setdefault(1, []).append(t)
        add(1, 0, 0)
        add(2, 1, 0)
        bot = TAL.Bot(tal, 1, 11)       # two points
        bot.learn(2, 0)                 # row 1 needs five points in the tree first
        self.assertEqual(bot.rank, {})
        bot.learn(1, 0)
        self.assertEqual(bot.rank, {1: 1})
        self.assertEqual(TAL.Bot(tal, 1, 9).free, 0)
        self.assertEqual(tal.earliest_level(tal.by_id[2]), 10 - 1 + 5 + 1)


# ---- the plan check: Deadmines needs against the test parties ------------------------------------------------------------
FALLBACKS = {"kill_order", "line_of_sight", "tank_positioning", "none"}
DEADMINES = 6
LEVELS = (15, 17, 20, 25)


class DeadminesPlan(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.needs = PLAN.load_needs(DEADMINES)
        cls.seats = PLAN.party_seats()

    def parties(self, level):
        return [p for p in (1, 2, 3, 4) if level >= PLAN.PARTY_MIN_LEVEL[p]]

    def test_the_seats_are_the_kernels(self):
        self.assertEqual(sorted(self.seats), [1, 2, 3, 4, 5])
        self.assertEqual([(r, c, s) for r, c, s in self.seats[1]],
                         [("tank", 1, 2), ("healer", 5, 1), ("dps", 1, 0), ("dps", 8, PLAN.KEEP_SPEC), ("dps", 4, PLAN.KEEP_SPEC)])
        self.assertTrue(all(len(v) == 5 and v[0][0] == "tank" and v[1][0] == "healer" for v in self.seats.values()))

    def test_the_needs_follow_the_route(self):
        steps = {int(r["step"]) for r in self.needs}
        import csv
        with open(ROOT / "data" / "dungeon_routes.csv", encoding="utf-8", newline="") as f:
            route = {int(r["step"]): r for r in csv.DictReader(f) if int(r["lfg_id"]) == DEADMINES}
        self.assertTrue(steps - {0} <= set(route))
        for step in steps - {0}:
            self.assertNotIn(route[step]["kind"], ("use", "door"))
            self.assertNotEqual(route[step]["entry"], "1", step)  # a path anchor asks nothing of the party
        for step, r in route.items():
            if r["kind"] == "boss":
                self.assertTrue([n for n in self.needs if int(n["step"]) == step and n["category"] == "taunt"], step)
        for n in self.needs:
            self.assertIn(n["fallback"], FALLBACKS)
            self.assertIn(n["severity"], ("must", "want"))
            self.assertTrue(n["because"] or int(n["step"]) == 0)
        cats = {n["category"] for n in self.needs}
        self.assertTrue({"taunt", "heal", "cc", "interrupt", "ranged_pull", "dispel", "resurrection"} <= cats)

    def test_every_need_resolves_or_names_its_fallback(self):
        table = TABLE
        for level in LEVELS:
            for party in self.parties(level):
                for n, seat, row in PLAN.resolve(table, self.needs, self.seats[party], level):
                    if row is None:
                        self.assertEqual(seat, -1)
                        self.assertIn(n["fallback"], FALLBACKS)
                    else:
                        self.assertEqual(row.category, n["category"])
                        first = TABLE.first_level(PLAN.CLASS_NAME[self.seats[party][seat][1]], 0 if self.seats[party][seat][2] < 0
                                                  else self.seats[party][seat][2], row.spell)
                        self.assertLessEqual(first, level, (party, level, row.name))

    def test_the_tank_taunts_and_the_healer_heals_at_every_level(self):
        for level in LEVELS:
            for party in self.parties(level):
                for n, seat, row in PLAN.resolve(TABLE, self.needs, self.seats[party], level):
                    if n["severity"] == "must":
                        self.assertIsNotNone(row, (party, level, n["category"]))
                        self.assertEqual(self.seats[party][seat][0], "tank" if n["category"] == "taunt" else "healer")

    def test_a_low_level_has_no_tool_the_table_says_it_has_not(self):
        # the plan never names a spell the table does not have at the level: at 15 there is no trap, no Hand of Reckoning
        for party in self.parties(15):
            for n, seat, row in PLAN.resolve(TABLE, self.needs, self.seats[party], 15):
                if row is not None:
                    self.assertNotIn(row.spell, (1499, 62124, 710, 16857))
        self.assertEqual(self.parties(15), [1, 4])

    def test_p2_and_p3_have_their_tools_from_16(self):
        res = {(n["category"], n["subtype"]): row for n, _s, row in PLAN.resolve(TABLE, self.needs, self.seats[2], 20)}
        self.assertEqual(res[("taunt", "single")].spell, 62124)
        res3 = {(n["category"], n["subtype"]): row for n, _s, row in PLAN.resolve(TABLE, self.needs, self.seats[3], 20)}
        self.assertEqual(res3[("taunt", "single")].spell, 6795)

    def test_the_fixture_of_the_cpp_tests_is_current(self):
        rows = []
        table = TABLE
        for party in (1, 2, 3, 4):
            for level in LEVELS:
                if level >= PLAN.PARTY_MIN_LEVEL[party]:
                    rows += PLAN.lines(table, self.needs, party, self.seats[party], level)
        want = ["\t".join(str(x) for x in r) for r in rows]
        with open(ROOT / "tests" / "fixtures" / "capability_plan.tsv", encoding="utf-8") as f:
            have = [l.rstrip("\n") for l in f if not l.startswith("#")]
        self.assertEqual(have, want)


if __name__ == "__main__":
    unittest.main()
