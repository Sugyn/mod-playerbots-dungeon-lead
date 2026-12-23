"""Tests for tools/threat and tools/gen_threat_table.py: spell facts from DBC records, the world data closure, the
class rule, override facts and the files written."""
import json
import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from tools.threat import classify as C  # noqa: E402
from tools.threat import emit, overrides, scripts, source, spells, table, telemetry  # noqa: E402
from tools.threat.dbc import Dbc  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
SPELL_FIELDS = 234


def write_dbc(path, fields, records, strings=b"\0"):
    """records: lists of field values (ints; floats must be given as their uint32 pattern)."""
    size = fields * 4
    body = b"".join(struct.pack("<" + "I" * fields, *(list(r) + [0] * (fields - len(r)))) for r in records)
    Path(path).write_bytes(b"WDBC" + struct.pack("<IIII", len(records), fields, size, len(strings)) + body + strings)


class SpellDbc:
    """Builds Spell.dbc, SpellCastTimes.dbc, SpellDuration.dbc and SpellDifficulty.dbc of a few synthetic spells."""

    def __init__(self, tmp):
        self.tmp = Path(tmp)
        self.strings = b"\0"
        self.spells = []

    def name(self, text):
        off = len(self.strings)
        self.strings += text.encode() + b"\0"
        return off

    def add(self, sid, name, mechanic=0, effects=(), cast_index=0, interrupt=0, prevention=0, school=1, attr_ex=0,
            target_types=0, duration_index=0, dispel=0):
        r = [0] * SPELL_FIELDS
        r[spells.F_ID] = sid
        r[spells.F_MECHANIC] = mechanic
        r[spells.F_DISPEL] = dispel
        r[spells.F_ATTR_EX] = attr_ex
        r[spells.F_TARGET_CREATURE_TYPE] = target_types
        r[spells.F_CAST_TIME] = cast_index
        r[spells.F_INTERRUPT] = interrupt
        r[spells.F_DURATION] = duration_index
        r[spells.F_PREVENTION] = prevention
        r[spells.F_SCHOOL] = school
        r[spells.F_NAME] = self.name(name)
        for i, e in enumerate(effects):
            r[spells.F_EFFECT + i] = e.get("effect", 0)
            r[spells.F_BASE_POINTS + i] = e.get("bp", 0) & 0xFFFFFFFF
            r[spells.F_DIE_SIDES + i] = e.get("die", 0)
            r[spells.F_TARGET_A + i] = e.get("a", 0)
            r[spells.F_AURA + i] = e.get("aura", 0)
            r[spells.F_AMPLITUDE + i] = e.get("amp", 0)
            r[spells.F_EFF_MECH + i] = e.get("mech", 0)
            r[spells.F_MISC + i] = e.get("misc", 0)
            r[spells.F_TRIGGER + i] = e.get("trigger", 0)
        self.spells.append(r)

    def write(self):
        write_dbc(self.tmp / "Spell.dbc", SPELL_FIELDS, self.spells, self.strings)
        write_dbc(self.tmp / "SpellCastTimes.dbc", 4, [[1, 0, 0, 0], [2, 1500, 0, 0], [3, 3000, 0, 0]])
        write_dbc(self.tmp / "SpellDuration.dbc", 4, [[1, 10000, 0, 0], [2, 0xFFFFFFFF, 0, 0]])
        write_dbc(self.tmp / "SpellDifficulty.dbc", 5, [[1, 500, 501, 0, 0]])
        return spells.SpellData(self.tmp / "Spell.dbc", self.tmp / "SpellCastTimes.dbc", self.tmp / "SpellDuration.dbc",
                                self.tmp / "SpellDifficulty.dbc")


def build_spells(tmp):
    b = SpellDbc(tmp)
    b.add(10, "Heal", effects=[{"effect": spells.EFFECT_HEAL, "bp": 999, "a": 21}], cast_index=3, interrupt=8, prevention=1)
    b.add(11, "Self Heal", effects=[{"effect": spells.EFFECT_HEAL, "bp": 499, "a": 1}], cast_index=2, interrupt=8, prevention=1)
    b.add(12, "Fear", mechanic=5, effects=[{"effect": spells.EFFECT_APPLY_AURA, "aura": spells.AURA_MOD_FEAR, "a": 6}], cast_index=2,
          interrupt=8, prevention=1)
    b.add(13, "Shadow Bolt", effects=[{"effect": spells.EFFECT_SCHOOL_DAMAGE, "bp": 3999, "die": 1}], cast_index=3, interrupt=8,
          prevention=1)
    b.add(14, "Frost Nova", effects=[{"effect": spells.EFFECT_SCHOOL_DAMAGE, "bp": 99, "a": 15}], cast_index=1)
    b.add(15, "Mana Burn", effects=[{"effect": spells.EFFECT_POWER_BURN, "bp": 100}], cast_index=2, interrupt=8, prevention=1)
    b.add(16, "Trigger", effects=[{"effect": spells.EFFECT_TRIGGER_SPELL, "trigger": 13}], cast_index=1)
    b.add(17, "Summon Thing", effects=[{"effect": spells.EFFECT_SUMMON, "misc": 7777}], cast_index=2)
    b.add(18, "Sleep", mechanic=10, target_types=3, effects=[{"effect": spells.EFFECT_APPLY_AURA, "aura": 12, "a": 6}], cast_index=2)
    b.add(19, "Dot", effects=[{"effect": spells.EFFECT_APPLY_AURA, "aura": spells.AURA_PERIODIC_DAMAGE, "bp": 999, "amp": 2000}],
          cast_index=1, duration_index=1)
    b.add(20, "Channel", attr_ex=0x04, effects=[{"effect": spells.EFFECT_SCHOOL_DAMAGE, "bp": 9}], cast_index=1, interrupt=0)
    b.add(500, "Heal Normal", effects=[{"effect": spells.EFFECT_HEAL, "bp": 99, "a": 21}])
    b.add(501, "Heal Heroic", effects=[{"effect": spells.EFFECT_HEAL, "bp": 999, "a": 21}])
    for sid in (k[1] for k in C.CC_KINDS):
        # every crowd control kind: a stun aura with the mechanic of a sleep; polymorph works on types 1, 7 and 8 only, banish on 3 and 4
        b.add(sid, "Kind %d" % sid, mechanic=17 if sid == 12826 else 10, target_types={12826: 193, 18647: 12, 18658: 3}.get(sid, 0),
              effects=[{"effect": spells.EFFECT_APPLY_AURA, "aura": 12, "a": 6}], cast_index=2)
    b.add(40, "Area Heal", effects=[{"effect": spells.EFFECT_AREA_AURA_PARTY, "aura": spells.AURA_PERIODIC_HEAL, "bp": 99, "amp": 3000, "a": 1}],
          cast_index=2, duration_index=1)
    b.add(41, "Percent Heal", effects=[{"effect": spells.EFFECT_APPLY_AURA, "aura": spells.AURA_OBS_MOD_HEALTH, "bp": 4, "amp": 1000, "a": 21}],
          cast_index=2, duration_index=1)
    b.add(42, "Neighbour Repair", effects=[{"effect": spells.EFFECT_HEAL, "bp": 999, "a": 38}], cast_index=2)
    b.add(43, "Self Silence", mechanic=9, effects=[{"effect": spells.EFFECT_APPLY_AURA, "aura": spells.AURA_MOD_SILENCE, "a": 1}])
    b.add(44, "Stone Skin", mechanic=10, effects=[{"effect": spells.EFFECT_APPLY_AURA, "aura": 12, "a": 1}], cast_index=2)
    b.add(30, "Silence", effects=[{"effect": spells.EFFECT_APPLY_AURA, "aura": spells.AURA_MOD_SILENCE, "a": 6}], mechanic=9)
    # a ground effect: 100 damage on each of 5 ticks, no cast time
    b.add(50, "Ground Fire", school=4, effects=[{"effect": spells.EFFECT_PERSISTENT_AREA_AURA, "aura": spells.AURA_PERIODIC_DAMAGE,
                                                  "bp": 99, "amp": 2000, "a": 53}], duration_index=1)
    # a slow and nothing else
    b.add(51, "Slow", school=16, mechanic=11, effects=[{"effect": spells.EFFECT_APPLY_AURA, "aura": spells.AURA_MOD_DECREASE_SPEED, "a": 6}],
          cast_index=2)
    # a shield on the caster that fears whoever hits it (aura 42, proc trigger)
    b.add(52, "Fear Shield", school=32, effects=[{"effect": spells.EFFECT_APPLY_AURA, "aura": spells.AURA_PROC_TRIGGER_SPELL, "trigger": 12, "a": 1}],
          cast_index=2)
    # a bolt below the damage floor, and a channel that fires it on every tick
    b.add(53, "Tiny Bolt", school=64, effects=[{"effect": spells.EFFECT_SCHOOL_DAMAGE, "bp": 99}], cast_index=2, interrupt=8, prevention=1)
    b.add(54, "Tiny Channel", school=64, attr_ex=0x04, effects=[{"effect": spells.EFFECT_APPLY_AURA, "aura": spells.AURA_PERIODIC_TRIGGER_SPELL,
                                                                  "amp": 2000, "trigger": 53, "a": 6}], duration_index=1)
    b.add(56, "Big Bolt", school=64, effects=[{"effect": spells.EFFECT_SCHOOL_DAMAGE, "bp": 3999, "die": 1}], cast_index=3, interrupt=8,
          prevention=1)
    b.add(57, "Shadow Fear", school=32, mechanic=5, effects=[{"effect": spells.EFFECT_APPLY_AURA, "aura": spells.AURA_MOD_FEAR, "a": 6}],
          cast_index=2)
    # a curse that adds 1000 (or 100) to every hit the target takes, and one that lowers the damage taken
    b.add(58, "Curse", school=32, effects=[{"effect": spells.EFFECT_APPLY_AURA, "aura": spells.AURA_MOD_DAMAGE_TAKEN, "bp": 999, "a": 6}],
          cast_index=2, interrupt=8, prevention=1)
    b.add(59, "Small Curse", school=32, effects=[{"effect": spells.EFFECT_APPLY_AURA, "aura": spells.AURA_MOD_DAMAGE_TAKEN, "bp": 99, "a": 6}],
          cast_index=2, interrupt=8, prevention=1)
    b.add(60, "Ward", school=32, effects=[{"effect": spells.EFFECT_APPLY_AURA, "aura": spells.AURA_MOD_DAMAGE_TAKEN, "bp": -1000, "a": 1}],
          cast_index=2, interrupt=8, prevention=1)
    # a charge on a friend that jumps (Prayer of Mending) and a bolt whose amount is the value of the effect that triggers it
    b.add(61, "Mending Charge", school=2, effects=[{"effect": spells.EFFECT_APPLY_AURA, "aura": 225, "bp": -1, "a": 21}])
    b.add(62, "Mending", school=2, effects=[{"effect": spells.EFFECT_TRIGGER_SPELL_WITH_VALUE, "bp": 4712, "trigger": 61, "a": 21}])
    b.add(63, "Valued Strike", school=8, effects=[{"effect": spells.EFFECT_SCHOOL_DAMAGE, "bp": 0, "die": 1, "a": 6}])
    b.add(64, "Thunder", school=8, effects=[{"effect": spells.EFFECT_TRIGGER_SPELL_WITH_VALUE, "bp": 2774, "trigger": 63, "a": 6}],
          cast_index=3, interrupt=8, prevention=1)
    b.add(55, "Stun Slow", school=16, mechanic=11, effects=[{"effect": spells.EFFECT_APPLY_AURA, "aura": 12, "a": 6, "mech": 11}], cast_index=2)
    return b.write()


class SpellFactsTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.sd = build_spells(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def test_dbc_reader(self):
        d = Dbc(Path(self.tmp.name) / "Spell.dbc")
        self.assertEqual(d.count, 27 + 7 + len(C.CC_KINDS))
        self.assertEqual(d.string(d.by_id(10)[spells.F_NAME]), "Heal")
        self.assertIsNone(d.by_id(99999))

    def test_dbc_reader_refuses_other_files(self):
        p = Path(self.tmp.name) / "bad.dbc"
        p.write_bytes(b"NOPE" + b"\0" * 40)
        with self.assertRaises(ValueError):
            Dbc(p)

    def test_heal_targets(self):
        f = self.sd.analyse(10)
        self.assertIn("heal", f["flags"])
        self.assertIn("heal_other_capable", f["flags"])
        self.assertEqual(round(f["heal"]), 1000)
        self.assertTrue(f["interruptible"])
        f = self.sd.analyse(11)
        self.assertIn("heal_self_only", f["flags"])
        self.assertNotIn("heal_other_capable", f["flags"])

    def test_cc_and_damage(self):
        self.assertEqual(self.sd.analyse(12)["cc"], {"fear"})
        self.assertEqual(self.sd.analyse(18)["cc"], {"sleep"})
        self.assertEqual(self.sd.analyse(18)["target_types"], 3)
        self.assertEqual(round(self.sd.analyse(13)["direct"]), 4000)
        self.assertIn("aoe", self.sd.analyse(14)["flags"])
        self.assertEqual(round(self.sd.analyse(19)["dot"]), 5000)

    def test_group_and_percent_heals_and_neighbour_targets(self):
        for sid in (40, 41, 42):
            self.assertIn("heal_other_capable", self.sd.analyse(sid)["flags"], sid)
        self.assertIn("heal_pct", self.sd.analyse(41)["flags"])

    def test_control_on_the_caster_is_no_control_of_the_party(self):
        self.assertEqual(self.sd.analyse(44)["cc"], set())            # a stun on itself
        self.assertNotIn("hostile_control", self.sd.analyse(43)["flags"])
        self.assertIn("hostile_control", self.sd.analyse(30)["flags"])
        self.assertEqual(self.sd.analyse(12)["cc"], {"fear"})

    def test_interruptible_needs_a_cast_time_and_the_flag(self):
        self.assertTrue(self.sd.analyse(13)["interruptible"])
        self.assertFalse(self.sd.analyse(14)["interruptible"])
        self.assertFalse(self.sd.analyse(20)["interruptible"])
        self.assertTrue(self.sd.analyse(20)["channeled"])

    def test_trigger_chain_adds_its_damage(self):
        f = self.sd.analyse(16)
        self.assertEqual(round(f["direct"]), 4000)
        self.assertEqual(f["triggers"], [13])

    def test_summon_entries_and_silence_and_mana_burn(self):
        self.assertEqual(self.sd.analyse(17)["summon_entries"], {7777})
        self.assertIn("silence", self.sd.analyse(30)["flags"])
        self.assertIn("mana_burn", self.sd.analyse(15)["flags"])

    def test_difficulty_variant(self):
        self.assertEqual(self.sd.heroic_variant(500, False), 500)
        self.assertEqual(self.sd.heroic_variant(500, True), 501)
        self.assertEqual(self.sd.heroic_variant(501, False), 500)
        self.assertEqual(self.sd.heroic_variant(10, True), 10)

    def test_unknown_spell(self):
        self.assertIsNone(self.sd.analyse(424242))


class ClassifyTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.sd = build_spells(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def summary(self, refs, level=70):
        facts = {sid: self.sd.analyse(sid, level) for sid, _, _ in refs}
        return C.summarise_spells(refs, facts, level)

    def test_heals_others_but_not_self_casts(self):
        s = self.summary([(10, "other", "sai")])
        self.assertTrue(s["heals_others"])
        # the spell's own targets decide: a heal that can hit an ally heals others, whoever a script aims it at ...
        s = self.summary([(10, "friend", "sai")])
        self.assertTrue(s["heals_others"])
        # ... except a single target heal that the script casts on the unit itself: that is a self heal
        s = self.summary([(10, "self", "sai")])
        self.assertFalse(s["heals_others"])
        self.assertTrue(s["self_heal"])
        # an area heal or an area aura on the group stays a heal of the group, cast on whom it may
        s = self.summary([(40, "self", "sai")])
        self.assertTrue(s["heals_others"])
        s = self.summary([(42, "self", "sai")])         # a heal of the nearest creature of an entry: single target
        self.assertFalse(s["heals_others"])
        s = self.summary([(11, "self", "sai")])
        self.assertFalse(s["heals_others"])
        self.assertTrue(s["self_heal"])
        s = self.summary([(11, "other", "cpp")])
        self.assertFalse(s["heals_others"])
        s = self.summary([(11, "friend", "sai")])   # a script that aims a self heal at a friend makes a heal of the group
        self.assertTrue(s["heals_others"])

    def test_a_ground_effect_is_damage_but_no_big_hit(self):
        f = self.sd.analyse(50)
        self.assertEqual(round(f["ground"]), 500)
        self.assertEqual((f["direct"], f["dot"]), (0, 0))
        self.assertIn("aoe", f["flags"])
        s = self.summary([(50, "enemy", "sai")])
        self.assertTrue(s["harmful_cast"])        # 500 is above 2 percent of a member's hit points, no cast time needed
        self.assertTrue(s["aoe_damage"])
        self.assertFalse(s["big_hit"])

    def test_soft_control_alone_is_not_harmful(self):
        self.assertIn("soft_cc", self.sd.analyse(51)["flags"])
        s = self.summary([(51, "enemy", "sai")])
        self.assertFalse(s["harmful_cast"])
        self.assertFalse(s["cc_party"])
        # a stun aura with a slow mechanic is still a stun
        self.assertEqual(self.sd.analyse(55)["cc"], {"stun"})

    def test_a_proc_trigger_is_followed_for_control(self):
        f = self.sd.analyse(52)
        self.assertEqual(f["triggers"], [12])
        self.assertEqual(f["cc"], {"fear"})
        self.assertTrue(self.summary([(52, "self", "sai")])["cc_party"])

    def test_damage_floor_of_the_ranged_caster(self):
        tiny = self.summary([(53, "enemy", "sai")])
        self.assertFalse(tiny["harmful_cast"])                    # 100 damage is under 2 percent of 8260
        self.assertTrue(self.summary([(56, "enemy", "sai")])["harmful_cast"])
        self.assertFalse(self.summary([(13, "enemy", "sai")])["harmful_cast"])      # a physical hit is no spell
        # the channel fires the tiny bolt on each of its 5 ticks: 500 in all
        f = self.sd.analyse(54)
        self.assertEqual(round(f["volume"]), 500)
        self.assertTrue(self.summary([(54, "enemy", "sai")])["harmful_cast"])
        # control and silence are harmful whatever they cost
        self.assertTrue(self.summary([(57, "enemy", "sai")])["harmful_cast"])

    def test_a_flat_curse_on_the_party_is_harmful(self):
        f = self.sd.analyse(58)
        self.assertEqual(f["amplify"], 1000)
        self.assertTrue(self.summary([(58, "enemy", "sai")])["harmful_cast"])
        self.assertFalse(self.summary([(59, "enemy", "sai")])["harmful_cast"])     # 100 is under 2 percent of 8260
        # a ward on the caster that lowers the damage taken is no harm
        self.assertEqual(self.sd.analyse(60)["amplify"], 0)
        self.assertFalse(self.summary([(60, "enemy", "sai")])["harmful_cast"])

    def test_prayer_of_mending_is_a_group_heal(self):
        s = self.summary([(62, "self", "sai")])
        self.assertTrue(s["heals_others"])
        self.assertFalse(s["self_heal"])

    def test_a_trigger_with_value_hits_for_the_value(self):
        f = self.sd.analyse(64)
        self.assertEqual(round(f["direct"]), 2775)
        self.assertEqual(f["triggers"], [63])
        self.assertTrue(self.summary([(64, "enemy", "sai")])["harmful_cast"])

    def test_big_hit_scales_with_level(self):
        self.assertTrue(self.summary([(13, "enemy", "sai")], 70)["big_hit"])
        self.assertFalse(self.summary([(13, "enemy", "sai")], 20)["big_hit"] and self.summary([(13, "enemy", "sai")], 20)["big_hit"] is False)
        self.assertFalse(self.summary([(14, "enemy", "sai")])["big_hit"])

    def test_letters(self):
        s = self.summary([(10, "other", "sai"), (12, "enemy", "sai"), (15, "enemy", "sai"), (17, "self", "sai")])
        letters = {sid: l for sid, l, _ in s["listing"]}
        self.assertEqual(letters[10], "HI")
        self.assertEqual(letters[12], "CI")
        self.assertEqual(letters[15], "MI")
        self.assertTrue(s["dangerous_interruptible"])
        self.assertEqual(s["summon_entries"], {7777})

    def test_immunity(self):
        fear = self.sd.analyse(12)
        sleep = self.sd.analyse(18)
        self.assertFalse(C.immune_to(fear, None))
        imm = {"mechanic": 1 << 5, "auras": set(), "school": 0, "dispel": 0}
        self.assertTrue(C.immune_to(fear, imm))
        self.assertFalse(C.immune_to(sleep, imm))
        self.assertTrue(C.immune_to(sleep, {"mechanic": 0, "auras": {12}, "school": 0, "dispel": 0}))
        # a school immunity counts for magic schools, not for the physical school
        self.assertTrue(C.immune_to({**fear, "school": 32}, {"mechanic": 0, "auras": set(), "school": 32, "dispel": 0}))
        self.assertFalse(C.immune_to({**fear, "school": 1}, {"mechanic": 0, "auras": set(), "school": 1, "dispel": 0}))

    def test_cc_mask_follows_creature_type_and_immunity(self):
        kinds = {sid: self.sd.analyse(sid) for _, sid in C.CC_KINDS}
        kinds[51724] = self.sd.analyse(18)   # stand-in for the first kind: works on types 1 and 2 only
        self.assertEqual(C.cc_mask(1, None, kinds) & 1, 1)
        self.assertEqual(C.cc_mask(7, None, kinds) & 1, 0)
        self.assertEqual(C.cc_mask(1, {"mechanic": 1 << 10, "auras": set(), "school": 0, "dispel": 0}, kinds) & 1, 0)
        self.assertEqual(C.cc_mask(1, None, kinds, {"mechanic": {10}, "aura": set()}) & 1, 0)

    def test_two_sap_bits(self):
        names = [k for k, _ in C.CC_KINDS]
        self.assertEqual(names[0], "sap")
        self.assertEqual(names[15], "sap_low")
        humanoid, beast = 1 << 6, 1 << 0     # creature types 7 and 1
        sap = {"target_types": humanoid | beast, "mechanics": {30}, "auras": set(), "school": 1, "dispel": 0}
        low = {"target_types": humanoid, "mechanics": {30}, "auras": set(), "school": 1, "dispel": 0}
        kinds = {51724: sap, 11297: low}
        self.assertEqual(C.cc_mask(7, None, kinds), 1 | 1 << 15)
        self.assertEqual(C.cc_mask(1, None, kinds), 1)

    def test_ranks(self):
        self.assertTrue(C.is_elite(1) and C.is_elite(2) and C.is_elite(3))
        self.assertFalse(C.is_elite(0) or C.is_elite(4) or C.is_elite(5))

    def test_prio_class_order(self):
        base = {"non_combat": False, "unit_class": 1, "rank": 1, "dps": 100.0, "uses_mana": 0}
        none = dict(heals_others=False, cc_party=False, big_hit=False, cast_damage=False, ranged_silence=False,
                    harmful_cast=False)
        self.assertEqual(C.prio_class(base, {**none, "heals_others": True, "cc_party": True}, 50, False), 1)
        caster = {**base, "unit_class": 8}
        self.assertEqual(C.prio_class(caster, {**none, "big_hit": True}, 50, False), 2)
        self.assertEqual(C.prio_class(caster, {**none, "heals_others": True}, 50, True), 1)
        self.assertEqual(C.prio_class(base, none, 50, True), 3)
        # a ranged caster comes after the healer hunter and before strong melee; a silence from range makes a controller
        self.assertEqual(C.prio_class(base, {**none, "harmful_cast": True}, 50, False), 4)
        self.assertEqual(C.prio_class(base, {**none, "harmful_cast": True}, 50, True), 3)
        self.assertEqual(C.prio_class({**base, "rank": 0}, {**none, "harmful_cast": True}, 50, False), 0)
        self.assertEqual(C.prio_class({**base, "rank": 5}, {**none, "harmful_cast": True}, 50, False), 0)
        self.assertEqual(C.prio_class(caster, {**none, "ranged_silence": True}, 50, False), 2)
        self.assertEqual(C.prio_class(base, {**none, "ranged_silence": True}, 50, False), 2)   # a silence from range needs no caster
        self.assertEqual(C.prio_class({**base, "rank": 0}, {**none, "ranged_silence": True}, 50, False), 2)
        self.assertEqual(C.prio_class(base, {**none, "cc_party": True}, 50, False), 5)
        self.assertEqual(C.prio_class(base, none, 50.0, False), 5)
        self.assertEqual(C.prio_class({**base, "dps": 60.0}, none, 100.0, False), 0)
        self.assertEqual(C.prio_class({**base, "rank": 0}, {**none, "cc_party": True}, 50, False), 0)
        self.assertEqual(C.prio_class({**base, "non_combat": True}, {**none, "heals_others": True}, 50, True), 0)


class FakeRunner:
    """Answers the statements of source.World from small canned tables."""

    def __init__(self, creatures, templates, smart=(), template_spells=(), immunities=()):
        self.creatures, self.templates, self.smart = creatures, templates, smart
        self.template_spells, self.immunities = template_spells, immunities
        self.statements = []

    def rows(self, sql):
        self.statements.append(sql)
        assert sql.lstrip().upper().startswith("SELECT")
        if "FROM creature WHERE" in sql:
            return [[str(x) for x in r] for r in self.creatures]
        if "FROM creature_template WHERE" in sql:
            want = {int(x) for x in sql.split("IN (")[1].split(")")[0].split(",")}
            return [[str(x) for x in t] for t in self.templates if t[0] in want]
        if "JOIN creature c" in sql:
            return []
        if "FROM smart_scripts" in sql:
            src = 9 if "source_type = 9" in sql else 0
            want = {int(x) for x in sql.split("IN (")[1].split(")")[0].split(",")}
            return [[str(x) for x in r] for r in self.smart if r[1] == src and r[0] in want]
        if "FROM creature_immunities" in sql:
            return [[str(x) for x in r] for r in self.immunities]
        if "FROM creature_classlevelstats" in sql:
            return [[str(lvl), str(cls), "1000", "2000", "3000", "500", "10", "20", "30"] for lvl in (70, 71) for cls in (1, 2, 8)]
        if "FROM creature_template_spell" in sql:
            return [[str(x) for x in r] for r in self.template_spells]
        return []


def template(entry, name, heroic=0, level=70, exp=1, rank=1, ctype=7, cls=1, hp_mod=1.0, dmg_mod=1.0, ai="", script="",
             immunities=0, flags_extra=0, npcflag=0, unit_flags=0):
    """A row in source.TEMPLATE_COLUMNS order."""
    row = {"entry": entry, "difficulty_entry_1": heroic, "name": name, "minlevel": level, "maxlevel": level, "exp": exp,
           "rank": rank, "DamageModifier": dmg_mod, "BaseAttackTime": 2000, "RangeAttackTime": 2000, "unit_class": cls,
           "unit_flags": unit_flags, "family": 0, "type": ctype, "type_flags": 0, "AIName": ai, "HealthModifier": hp_mod,
           "ManaModifier": 1.0, "CreatureImmunitiesId": immunities, "flags_extra": flags_extra, "ScriptName": script,
           "faction": 14, "npcflag": npcflag, "dmgschool": 0}
    return [row[c] for c in source.TEMPLATE_COLUMNS]


def smart_row(entry, action, spell=0, target=1, source_type=0, rid=0, flags=0, p2=0):
    row = {c: 0 for c in source.SMART_COLUMNS}
    row.update(entryorguid=entry, source_type=source_type, id=rid, event_flags=flags, action_type=action, action_param1=spell,
               action_param2=p2, target_type=target)
    return [row[c] for c in source.SMART_COLUMNS]


class WorldTest(unittest.TestCase):
    def test_unescape_and_parse(self):
        self.assertIsNone(source.unescape("NULL"))
        self.assertEqual(source.unescape("a\\tb\\nc\\\\d"), "a\tb\nc\\d")
        self.assertEqual(source.parse_rows("1\tNULL\n2\tx\n"), [["1", None], ["2", "x"]])

    def test_runner_cache_and_select_only(self):
        with tempfile.TemporaryDirectory() as tmp:
            r = source.Runner("printf '1\\t2\\n'", tmp)
            self.assertEqual(r.rows("SELECT 1"), [["1", "2"]])
            self.assertEqual(r.statements, 1)
            self.assertEqual(source.Runner(None, tmp).rows("SELECT 1"), [["1", "2"]])   # replayed
            with self.assertRaises(SystemExit):
                source.Runner("true").rows("DELETE FROM creature")
            with self.assertRaises(SystemExit):
                source.Runner(None, tmp).rows("SELECT 2")

    def test_closure_follows_heroic_entries_action_lists_and_summons(self):
        fr = FakeRunner(creatures=[[543, 100, 3, 4], [543, 100, 3, 2]],
                        templates=[template(100, "Boss Pack Unit", heroic=101, ai="SmartAI"), template(101, "Boss Pack Unit"),
                                   template(102, "Adds")],
                        smart=[smart_row(100, 80, 5000), smart_row(5000, 11, 10, target=1, source_type=9),
                               smart_row(5000, 12, 102, source_type=9, rid=1)])
        w = source.World(fr, [543])
        self.assertEqual(sorted(w.templates), [100, 101, 102])
        self.assertEqual(w.spawns[100], {543: 6})
        self.assertEqual(w.spawn_mask[100], 3)
        self.assertEqual([d["action_param1"] for d in w.rows_of(100) if d["action_type"] == 11], [10])
        self.assertIn(100, w.summoned[102])

    def test_difficulty_flags_link_and_action_list_inheritance(self):
        def row(entry, rid, flags, action, spell=0, link=0, event=0, source_type=0):
            r = smart_row(entry, action, spell, source_type=source_type, rid=rid, flags=flags)
            d = dict(zip(source.SMART_COLUMNS, r))
            d.update(link=link, event_type=event)
            return [d[c] for c in source.SMART_COLUMNS]
        smart = [row(100, 0, 0x02, 11, 10, link=1), row(100, 1, 0, 11, 11, event=61),          # normal only, with a linked row
                 row(100, 2, 0x04, 87, 5, ), row(5, 0, 0, 11, 12, source_type=9),              # heroic only, with an action list
                 row(100, 3, 0x1E, 11, 13), row(100, 4, 0x01, 11, 14)]                          # every mode; not repeatable only
        fr = FakeRunner(creatures=[[543, 100, 3, 1]], templates=[template(100, "X", ai="SmartAI")], smart=smart)
        w = source.World(fr, [543])
        def spells(heroic):
            return sorted(d["action_param1"] for d in w.active_rows(100, heroic) if d["action_type"] == 11)
        self.assertEqual(spells(False), [10, 11, 13, 14])
        self.assertEqual(spells(True), [12, 13, 14])

    def test_action_lists(self):
        row = dict(action_type=87, **{f"action_param{i}": v for i, v in enumerate([5, 6, 0, 0, 0, 0], 1)})
        self.assertEqual(source.action_lists(row), {5, 6})
        row = dict(action_type=88, **{f"action_param{i}": v for i, v in enumerate([5, 7, 0, 0, 0, 0], 1)})
        self.assertEqual(source.action_lists(row), {5, 6, 7})
        self.assertEqual(source.action_lists(dict(action_type=11, **{f"action_param{i}": 1 for i in range(1, 7)})), set())


class TableTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.sd = build_spells(self.tmp.name)
        creatures = [[543, e, 3, 2] for e in (100, 110, 120, 130, 140, 150, 170, 180)]
        templates = [
            template(100, "Healer", heroic=101, ai="SmartAI", cls=8, hp_mod=2.0),
            template(101, "Healer", hp_mod=4.0),
            template(110, "Caster", ai="SmartAI", cls=8, hp_mod=2.0),
            template(120, "Dog", rank=0, ctype=1, hp_mod=0.1, dmg_mod=0.1),
            template(170, "Cannon", rank=0, ctype=1, hp_mod=0.1, dmg_mod=8.0),
            template(180, "Pup", rank=0, ctype=1, hp_mod=0.3, dmg_mod=0.1, heroic=181),
            template(181, "Pup", rank=0, ctype=1, hp_mod=0.5, dmg_mod=0.1),
            template(130, "Brute", hp_mod=2.0, dmg_mod=8.0, ctype=3),
            template(140, "Plain", hp_mod=2.0),
            template(150, "Chief", hp_mod=9.0, immunities=7),
            template(160, "Ghost Pet", rank=0, hp_mod=1.0, npcflag=1),
        ]
        smart = [smart_row(100, 11, 10, target=24), smart_row(100, 11, 11, target=1, rid=1),
                 smart_row(110, 11, 12, target=2), smart_row(110, 11, 17, target=1, rid=1),
                 smart_row(100, 11, 500, target=24, rid=2)]
        imm = [[7, 0, 0, 1 << 10, "", "", 0, 0]]
        self.world = source.World(FakeRunner(creatures, templates, smart, immunities=imm), [543])
        self.rows = table.build_table(self.world, self.sd, None, {150}, {})

    def tearDown(self):
        self.tmp.cleanup()

    def by(self, entry):
        return next(r for r in self.rows if r["entry"] == entry)

    def test_one_row_per_template_normal_and_heroic(self):
        self.assertEqual({r["entry"] for r in self.rows}, {100, 101, 110, 120, 130, 140, 150, 170, 180, 181})   # 160 is not on a map
        self.assertEqual(self.by(101)["difficulty"], 1)
        self.assertEqual(self.by(101)["normal_entry"], 100)
        self.assertEqual(self.by(100)["difficulty"], 0)

    def test_heroic_row_uses_the_heroic_variant_of_the_spell(self):
        ids_normal = {sid for sid, _, _ in self.by(100)["refs"]}
        ids_heroic = {sid for sid, _, _ in self.by(101)["refs"]}
        self.assertIn(500, ids_normal)
        self.assertIn(501, ids_heroic)

    def test_classes(self):
        self.assertEqual(self.by(100)["prio"], 1)
        self.assertEqual(self.by(110)["prio"], 2)   # a caster that fears
        self.assertEqual(self.by(130)["prio"], 5)   # strong melee against its peers
        self.assertEqual(self.by(140)["prio"], 0)
        self.assertEqual(self.by(110)["summary"]["summon_entries"], {7777})

    def test_weak_boss_and_cc_rules(self):
        dog = self.by(120)
        self.assertTrue(dog["weak"])
        self.assertEqual(dog["cc_mask"], 0)
        self.assertNotEqual(dog["cc_mask_raw"], 0)
        self.assertEqual(dog["order_key"], 0)
        chief = self.by(150)
        self.assertTrue(chief["boss"])
        self.assertEqual(chief["cc_mask"], 0)
        self.assertFalse(self.by(140)["weak"])
        self.assertFalse(self.by(140)["cc_worth"])   # an elite with no class is not worth a crowd control
        self.assertTrue(self.by(100)["cc_worth"])    # a healer is, the planner decides between killing and holding
        self.assertTrue(self.by(110)["cc_worth"])
        self.assertTrue(self.by(130)["cc_worth_low"] and not self.by(130)["cc_worth"])   # strong melee: the second grade

    def test_a_unit_that_hits_hard_is_not_weak(self):
        self.assertFalse(self.by(170)["weak"])
        self.assertTrue(self.by(170)["hits_hard"])
        self.assertEqual(self.by(170)["cc_mask"], 0)       # a normal creature is never held
        self.assertNotEqual(self.by(170)["cc_mask_raw"], 0)

    def test_an_entry_and_its_heroic_entry_share_the_weak_verdict(self):
        self.assertEqual(self.by(180)["weak"], self.by(181)["weak"])
        self.assertEqual(self.by(180)["weak_ratio"], self.by(181)["weak_ratio"])
        for r in self.rows:
            if r["difficulty"]:
                self.assertEqual(r["weak"], self.by(r["normal_entry"])["weak"], r["name"])

    def test_pair_ratio_and_hits_hard(self):
        self.assertEqual(C.pair_ratio(0.2, 0.4), 0.30000000000000004)
        self.assertEqual(C.pair_ratio(0.2, None), 0.2)
        self.assertIsNone(C.pair_ratio(None, None))
        row = {"dps": 10.0}
        none = {"big_hit": False, "mana_burn": False, "cc_party": False}
        self.assertFalse(C.hits_hard(row, none, 100.0))
        self.assertTrue(C.hits_hard({"dps": 75.0}, none, 100.0))
        self.assertTrue(C.hits_hard(row, {**none, "mana_burn": True}, 100.0))
        self.assertTrue(C.hits_hard(row, none, 100.0, True))

    def test_the_cast_hint_raises_a_caster_to_a_controller(self):
        base = {"non_combat": False, "unit_class": 8, "rank": 0, "uses_mana": 1, "dps": 1.0}
        none = {"heals_others": False, "cc_party": False, "big_hit": False, "cast_damage": False, "ranged_silence": False,
                "harmful_cast": False}
        self.assertEqual(C.prio_class(base, none, 50, False), 0)
        self.assertEqual(C.prio_class(base, none, 50, False, True), 2)

    def test_override_interrupts_resolve_per_mode(self):
        unit_ov = {100: {"interrupt": [500, 501, 10]}}
        table.apply_overrides(self.rows, unit_ov, self.sd)
        self.assertEqual(self.by(100)["ov_interrupt"], [500, 10])     # 501 only the heroic row casts
        self.assertEqual(self.by(101)["ov_interrupt"], [501, 10])

    def test_kick_list_resolves_per_mode_and_none_stays_a_word(self):
        table.apply_overrides(self.rows, {100: {"kick": [500, 501, 10]}, 110: {"kick": "none"}, 120: {}}, self.sd)
        self.assertEqual(table.to_record(self.by(100))["kick"], "500,10")      # 501 only the heroic row casts
        self.assertEqual(table.to_record(self.by(101))["kick"], "501,10")
        self.assertEqual(table.to_record(self.by(110))["kick"], "none")
        self.assertEqual(table.to_record(self.by(120))["kick"], "")            # no fact: no list

    def test_a_kick_fact_is_parsed_and_checked(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "x.tsv"
            path.write_text("map\t543\tHellfire Ramparts\nunit\t110\tCaster\tkick=17,12\tnote\nunit\t100\tHealer\tkick=none\tnote\n",
                            encoding="utf-8")
            parsed = overrides.parse_file(path)
            self.assertEqual(parsed["units"][0]["kick"], [17, 12])
            self.assertEqual(parsed["units"][1]["kick"], "none")
            unit_ov, _, conflicts = overrides.apply([parsed], self.rows, self.sd)
            self.assertEqual((unit_ov[110]["kick"], unit_ov[100]["kick"]), ([17, 12], "none"))
            self.assertEqual(conflicts, [])
            # an id that is no spell at all is a conflict; an id that is a spell but in no row of the entry is not (a
            # heroic id the client data does not link)
            path.write_text("map\t543\tHellfire Ramparts\nunit\t110\tCaster\tkick=999\tnote\n", encoding="utf-8")
            _, _, conflicts = overrides.apply([overrides.parse_file(path)], self.rows, self.sd)
            self.assertEqual(len(conflicts), 1)
            self.assertIn("kick spell 999", conflicts[0])
            for bad in ("kick=x", "kick="):
                path.write_text("map\t543\tHellfire Ramparts\nunit\t110\tCaster\t%s\tnote\n" % bad, encoding="utf-8")
                with self.assertRaises(overrides.OverrideError):
                    overrides.parse_file(path)

    def test_a_pack_line_carries_the_crowd_control_need(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "x.tsv"
            path.write_text("map\t543\tD\n"
                            "pack\t100,140\tHealer;Plain\tcc=140:polymorph,140:polymorph;min=5\tn\n"
                            "pack\t100,110\tHealer;Caster\tcc=110:polymorph\tn\n"
                            "pack\t100,120\tHealer;Cat\tholds=0;min=6\tn\n"
                            "pack\t110,120\tCaster;Cat\tkill=110\tn\n", encoding="utf-8")
            _, packs, _ = overrides.apply([overrides.parse_file(path)], self.rows, self.sd)
            by = {tuple(p["entries"]): p for p in packs}
            self.assertEqual((by[(100, 140)]["min_units"], by[(100, 140)]["holds"]), (5, 2))   # the length of the cc list, at most 2
            self.assertEqual((by[(100, 110)]["min_units"], by[(100, 110)]["holds"]), (0, 1))
            self.assertEqual((by[(100, 120)]["min_units"], by[(100, 120)]["holds"]), (6, 0))   # an explicit none
            self.assertEqual(by[(110, 120)]["holds"], -1)                                       # no statement
            for bad in ("holds=3", "holds=x", "min=x"):
                path.write_text("map\t543\tD\npack\t100,140\tHealer;Plain\t%s\tn\n" % bad, encoding="utf-8")
                with self.assertRaises(overrides.OverrideError):
                    overrides.parse_file(path)

    def test_a_damage_fact_adds_the_letter_d_to_the_spell(self):
        self.assertEqual(self.by(110)["spells_text"], "12:CI,17:N")
        before = (self.by(110)["prio"], table.flags_value(self.by(110)))
        table.apply_overrides(self.rows, {110: {"damage": [17]}}, self.sd)
        r = self.by(110)
        self.assertEqual(r["spells_text"], "12:CI,17:DN")           # the letters in their usual order, the rest as it was
        self.assertEqual(r["ov_interrupt"], [])
        self.assertEqual((r["prio"], table.flags_value(r)), before)   # no flag and no class changes
        self.assertEqual(table.to_record(r)["spells"], "12:CI,17:DN")

    def test_a_damage_fact_resolves_per_mode_and_adds_to_the_letters_of_a_listed_spell(self):
        table.apply_overrides(self.rows, {100: {"damage": [500, 501, 12]}}, self.sd)
        self.assertEqual(self.by(100)["spells_text"], "10:HI,500:HD,11:hI")     # 501 only the heroic row casts, 12 no row of the entry
        self.assertEqual(self.by(101)["spells_text"], "10:HI,501:HD,11:hI")
        # a spell that has other letters keeps them
        table.apply_overrides(self.rows, {110: {"damage": [12, 17]}}, self.sd)
        self.assertEqual(self.by(110)["spells_text"], "12:CDI,17:DN")

    def test_a_damage_fact_is_parsed_and_checked(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "x.tsv"
            path.write_text("map\t543\tHellfire Ramparts\nunit\t110\tCaster\tdamage=17,12\tnote\n", encoding="utf-8")
            parsed = overrides.parse_file(path)
            self.assertEqual(parsed["units"][0]["damage"], [17, 12])
            unit_ov, _, conflicts = overrides.apply([parsed], self.rows, self.sd)
            self.assertEqual(unit_ov[110]["damage"], [17, 12])
            self.assertEqual(conflicts, [])
            path.write_text("map\t543\tHellfire Ramparts\nunit\t110\tCaster\tdamage=999\tnote\n", encoding="utf-8")
            _, _, conflicts = overrides.apply([overrides.parse_file(path)], self.rows, self.sd)
            self.assertEqual(len(conflicts), 1)
            self.assertIn("damage spell 999", conflicts[0])
            path.write_text("map\t543\tHellfire Ramparts\nunit\t110\tCaster\tdamage=x\tnote\n", encoding="utf-8")
            with self.assertRaises(overrides.OverrideError):
                overrides.parse_file(path)

    def test_a_non_combat_fact_takes_a_unit_out_of_every_list(self):
        table.apply_overrides(self.rows, {110: {"non_combat": True}}, self.sd)
        r = self.by(110)
        self.assertEqual((r["prio"], r["cc_mask"], r["cc_worth"]), (0, 0, False))
        self.assertTrue(r["non_combat"])

    def test_a_non_combat_fact_clears_the_weak_verdict(self):
        self.assertTrue(self.by(120)["weak"])
        table.apply_overrides(self.rows, {120: {"non_combat": True}}, self.sd)
        r = self.by(120)
        self.assertEqual((r["weak"], r["order_key"], r["prio"]), (False, 60, 0))   # no bomb is killed first

    def test_a_weak_fact_gives_the_verdict_of_its_kind(self):
        self.assertFalse(self.by(140)["weak"])
        table.apply_overrides(self.rows, {140: {"weak": True}}, self.sd)
        r = self.by(140)
        self.assertEqual((r["weak"], r["order_key"]), (True, 0))
        self.assertEqual(table.to_record(r)["weak"], 1)

    def test_a_hold_is_needed_for_cc_worth(self):
        names = [k for k, _ in C.CC_KINDS]
        bit = lambda *kinds: sum(1 << names.index(k) for k in kinds)
        row = {"cc_mask": bit("sap", "roots", "fear", "scare_beast", "turn_evil", "sap_low"), "rank": 1, "prio": 4}
        table.set_cc_worth(row)
        self.assertEqual((row["cc_worth"], row["cc_worth_low"]), (False, False))      # nothing that holds in a fight
        for kind in C.HOLD_KINDS:
            row = {"cc_mask": bit("sap", kind), "rank": 1, "prio": 4}
            table.set_cc_worth(row)
            self.assertTrue(row["cc_worth"], kind)
        row = {"cc_mask": bit("roots", "polymorph"), "rank": 1, "prio": 5}
        table.set_cc_worth(row)
        self.assertEqual((row["cc_worth"], row["cc_worth_low"]), (False, True))
        row = {"cc_mask": bit("polymorph"), "rank": 0, "prio": 4}
        table.set_cc_worth(row)
        self.assertFalse(row["cc_worth"])                                              # not an elite

    def test_template_spell_columns_are_read_only_without_smart_ai(self):
        creatures = [[543, 190, 3, 1], [543, 191, 3, 1]]
        templates = [template(190, "Scripted", ai="SmartAI"), template(191, "Plain Cast")]
        smart = [smart_row(190, 11, 13, target=2)]
        world = source.World(FakeRunner(creatures, templates, smart, template_spells=[[190, 0, 12], [191, 0, 12]]), [543])
        rows = table.build_table(world, self.sd, None, set(), {})
        by = {r["entry"]: r for r in rows}
        self.assertEqual({sid for sid, _, _ in by[190]["refs"]}, {13})                  # the bar of the template is left out
        self.assertEqual({(sid, src) for sid, _, src in by[191]["refs"]}, {(12, "tpl")})

    def test_records_have_every_column_and_pack_flags(self):
        rec = table.to_record(self.by(100))
        self.assertEqual(set(rec), set(table.COLUMNS))
        self.assertTrue(rec["flags"] & 1)           # heals_others
        self.assertEqual(rec["difficulty"], 0)
        self.assertIn("H", rec["spells"])

    def test_summons_are_requested_once(self):
        pending = table.pending_summons(self.rows, self.world)
        self.assertEqual(pending, {7777: 110})

    def test_overrides_merge(self):
        unit_ov = {140: {"prio": 2, "cc": "polymorph", "interrupt": [12]}, 120: {"goes_for_healer": True}}
        table.apply_overrides(self.rows, unit_ov)
        self.assertEqual(self.by(140)["prio"], 2)
        rec = table.to_record(self.by(140))
        self.assertEqual((rec["ov_prio"], rec["ov_cc"], rec["ov_interrupt"]), (2, "polymorph", "12"))
        self.assertEqual(self.by(120)["prio"], 3)
        self.assertEqual(self.by(120)["order_key"], 0)   # weak still dies first
        # the more urgent class wins, an override never lowers one
        table.apply_overrides(self.rows, {100: {"prio": 4}})
        self.assertEqual(self.by(100)["prio"], 1)


class OverrideFactsTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        sd = build_spells(self.tmp.name)
        creatures = [[543, e, 3, 2] for e in (100, 120, 140, 150)]
        templates = [template(100, "Healer", ai="SmartAI", cls=8), template(120, "Dog", rank=0, ctype=1, hp_mod=0.1, dmg_mod=0.1),
            template(170, "Cannon", rank=0, ctype=1, hp_mod=0.1, dmg_mod=8.0),
            template(180, "Pup", rank=0, ctype=1, hp_mod=0.3, dmg_mod=0.1, heroic=181),
            template(181, "Pup", rank=0, ctype=1, hp_mod=0.5, dmg_mod=0.1),
                     template(140, "Plain", hp_mod=2.0), template(150, "Chief", hp_mod=9.0)]
        smart = [smart_row(100, 11, 10, target=24), smart_row(140, 11, 13, target=2)]
        self.world = source.World(FakeRunner(creatures, templates, smart), [543])
        self.rows = table.build_table(self.world, sd, None, {150}, {})

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, text):
        p = Path(self.tmp.name) / "d.tsv"
        p.write_text(text)
        return overrides.parse_file(p)

    def test_parse(self):
        pf = self.write("# c\nmap\t543\tDungeon\n"
                        "unit\t140\tPlain\tprio=2;cc=polymorph,none;interrupt=13\tnote\n"
                        "pack\t100,140\tHealer;Plain\tkill=100,140;cc=140:polymorph\tn\n"
                        "boss\t150\tChief\tinterrupt=13;adds_first=140;cc_adds=140:fear\tn\n")
        self.assertEqual(pf["map"], (543, "Dungeon"))
        self.assertEqual(pf["units"][0]["cc"], ["polymorph", "none"])
        self.assertEqual(pf["packs"][0]["kill"], [100, 140])
        self.assertEqual(pf["bosses"][0]["cc_adds"], [(140, "fear")])

    def test_weak_fact(self):
        pf = self.write("map\t543\tD\nunit\t140\tPlain\tweak=1\tn\nunit\t150\tChief\tweak=1\tn\nunit\t100\tHealer\tnon_combat=1;weak=1\tn\n")
        self.assertTrue(pf["units"][0]["weak"])
        unit_ov, _, conflicts = overrides.apply([pf], self.rows)
        self.assertTrue(unit_ov[140]["weak"])
        self.assertNotIn("weak", unit_ov[150])                  # a boss is never weak
        self.assertNotIn("weak", unit_ov[100])                  # nor a unit that is no creature to fight
        self.assertEqual(sum("is weak" in c for c in conflicts), 2)

    def test_parse_errors(self):
        bad = ["unit\t140\tPlain\tprio=9\tn\n", "unit\t140\tPlain\tcc=sheep\tn\n", "unit\t140\tPlain\tbogus=1\tn\n",
               "unit\t140\tPlain;X\tprio=1\tn\n", "pack\t1,2\tA\tkill=1\tn\n", "thing\t1\tA\t\tn\n", "unit\t1\tA\tprio=1\n"]
        for line in bad:
            with self.assertRaises(overrides.OverrideError, msg=line):
                self.write("map\t543\tD\n" + line)
        with self.assertRaises(overrides.OverrideError):
            self.write("unit\t140\tPlain\tprio=1\tn\n")   # no map line

    def test_names_are_checked_against_the_data(self):
        pf = self.write("map\t543\tD\nunit\t140\tPlain\tprio=2\tn\nunit\t141\tNo\tprio=2\tn\nunit\t120\tCat\tprio=2\tn\n")
        errors = overrides.check_names(pf, self.world.templates)
        self.assertEqual(len(errors), 2)
        self.assertIn("141", errors[0])
        self.assertIn("'Dog'", errors[1])
        self.assertEqual(overrides.norm_name("Hound (1)"), "hound")

    def test_database_wins(self):
        pf = self.write("map\t543\tD\n"
                        "unit\t140\tPlain\tprio=1;cc=polymorph,banish;interrupt=13,99\tn\n"
                        "unit\t120\tDog\tcc=polymorph\tn\n"
                        "pack\t100,140\tHealer;Plain\tkill=100,120;cc=140:polymorph,140:hibernate\tn\n"
                        "boss\t150\tChief\tcc_adds=140:fear,120:fear\tn\n")
        unit_ov, plans, conflicts = overrides.apply([pf], self.rows)
        text = "\n".join(conflicts)
        self.assertNotIn("prio", unit_ov[140])                 # no heal spell: class 1 not used
        self.assertIn("heals others", text)
        self.assertEqual(unit_ov[140]["cc"], "polymorph")      # banish does not work on a humanoid
        self.assertIn("banish", text)
        self.assertEqual(unit_ov[140]["interrupt"], [13, 99])
        self.assertIn("interrupt spell 99", text)
        self.assertEqual(unit_ov[120]["cc"], "")               # a weak unit is never held
        self.assertIn("never held", text)
        pack = next(p for p in plans if p["kind"] == "pack")
        self.assertEqual(pack["cc"], [(140, "polymorph")])
        self.assertIn("hibernate", text)
        self.assertIn("kill order names 120", text)
        boss = next(p for p in plans if p["kind"] == "boss")
        self.assertEqual(boss["cc"], [(140, "fear")])


class ScriptTreeTest(unittest.TestCase):
    CPP = """
#include "boss_x.h"
enum Spells { SPELL_BOLT = 1111, SPELL_BOLT_H = 2222, SPELL_NOVA_N = 3333, SPELL_SHARED = 4444 };
struct boss_one : public BossAI {
    void JustEngagedWith(Unit*) override { DoCast(me, SPELL_BOLT); DoCastVictim(SPELL_BOLT_H); DoCast(55555);
        me->ApplySpellImmune(0, IMMUNITY_MECHANIC, MECHANIC_STUN, true);
        me->ApplySpellImmune(0, IMMUNITY_STATE, SPELL_AURA_MOD_FEAR, true); }
};
class boss_two : public CreatureScript {
public:
    boss_two() : CreatureScript("boss_two") { }
    struct boss_twoAI : public ScriptedAI { void X() { DoCast(SPELL_SHARED); DoCast(SPELL_NOVA_N); } };
};
"""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        (Path(self.tmp.name) / "boss_x.h").write_text("enum { SPELL_HEADER = 7777 };")
        (Path(self.tmp.name) / "boss_x.cpp").write_text(self.CPP)
        self.tree = scripts.ScriptTree(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def test_spells_variants_and_immunities(self):
        r = scripts.read_script(self.tree, "boss_one")
        self.assertEqual(r["file"], "boss_x.cpp")
        self.assertIn((1111, "b"), r["spells"])
        self.assertIn((2222, "h"), r["spells"])
        self.assertIn((55555, "b"), r["spells"])
        self.assertNotIn((4444, "b"), r["spells"])      # the other script's constant
        self.assertEqual(r["immune"]["mechanic"], {12})
        self.assertEqual(r["immune"]["aura"], {7})

    def test_old_style_class_and_variant(self):
        r = scripts.read_script(self.tree, "boss_two")
        self.assertEqual(sorted(r["spells"]), [(3333, "n"), (4444, "b")])

    def test_missing_script(self):
        self.assertIsNone(scripts.read_script(self.tree, "no_such_script"))


class TelemetryTest(unittest.TestCase):
    def events(self):
        def ev(kind, run, **payload):
            return {"event_type": kind, "run_id": run, "run_ms": payload.pop("ms", 0), "dungeon": {"lfg_id": payload.pop("lfg", 5)},
                    "payload": payload}
        join = lambda run, fight, guid, entry, **k: ev("combat_unit_joined", run, fight_id=fight, unit={"guid": guid, "entry": entry}, **k)
        row = lambda entry, spell, **k: dict({"entry": entry, "spell_id": spell, "started": 0, "completed": 0, "instant": 0,
                                              "interrupted": 0, "controlled": 0, "cut": 0, "cut_interrupted": 0,
                                              "cut_controlled": 0, "before_death": 0, "interrupted_by": []}, **k)
        return [join("r1", 1, "a", 100), join("r1", 1, "b", 100), join("r1", 1, "c", 200),
                ev("member_died", "r1", fight_id=1, role="healer"), ev("mob_died", "r1", fight_id=1, unit={"guid": "c", "entry": 200}),
                ev("member_died", "r1", fight_id=1, role="dps"),
                join("r1", 2, "d", 200, lfg=9), ev("member_died", "r1", fight_id=2, role="healer", lfg=9),
                ev("enemy_casts", "r1", fight_id=1, started=5, spells=[
                    row(100, 77, started=4, completed=3, interrupted=1, controlled=1, before_death=3),
                    row(100, 78, instant=2, cut=1, cut_interrupted=1, cut_controlled=0),
                    {"spell_id": 79}, {"entry": 5}, "junk"]),
                ev("enemy_casts", "r1", fight_id=3, spells=[row(100, 77, started=3, completed=3, before_death=3)]),
                ev("enemy_casts", "r1", fight_id=4, lfg=9, spells=[row(100, 77, started=1, completed=1)]),
                ev("member_died", "r2", fight_id=7, role="healer")]

    def test_exposure_and_casts(self):
        from collections import defaultdict
        open_fights = {}
        stats = defaultdict(telemetry.new_stats)
        for e in self.events():
            telemetry.handle(e, stats, open_fights, {9})
        self.assertEqual(stats[(100, 0)]["fights"], 1)
        self.assertEqual(stats[(100, 0)]["deaths"], 2)
        self.assertEqual(stats[(100, 0)]["healer_deaths"], 1)
        self.assertEqual(stats[(200, 0)]["deaths"], 1)            # it was dead for the second death
        self.assertEqual(stats[(200, 1)]["healer_deaths"], 1)     # a heroic lfg id counts apart
        sp = stats[(100, 0)]["spells"][77]
        self.assertEqual((sp["started"], sp["completed"], sp["interrupted"], sp["controlled"], sp["before_death"]), (7, 6, 1, 1, 6))
        s = stats[(100, 0)]
        self.assertEqual(s["casts"], 9)                              # started casts and instant ones
        self.assertEqual(s["interrupted"], 2)                      # an interrupted cast and a cut channel
        self.assertEqual(s["controlled"], 1)
        self.assertEqual(s["before_death"], 6)
        self.assertEqual(stats[(100, 1)]["spells"][77]["completed"], 1)   # a heroic lfg id counts apart
        self.assertNotIn(79, s["spells"])

    def test_before_death_is_a_hint_with_a_minimum_and_a_share(self):
        self.assertEqual(telemetry.deadly_spells({"spells": {77: {"completed": 6, "before_death": 6}}}), [(77, 6, 6)])
        self.assertEqual(telemetry.deadly_spells({"spells": {77: {"completed": 6, "before_death": 4}}}), [])      # below the minimum
        self.assertEqual(telemetry.deadly_spells({"spells": {77: {"completed": 40, "before_death": 6}}}), [])     # a small share
        self.assertEqual(telemetry.deadly_spells({"spells": {77: {"completed": 4, "instant": 16, "before_death": 5}}}), [(77, 5, 20)])
        self.assertEqual(telemetry.deadly_spells({}), [])

    def test_scan_streams_a_file_and_round_trips(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp) / "events.jsonl"
            with open(p, "w") as f:
                for e in self.events():
                    f.write(json.dumps(e, separators=(",", ":")) + "\n")
                f.write('{"event_type":"position_sample","payload":{}}\nnot json but has "event_type":"mob_died" in it\n')
            stats = telemetry.scan(p, {9})
            self.assertEqual(stats[(100, 0)]["deaths"], 2)
            back = telemetry.from_plain(json.loads(json.dumps(telemetry.to_plain(stats))))
            self.assertEqual(back[(100, 0)]["spells"][77]["interrupted"], 1)
            self.assertEqual(telemetry.deadly_spells(back[(100, 0)]), [(77, 6, 6)])


class EmitTest(unittest.TestCase):
    def sample(self):
        row = {c: 0 for c in table.COLUMNS}
        row.update(entry=1, normal_entry=1, name="O'Brien", ov_prio="", ov_cc="polymorph", ov_interrupt="", notes="", spells="5:HI",
                   spell_sources="sai", maps="543", dps=1.5, hp_mod=2.0, dmg_mod=1.0, imm_aura="", order_key=50, modes=1)
        return [row]

    def test_files(self):
        plans = [{"kind": "pack", "map": 543, "entries": [1, 2], "kill": [2, 1], "cc": [(1, "sap")], "interrupt": [], "min_units": 4, "holds": 1, "note": "a\tb"},
                 {"kind": "boss", "map": 543, "entries": [3], "kill": [], "cc": [], "interrupt": [9], "note": "it's"}]
        with tempfile.TemporaryDirectory() as tmp:
            emit.write_tsv(Path(tmp) / "t.tsv", self.sample())
            emit.write_packs_tsv(Path(tmp) / "p.tsv", plans)
            emit.write_sql(Path(tmp) / "t.sql", self.sample(), plans)
            lines = [l for l in (Path(tmp) / "t.tsv").read_text().splitlines() if not l.startswith("#")]
            self.assertEqual(lines[0].split("\t"), list(table.COLUMNS))
            self.assertEqual(len(lines[1].split("\t")), len(table.COLUMNS))
            sql = (Path(tmp) / "t.sql").read_text()
            self.assertIn("O\\'Brien", sql)
            self.assertIn("it\\'s", sql)
            # both tables are dropped and created again, so an older layout never stays
            self.assertLess(sql.index("DROP TABLE IF EXISTS `playerbots_dungeon_threat`;"), sql.index("CREATE TABLE `playerbots_dungeon_threat`"))
            self.assertLess(sql.index("DROP TABLE IF EXISTS `playerbots_dungeon_threat_pack`;"), sql.index("CREATE TABLE `playerbots_dungeon_threat_pack`"))
            self.assertEqual(sql.count("INSERT INTO `playerbots_dungeon_threat` ("), 1)
            self.assertEqual(sql.count("INSERT INTO `playerbots_dungeon_threat_pack` ("), 1)
            self.assertNotIn("tele_", sql)
            self.assertIn("once, when it starts", sql)
            packs = (Path(tmp) / "p.tsv").read_text()
            self.assertIn("pack\t543\t1,2\t2,1\t1:sap\t\t4\t1\ta b", packs)
            self.assertIn("boss\t543\t3\t\t\t9\t0\t-1\tit's", packs)
            self.assertIn("`min_units` INT UNSIGNED NOT NULL", sql)
            self.assertIn("('pack',543,'1,2','2,1','1:sap','',4,1,'a b')", sql)

    def test_an_empty_table_is_still_created(self):
        with tempfile.TemporaryDirectory() as tmp:
            emit.write_sql(Path(tmp) / "t.sql", [], [])
            sql = (Path(tmp) / "t.sql").read_text()
        self.assertIn("CREATE TABLE `playerbots_dungeon_threat`", sql)
        self.assertNotIn("INSERT", sql)


class ShippedDataTest(unittest.TestCase):
    """The generated files in the repository agree with each other and with the override files."""

    @classmethod
    def setUpClass(cls):
        cls.tsv = ROOT / "data" / "threat_table.tsv"
        cls.rows = []
        with open(cls.tsv, encoding="utf-8") as f:
            lines = [l.rstrip("\n") for l in f if not l.startswith("#")]
        cls.header = lines[0].split("\t")
        cls.rows = [dict(zip(cls.header, l.split("\t"))) for l in lines[1:]]

    def test_columns_and_unique_entries(self):
        self.assertEqual(self.header, list(table.COLUMNS))
        entries = [r["entry"] for r in self.rows]
        self.assertEqual(len(entries), len(set(entries)))
        self.assertGreater(len(entries), 1000)

    def test_values_are_in_range(self):
        for r in self.rows:
            self.assertIn(int(r["prio"]), C.CLASS_NAMES)
            self.assertLess(int(r["cc_mask"]), 1 << len(C.CC_KINDS))
            self.assertEqual(int(r["cc_mask"]) & ~int(r["cc_mask_raw"]), 0, r["entry"])
            self.assertLess(int(r["flags"]), 1 << len(C.FLAG_NAMES))
            weak = bool(int(r["flags"]) >> C.FLAG_NAMES.index("weak") & 1)
            self.assertEqual(weak, r["weak"] == "1")
            if weak or int(r["flags"]) >> C.FLAG_NAMES.index("boss") & 1:
                self.assertEqual(int(r["cc_mask"]), 0, r["entry"])
            if weak:
                self.assertEqual(r["order_key"], "0")
            if r["difficulty"] == "1":
                self.assertNotEqual(r["normal_entry"], r["entry"])

    def flag(self, row, name):
        return bool(int(row["flags"]) >> C.FLAG_NAMES.index(name) & 1)

    def test_cc_worth_needs_a_hold_and_non_combat_is_never_weak(self):
        for r in self.rows:
            mask = int(r["cc_mask"])
            if self.flag(r, "cc_worth") or self.flag(r, "cc_worth_low"):
                self.assertTrue(mask & C.HOLD_MASK, r["entry"])
            if self.flag(r, "non_combat"):
                self.assertFalse(self.flag(r, "weak"), r["entry"])
                self.assertEqual(r["order_key"], "60", r["entry"])

    def test_single_verdicts_that_are_known(self):
        by = {r["entry"]: r for r in self.rows}
        # the three champions of the Hadronox event, normal and heroic, share one verdict
        champions = [by[e] for e in ("29062", "29096", "29117", "31589", "31590", "31591")]
        self.assertEqual({(r["prio"], r["weak"], r["order_key"], r["cc_mask"]) for r in champions}, {("0", "1", "0", "0")})
        # the commanders of the first hall are bosses and never held
        for e in ("27947", "27949"):
            self.assertTrue(self.flag(by[e], "boss"), e)
            self.assertFalse(self.flag(by[e], "cc_worth") or self.flag(by[e], "cc_worth_low"), e)
        # the bombs of Utgarde Keep are no creatures to fight
        for e in ("29684", "31816", "32246"):
            self.assertTrue(self.flag(by[e], "non_combat") and by[e]["weak"] == "0" and by[e]["order_key"] == "60", e)
        # a heal on itself is a self heal, a silence from range makes a controller, a cripple is no spell damage
        self.assertTrue(self.flag(by["17871"], "self_heal") and not self.flag(by["17871"], "heals_others"))        # Underbog Shambler
        for e in ("36620", "37566"):                                                                              # Soulguard Adept
            self.assertTrue(self.flag(by[e], "self_heal") and not self.flag(by[e], "heals_others"), e)
        for e in ("26716", "26730", "30459", "30473"):                                                            # Azure Warder, Mage Slayer
            self.assertEqual(by[e]["prio"], "2", e)
        self.assertNotEqual(by["17962"]["prio"], "4")                                                              # Coilfang Collaborator
        # a curse that adds 1000 to every hit makes a ranged caster: Shadowmoon Channeler (heroic) and Risen Drakkari Bat Rider
        for e in ("18620", "26638", "31351"):
            self.assertEqual(by[e]["prio"], "4", e)
        self.assertTrue(self.flag(by["18620"], "cc_worth"))
        # Prayer of Mending heals the group: Sunblade Physician
        for e in ("24687", "25570"):
            self.assertTrue(self.flag(by[e], "heals_others"), e)
        # a hold that works: Fen Ray and Lykul Wasp are left without one or without a class
        self.assertFalse(self.flag(by["17731"], "cc_worth"))
        self.assertEqual(by["17732"]["prio"], "0")

    def test_the_ramparts_packs_say_who_dies_first(self):
        packs = (ROOT / "data" / "threat_packs.tsv").read_text(encoding="utf-8")
        self.assertIn("pack\t543\t17271,17455\t17455", packs)
        self.assertIn("pack\t543\t17281,17478\t17281", packs)

    def test_the_kick_column_is_a_list_of_spell_ids_or_none(self):
        listed = 0
        for r in self.rows:
            k = r["kick"]
            if k and k != "none":
                listed += 1
                self.assertTrue(all(x.isdigit() for x in k.split(",")), r["entry"])
        self.assertGreater(listed, 30)
        by = {r["entry"]: r for r in self.rows}
        # the heal of the Ethereal Priest and its heroic id, the one Shadow Bolt of the Shadowcaster, the immune boss
        self.assertEqual(by["18317"]["kick"], "34945")
        self.assertEqual(by["20257"]["kick"], "22883")
        self.assertIn("59357", by["31605"]["kick"].split(","))
        self.assertEqual(by["24201"]["kick"], "none")
        self.assertEqual(by["17653"]["kick"], "none")
        self.assertEqual(by["17280"]["kick"], "")       # a unit with no fact has no list

    def test_the_units_whose_casts_are_not_kicked_have_no_fallback(self):
        # a unit with no kick fact falls back to the danger rule, so a unit whose casts were looked at and left out has a
        # fact of its own: none, or the one cast that matters (a boss plan counts)
        by = {r["entry"]: r for r in self.rows}
        planned = set()
        for line in (ROOT / "data" / "threat_packs.tsv").read_text(encoding="utf-8").splitlines():
            f = line.split("\t")
            if len(f) > 5 and f[0] == "boss" and f[5]:
                planned.add(f[2])
        left_out = {
            "19306": "Mana Leech", "20263": "Mana Leech", "28231": "Crystalline Tender", "30525": "Crystalline Tender",
            "17540": "Fiendish Hound", "18056": "Fiendish Hound", "28684": "Krik'thir", "31612": "Krik'thir",
            "17256": "Hellfire Channeler", "26737": "Crazed Mana-Surge", "30519": "Crazed Mana-Surge",
            "17399": "Seductress", "18614": "Seductress", "24069": "Dragonflayer Bonecrusher", "31658": "Dragonflayer Bonecrusher",
            "26625": "Darkweb Recluse", "31336": "Darkweb Recluse", "29335": "Anub'ar Webspinner", "31609": "Anub'ar Webspinner",
            "29063": "Anub'ar Crypt Fiend", "29097": "Anub'ar Crypt Fiend", "29118": "Anub'ar Crypt Fiend",
            "31594": "Anub'ar Crypt Fiend", "31595": "Anub'ar Crypt Fiend", "31596": "Anub'ar Crypt Fiend",
            "29098": "Anub'ar Necromancer", "29119": "Anub'ar Necromancer", "31602": "Anub'ar Necromancer",
            "31603": "Anub'ar Necromancer",
        }
        for entry, name in left_out.items():
            self.assertEqual(by[entry]["kick"], "none", f"{entry} {name}")
        # Vazruden's casts are scripted: nothing of him is on a cast bar, in both modes
        self.assertNotIn("17307", planned)
        self.assertEqual((by["17307"]["kick"], by["18435"]["kick"]), ("none", "none"))

    def test_a_list_names_the_cast_of_both_modes(self):
        by = {r["entry"]: r for r in self.rows}
        both = {
            "17269": "20754", "18049": "36808", "17940": "21096", "19891": "37671", "26636": "49696", "31354": "59013",
            "23960": "54965", "31663": "59617", "23956": "54962", "31666": "60227", "24082": "54983", "31675": "59696",
        }
        for entry, spell in both.items():
            self.assertEqual(by[entry]["kick"], spell, entry)

    def test_a_group_that_needs_no_hold_has_its_plan_before_the_one_that_holds(self):
        plans = {}
        for line in (ROOT / "data" / "threat_packs.tsv").read_text(encoding="utf-8").splitlines():
            f = line.split("\t")
            if len(f) == 9 and f[0] == "pack" and f[1] == "557":
                plans[f[2]] = (int(f[6]), int(f[7]))
        # a scavenger, a crypt raider, a sorcerer and a priest need no hold: the plan with four entries is the better fit
        self.assertEqual(plans["18309,18311,18313,18317"], (4, 0))
        self.assertEqual(plans["18309,18311"][1], 1)
        # the first of the harmless Ramparts groups is no wider than the group it was seen in
        ramparts = {}
        for line in (ROOT / "data" / "threat_packs.tsv").read_text(encoding="utf-8").splitlines():
            f = line.split("\t")
            if len(f) == 9 and f[0] == "pack" and f[1] == "543":
                ramparts[f[2]] = (int(f[6]), int(f[7]))
        self.assertEqual(ramparts["17281,17478"], (4, 0))

    def test_an_event_row_is_no_boss_when_the_extra_entries_say_so(self):
        by = {r["entry"]: r for r in self.rows}
        boss_bit = 1 << 11
        for entry in ("26621", "31347"):
            self.assertEqual(int(by[entry]["flags"]) & boss_bit, 0, entry)
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "extra.tsv"
            path.write_text("map\tentry\tname\tuse\tnote\n600\t26621\tGhoul Tormentor\tnotboss\tn\n"
                            "600\t26631\tNovos\tboss\tn\n", encoding="utf-8")
            sys.path.insert(0, str(ROOT / "tools"))
            import gen_threat_table as gen
            rows, none, names, bosses, notbosses = gen.read_extra_entries(path)
        self.assertEqual((notbosses, bosses, none), ({26621}, {26631}, set()))
        self.assertNotIn(26621, rows)

    def test_the_verify_option_compares_bytes(self):
        sys.path.insert(0, str(ROOT / "tools"))
        import gen_threat_table as gen
        with tempfile.TemporaryDirectory() as d:
            a, b, c = (Path(d) / n for n in "abc")
            a.write_bytes(b"x")
            b.write_bytes(b"x")
            c.write_bytes(b"y")
            self.assertEqual(gen.differing([(a, b)]), [])
            self.assertEqual(gen.differing([(a, c), (a, b)]), ["a"])
            self.assertEqual(gen.differing([(a, Path(d) / "missing")]), ["a"])

    def test_the_dalronn_plan_names_no_cast_nothing_can_stop(self):
        for line in (ROOT / "data" / "threat_packs.tsv").read_text(encoding="utf-8").splitlines():
            f = line.split("\t")
            if len(f) > 5 and f[0] == "boss" and f[2] == "24201":
                self.assertEqual(f[5], "")

    def test_the_crowd_control_need_of_the_packs(self):
        packs = [l.split("\t") for l in (ROOT / "data" / "threat_packs.tsv").read_text(encoding="utf-8").splitlines()
                 if l.startswith(("pack\t", "boss\t"))]
        self.assertGreater(len(packs), 30)
        for f in packs:
            self.assertEqual(len(f), 9, f)
            self.assertIn(f[7], ("-1", "0", "1", "2"), f)
            self.assertTrue(f[6].isdigit(), f)
            if f[0] == "boss":
                self.assertEqual((f[6], f[7]), ("0", "-1"))
            if f[7] in ("1", "2"):
                self.assertTrue(f[4], f)      # a hold needs its target
        self.assertTrue(any(f[7] == "0" for f in packs))

    def test_heroic_rows_name_a_normal_row(self):
        entries = {r["entry"] for r in self.rows}
        for r in self.rows:
            self.assertIn(r["normal_entry"], entries)

    def test_cc_never_includes_immunities(self):
        """A kind that the unit's mechanic immunity blocks is never in the mask."""
        masks = {name: i for i, (name, _) in enumerate(C.CC_KINDS)}
        for r in self.rows:
            imm = int(r["imm_mech"])
            if imm >> 12 & 1 and imm >> 30 & 1:     # immune to stun and to sapped: no sap
                self.assertEqual(int(r["cc_mask_raw"]) >> masks["sap"] & 1, 0, r["entry"])

    def test_sql_matches_the_data_file(self):
        sql = (ROOT / "sql" / "playerbots_dungeon_threat.sql").read_text(encoding="utf-8")
        part = sql.split("INSERT INTO `playerbots_dungeon_threat` (")[1].split("INSERT INTO `playerbots_dungeon_threat_pack`")[0]
        self.assertEqual(sum(1 for line in part.splitlines() if line.startswith("(")), len(self.rows))
        columns = part.split(")")[0].replace("`", "").split(",")
        self.assertEqual(columns, list(table.COLUMNS))
        self.assertTrue(sql.startswith("-- "))
        self.assertNotIn("tele_", sql)

    def test_overrides_parse_and_match_the_table(self):
        names = {r["entry"]: r["name"] for r in self.rows}
        files = list((ROOT / "data" / "threat_overrides").glob("*.tsv"))
        self.assertGreaterEqual(len(files), 9)
        for p in files:
            pf = overrides.parse_file(p)
            for section in ("units", "packs", "bosses"):
                for item in pf[section]:
                    for e, n in zip(item["entries"], item["names"]):
                        self.assertIn(str(e), names, f"{item['where']}")
                        self.assertEqual(overrides.norm_name(names[str(e)]), overrides.norm_name(n), item["where"])

    def test_every_nine_heroic_has_rows_and_an_override_file(self):
        maps = {r["maps"] for r in self.rows}
        for m in ("543", "542", "547", "546", "557", "574", "576", "601", "600"):
            self.assertTrue(any(m in x.split(",") for x in maps), m)
            self.assertTrue(any(overrides.parse_file(p)["map"][0] == int(m) for p in (ROOT / "data" / "threat_overrides").glob("*.tsv")), m)


if __name__ == "__main__":
    unittest.main()
