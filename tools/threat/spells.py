"""What a spell does to a player, read from Spell.dbc, SpellCastTimes.dbc, SpellDuration.dbc, SpellDifficulty.dbc and
SpellRange.dbc.

The field indexes are the record layout of the core's SpellEntry (server/shared/DataStores/DBCStructure.h),
the enum values are the core's SharedDefines.h (SpellEffects, Mechanics, CreatureType) and
SpellAuraDefines.h (AuraType). Nothing here knows about a creature: `analyse` returns facts of a spell,
`classify.py` decides what they mean for an entry.
"""
from .dbc import Dbc, as_float, signed

# --- Spell.dbc field indexes ----------------------------------------------------------------------
F_ID, F_DISPEL, F_MECHANIC, F_ATTR_EX = 0, 2, 3, 5
F_TARGET_CREATURE_TYPE, F_CAST_TIME = 17, 28
F_INTERRUPT, F_CHANNEL_INTERRUPT = 31, 33
F_DURATION, F_MAX_LEVEL, F_BASE_LEVEL = 40, 37, 38
F_EFFECT, F_DIE_SIDES, F_PER_LEVEL, F_BASE_POINTS, F_EFF_MECH = 71, 74, 77, 80, 83
F_TARGET_A, F_TARGET_B, F_AURA, F_AMPLITUDE, F_MISC, F_TRIGGER = 86, 89, 95, 98, 110, 116
F_RANGE_INDEX = 46
F_NAME, F_RANK, F_PREVENTION, F_SCHOOL = 136, 153, 214, 225

# --- core enums ----------------------------------------------------------------------------------
EFFECT_SCHOOL_DAMAGE, EFFECT_APPLY_AURA, EFFECT_HEALTH_LEECH, EFFECT_HEAL = 2, 6, 9, 10
EFFECT_WEAPON_DAMAGE_NOSCHOOL, EFFECT_WEAPON_PERCENT_DAMAGE, EFFECT_WEAPON_DAMAGE = 17, 31, 58
EFFECT_TRIGGER_MISSILE, EFFECT_TRIGGER_SPELL, EFFECT_HEAL_MAX_HEALTH = 32, 64, 67
EFFECT_INTERRUPT_CAST, EFFECT_POWER_BURN, EFFECT_KNOCK_BACK, EFFECT_PULL, EFFECT_FORCE_CAST = 68, 62, 98, 70, 140
EFFECT_HEAL_PCT, EFFECT_APPLY_AREA_AURA_ENEMY = 136, 129
EFFECT_TRIGGER_SPELL_WITH_VALUE = 142   # Prayer of Mending: the spell it names does the work
EFFECT_HEAL_MECHANICAL = 75
EFFECT_PERSISTENT_AREA_AURA = 27   # a ground effect: Blizzard, Rain of Fire, a fire patch (its aura hurts whoever stands in it)
EFFECT_AREA_AURA_PARTY, EFFECT_AREA_AURA_RAID, EFFECT_AREA_AURA_PET, EFFECT_AREA_AURA_FRIEND, EFFECT_AREA_AURA_OWNER = 35, 65, 119, 128, 143
# area auras that land on the caster's own side (a heal over time of this kind heals the group)
FRIENDLY_AREA_AURAS = {EFFECT_AREA_AURA_PARTY, EFFECT_AREA_AURA_RAID, EFFECT_AREA_AURA_PET, EFFECT_AREA_AURA_FRIEND,
                       EFFECT_AREA_AURA_OWNER}
