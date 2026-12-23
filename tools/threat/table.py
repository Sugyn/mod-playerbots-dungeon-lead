"""Builds the table rows (see classify.py for the rules and docs/threat-table.md for the columns)."""
from . import classify as C
from . import telemetry
from .build import (MODE_HEROIC, MODE_NORMAL, creature_stats, entry_refs, owner_map)

COLUMNS = ("entry", "normal_entry", "difficulty", "modes", "name", "level_min", "level_max", "rank", "ctype", "family",
           "unit_class", "uses_mana", "hp", "mana", "dps", "hp_mod", "dmg_mod", "imm_mech", "imm_school", "imm_dispel",
           "imm_aura", "flags_extra", "flags", "prio", "weak", "order_key", "cc_mask", "cc_mask_raw", "spells",
           "spell_sources", "maps", "spawns", "ov_prio", "ov_cc", "ov_interrupt", "kick", "notes")
ORDER_KEY = {"weak": 0, 1: 10, 2: 20, 3: 30, 4: 40, 5: 50, 0: 60}
MAX_LISTED_SPELLS = 14
NPC_FLAG_GOSSIP = 1
WEAK_RANKS = C.WEAK_RANKS


LETTER_ORDER = "HhCDASMKNI"   # the order the letters of a spell are written in


def spell_listing(listing):
    """`id:letters` of the spells that matter, the most dangerous letters first."""
    rank = {"H": 0, "C": 1, "D": 2, "S": 3, "M": 4, "N": 5, "A": 6, "K": 7, "h": 8, "I": 9}
    listing = sorted(listing, key=lambda x: (min(rank.get(c, 9) for c in x[1]), x[0]))
    return ",".join(f"{sid}:{letters}" for sid, letters, _ in listing[:MAX_LISTED_SPELLS])


def build_table(world, sd, tree, bosses, tele=None):
    """The rows of every template entry of the route maps. `bosses`: entries that are encounter credit or route bosses."""
    tele = tele or {}
    owners = owner_map(world.templates)
    script_cache = {}
    kind_spells = {sid: sd.analyse(sid, 70) for _, sid in C.CC_KINDS}
    rows = []
    for entry, t in sorted(world.templates.items()):
        heroic = entry in owners
        owner = owners.get(entry, entry)
        otpl = world.templates.get(owner, t)
        spawned = (owner in world.spawns or entry in world.spawns or owner in bosses or owner in world.extra_maps
                   or entry in world.extra_maps)
        summoned = owner in world.summoned or entry in world.summoned
        if not (spawned or summoned):
            continue
        level = max(t["minlevel"], t["maxlevel"])
        stats = creature_stats(t, world.class_stats)
        imm = world.immunities.get(t["CreatureImmunitiesId"])
        refs, script_imm, note = entry_refs(world, tree, owner, t, heroic, sd, script_cache)
        facts = {}
        missing = []
        for sid, _, _ in refs:
            if sid not in facts:
                facts[sid] = sd.analyse(sid, level)
                if facts[sid] is None:
                    missing.append(sid)
        summary = C.summarise_spells(refs, facts, level)
        flags_extra = t["flags_extra"]
        # an npc flag is no reason alone: a gossip flag (1) also stands on a creature that fights (a boss's pet that
        # speaks after the fight); any other npc flag (vendor, trainer, quest giver, ...) is
        non_combat = bool(flags_extra & (C.FLAGS_EXTRA_TRIGGER | C.FLAGS_EXTRA_CIVILIAN) or t["unit_flags"] & C.UNIT_FLAG_NON_ATTACKABLE
                          or t["npcflag"] & ~NPC_FLAG_GOSSIP or t["type"] in (8, 11, 12, 13) and not summary["listing"])
        mask = world.spawn_mask.get(owner, world.spawn_mask.get(entry, 0))
        is_boss = owner in bosses or entry in bosses or bool(t["rank"] == 3)
        modes = (MODE_HEROIC if heroic else (mask & (MODE_NORMAL | MODE_HEROIC)) or MODE_NORMAL)
        if not heroic and mask & MODE_HEROIC and not mask & MODE_NORMAL:
            modes = MODE_HEROIC
        rows.append({
            "entry": entry, "normal_entry": owner, "difficulty": 1 if heroic else 0, "modes": modes,
            "name": t["name"], "level_min": t["minlevel"], "level_max": t["maxlevel"], "rank": t["rank"],
            "ctype": t["type"], "family": t["family"], "unit_class": t["unit_class"],
            "uses_mana": 1 if t["unit_class"] in (2, 8) else 0, "hp": stats["hp"], "mana": stats["mana"],
            "dps": stats["dps"], "hp_mod": t["HealthModifier"], "dmg_mod": t["DamageModifier"],
            "imm": imm, "script_imm": script_imm, "flags_extra": flags_extra, "boss": is_boss,
            "non_combat": non_combat, "summary": summary, "refs": refs, "missing": missing,
            "script_note": note, "level": level,
            "maps": sorted(maps_of(world, entry, owner)), "spawns": sum(world.spawns.get(owner, world.spawns.get(entry, {})).values()),
        })
    finish(rows, tele, kind_spells)
    return rows


