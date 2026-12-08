"""The priority class of an entry, and the crowd control that can be used on it. This file is the one place of the rule.

PRIORITY CLASSES (`prio`, 1 is killed first; 0 is a unit with no special danger)

  1 HEALER         the unit heals other creatures: a heal spell whose own targets can be an ally (a direct heal, a
                   heal over time, a percent heal, an area aura on the group), whoever the script aims it at; a
                   single target heal that the script casts on the unit itself is a self heal, an area heal is not
  2 CONTROLLER     a unit that silences or counterspells from range, or a caster that controls the party (fear,
                   polymorph, charm, stun, sleep, confuse) or hits hard (one direct hit of 25 percent of a member's
                   hit points, or a damage over time of 50 percent, or a cast the module's own telemetry saw before
                   member deaths often enough, `hint_hit`: at least 5 and a quarter of its casts; an upper bound,
                   so only a hint)
  3 HEALER_HUNTER  the unit goes for the healer: a mana burn or mana drain spell, an override fact, or own telemetry
                   that shows it is present in the deaths of healers far more often than in other deaths
  4 RANGED_CASTER  an elite with a harmful spell of a school other than physical that has a cast time or is
                   channelled (weapon shots and other physical attacks do not count). Harmful: it does at least 2
                   percent of a member's hit points (direct damage and damage over time, ground effects included), or
                   it puts a curse on the party that adds a flat amount of at least that much to every hit
                   (aura 14, "damage taken"), or it controls (crowd control, silence, mana burn); a slow or a
                   cripple alone is not harmful
  5 MELEE          a strong melee unit: elite and a damage rate of 1.4 times the median of its peers, or crowd
                   control or a big hit that is not cast from range
  0 NONE           everything else

A unit takes the first class it fits. Class 2 needs a caster (a mage class unit, or a unit that casts its
damage, or one that uses mana and controls the party), except for the ranged silence. Elite means rank 1, 2 or 3; rank 5 is a normal creature
(a trivial one), like rank 0, and rank 4 (rare, not elite) is one too.

WEAK (`weak`, independent of the class): not a boss, rank elite or normal, and hit points of at most 35 percent of
the median of the elite non-boss peers (same difficulty, level within 2). An entry and its heroic entry share
one verdict: each is measured against the peers of its own mode, and both take the mean of the two ratios.
A unit that hits hard (`hits_hard`: a big hit, a mana burn, crowd control on players, or a damage rate of at least
75 percent of the elite peers) is never weak, whatever its hit points; if either of the pair hits hard, neither is
weak. A weak unit gets the skull and dies first (`order_key` 0).

CC (`cc_mask`): bit i is set when the crowd control kind CC_KINDS[i] works on the unit: the creature type is in
the spell's target creature types, no immunity of the unit blocks the spell (mechanic, school, dispel type,
aura type). A unit that is never held gets mask 0 (`cc_never`) and the mask that its type and immunities allow
stays in `cc_mask_raw` for reading. Never held: a boss, a weak unit, a non combatant, a normal (non elite)
creature, a totem and a dummy. `cc_worth` marks the units the planner may spend a crowd control on: an elite of
class 1, 2, 3 or 4 with at least one HOLD that works on it (healers included: which unit is killed first instead of
held is the planner's choice, not the table's). A hold is a kind that keeps the unit out of the fight while it is
in combat (`HOLD_KINDS`: not sap, roots, fear, scare beast or turn evil). `cc_worth_low` is the second grade: a
strong melee elite with a hold, to be held only if nothing better is left.
"""
from .spells import HARD_CC_MECHANICS, MELEE_RANGE_YD

# bit order is part of the data format
# sap is the rank of level 71 (humanoid, beast, demon and dragonkin); sap_low stands for ranks 1 to 3 (humanoids only)
CC_KINDS = (("sap", 51724), ("polymorph", 12826), ("hex", 51514), ("shackle", 10955), ("banish", 18647),
            ("hibernate", 18658), ("roots", 53308), ("fear", 6215), ("trap", 3355), ("seduce", 6358),
            ("enslave", 1098), ("repentance", 20066), ("cyclone", 33786), ("scare_beast", 14327), ("turn_evil", 10326),
            ("sap_low", 11297))

# bit order is part of the data format
# crowd control kinds that hold a unit for a time in a fight: a hold works while the unit is in combat and
# leaves it out of the fight until it is damaged. The other kinds are no hold: sap needs a target that is not in
# combat, roots leave a caster casting, fear and its two relatives (scare beast, turn evil) send the unit into
# the next pack. A unit that only has those kinds is not worth a crowd control.
HOLD_KINDS = ("polymorph", "hex", "shackle", "banish", "hibernate", "trap", "seduce", "enslave", "repentance", "cyclone")
HOLD_MASK = sum(1 << i for i, (name, _) in enumerate(CC_KINDS) if name in HOLD_KINDS)

