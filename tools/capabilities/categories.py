"""What a spell is for: the categories of the capability table, decided from the effects, auras and mechanics of the spell
(and of the spells it triggers) and nothing else.

A category entry is `Entry(category, subtype, tag, needs)`:
  category  cc, interrupt, silence, stun, fear, root_snare, ranged_pull, taunt, dispel, aoe, heal, resurrection
  subtype   what the category is split by: the creature type for cc and fear (any when no type is named), the dispel
            type for dispel, root or snare, spell or weapon for a ranged pull, single or area for a taunt, direct,
            over_time, group or self for a heal ...
  tag       the kind inside the category (for cc: polymorph, hex, sap, shackle, banish, cyclone, hibernate, scare_beast,
            turn_evil, fear, trap, seduce, enslave, mind_control, repentance, blind, incapacitate, roots)
  needs     what the spell wants besides the spell: a form, stealth, a reagent, a totem item, a weapon, ammunition, a pet
"""
from collections import namedtuple

from . import spelldb as D

Entry = namedtuple("Entry", "category subtype tag needs")

CLASS_SHAMAN, CLASS_PALADIN, CLASS_DRUID = 7, 2, 11

DAMAGE_EFFECTS = {D.E_SCHOOL_DAMAGE, D.E_HEALTH_LEECH, D.E_WEAPON_DAMAGE, D.E_WEAPON_DAMAGE_NOSCHOOL, D.E_WEAPON_PCT, 121}
HEAL_EFFECTS = {D.E_HEAL, D.E_HEAL_MAX_HEALTH, D.E_HEAL_PCT}
PERIODIC_TRIGGER_AURA = 23
AURA_EFFECTS = (D.E_APPLY_AURA, D.E_PERSISTENT_AREA_AURA)
TRIGGER_EFFECTS = {D.E_TRIGGER_SPELL, D.E_TRIGGER_MISSILE, D.E_FORCE_CAST}
RESURRECT_EFFECTS = {D.E_RESURRECT, D.E_RESURRECT_NEW}
# weapon subclass masks of the item classes a spell names (ItemSubClass bit = 1 << subclass)
RANGED_WEAPON_MASK = (1 << 2) | (1 << 3) | (1 << 16) | (1 << 18) | (1 << 19)
AMMO_WEAPON_MASK = (1 << 2) | (1 << 3) | (1 << 18)
SHIELD_MASK = 1 << 6
ITEM_CLASS_WEAPON, ITEM_CLASS_ARMOR = 2, 4
RANGED_PULL_MIN_RANGE = 15.0
RANGED_PULL_MAX_CAST_MS = 3000
RANGED_PULL_MAX_COOLDOWN_MS = 30000
# the creature types a spell is listed for; the others of the DBC (critter, not specified, totem ...) are no target of a party
LISTED_TYPES = ("humanoid", "beast", "undead", "demon", "elemental", "dragonkin", "giant", "mechanical")

# a spell whose DUMMY effect the core's script answers by casting another spell (the DBC does not say so): Death Grip
# casts the spell that pulls, roots and taunts
SCRIPT_TRIGGERS = {49576: (49560,)}


class Expander:
    """The effects a spell has, with those of the spells it triggers (two levels) and of the trap it lays."""

    def __init__(self, sdb, trap_spells=None, totem_spells=None):
        self.sdb = sdb
        self.traps = trap_spells or {}      # gameobject entry -> spell it casts
        self.totems = totem_spells or {}    # creature entry -> spells it casts

    def effects(self, spell_id, depth=2, via=""):
        """[(effect dict, spell facts, via)]: `via` is "" for the spell's own effects, else trigger, trap or totem."""
        f = self.sdb.get(spell_id)
        if not f:
            return []
        out = []
        for e in f["effects"]:
            out.append((e, f, via))
            if depth <= 0:
                continue
            periodic_trigger = e["effect"] in AURA_EFFECTS and e["aura"] == PERIODIC_TRIGGER_AURA
            if e["effect"] == D.E_DUMMY and spell_id in SCRIPT_TRIGGERS:
                for target in SCRIPT_TRIGGERS[spell_id]:
                    out.extend(self.effects(target, depth - 1, via or "script"))
            elif (e["effect"] in TRIGGER_EFFECTS or periodic_trigger) and e["trigger"] and e["trigger"] != spell_id:
                out.extend(self.effects(e["trigger"], depth - 1, via or "trigger"))
            elif e["effect"] == D.E_SUMMON_OBJECT_WILD and e["misc"] in self.traps:
                out.extend(self.effects(self.traps[e["misc"]], depth - 1, "trap"))
            elif e["effect"] == D.E_SUMMON and e["misc"] in self.totems:
                for t in self.totems[e["misc"]]:
                    out.extend(self.effects(t, depth - 1, "totem"))
        return out


