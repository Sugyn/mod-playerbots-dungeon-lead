"""The rules of a gear band: which item fits a class, role and slot, how it scores, and how the outfit of a
class and role is picked at a level. Pure functions on plain dicts - no database, no files - so the tests run them
on synthetic items.

An item is a dict:  entry, name, quality, slot_kind (see SLOT_KINDS), subclass, armor_class (item class 4) or
weapon subclass, ilevel, req_level, allowable_class (mask, -1 or 0 = every class), stats (bucket -> value),
armor, dps, source (best source tuple), sources (all of them).
"""
from collections import defaultdict

CLASS_NAMES = {1: "warrior", 2: "paladin", 3: "hunter", 4: "rogue", 5: "priest", 6: "death_knight", 7: "shaman",
               8: "mage", 9: "warlock", 11: "druid"}
CLASS_MIN_LEVEL = {6: 55}  # death knights start at 55
ROLES = ("tank", "healer", "melee", "caster", "hunter")
# the roles a class has, by the facts of mod-playerbots (PlayerbotAI::IsTank, IsHeal, IsRanged, IsCaster): a tank is a
# Protection warrior or paladin, a bear, a Blood death knight; a healer a Discipline or Holy priest, Holy paladin,
# Restoration shaman or druid; a melee fighter every other warrior, rogue, death knight, Retribution paladin,
# Enhancement shaman, cat; a caster every other priest, shaman, druid and every mage and warlock; a hunter is its own
CLASS_ROLES = {1: ("tank", "melee"), 2: ("tank", "healer", "melee"), 3: ("hunter",), 4: ("melee",),
               5: ("healer", "caster"), 6: ("tank", "melee"), 7: ("healer", "melee", "caster"), 8: ("caster",),
               9: ("caster",), 11: ("tank", "healer", "melee", "caster")}

CLASS_NAMES_ORDER = {name: cid for cid, name in CLASS_NAMES.items()}
SLOTS = ("head", "neck", "shoulder", "back", "chest", "wrist", "hands", "waist", "legs", "feet", "finger", "trinket",
         "mainhand", "offhand", "ranged")
SLOT_COUNT = {"finger": 2, "trinket": 2}
# character sheet slot -> the core's equipment slot index (finger and trinket take the first and the second)
EQUIP_SLOT = {"head": 0, "neck": 1, "shoulder": 2, "chest": 4, "waist": 5, "legs": 6, "feet": 7, "wrist": 8,
              "hands": 9, "finger": 10, "trinket": 12, "back": 14, "mainhand": 15, "offhand": 16, "ranged": 17}

# inventory type -> slot kind. 1h = a weapon of one hand (either), mh = main hand only, oh = off hand weapon only,
# 2h = two hands, shield, held = held in the off hand, ranged = bow, gun, crossbow, wand, thrown (their subclass says
# which), relic = libram, idol, totem, sigil
INV_KIND = {1: "head", 2: "neck", 3: "shoulder", 5: "chest", 20: "chest", 6: "waist", 7: "legs", 8: "feet",
            9: "wrist", 10: "hands", 11: "finger", 12: "trinket", 16: "back", 13: "1h", 21: "mh", 22: "oh",
            17: "2h", 14: "shield", 23: "held", 15: "ranged", 25: "ranged", 26: "ranged", 28: "relic"}
ARMOR_SLOT_KINDS = ("head", "neck", "shoulder", "back", "chest", "wrist", "hands", "waist", "legs", "feet", "finger",
                    "trinket")

# weapon subclasses (item class 2)
W_AXE1, W_AXE2, W_BOW, W_GUN, W_MACE1, W_MACE2, W_POLE, W_SWORD1, W_SWORD2 = 0, 1, 2, 3, 4, 5, 6, 7, 8
W_STAFF, W_FIST, W_DAGGER, W_THROWN, W_XBOW, W_WAND = 10, 13, 15, 16, 18, 19
# armor subclasses (item class 4)
A_MISC, A_CLOTH, A_LEATHER, A_MAIL, A_PLATE, A_SHIELD, A_LIBRAM, A_IDOL, A_TOTEM, A_SIGIL = 0, 1, 2, 3, 4, 6, 7, 8, 9, 10

