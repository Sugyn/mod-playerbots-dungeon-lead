"""Assembles the rows: world data + spell facts + script spells, one dict per creature template entry."""
from . import scripts as scripts_mod
from .spells import HARD_CC_MECHANICS

SMART_CAST_ACTIONS = {11: 1, 85: 1, 86: 1, 134: 1, 75: 1}   # action -> index of the spell parameter
T_SELF = {1}
T_ENEMY = {2, 3, 4, 5, 6, 16, 17, 22, 23, 25}
T_FRIEND = {9, 10, 11, 18, 21, 24}


def member_hp(level):
    """A rough hit point count of a party member of `level` (a cloth wearer; used to call a hit big)."""
    return 20.0 * level + 0.02 * level ** 3


def smart_target_kind(target_type):
    if target_type in T_SELF:
        return "self"
    if target_type in T_ENEMY:
        return "enemy"
    if target_type in T_FRIEND:
        return "friend"
    return "other"


def smart_spell_refs(rows):
    """[(spell id, target kind, source)] from SmartAI rows (already those that run in the dungeon mode)."""
    out = []
    for d in rows:
        t = d["action_type"]
        if t not in SMART_CAST_ACTIONS or not d["action_param1"]:
            continue
        out.append((d["action_param1"], smart_target_kind(d["target_type"]), "sai"))
    return out


def creature_stats(t, stats):
    """Hit points and a melee damage rate from the class and level stats and the template modifiers."""
    lvl = max(t["minlevel"], t["maxlevel"])
    s = stats.get((lvl, t["unit_class"])) or stats.get((lvl, 1))
    if not s:
        return {"hp": 0, "mana": 0, "dps": 0.0}
    exp = min(max(t["exp"], 0), 2)
    hp = s["hp"][exp] * t["HealthModifier"]
    mana = s["mana"] * t["ManaModifier"] if t["unit_class"] in (2, 8) else 0
    base_dmg = s["dmg"][exp] * t["DamageModifier"]
    dps = base_dmg / (t["BaseAttackTime"] / 1000.0) if t["BaseAttackTime"] else 0.0
    return {"hp": int(hp), "mana": int(mana), "dps": round(dps, 1)}


MODE_NORMAL, MODE_HEROIC = 1, 2


def owner_map(templates):
    """heroic template entry -> the normal entry whose script and spawns it shares."""
    out = {}
    for e, t in templates.items():
        if t["difficulty_entry_1"]:
            out[t["difficulty_entry_1"]] = e
    return out


def entry_refs(world, tree, owner, template, heroic, sd, script_cache):
    """Every spell reference of an entry: [(resolved spell id, target kind, source)], the script immunities, notes."""
    refs = list(smart_spell_refs(world.active_rows(owner, heroic)))
    # the spell columns of the template (creature_template_spell) are a vehicle's or pet's bar: a creature with SmartAI
    # casts what its script says and nothing else, so they are read only for a creature without it
    if world.templates[owner]["AIName"] != "SmartAI":
        for sid in world.template_spells.get(template["entry"], []) or world.template_spells.get(owner, []):
            refs.append((sid, "other", "tpl"))
    script_imm = None
    name = world.templates[owner]["ScriptName"]
    note = ""
    if name:
        if name not in script_cache:
            script_cache[name] = scripts_mod.read_script(tree, name) if tree else None
        found = script_cache[name]
        if found is None:
            note = "script_not_found"
        else:
            for sid, variant in found["spells"]:
                if (variant == "h" and not heroic) or (variant == "n" and heroic):
                    continue
                refs.append((sid, "other", "cpp"))
            script_imm = found["immune"]
    merged = {}
    for sid, kind, source in refs:
        rid = sd.heroic_variant(sid, heroic)
        kinds, sources = merged.setdefault(rid, (set(), set()))
        kinds.add(kind)
        sources.add(source)
    resolved = []
    for rid, (kinds, sources) in sorted(merged.items()):
        kind = "self" if kinds == {"self"} else "friend" if kinds == {"friend"} else "other"
        resolved.append((rid, kind, "+".join(sorted(sources))))
    return resolved, script_imm, note