def maps_of(world, entry, owner):
    """The maps an entry is found on: where it spawns, or where the creatures whose spells summon it spawn."""
    own = world.spawns.get(owner) or world.spawns.get(entry)
    if own:
        return set(own)
    out = set(world.extra_maps.get(owner, ())) | set(world.extra_maps.get(entry, ()))
    for s in world.summoned.get(owner, set()) | world.summoned.get(entry, set()):
        out |= set(world.spawns.get(s, {}))
    return out


def finish(rows, tele, kind_spells):
    peers = C.Peers(rows)
    by_entry = {r["entry"]: r for r in rows}
    heroic_of = {r["normal_entry"]: r for r in rows if r["difficulty"] and r["normal_entry"] != r["entry"]}
    for r in rows:
        r["hp_ratio"] = None
        hp_med, _ = peers.medians(r)
        if hp_med and r["hp"] > 0:
            r["hp_ratio"] = r["hp"] / hp_med
    for r in rows:
        t = tele.get((r["entry"], r["difficulty"])) or tele.get((r["normal_entry"], r["difficulty"])) or {}
        r["deadly"] = telemetry.deadly_spells(t)
        r["hits_hard"] = C.hits_hard(r, r["summary"], peers.medians(r)[1], bool(r["deadly"]))
    for r in rows:
        hp_med, dps_med = peers.medians(r)
        s = r["summary"]
        partner = by_entry.get(r["normal_entry"]) if r["difficulty"] else heroic_of.get(r["entry"])
        partner = partner if partner is not r else None
        r["weak_ratio"] = C.pair_ratio(r["hp_ratio"], partner["hp_ratio"] if partner else None)
        glass_cannon = r["hits_hard"] or bool(partner and partner["hits_hard"])
        r["weak"] = bool(not r["boss"] and not r["non_combat"] and r["rank"] in WEAK_RANKS and r["weak_ratio"] is not None
                         and r["weak_ratio"] <= C.WEAK_HP_FACTOR and not glass_cannon)
        t = tele.get((r["entry"], r["difficulty"])) or tele.get((r["normal_entry"], r["difficulty"])) or {}
        hunter_tele = (t.get("deaths", 0) >= C.MIN_DEATHS_FOR_HEALER_HUNT
                       and t.get("healer_deaths", 0) >= C.HEALER_HUNT_SHARE * t.get("deaths", 0))
        goes = bool(s["mana_burn"] or hunter_tele)
        r["dps_peer_median"] = dps_med
        r["prio_db"] = C.prio_class(r, s, dps_med, goes, bool(r["deadly"]))
        r["goes_for_healer"] = goes
        r["prio"] = r["prio_db"]
        r["order_key"] = ORDER_KEY["weak"] if r["weak"] else ORDER_KEY[r["prio"]]
        imm = r["imm"]
        raw = C.cc_mask(r["ctype"], imm, kind_spells, r["script_imm"])
        r["cc_mask_raw"] = raw
        never = C.never_held(r)
        r["cc_never"] = never
        r["cc_mask"] = 0 if never else raw
        set_cc_worth(r)
        r["tele"] = t
        r["ov"] = {}
        r["spells_text"] = spell_listing(s["listing"])
        r["spell_ids"] = {sid for sid, _, _ in r["refs"]}
        r["caster"] = bool(r["unit_class"] == 8 or s["cast_damage"])
        r["ranged"] = bool(r["caster"] or r["uses_mana"])