FLAG_NAMES = ("heals_others", "self_heal", "cc_party", "big_hit", "aoe_damage", "silences", "mana_burn",
              "dangerous_interruptible", "knockback", "summons", "caster", "boss", "non_combat", "goes_for_healer",
              "weak", "cc_never", "cc_worth", "ranged", "cc_worth_low")

CLASS_NAMES = {0: "none", 1: "healer", 2: "controller", 3: "healer_hunter", 4: "ranged_caster", 5: "melee"}
PRIO_RANGED_CASTER, PRIO_MELEE = 4, 5
ELITE_RANKS = (1, 2, 3)
WEAK_RANKS = (0, 1, 4, 5)   # normal, elite and the two kinds that count as normal (rare, trivial)
CTYPE_TOTEM = 11
PHYSICAL = 1
FLAGS_EXTRA_TRIGGER, FLAGS_EXTRA_CIVILIAN = 0x80, 0x02
UNIT_FLAG_NON_ATTACKABLE = 0x02
BIG_HIT_FRACTION, BIG_DOT_FRACTION = 0.25, 0.5
RANGED_DAMAGE_FLOOR = 0.02
STRONG_MELEE_FACTOR, WEAK_HP_FACTOR, PEER_LEVELS = 1.4, 0.35, 2
WEAK_DPS_FACTOR = 0.75
MIN_DEATHS_FOR_HEALER_HUNT, HEALER_HUNT_SHARE = 6, 0.6


def is_elite(rank):
    return rank in ELITE_RANKS


def never_held(row):
    """A creature that is never crowd controlled, whatever works on it."""
    name = (row.get("name") or "").lower()
    return bool(row["boss"] or row["weak"] or row["non_combat"] or not is_elite(row["rank"])
                or row["ctype"] == CTYPE_TOTEM or "dummy" in name)


def hits_hard(row, summary, peers_dps, hint=False):
    """A unit that hurts: a big hit, a mana burn, crowd control on players, or a damage rate of at least
    WEAK_DPS_FACTOR of the elite peers. Few hit points do not make such a unit weak."""
    return bool(summary["big_hit"] or summary["mana_burn"] or summary["cc_party"] or hint
                or (peers_dps and row["dps"] >= WEAK_DPS_FACTOR * peers_dps))


def pair_ratio(own, partner):
    """The hit point ratio the weak test uses: an entry and its heroic entry stand for one creature, so both
    take the mean of their two ratios (each is measured against the elite peers of its own mode, which
    differ). An entry without a partner uses its own ratio."""
    values = [v for v in (own, partner) if v is not None]
    return sum(values) / len(values) if values else None


def immune_to(spell, imm):
    """True when a creature with immunities `imm` (None: none) cannot be affected by the analysed spell."""
    if not imm:
        return False
    if any(imm["mechanic"] >> m & 1 for m in spell["mechanics"]):
        return True
    if imm["auras"] & spell["auras"]:
        return True
    school = spell["school"]
    if school != 1 and school & imm["school"]:
        return True
    if spell["dispel"] and imm["dispel"] >> spell["dispel"] & 1:
        return True
    return False


def cc_mask(ctype, imm, kind_spells, script_imm=None):
    """Bit mask of the CC kinds that work on a creature of `ctype` with immunities `imm`."""
    mask = 0
    for i, (_, sid) in enumerate(CC_KINDS):
        sp = kind_spells.get(sid)
        if sp is None:
            continue
        tct = sp["target_types"]
        if tct and not (ctype >= 1 and tct >> (ctype - 1) & 1):
            continue
        if immune_to(sp, imm):
            continue
        if script_imm and (script_imm["mechanic"] & {*sp["mechanics"]} or script_imm["aura"] & sp["auras"]):
            continue
        mask |= 1 << i
    return mask