EFFECT_SUMMON, EFFECT_DISPEL, EFFECT_INSTAKILL = 28, 38, 1
HEAL_EFFECTS = {EFFECT_HEAL, EFFECT_HEAL_MAX_HEALTH, EFFECT_HEAL_PCT, EFFECT_HEAL_MECHANICAL}
DIRECT_DAMAGE_EFFECTS = {EFFECT_SCHOOL_DAMAGE, EFFECT_HEALTH_LEECH}
WEAPON_EFFECTS = {EFFECT_WEAPON_DAMAGE_NOSCHOOL, EFFECT_WEAPON_PERCENT_DAMAGE, EFFECT_WEAPON_DAMAGE}
TRIGGER_EFFECTS = {EFFECT_TRIGGER_MISSILE, EFFECT_TRIGGER_SPELL, EFFECT_FORCE_CAST, EFFECT_TRIGGER_SPELL_WITH_VALUE}
AURA_EFFECTS = {EFFECT_APPLY_AURA, EFFECT_APPLY_AREA_AURA_ENEMY, EFFECT_PERSISTENT_AREA_AURA} | FRIENDLY_AREA_AURAS

AURA_PERIODIC_DAMAGE, AURA_MOD_CONFUSE, AURA_MOD_CHARM, AURA_MOD_FEAR, AURA_PERIODIC_HEAL = 3, 5, 6, 7, 8
AURA_MOD_STUN, AURA_PERIODIC_TRIGGER_SPELL, AURA_MOD_ROOT, AURA_MOD_SILENCE, AURA_MOD_POSSESS = 12, 23, 26, 27, 2
AURA_TRANSFORM, AURA_MOD_PACIFY_SILENCE, AURA_PERIODIC_LEECH, AURA_PERIODIC_MANA_LEECH = 56, 60, 53, 64
AURA_PERIODIC_DAMAGE_PERCENT, AURA_MOD_DECREASE_SPEED = 89, 33
AURA_PROC_TRIGGER_SPELL = 42   # a spell that triggers another on a proc (control on a hit, a shield that stuns the attacker)
AURA_MOD_DAMAGE_TAKEN = 14   # a flat amount added to every hit the target takes (Mark of Shadow, Curse of Blood)
AURA_PRAYER_OF_MENDING = (222, 225)   # only Prayer of Mending has them: a charge on a friend whose heal the core casts
AURA_OBS_MOD_HEALTH = 20    # a heal over time that gives a percentage of the maximum health
CC_AURAS = {AURA_MOD_CONFUSE: "confuse", AURA_MOD_CHARM: "charm", AURA_MOD_FEAR: "fear", AURA_MOD_STUN: "stun",
            AURA_MOD_POSSESS: "charm", AURA_TRANSFORM: "transform"}

MECH_CHARM, MECH_DISORIENTED, MECH_FEAR, MECH_ROOT, MECH_SILENCE, MECH_SLEEP, MECH_SNARE, MECH_STUN = 1, 2, 5, 7, 9, 10, 11, 12
MECH_FREEZE, MECH_KNOCKOUT, MECH_POLYMORPH, MECH_BANISH, MECH_SHACKLE, MECH_TURN, MECH_HORROR = 13, 14, 17, 18, 20, 23, 24
MECH_INTERRUPT, MECH_SAPPED = 26, 30
# a mechanic that takes a party member out of the fight (the group is not able to act)
HARD_CC_MECHANICS = {MECH_CHARM: "charm", MECH_DISORIENTED: "disorient", MECH_FEAR: "fear", MECH_SLEEP: "sleep",
                     MECH_STUN: "stun", MECH_FREEZE: "stun", MECH_KNOCKOUT: "stun", MECH_POLYMORPH: "polymorph",
                     MECH_BANISH: "banish", MECH_SHACKLE: "shackle", MECH_HORROR: "fear", MECH_SAPPED: "sleep",
                     MECH_TURN: "fear"}
SOFT_CC_MECHANICS = {MECH_ROOT: "root", MECH_SNARE: "slow"}