WEAPON_SKILLS = {  # the weapons a class can use below level 25 (the class trainers' skills)
    1: {W_AXE1, W_AXE2, W_BOW, W_GUN, W_MACE1, W_MACE2, W_POLE, W_SWORD1, W_SWORD2, W_STAFF, W_FIST, W_DAGGER, W_THROWN,
        W_XBOW},
    2: {W_AXE1, W_AXE2, W_MACE1, W_MACE2, W_POLE, W_SWORD1, W_SWORD2},
    3: {W_AXE1, W_AXE2, W_BOW, W_GUN, W_POLE, W_SWORD1, W_SWORD2, W_STAFF, W_FIST, W_DAGGER, W_XBOW},
    4: {W_BOW, W_GUN, W_MACE1, W_SWORD1, W_FIST, W_DAGGER, W_THROWN, W_XBOW},
    5: {W_MACE1, W_STAFF, W_DAGGER, W_WAND},
    6: {W_AXE1, W_AXE2, W_MACE1, W_MACE2, W_POLE, W_SWORD1, W_SWORD2},
    7: {W_AXE1, W_AXE2, W_MACE1, W_MACE2, W_STAFF, W_FIST, W_DAGGER},
    8: {W_SWORD1, W_STAFF, W_DAGGER, W_WAND},
    9: {W_SWORD1, W_STAFF, W_DAGGER, W_WAND},
    11: {W_MACE1, W_MACE2, W_POLE, W_STAFF, W_FIST, W_DAGGER},
}
RELIC_SUBCLASS = {2: A_LIBRAM, 7: A_TOTEM, 11: A_IDOL, 6: A_SIGIL}
SHIELD_CLASSES = (1, 2, 7)
ARMOR_TYPE_LEVEL = {  # class -> [(from level, best armor type)] : mail and plate come at 40
    1: [(1, A_MAIL), (40, A_PLATE)], 2: [(1, A_MAIL), (40, A_PLATE)], 3: [(1, A_LEATHER), (40, A_MAIL)],
    4: [(1, A_LEATHER)], 5: [(1, A_CLOTH)], 6: [(1, A_PLATE)], 7: [(1, A_LEATHER), (40, A_MAIL)], 8: [(1, A_CLOTH)],
    9: [(1, A_CLOTH)], 11: [(1, A_LEATHER)],
}
RANGED_KINDS = {  # class, role -> the weapon subclasses of the ranged slot, the pull tool of a tank first of all
    1: {W_BOW, W_GUN, W_XBOW, W_THROWN}, 3: {W_BOW, W_GUN, W_XBOW}, 4: {W_BOW, W_GUN, W_XBOW, W_THROWN},
    5: {W_WAND}, 8: {W_WAND}, 9: {W_WAND},
}

# which weapon kinds the main and the off hand take, by class and role (the facts of the spec: a tank carries a shield, a
# bear a staff or a two-hand mace, a rogue two one-hand weapons, a caster a one-hand weapon and an off hand frill or a
# staff)
HANDS = {
    "tank": {"main": ("1h", "mh"), "off": ("shield",)},
    "healer": {"main": ("1h", "mh", "2h"), "off": ("shield", "held")},
    "melee": {"main": ("2h",), "off": ()},
    "caster": {"main": ("1h", "mh", "2h"), "off": ("shield", "held")},
    "hunter": {"main": ("2h", "1h", "mh"), "off": ()},
}
HANDS_BY_CLASS_ROLE = {
    (11, "tank"): {"main": ("2h",), "off": ()},
    (4, "melee"): {"main": ("1h", "mh"), "off": ("1h", "oh")},
    (7, "melee"): {"main": ("2h", "1h", "mh"), "off": ("shield",)},
}
# the off hand kinds a class can hold: shields need the skill, a held frill any caster class
OFF_CLASS = {"shield": SHIELD_CLASSES, "held": (2, 5, 7, 8, 9, 11, 3)}

# --- stats -----------------------------------------------------------------------------------------------------------
# ITEM_MOD of the core's item stats -> bucket
STAT_BUCKET = {0: "mana", 3: "agi", 4: "str", 5: "int", 6: "spi", 7: "sta", 12: "def", 13: "dodge", 14: "parry",
               15: "block", 16: "hit", 17: "hit", 18: "hit", 19: "crit", 20: "crit", 21: "crit", 31: "hit",
               32: "crit", 35: "res", 36: "haste", 37: "exp", 38: "ap", 39: "ap", 40: "ap", 41: "heal", 42: "sp",
               43: "mp5", 44: "armorpen", 45: "sp", 47: "sp", 48: "blockvalue"}