def type_names(mask):
    """The listed creature types a creature type mask names; ["any"] for an empty mask."""
    if not mask:
        return ["any"]
    names = [D.CREATURE_TYPES[t] for t in range(1, 14) if mask >> (t - 1) & 1 and D.CREATURE_TYPES[t] in LISTED_TYPES]
    return names or ["any"]


def _needs(sdb, f):
    needs = []
    forms = sdb.stance_names(f)
    if forms:
        needs.append("form:" + "|".join(n.lower().replace(" ", "_") for n in forms))
    for item, _count in f["reagents"]:
        needs.append("reagent:%d" % item)
    for item in f["totem_items"]:
        needs.append("totem:%d" % item)
    if f["equip_class"] == ITEM_CLASS_WEAPON and f["equip_subclass"]:
        if f["equip_subclass"] & ~RANGED_WEAPON_MASK == 0:
            needs.append("ranged_weapon")
            if f["equip_subclass"] & AMMO_WEAPON_MASK:
                needs.append("ammo")
        else:
            needs.append("melee_weapon")
    elif f["equip_class"] == ITEM_CLASS_ARMOR and f["equip_subclass"] & SHIELD_MASK:
        needs.append("shield")
    return needs


def _mechanic(e, f):
    return e["mechanic"] or f["mechanic"]


def _cc_tag(class_id, e, f):
    """The kind of crowd control an aura effect is, or "" when it is none."""
    aura, mech = e["aura"], _mechanic(e, f)
    types = f["creature_types"]
    if aura in (D.A_TRANSFORM, D.A_MOD_CONFUSE):
        if mech == D.M_POLYMORPH:
            return "hex" if class_id == CLASS_SHAMAN else "polymorph"
        if mech == D.M_DISORIENTED:
            return "blind"
        return ""
    if aura == D.A_MOD_STUN:
        if mech == D.M_SAPPED:
            return "sap"
        if mech == D.M_SLEEP:
            return "hibernate"
        if mech == D.M_BANISH:
            return "cyclone" if class_id == CLASS_DRUID else "banish"
        if mech == D.M_SHACKLE:
            return "shackle"
        if mech == D.M_KNOCKOUT:
            return "repentance" if class_id == CLASS_PALADIN else "incapacitate"
        if mech == D.M_CHARM:
            return "seduce"
        return ""
    if aura == D.A_MOD_FEAR:
        names = type_names(types)
        if names == ["beast"]:
            return "scare_beast"
        if set(names) == {"undead", "demon"}:
            return "turn_evil"
        return "fear"
    if aura in (D.A_POSSESS, D.A_MOD_CHARM):
        return "enslave" if type_names(types) == ["demon"] else "mind_control"
    if aura == D.A_MOD_ROOT:
        return "roots"
    return ""


