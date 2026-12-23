"""The facts of a spell as the client data (Spell.dbc and its small side files) states them.

The record layout is the core's SpellEntry (DBCStructure.h); the enum values are those of its SharedDefines.h. Nothing here
decides what a spell is for: `categories.py` does.
"""
from tools.threat.dbc import Dbc, as_float, signed

# --- Spell.dbc field indexes ------------------------------------------------------------------------
F_ID, F_CATEGORY, F_DISPEL, F_MECHANIC = 0, 1, 2, 3
F_ATTR0, F_ATTR1, F_ATTR2, F_ATTR3 = 4, 5, 6, 7
F_STANCES, F_STANCES_NOT, F_TARGET_CREATURE_TYPE = 12, 14, 17
F_CAST_TIME, F_RECOVERY, F_CATEGORY_RECOVERY, F_INTERRUPT_FLAGS, F_AURA_INTERRUPT, F_CHANNEL_INTERRUPT = 28, 29, 30, 31, 32, 33
F_MAX_LEVEL, F_BASE_LEVEL, F_SPELL_LEVEL, F_DURATION, F_POWER_TYPE, F_MANA_COST = 37, 38, 39, 40, 41, 42
F_RANGE, F_TOTEM, F_REAGENT, F_REAGENT_COUNT = 46, 50, 52, 60
F_EQUIP_CLASS, F_EQUIP_SUBCLASS = 68, 69
F_EFFECT, F_BASE_POINTS, F_EFF_MECHANIC, F_TARGET_A, F_TARGET_B = 71, 80, 83, 86, 89
F_AURA, F_CHAIN, F_MISC, F_TRIGGER = 95, 104, 110, 116
F_NAME, F_RANK, F_FAMILY, F_PREVENTION, F_SCHOOL = 136, 153, 208, 214, 225

ATTR0_PASSIVE = 0x40
ATTR0_NEXT_SWING = 0x4
ATTR2_NOT_NEED_SHAPESHIFT = 0x80000
AURA_INTERRUPT_DAMAGE = 0x2

# --- effects, auras, mechanics (SharedDefines.h) ------------------------------------------------------
E_SCHOOL_DAMAGE, E_APPLY_AURA, E_HEAL, E_DISPEL, E_SUMMON, E_RESURRECT = 2, 6, 10, 38, 28, 18
E_TRIGGER_MISSILE, E_TRIGGER_SPELL, E_INTERRUPT_CAST, E_HEAL_MAX_HEALTH, E_THREAT, E_RESURRECT_NEW = 32, 64, 68, 67, 63, 113
E_ATTACK_ME, E_LEARN_SPELL, E_SUMMON_OBJECT_WILD, E_HEAL_PCT, E_WEAPON_DAMAGE, E_WEAPON_PCT = 114, 36, 104, 136, 58, 31
E_WEAPON_DAMAGE_NOSCHOOL, E_HEALTH_LEECH, E_PERSISTENT_AREA_AURA, E_APPLY_AREA_AURA_PARTY = 17, 9, 27, 35
E_APPLY_AREA_AURA_RAID, E_APPLY_AREA_AURA_FRIEND, E_APPLY_AREA_AURA_ENEMY, E_TRIGGER_SPELL_WITH_VALUE = 65, 128, 129, 142
E_FORCE_CAST, E_PULL, E_DUMMY = 140, 70, 3
A_POSSESS, A_PERIODIC_DAMAGE, A_DUMMY, A_MOD_CONFUSE, A_MOD_CHARM, A_MOD_FEAR, A_PERIODIC_HEAL = 2, 3, 4, 5, 6, 7, 8
A_MOD_TAUNT, A_MOD_STUN, A_MOD_ROOT, A_MOD_SILENCE, A_MOD_DECREASE_SPEED, A_TRANSFORM = 11, 12, 26, 27, 33, 56
A_MOD_PACIFY_SILENCE = 60

M_CHARM, M_DISORIENTED, M_FEAR, M_ROOT, M_SILENCE, M_SLEEP, M_SNARE, M_STUN = 1, 2, 5, 7, 9, 10, 11, 12
M_FREEZE, M_KNOCKOUT, M_POLYMORPH, M_BANISH, M_SHACKLE, M_TURN, M_HORROR, M_INTERRUPT, M_SAPPED = 13, 14, 17, 18, 20, 23, 24, 26, 30

# targets: the enemy a spell is cast at, the enemy area, friends, the caster
T_ENEMY = {6, 77}
T_ENEMY_AREA = {7, 8, 15, 16, 24, 28, 53, 54, 104}
T_ALLY = {3, 4, 5, 21, 25, 27, 35, 38, 45, 57, 58, 92}
T_ALLY_AREA = {20, 30, 31, 33, 34, 37, 56, 59}
T_SELF = {1, 18, 22}