# spell aura -> bucket of an on-equip spell (the item's "Equip:" line of the older items); value = base points + 1
AURA_BUCKET = {13: "sp", 135: "heal", 99: "ap", 124: "ap", 85: "mp5", 49: "dodge_pct", 47: "parry_pct",
               51: "block_pct", 52: "crit_pct", 57: "crit_pct", 54: "hit_pct", 55: "hit_pct"}
PCT_TO_RATING = 12.0  # one percent of crit, hit, dodge, parry or block is worth about this many points of the rest
PCT_BUCKETS = {"dodge_pct": "dodge", "parry_pct": "parry", "block_pct": "block", "crit_pct": "crit", "hit_pct": "hit"}

_COMMON = {"sta": 0.3, "armor": 0.005}
_BASE = {
    "tank": {"sta": 1.0, "str": 0.5, "agi": 0.4, "def": 1.5, "dodge": 1.2, "parry": 1.2, "block": 0.8,
             "blockvalue": 0.3, "armor": 0.04, "exp": 0.8, "hit": 0.4, "crit": 0.2, "ap": 0.15, "dps": 2.0},
    "healer": {"heal": 1.0, "sp": 1.0, "int": 0.9, "spi": 0.8, "mp5": 2.0, "sta": 0.3, "crit": 0.4, "haste": 0.5,
               "armor": 0.003},
    "caster": {"sp": 1.0, "int": 0.7, "spi": 0.3, "sta": 0.4, "crit": 0.8, "hit": 1.0, "haste": 0.8, "mp5": 0.5,
               "dps": 0.2, "armor": 0.003},
    "melee": {"str": 1.0, "agi": 0.5, "sta": 0.4, "ap": 0.45, "crit": 1.0, "hit": 1.0, "exp": 1.0, "haste": 0.5,
              "armorpen": 0.8, "dps": 3.0, "armor": 0.004},
    "hunter": {"agi": 1.0, "ap": 0.5, "int": 0.4, "sta": 0.4, "str": 0.15, "crit": 1.0, "hit": 1.0, "haste": 0.5,
               "armorpen": 0.8, "dps": 3.0, "armor": 0.004},
}
_BY_CLASS_ROLE = {
    (11, "tank"): {"agi": 0.9, "str": 0.4, "def": 0.0, "parry": 0.0, "block": 0.0, "blockvalue": 0.0, "dodge": 1.0,
                   "armor": 0.03, "ap": 0.2},
    (2, "tank"): {"str": 0.6, "int": 0.1, "block": 1.0},
    (2, "healer"): {"int": 1.0, "spi": 0.4, "sta": 0.4},
    (7, "healer"): {"int": 1.0, "spi": 0.5, "mp5": 2.0},
    (4, "melee"): {"agi": 1.0, "str": 0.5, "dps": 3.5},
    (2, "melee"): {"str": 1.0, "agi": 0.3, "int": 0.3, "sp": 0.3},
    (11, "melee"): {"agi": 1.0, "str": 0.8, "ap": 0.5, "dps": 2.5},
    (7, "melee"): {"agi": 0.7, "str": 0.7, "int": 0.5, "sp": 0.4},
    (1, "melee"): {"str": 1.0, "agi": 0.5},
    (8, "caster"): {"int": 0.8, "spi": 0.4},
    (9, "caster"): {"sta": 0.6, "spi": 0.1},
    (5, "caster"): {"spi": 0.5},
}
# the weight of a weapon's damage per second by the slot it goes in; a wand matters for a caster, a ranged weapon for a
# hunter above all
RANGED_DPS_WEIGHT = {"hunter": 6.0, "tank": 1.0, "melee": 2.0, "caster": 1.0, "healer": 0.5}


def weights(class_id, role):
    w = dict(_COMMON)
    w.update(_BASE[role])
    w.update(_BY_CLASS_ROLE.get((class_id, role), {}))
    return w


BODY_KINDS = ("head", "shoulder", "chest", "wrist", "hands", "waist", "legs", "feet")
BEST_TYPE_BONUS = 1.25


def score_item(item, class_id, role, level=None):
    """The simple stat score of an item for a class in a role: the weighted sum of its stats, its armor and its weapon
    damage per second; body armor of the best type the class wears at `level` counts a quarter more."""
    w = weights(class_id, role)
    total = 0.0
    for bucket, value in item["stats"].items():
        v = value
        if bucket in PCT_BUCKETS:  # a percent
            bucket, v = PCT_BUCKETS[bucket], value * PCT_TO_RATING
        total += w.get(bucket, 0.0) * v
    total += w.get("armor", 0.0) * item.get("armor", 0)
    dps = item.get("dps", 0.0)
    if dps:
        total += dps * (RANGED_DPS_WEIGHT.get(role, 1.0) if item["slot_kind"] == "ranged" else w.get("dps", 0.0))
    if level is not None and item["slot_kind"] in BODY_KINDS and item["item_class"] == 4 and \
            item["subclass"] == best_armor_type(class_id, level):
        total *= BEST_TYPE_BONUS
    return round(total, 2)