def classify(sdb, expander, spell_id, class_id):
    """The entries of a spell for a class: a list of Entry, empty for a passive spell or one that is none of the categories."""
    f = sdb.get(spell_id)
    if not f or f["attr0"] & D.ATTR0_PASSIVE:
        return []
    needs = _needs(sdb, f)
    out = []
    seen = set()

    def add(category, subtype, tag="", via=""):
        key = (category, subtype, tag)
        if key not in seen:
            seen.add(key)
            extra = ("via:" + via,) if via else ()
            out.append(Entry(category, subtype, tag, tuple(needs) + extra))

    expanded = expander.effects(spell_id)
    damaging = any(e["effect"] in DAMAGE_EFFECTS or (e["effect"] in AURA_EFFECTS and e["aura"] == D.A_PERIODIC_DAMAGE)
                   for e, _f, _v in expanded)
    for e, src, via in expanded:
        effect, aura = e["effect"], e["aura"]
        enemy_single = e["target_a"] in D.T_ENEMY
        enemy_area = e["target_a"] in D.T_ENEMY_AREA or e["target_b"] in D.T_ENEMY_AREA
        on_enemy = enemy_single or enemy_area
        friendly = e["target_a"] in D.T_ALLY | D.T_ALLY_AREA | D.T_SELF
        mech = _mechanic(e, src)
        types = src["creature_types"] or f["creature_types"]
        if effect == D.E_INTERRUPT_CAST:
            add("interrupt", "ranged" if f["range_hostile"] > 8 else "melee", "", via)
        if effect in (D.E_APPLY_AURA, D.E_APPLY_AREA_AURA_ENEMY) and on_enemy:
            tag = _cc_tag(class_id, e, src)
            if via == "trap" and aura == D.A_MOD_STUN and mech in (D.M_STUN, D.M_FREEZE):
                tag = "trap"
            if tag and tag != "fear":
                for t in type_names(types):
                    add("cc", t, tag, via)
            if aura == D.A_MOD_STUN and mech in (0, D.M_STUN, D.M_FREEZE) and via != "trap":
                add("stun", "any", "", via)
            if aura == D.A_MOD_FEAR:
                for t in type_names(types):
                    add("fear", t, "", via)
                    if tag in ("scare_beast", "turn_evil"):
                        add("cc", t, tag, via)
            if aura == D.A_MOD_SILENCE:
                add("silence", "any", "", via)
            if aura == D.A_MOD_ROOT:
                add("root_snare", "root", "", via)
            if aura == D.A_MOD_DECREASE_SPEED:
                add("root_snare", "snare", "", via)
            if aura == D.A_MOD_TAUNT:
                add("taunt", "single" if enemy_single else "area", "", via)
        if effect == D.E_APPLY_AURA and aura == D.A_MOD_TAUNT and e["target_a"] in D.T_SELF:
            add("taunt", "area", "", via)
        if effect == D.E_ATTACK_ME:
            add("taunt", "single", "", via)
        if (effect == D.E_THREAT and (enemy_single or e["target_a"] in D.T_SELF) and e["points"] >= 0 and via != "totem" and
                not any(x["effect"] == D.E_INTERRUPT_CAST for x in f["effects"])):
            add("taunt", "threat", "", via)
        if effect == D.E_DISPEL and e["misc"] in D.DISPEL_TYPES:
            add("dispel", D.DISPEL_TYPES[e["misc"]], "friend" if friendly else "enemy", via)
        if effect in RESURRECT_EFFECTS:
            add("resurrection", "any", "", via)
        if effect in HEAL_EFFECTS or (effect == D.E_APPLY_AURA and aura in (D.A_PERIODIC_HEAL, 20)):
            if via == "totem" or friendly:
                if via == "totem" or e["target_a"] in D.T_ALLY_AREA:
                    sub = "group"
                elif e["target_a"] in D.T_SELF:
                    sub = "self"
                else:
                    sub = "over_time" if effect == D.E_APPLY_AURA else "direct"
                add("heal", sub, "", via)
        if (effect in DAMAGE_EFFECTS or (effect in AURA_EFFECTS and aura == D.A_PERIODIC_DAMAGE)) and via != "totem":
            if enemy_area:
                add("aoe", "area", "", via)
            elif e["chain"] > 1 and enemy_single:
                add("aoe", "chain", "", via)
        if effect == D.E_PERSISTENT_AREA_AURA and damaging and (enemy_area or e["target_a"] == 28 or e["target_b"] == 28):
            add("aoe", "ground", "", via)
    # a ranged pull: cast at one enemy from afar, quickly, that harms it or marks it for threat, and is no control spell
    own = [e for e, _f, v in expanded if not v]
    pull_ok = (f["range_hostile"] >= RANGED_PULL_MIN_RANGE and f["cast_ms"] <= RANGED_PULL_MAX_CAST_MS and
               max(f["cooldown_ms"], f["category_cooldown_ms"]) <= RANGED_PULL_MAX_COOLDOWN_MS)
    controls = {"cc", "stun", "fear", "silence", "interrupt", "dispel", "resurrection", "heal"}
    if pull_ok and not any(x.category in controls for x in out) and any(e["target_a"] in D.T_ENEMY for e in own):
        harmful = any(e["target_a"] in D.T_ENEMY and
                      (e["effect"] in DAMAGE_EFFECTS or e["effect"] in (D.E_ATTACK_ME, D.E_THREAT, D.E_PULL) or
                       e["effect"] == D.E_APPLY_AURA) for e in own)
        if harmful:
            taunt = any(e["effect"] == D.E_ATTACK_ME or e["aura"] == D.A_MOD_TAUNT for e, _f, _v in expanded)
            weapon = f["equip_class"] == ITEM_CLASS_WEAPON and f["equip_subclass"] & RANGED_WEAPON_MASK
            add("ranged_pull", "weapon" if weapon else "spell", "taunt" if taunt else "")
    return out