CREATURE_TYPES = {1: "beast", 2: "dragonkin", 3: "demon", 4: "elemental", 5: "giant", 6: "undead", 7: "humanoid",
                  8: "critter", 9: "mechanical", 10: "not_specified", 11: "totem", 12: "non_combat_pet",
                  13: "gas_cloud"}
DISPEL_TYPES = {1: "magic", 2: "curse", 3: "disease", 4: "poison", 5: "stealth", 6: "invisibility", 9: "enrage"}


class SpellDb:
    """Spell.dbc, SpellRange.dbc, SpellCastTimes.dbc and SpellShapeshiftForm.dbc of one folder."""

    def __init__(self, dbc_dir):
        self.spell = Dbc(f"{dbc_dir}/Spell.dbc")
        self.ranges = Dbc(f"{dbc_dir}/SpellRange.dbc")
        self.cast_times = Dbc(f"{dbc_dir}/SpellCastTimes.dbc")
        forms = Dbc(f"{dbc_dir}/SpellShapeshiftForm.dbc")
        self.forms = {r[0]: forms.string(r[2]) for r in forms.records()}
        self._cache = {}

    def exists(self, spell_id):
        return self.spell.by_id(spell_id) is not None

    def get(self, spell_id):
        """A dict of the facts of the spell, or None when the DBC does not know it."""
        if spell_id in self._cache:
            return self._cache[spell_id]
        s = self.spell.by_id(spell_id)
        out = None if s is None else self._facts(s)
        self._cache[spell_id] = out
        return out

    def _facts(self, s):
        cast = self.cast_times.by_id(s[F_CAST_TIME])
        rng = self.ranges.by_id(s[F_RANGE])
        effects = []
        for i in range(3):
            if s[F_EFFECT + i]:
                effects.append({"effect": s[F_EFFECT + i], "aura": s[F_AURA + i], "mechanic": s[F_EFF_MECHANIC + i],
                                "target_a": s[F_TARGET_A + i], "target_b": s[F_TARGET_B + i], "misc": signed(s[F_MISC + i]),
                                "trigger": s[F_TRIGGER + i], "chain": s[F_CHAIN + i], "points": signed(s[F_BASE_POINTS + i])})
        return {
            "id": s[F_ID], "name": self.spell.string(s[F_NAME]), "rank": self.spell.string(s[F_RANK]),
            "dispel": s[F_DISPEL], "mechanic": s[F_MECHANIC], "attr0": s[F_ATTR0], "attr1": s[F_ATTR1], "attr2": s[F_ATTR2],
            "stances": s[F_STANCES], "stances_not": s[F_STANCES_NOT], "creature_types": s[F_TARGET_CREATURE_TYPE],
            "cast_ms": max(0, signed(cast[1])) if cast else 0, "cooldown_ms": s[F_RECOVERY],
            "category_cooldown_ms": s[F_CATEGORY_RECOVERY], "aura_interrupt": s[F_AURA_INTERRUPT],
            "base_level": s[F_BASE_LEVEL], "spell_level": s[F_SPELL_LEVEL], "max_level": s[F_MAX_LEVEL],
            "power": s[F_POWER_TYPE], "range_hostile": as_float(rng[3]) if rng else 0.0,
            "range_min": as_float(rng[1]) if rng else 0.0,
            "totem_items": [x for x in s[F_TOTEM:F_TOTEM + 2] if x],
            "reagents": [(s[F_REAGENT + i], s[F_REAGENT_COUNT + i]) for i in range(8) if s[F_REAGENT + i]],
            "equip_class": signed(s[F_EQUIP_CLASS]), "equip_subclass": s[F_EQUIP_SUBCLASS],
            "family": s[F_FAMILY], "school": s[F_SCHOOL], "effects": effects,
        }

    def passive(self, spell_id):
        f = self.get(spell_id)
        return bool(f and f["attr0"] & ATTR0_PASSIVE)

    def stance_names(self, f):
        """The forms a spell needs ([] when it needs none or needs none by its attribute)."""
        if not f["stances"] or f["attr2"] & ATTR2_NOT_NEED_SHAPESHIFT:
            return []
        names = []
        for bit in range(32):
            if f["stances"] >> bit & 1:
                names.append(self.forms.get(bit + 1, "form%d" % (bit + 1)))
        return names

    def learned_by(self, spell_id):
        """The spells a spell teaches (its LEARN_SPELL effects), [] when it is no teaching spell."""
        f = self.get(spell_id)
        return [e["trigger"] for e in f["effects"] if e["effect"] == E_LEARN_SPELL and e["trigger"]] if f else []