def summarise_spells(refs, facts_by_id, level):
    """Entry facts from the analysed spells. refs: [(spell id, target kind, source)]."""
    hp = member_hp(level)
    out = {"heals_others": False, "self_heal": False, "cc_party": False, "big_hit": False, "aoe_damage": False,
           "silences": False, "mana_burn": False, "dangerous_interruptible": False, "knockback": False,
           "summons": False, "cast_damage": False, "ranged_silence": False, "harmful_cast": False,
           "summon_entries": set()}
    listing = []
    for sid, kind, source in refs:
        f = facts_by_id.get(sid)
        if f is None:
            continue
        flags = f["flags"]
        letters = ""
        heal = "heal" in flags
        if heal:
            # the spell's own targets decide; a script that aims a heal at a friend makes a heal of the group too.
            # A single target heal that the script casts on the caster itself is a self heal; an area heal or an
            # area aura on the group heals the group whoever it is cast on
            single_on_self = kind == "self" and "heal_area" not in flags
            if kind == "friend" or ("heal_other_capable" in flags and not single_on_self):
                out["heals_others"] = True
                letters += "H"
            else:
                out["self_heal"] = True
                letters += "h"
        hostile = kind != "friend"
        if f["cc"] and hostile:
            out["cc_party"] = True
            letters += "C"
        big = hostile and (f["direct"] >= BIG_HIT_FRACTION * hp or f["dot"] >= BIG_DOT_FRACTION * hp)
        if big:
            out["big_hit"] = True
            letters += "D"
        if hostile and (f["direct"] > 0 or f["dot"] > 0) and f["cast_ms"] > 0:
            out["cast_damage"] = True
        # a cast is harmful when it hurts (at least RANGED_DAMAGE_FLOOR of a member's hit points: a sting of 1 percent is
        # no danger) or controls (crowd control, silence, mana burn); a slow or a cripple alone does not count
        # a curse that adds a flat amount to every hit the party takes counts when the amount is at least that floor too
        harmful = (f["volume"] >= RANGED_DAMAGE_FLOOR * hp or f["amplify"] >= RANGED_DAMAGE_FLOOR * hp or f["cc"]
                   or "silence" in flags or "mana_burn" in flags)
        if hostile and harmful and f["school"] != PHYSICAL and (f["cast_ms"] > 0 or f["channeled"]):
            out["harmful_cast"] = True
        # a ground effect is cast at once and needs no cast time to count: a caster that drops it is a ranged caster
        if hostile and f["ground"] >= RANGED_DAMAGE_FLOOR * hp and f["school"] != PHYSICAL:
            out["harmful_cast"] = True
        if "aoe" in flags and (f["direct"] > 0 or f["dot"] > 0 or f["ground"] > 0):
            out["aoe_damage"] = True
            letters += "A"
        if "silence" in flags or "interrupt_effect" in flags:
            out["silences"] = True
            letters += "S"
            if hostile and "hostile_control" in flags and (f.get("range") is None or f["range"] > MELEE_RANGE_YD):
                out["ranged_silence"] = True
        if "mana_burn" in flags:
            out["mana_burn"] = True
            letters += "M"
        if "knockback" in flags:
            out["knockback"] = True
            letters += "K"
        if "summon" in flags:
            out["summons"] = True
            out["summon_entries"] |= f["summon_entries"]
            letters += "N"
        if f["interruptible"]:
            letters += "I"
            if set(letters) & set("HCD"):
                out["dangerous_interruptible"] = True
        if letters:
            listing.append((sid, letters, f["name"]))
    out["listing"] = listing
    return out


def member_hp(level):
    return 20.0 * level + 0.02 * level ** 3


def median(values):
    values = sorted(values)
    if not values:
        return 0.0
    n = len(values)
    return values[n // 2] if n % 2 else (values[n // 2 - 1] + values[n // 2]) / 2.0


class Peers:
    """Medians of hit points and damage rate of the elite non-boss entries, per difficulty and level."""

    def __init__(self, rows):
        self.rows = [r for r in rows if is_elite(r["rank"]) and not r["boss"] and not r["non_combat"] and r["hp"] > 0]

    def around(self, row):
        lo, hi = row["level_max"] - PEER_LEVELS, row["level_max"] + PEER_LEVELS
        return [r for r in self.rows if r["difficulty"] == row["difficulty"] and lo <= r["level_max"] <= hi]

    def medians(self, row):
        peers = self.around(row)
        return median([p["hp"] for p in peers]), median([p["dps"] for p in peers])


def prio_class(row, summary, peers_dps, goes_for_healer, hint_hit=False):
    """The priority class of a row given its spell summary (see the module text)."""
    if row["non_combat"]:
        return 0
    if summary["heals_others"]:
        return 1
    caster = row["unit_class"] == 8 or summary["cast_damage"] or (row["uses_mana"] and summary["cc_party"])
    if summary["ranged_silence"] or (caster and (summary["cc_party"] or summary["big_hit"] or hint_hit)):
        return 2
    if goes_for_healer:
        return 3
    if not is_elite(row["rank"]):
        return 0
    if summary["harmful_cast"]:
        return PRIO_RANGED_CASTER
    if summary["cc_party"] or summary["big_hit"] or hint_hit or (peers_dps and row["dps"] >= STRONG_MELEE_FACTOR * peers_dps):
        return PRIO_MELEE
    return 0