T_SELF = {1, 18, 22}
T_ALLY = {3, 4, 5, 21, 27, 35, 38, 45, 57, 58, 92, 25}   # 38: the nearest creature of an entry (a repair or a heal of a neighbour)
T_ALLY_AREA = {20, 30, 31, 33, 34, 37, 56, 59}
T_ENEMY_AREA = {7, 8, 15, 16, 24, 28, 53, 54, 104}
T_CASTER_ONLY = {0, 1}   # an effect whose targets are only these is a spell on the caster itself
MELEE_RANGE_YD = 8.0

SCHOOL_PHYSICAL = 1
INTERRUPT_FLAG_INTERRUPT = 0x08
PREVENTION_SILENCE = 1
ATTR1_CHANNELED = 0x04 | 0x40


class SpellData:
    """The three dbc files an analysis needs, plus a cache of the analysed spells."""

    def __init__(self, spell_dbc, cast_times_dbc, duration_dbc, difficulty_dbc=None, range_dbc=None):
        self.spell = Dbc(spell_dbc)
        self.cast_times = Dbc(cast_times_dbc)
        self.durations = Dbc(duration_dbc)
        self.difficulty = Dbc(difficulty_dbc) if difficulty_dbc else None
        self.ranges = Dbc(range_dbc) if range_dbc else None
        self._cache = {}
        self._by_spell = None

    def heroic_variant(self, spell_id, heroic):
        """The id a spell has in a dungeon difficulty (SpellDifficulty.dbc: id, normal, heroic, ...; the core picks
        SpellID[spawn mode] and the spawn mode of a heroic dungeon is 1)."""
        if self.difficulty is None:
            return spell_id
        if self._by_spell is None:
            self._by_spell = {}
            for r in self.difficulty.records():
                for sid in r[1:5]:
                    if sid:
                        self._by_spell.setdefault(sid, r)
        rec = self._by_spell.get(spell_id)
        if rec is None:
            return spell_id
        return rec[2 if heroic else 1] or spell_id

    def cast_ms(self, spell):
        rec = self.cast_times.by_id(spell[F_CAST_TIME])
        return max(0, signed(rec[1])) if rec else 0

    def max_range(self, spell):
        """The longest hostile range in yards (SpellRange.dbc: id, min hostile, min friend, max hostile, ...); None
        when no range file was given. Index 1 is the caster itself."""
        if self.ranges is None:
            return None
        rec = self.ranges.by_id(spell[F_RANGE_INDEX])
        return as_float(rec[3]) if rec else 0.0

    def duration_ms(self, spell):
        rec = self.durations.by_id(spell[F_DURATION])
        return signed(rec[1]) if rec else 0

    def analyse(self, spell_id, level=70, depth=0):
        """Facts of spell `spell_id` for a caster of `level`; None when the spell is not in the DBC."""
        key = (spell_id, level)
        if key in self._cache:
            return self._cache[key]
        rec = self.spell.by_id(spell_id)
        self._cache[key] = None if rec is None else self._facts(rec, level, depth)
        return self._cache[key]

    def _facts(self, s, level, depth):
        f = {"id": s[F_ID], "name": self.spell.string(s[F_NAME]), "rank": self.spell.string(s[F_RANK]),
             "school": s[F_SCHOOL], "cast_ms": self.cast_ms(s), "target_types": s[F_TARGET_CREATURE_TYPE],
             "mechanic": s[F_MECHANIC], "dispel": s[F_DISPEL],
             "channeled": bool(s[F_ATTR_EX] & ATTR1_CHANNELED)}
        f["interruptible"] = (s[F_PREVENTION] == PREVENTION_SILENCE and
                              ((f["cast_ms"] > 0 and bool(s[F_INTERRUPT] & INTERRUPT_FLAG_INTERRUPT)) or
                               (f["channeled"] and bool(s[F_CHANNEL_INTERRUPT] & INTERRUPT_FLAG_INTERRUPT))))
        duration = self.duration_ms(s)
        direct = dot = heal = hot = ground = amplify = 0.0
        flags = set()
        cc = set()
        auras = set()
        effects = set()
        mechanics = {s[F_MECHANIC]} - {0}
        summon_entries = set()
        triggers = []
        with_value = {}   # trigger spell -> the amount a 'trigger with value' effect hands it
        all_caster_only = True
        for i in range(3):
            eff = s[F_EFFECT + i]
            if not eff:
                continue
            effects.add(eff)
            aura = s[F_AURA + i]
            die = signed(s[F_DIE_SIDES + i])
            bp = signed(s[F_BASE_POINTS + i])
            per_level = as_float(s[F_PER_LEVEL + i])
            span = max(0, min(level, s[F_MAX_LEVEL] or level) - s[F_BASE_LEVEL])
            avg = bp + (1 + die) / 2.0 if die > 1 else bp + 1
            avg += per_level * span
            tgt_a = s[F_TARGET_A + i]
            tgt_b = s[F_TARGET_B + i]
            mech = s[F_EFF_MECH + i] or s[F_MECHANIC]
            if s[F_EFF_MECH + i]:
                mechanics.add(s[F_EFF_MECH + i])
            targets = {tgt_a, tgt_b}
            if targets & T_ENEMY_AREA or eff == EFFECT_PERSISTENT_AREA_AURA:
                flags.add("aoe")
            caster_only = targets <= T_CASTER_ONLY
            all_caster_only = all_caster_only and caster_only
            if eff in DIRECT_DAMAGE_EFFECTS:
                direct += abs(avg)
            elif eff in WEAPON_EFFECTS:
                flags.add("weapon")
            elif eff in HEAL_EFFECTS:
                heal += abs(avg) if eff != EFFECT_HEAL_PCT else 0
                flags.add("heal")
                if eff in (EFFECT_HEAL_PCT, EFFECT_HEAL_MAX_HEALTH):
                    flags.add("heal_pct")
                flags.add("heal_other_capable" if targets & (T_ALLY | T_ALLY_AREA) else "heal_self_only")
                if targets & T_ALLY_AREA:
                    flags.add("heal_area")
            elif eff == EFFECT_INTERRUPT_CAST:
                flags.add("interrupt_effect")
                if not caster_only:
                    flags.add("hostile_control")
            elif eff == EFFECT_POWER_BURN:
                flags.add("mana_burn")
            elif eff == EFFECT_KNOCK_BACK:
                flags.add("knockback")
            elif eff == EFFECT_PULL:
                flags.add("pull")
            elif eff == EFFECT_SUMMON:
                flags.add("summon")
                if s[F_MISC + i]:
                    summon_entries.add(s[F_MISC + i])
            elif eff == EFFECT_INSTAKILL:
                flags.add("instakill")
            elif eff == EFFECT_DISPEL:
                flags.add("dispel")
            ticks = (duration // s[F_AMPLITUDE + i]) if (duration > 0 and s[F_AMPLITUDE + i]) else 0
            if eff in AURA_EFFECTS and aura:
                auras.add(aura)
                friendly_area = eff in FRIENDLY_AREA_AURAS
                if aura in (AURA_PERIODIC_DAMAGE, AURA_PERIODIC_LEECH):
                    # a ground effect hurts whoever stands in it: damage, but the party can step out of it
                    if eff == EFFECT_PERSISTENT_AREA_AURA:
                        ground += abs(avg) * (ticks or 1)
                    else:
                        dot += abs(avg) * (ticks or 1)
                elif aura in (AURA_PERIODIC_HEAL, AURA_OBS_MOD_HEALTH):
                    hot += abs(avg) * (ticks or 1)
                    flags.add("heal")
                    if aura == AURA_OBS_MOD_HEALTH:
                        flags.add("heal_pct")
                    flags.add("heal_other_capable" if (friendly_area or targets & (T_ALLY | T_ALLY_AREA)) else "heal_self_only")
                    if friendly_area or targets & T_ALLY_AREA:
                        flags.add("heal_area")
                elif aura == AURA_MOD_DAMAGE_TAKEN:
                    # a curse on an enemy that makes every hit it takes harder: the largest flat amount counts (a
                    # negative amount lowers the damage taken and is no harm)
                    if not caster_only and not friendly_area and avg > 0:
                        amplify = max(amplify, avg)
                        flags.add("amplify")
                elif aura in AURA_PRAYER_OF_MENDING:
                    # the charge jumps from the target to the friends around it: a group heal whoever is the first target
                    flags.update(("heal", "heal_other_capable", "heal_area"))
                elif aura == AURA_PERIODIC_MANA_LEECH:
                    flags.add("mana_burn")
                elif aura == AURA_MOD_SILENCE or aura == AURA_MOD_PACIFY_SILENCE:
                    flags.add("silence")
                    if not caster_only and not friendly_area:
                        flags.add("hostile_control")
                # control of the party needs a target other than the caster (a shape change or a shield on itself is none)
                if caster_only or friendly_area:
                    pass
                elif mech in HARD_CC_MECHANICS and aura not in (AURA_MOD_ROOT,):
                    cc.add(HARD_CC_MECHANICS[mech])
                elif aura in CC_AURAS and (mech not in SOFT_CC_MECHANICS or aura == AURA_MOD_STUN):
                    cc.add(CC_AURAS[aura])
                elif aura == AURA_MOD_ROOT or mech in SOFT_CC_MECHANICS:
                    flags.add("soft_cc")
            if eff in TRIGGER_EFFECTS or aura in (AURA_PERIODIC_TRIGGER_SPELL, AURA_PROC_TRIGGER_SPELL):
                trig = s[F_TRIGGER + i]
                if trig and eff == EFFECT_TRIGGER_SPELL_WITH_VALUE:
                    with_value[trig] = abs(avg)
                if trig and trig != s[F_ID]:
                    # a periodic trigger fires on every tick: its damage is the tick count times one hit
                    triggers.append((trig, max(1, ticks) if aura == AURA_PERIODIC_TRIGGER_SPELL else 1,
                                     eff == EFFECT_PERSISTENT_AREA_AURA))
        if f["mechanic"] in HARD_CC_MECHANICS and auras & (set(CC_AURAS) | {AURA_MOD_ROOT}) and not cc and not all_caster_only:
            cc.add(HARD_CC_MECHANICS[f["mechanic"]])
        f.update(range=self.max_range(s), direct=direct, dot=dot, ground=ground, amplify=amplify, volume=direct + dot + ground, heal=heal, hot=hot, flags=flags, cc=cc, auras=auras, effects=effects,
                 triggers=[t for t, _, _ in triggers], mechanics=mechanics, summon_entries=summon_entries, hostile_self=bool(flags & {"heal_self_only"}) and not (flags & {"heal_other_capable"}))
        if depth < 2:
            for trig, mult, on_ground in triggers:
                sub = self.analyse(trig, level, depth + 1)
                if sub is None:
                    continue
                if trig in with_value and sub["direct"] > 0:
                    # the triggered spell is a hit whose amount is the value of the effect that triggers it
                    extra = max(0.0, with_value[trig] - sub["direct"])
                    f["direct"] += extra
                    f["volume"] += extra
                f["volume"] += sub["volume"] * mult
                if on_ground:
                    f["ground"] += sub["volume"] * mult
                else:
                    f["direct"] += sub["direct"]
                    f["dot"] += sub["dot"]
                    f["ground"] += sub["ground"] * mult
                f["amplify"] = max(f["amplify"], sub["amplify"])
                f["heal"] += sub["heal"]
                f["hot"] += sub["hot"]
                f["flags"] |= sub["flags"]
                f["cc"] |= sub["cc"]
                f["auras"] |= sub["auras"]
                f["mechanics"] |= sub["mechanics"]
                f["summon_entries"] |= sub["summon_entries"]
        return f