# --- what a class can wear and wield ------------------------------------------------------------------------------
def best_armor_type(class_id, level):
    best = A_CLOTH
    for from_level, kind in ARMOR_TYPE_LEVEL[class_id]:
        if level >= from_level:
            best = kind
    return best


def class_allowed(item, class_id):
    mask = item.get("allowable_class", -1)
    return mask in (-1, 0) or bool(mask & (1 << (class_id - 1))) or (mask & 1535) == 1535


def usable(item, class_id, level):
    """Whether a class can wear or wield the item at the level (the skills of the class, not its role)."""
    if not class_allowed(item, class_id):
        return False
    kind, sub = item["slot_kind"], item["subclass"]
    if item["item_class"] == 4:
        if kind in ARMOR_SLOT_KINDS:
            if kind in ("neck", "finger", "trinket", "back"):
                return True  # no armor type: a cloak is cloth for everyone, the rest has no type
            return sub in (A_CLOTH, A_MISC) or A_CLOTH <= sub <= best_armor_type(class_id, level)
        if kind == "shield":
            return sub == A_SHIELD and class_id in SHIELD_CLASSES
        if kind == "held":
            return class_id in OFF_CLASS["held"]
        if kind == "relic":
            return sub == RELIC_SUBCLASS.get(class_id)
        return False
    if item["item_class"] == 2:
        if kind == "ranged":
            return sub in RANGED_KINDS.get(class_id, ()) and sub in WEAPON_SKILLS[class_id]
        return sub in WEAPON_SKILLS[class_id]
    return False


def hands(class_id, role):
    return HANDS_BY_CLASS_ROLE.get((class_id, role), HANDS[role])


def kinds_for_slot(slot, class_id, role):
    """The slot kinds an item may have to go into `slot` for this class and role."""
    if slot in ("mainhand",):
        return hands(class_id, role)["main"]
    if slot == "offhand":
        return hands(class_id, role)["off"]
    if slot == "ranged":
        return ("ranged", "relic")
    return (slot,)


def candidate_slots(item):
    """The slots an item can be put in, by its kind."""
    kind = item["slot_kind"]
    if kind in ARMOR_SLOT_KINDS:
        return (kind,)
    if kind in ("1h", "mh", "2h"):
        return ("mainhand", "offhand") if kind == "1h" else ("mainhand",)
    if kind in ("oh", "shield", "held"):
        return ("offhand",)
    if kind in ("ranged", "relic"):
        return ("ranged",)
    return ()


# --- the band --------------------------------------------------------------------------------------------------------
RULE = {"ilvl_below": 8, "ilvl_above": 6, "max_blue": 4, "blue_gain": 0.15, "max_professions": 2, "alternates": 4}
SOURCE_ORDER = {"quest": 0, "loot": 1, "craft": 2}


def source_allowed(source, class_id):
    mask = source[3]
    return mask == 0 or bool(mask & (1 << (class_id - 1)))


def best_source(item, class_id, banned=()):
    """The source of an item for a class: quest first, then loot, then craft (an item that can be dropped needs no trade skill)."""
    ok = [s for s in item["sources"] if source_allowed(s, class_id) and not (s[0] == "craft" and s[2] in banned)]
    return min(ok, key=lambda s: (SOURCE_ORDER[s[0]], s[1])) if ok else None


def candidates(items, class_id, role, level, rule=RULE):
    """slot -> items that fit class, role, level and the band, best score first. Quality 2 and 3 only (no epic, no
    heirloom is ever in the list), required level at most `level`, item level in [level - ilvl_below, level +
    ilvl_above]; an item without a source open to the class is left out."""
    lo, hi = level - rule["ilvl_below"], level + rule["ilvl_above"]
    by_slot = defaultdict(list)
    for item in items:
        if item["quality"] not in (2, 3) or item["req_level"] > level or not lo <= item["ilevel"] <= hi:
            continue
        if not usable(item, class_id, level) or best_source(item, class_id) is None:
            continue
        if score_item(item, class_id, role, level) <= 0:  # it gives the role nothing
            continue
        for slot in candidate_slots(item):
            if item["slot_kind"] in kinds_for_slot(slot, class_id, role):
                by_slot[slot].append(item)
    for lst in by_slot.values():
        lst.sort(key=lambda it: (-score_item(it, class_id, role, level), it["entry"]))
    return by_slot