def set_cc_worth(r):
    """cc_worth: an elite of class 1 to 4 that a crowd control can be spent on, with a hold that works on it (the
    planner decides who dies first instead); cc_worth_low: a strong melee elite with a hold, the second grade."""
    held = bool(r["cc_mask"] & C.HOLD_MASK) and C.is_elite(r["rank"])
    r["cc_worth"] = held and r["prio"] in (1, 2, 3, C.PRIO_RANGED_CASTER)
    r["cc_worth_low"] = held and r["prio"] == C.PRIO_MELEE


def flags_value(r):
    s = r["summary"]
    vals = {"heals_others": s["heals_others"], "self_heal": s["self_heal"], "cc_party": s["cc_party"],
            "big_hit": s["big_hit"], "aoe_damage": s["aoe_damage"], "silences": s["silences"],
            "mana_burn": s["mana_burn"], "dangerous_interruptible": s["dangerous_interruptible"],
            "knockback": s["knockback"], "summons": s["summons"], "caster": r["caster"], "boss": r["boss"],
            "non_combat": r["non_combat"], "goes_for_healer": r["goes_for_healer"], "weak": r["weak"],
            "cc_never": r["cc_never"], "cc_worth": r["cc_worth"], "ranged": r["ranged"],
            "cc_worth_low": r["cc_worth_low"]}
    return sum(1 << i for i, n in enumerate(C.FLAG_NAMES) if vals[n])


def to_record(r):
    imm = r["imm"] or {"mechanic": 0, "school": 0, "dispel": 0, "auras": set()}
    t = r["tele"]
    sources = sorted({x for _, _, src in r["refs"] for x in src.split("+")})
    notes = []
    if r["missing"]:
        notes.append("spells_not_in_dbc=" + "/".join(map(str, sorted(set(r["missing"]))[:6])))
    if r["script_note"]:
        notes.append(r["script_note"])
    return {
        "entry": r["entry"], "normal_entry": r["normal_entry"], "difficulty": r["difficulty"], "modes": r["modes"],
        "name": r["name"], "level_min": r["level_min"], "level_max": r["level_max"], "rank": r["rank"],
        "ctype": r["ctype"], "family": r["family"], "unit_class": r["unit_class"], "uses_mana": r["uses_mana"],
        "hp": r["hp"], "mana": r["mana"], "dps": r["dps"], "hp_mod": round(r["hp_mod"], 3), "dmg_mod": round(r["dmg_mod"], 3),
        "imm_mech": imm["mechanic"], "imm_school": imm["school"], "imm_dispel": imm["dispel"],
        "imm_aura": ",".join(map(str, sorted(imm["auras"]))), "flags_extra": r["flags_extra"],
        "flags": flags_value(r), "prio": r["prio"], "weak": int(r["weak"]), "order_key": r["order_key"],
        "cc_mask": r["cc_mask"], "cc_mask_raw": r["cc_mask_raw"], "spells": r["spells_text"],
        "spell_sources": ",".join(sources), "maps": ",".join(map(str, r["maps"])), "spawns": r["spawns"],
        "ov_prio": "" if r["ov"].get("prio") is None else r["ov"]["prio"], "ov_cc": r["ov"].get("cc", ""),
        "ov_interrupt": ",".join(map(str, r.get("ov_interrupt", []))),
        "kick": r.get("kick_text", ""),
        "notes": ";".join(notes),
    }


def apply_overrides(rows, unit_ov, sd=None):
    """Override facts per normal entry: the more urgent class wins, a goes-for-healer fact raises a unit to class 3
    when it has no class yet, crowd control preferences are kept as written (conflicts were dropped by overrides.apply).
    Interrupt spells are written once (for either mode) and resolved to the id the row's own mode casts."""
    known_by_entry = {}
    for r in rows:
        known_by_entry.setdefault(r["normal_entry"], set()).update(r["spell_ids"])
    for r in rows:
        ov = unit_ov.get(r["normal_entry"])
        if not ov:
            continue
        r["ov"] = ov
        if ov.get("goes_for_healer"):
            r["goes_for_healer"] = True
        if ov.get("non_combat"):
            r["non_combat"] = True
            r["cc_never"] = True
            r["cc_mask"] = 0
            r["weak"] = False   # a unit that is no creature to fight is not killed first either
        elif ov.get("weak"):
            r["weak"] = True    # an override fact: the unit shares the verdict of its kind
        p = ov.get("prio")
        cands = [x for x in (r["prio_db"], p, 3 if ov.get("goes_for_healer") else None) if x]
        r["prio"] = min(cands) if cands else 0
        if ov.get("non_combat"):
            r["prio"] = 0
        r["order_key"] = ORDER_KEY["weak"] if r["weak"] else ORDER_KEY[r["prio"]]
        set_cc_worth(r)
        # an override fact may name the spell id of either mode (some modes use a spell that is not linked to the
        # other in SpellDifficulty): a row keeps the ids it casts itself or the id its mode makes of them; an id that
        # only the other mode's row casts is left out; an id no row of the entry casts is kept (it is flagged)
        def resolve(listed):
            ids = []
            for sid in listed:
                own = sd.heroic_variant(sid, bool(r["difficulty"])) if sd else sid
                if own in r["spell_ids"]:
                    rid = own
                elif sid in r["spell_ids"]:
                    rid = sid
                elif sid in known_by_entry.get(r["normal_entry"], set()):
                    continue
                else:
                    rid = own
                if rid not in ids:
                    ids.append(rid)
            return ids
        r["ov_interrupt"] = resolve(ov.get("interrupt", []))
        # the must-kick list: the same resolution; `none` stays the word, an empty text is a unit with no list
        kick = ov.get("kick")
        r["kick_text"] = "" if kick is None else "none" if kick == "none" else ",".join(map(str, resolve(kick)))
        # a spell an override fact calls a hit gets the letter D (the id of its own mode, as above); a spell the row
        # does not list yet is listed with D alone
        marked = []
        for sid in ov.get("damage", []):
            own = sd.heroic_variant(sid, bool(r["difficulty"])) if sd else sid
            rid = own if own in r["spell_ids"] else (sid if sid in r["spell_ids"] else None)
            if rid is not None and rid not in marked:
                marked.append(rid)
        if marked:
            listing = {sid: (letters, name) for sid, letters, name in r["summary"]["listing"]}
            for sid in marked:
                letters, name = listing.get(sid, ("", ""))
                listing[sid] = ("".join(sorted(set(letters) | {"D"}, key=LETTER_ORDER.index)), name)
            r["spells_text"] = spell_listing([(sid, letters, name) for sid, (letters, name) in listing.items()])


def pending_summons(rows, world):
    """{summoned entry: the entry whose spells summon it} for the summons the world data does not have yet."""
    out = {}
    for r in rows:
        for e in r["summary"]["summon_entries"]:
            if e not in world.templates:
                out.setdefault(e, r["normal_entry"])
    return out