def _split(lst, class_id, banned):
    """Green and blue items of a slot (best first) that still have a source with the banned trade skills left out."""
    green, blue = [], []
    for it in lst:
        if best_source(it, class_id, banned) is None:
            continue
        (green if it["quality"] == 2 else blue).append(it)
    return green, blue


def select_outfit(by_slot, class_id, role, level, rule=RULE):
    """The outfit of one class and role at one level: slot -> [(item, source)], two for finger and trinket. The best
    score per slot, green; blue in at most `max_blue` slots where it beats the green by `blue_gain` (or fills a slot
    that has no green). The weapon is one choice: a one-hand weapon with an off hand, or a two-hand weapon alone,
    whichever scores more. The crafted items come from at most `max_professions` trade skills."""
    banned = set()
    while True:
        not_off = set()
        while True:
            outfit = _select(by_slot, class_id, role, level, rule, banned, not_off)
            # a character does not get one item for both hands (a reward or a drop is one piece, and the module's
            # outfit reader keeps an item once): the off hand is then the best other piece
            main = {it["entry"] for it, _ in outfit.get("mainhand", [])}
            dup = {it["entry"] for it, _ in outfit.get("offhand", [])} & main
            if not dup:
                break
            not_off |= dup
        profs = defaultdict(float)
        for pairs in outfit.values():
            for it, src in pairs:
                if src[0] == "craft":
                    profs[src[2]] += score_item(it, class_id, role, level)
        if len(profs) <= rule["max_professions"]:
            return outfit
        banned.add(min(profs, key=lambda p: (profs[p], p)))  # the trade skill that brings least goes


def _select(by_slot, class_id, role, level, rule, banned, not_off=frozenset()):
    sc = lambda it: score_item(it, class_id, role, level)
    pick = {slot: _split(by_slot.get(slot, []), class_id, banned) for slot in SLOTS}
    h = hands(class_id, role)
    mains = pick["mainhand"][0] + pick["mainhand"][1]
    offs = pick["offhand"][0] + pick["offhand"][1]
    best_two = max([sc(i) for i in mains if i["slot_kind"] == "2h"] or [0.0])
    best_one = max([sc(i) for i in mains if i["slot_kind"] != "2h"] or [0.0])
    best_off = max([sc(i) for i in offs] or [0.0])
    two_ok, one_ok = "2h" in h["main"], any(k != "2h" for k in h["main"])
    if two_ok and one_ok:
        use_two = best_two > best_one + (best_off if h["off"] else 0.0)
    else:
        use_two = two_ok
    green, blue = pick["mainhand"]
    flt = (lambda i: i["slot_kind"] == "2h") if use_two else (lambda i: i["slot_kind"] != "2h")
    pick["mainhand"] = ([i for i in green if flt(i)], [i for i in blue if flt(i)])
    if use_two:
        pick["offhand"] = ([], [])
    pick["offhand"] = tuple([i for i in lst if i["entry"] not in not_off] for lst in pick["offhand"])
    ups = []
    for slot in SLOTS:
        green, blue = pick[slot]
        for pos in range(SLOT_COUNT.get(slot, 1)):
            g = green[pos] if pos < len(green) else None
            b = blue[pos] if pos < len(blue) else None
            if b is None:
                continue
            gain = float("inf") if g is None else ((sc(b) - sc(g)) / sc(g) if sc(g) > 0 else float("inf"))
            if g is None or gain >= rule["blue_gain"]:
                ups.append((gain, SLOTS.index(slot), pos))
    ups.sort(key=lambda u: (-u[0], u[1], u[2]))
    blue_at = {(u[1], u[2]) for u in ups[:rule["max_blue"]]}
    outfit = {}
    for si, slot in enumerate(SLOTS):
        green, blue = pick[slot]
        chosen, used = [], set()
        for pos in range(SLOT_COUNT.get(slot, 1)):
            it = blue[pos] if (si, pos) in blue_at and pos < len(blue) else (green[pos] if pos < len(green) else None)
            if it is None or it["entry"] in used:
                continue
            used.add(it["entry"])
            chosen.append((it, best_source(it, class_id, banned)))
        if chosen:
            outfit[slot] = chosen
    return outfit
