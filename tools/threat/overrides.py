"""Dungeon facts (the override files), one tab-separated file per dungeon in data/threat_overrides/.

A file says, for creatures and packs of one
dungeon, what the table cannot read from the database: the kill order of a pack, the crowd control a pack is
planned around, the casts worth an interrupt, the units that go for the healer. Lines:

  map      <map id>   <dungeon name>
  unit     <entry>    <name>      key=value;key=value     <note>
  pack     <entries>  <names>     key=value;key=value     <note>
  boss     <entry>    <name>      key=value;key=value     <note>

Entries are normal entries (a heroic entry shares the facts of its normal entry); the name column is checked
against the database so a mistyped entry is an error. Keys:

  unit:  prio=0..5  cc=<kind>[,<kind>]|none  interrupt=<spell id>[,...]  damage=<spell id>[,...]  goes_for_healer=1
         non_combat=1  weak=1  kick=<spell id>[,...]|none
  pack:  kill=<entry>[,<entry>...]  (first dies first)   cc=<entry>:<kind>[,<entry>:<kind>...]   min=<units>   holds=0..2
  boss:  interrupt=<spell id>[,...]   adds_first=<entry>[,...]   cc_adds=<entry>:<kind>[,...]

`kick=` is the must-kick list of the unit: the casts that are worth an interrupt order, normally one spell per unit
(a heal of others, a crowd control or mana burn cast on the party, a big area or single hit, a summon), the ids of either
mode. `kick=none` says that nothing of the unit is ordered; a unit with no `kick` fact has no list (the module's own judgement
of danger 3 casts decides for it). On a boss line the `interrupt=` list is the boss's kick list.

`min=` and `holds=` on a pack line are the crowd control need of the pack: the plan applies to a group of at least `min`
living units (the entries of a pack plan are a set, a count is not part of it), and the group gets at most `holds`
crowd control holds (0 = none needed; without `holds` the number of units of the `cc=` list, at most 2). A group that no
plan names a count for is judged by size alone: five or more strong units get two holds, fewer none.

`damage=` names the casts of the unit that hit hard in play whatever their numbers say (measured: the completed casts of
the spell are often shortly before a member's death): the spell is listed with the letter D, so that the interrupts judge
it as a hit (damage) and not as a minor cast that is left alone while only one interrupt is ready. It changes no flag and
no class of the unit; an `interrupt=` fact (dangerous) is the stronger one.

WHEN AN OVERRIDE FACT AND THE DATABASE DISAGREE THE DATABASE WINS: a crowd control kind that does not work on the unit
(creature type, immunity, boss) is dropped, prio 1 (healer) without a heal spell in the data is dropped, an
interrupt of a spell the unit does not cast is kept but flagged. Every such case is a conflict, reported by
`check` and written by `--conflicts`.
"""
import re
from pathlib import Path

from .classify import CC_KINDS, CLASS_NAMES, WEAK_RANKS

KIND_NAMES = [k for k, _ in CC_KINDS]
UNIT_KEYS = {"prio", "cc", "interrupt", "damage", "goes_for_healer", "non_combat", "weak", "kick"}
PACK_KEYS = {"kill", "cc", "min", "holds"}
BOSS_KEYS = {"interrupt", "adds_first", "cc_adds"}


class OverrideError(ValueError):
    pass


def norm_name(name):
    return re.sub(r"\s*\(\d+\)\s*$", "", name or "").strip().lower()


def parse_kv(text, allowed, where):
    out = {}
    for part in filter(None, (p.strip() for p in text.split(";"))):
        if "=" not in part:
            raise OverrideError(f"{where}: '{part}' is not key=value")
        k, v = part.split("=", 1)
        if k not in allowed:
            raise OverrideError(f"{where}: unknown key '{k}' (allowed: {', '.join(sorted(allowed))})")
        out[k] = v.strip()
    return out


def ints(text, where):
    try:
        return [int(x) for x in text.split(",") if x.strip()]
    except ValueError:
        raise OverrideError(f"{where}: '{text}' is not a list of numbers")


def kinds(text, where):
    out = [x.strip() for x in text.split(",") if x.strip()]
    for k in out:
        if k not in KIND_NAMES and k != "none":
            raise OverrideError(f"{where}: unknown crowd control kind '{k}' (known: {', '.join(KIND_NAMES)})")
    return out


def entry_kinds(text, where):
    out = []
    for item in filter(None, (x.strip() for x in text.split(","))):
        if ":" not in item:
            raise OverrideError(f"{where}: '{item}' is not entry:kind")
        e, k = item.split(":", 1)
        out.append((ints(e, where)[0], kinds(k, where)[0]))
    return out


def parse_file(path):
    """{"map": (id, name), "units": [...], "packs": [...], "bosses": [...]} of one override file."""
    path = Path(path)
    out = {"file": path.name, "map": None, "units": [], "packs": [], "bosses": []}
    for n, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        where = f"{path.name}:{n}"
        f = line.split("\t")
        kind = f[0]
        if kind == "map":
            if len(f) < 3:
                raise OverrideError(f"{where}: map needs an id and a name")
            out["map"] = (int(f[1]), f[2])
            continue
        if kind not in ("unit", "pack", "boss") or len(f) < 5:
            raise OverrideError(f"{where}: expected 'unit|pack|boss<TAB>entries<TAB>names<TAB>data<TAB>note'")
        entries = ints(f[1], where)
        names = [x.strip() for x in f[2].split(";") if x.strip()]
        if len(names) != len(entries):
            raise OverrideError(f"{where}: {len(entries)} entries but {len(names)} names (separate names with ';')")
        item = {"where": where, "entries": entries, "names": names, "note": f[4].strip()}
        if kind == "unit":
            kv = parse_kv(f[3], UNIT_KEYS, where)
            if len(entries) != 1:
                raise OverrideError(f"{where}: a unit line has one entry")
            if "prio" in kv:
                item["prio"] = int(kv["prio"])
                if item["prio"] not in CLASS_NAMES:
                    raise OverrideError(f"{where}: prio must be 0..{max(CLASS_NAMES)}")
            if "cc" in kv:
                item["cc"] = kinds(kv["cc"], where)
            if "interrupt" in kv:
                item["interrupt"] = ints(kv["interrupt"], where)
            if "damage" in kv:
                item["damage"] = ints(kv["damage"], where)
            if "kick" in kv:
                if kv["kick"] == "none":
                    item["kick"] = "none"
                else:
                    item["kick"] = ints(kv["kick"], where)
                    if not item["kick"]:
                        raise OverrideError(f"{where}: kick needs spell ids or 'none'")
            if "goes_for_healer" in kv:
                item["goes_for_healer"] = kv["goes_for_healer"] == "1"
            if "non_combat" in kv:
                item["non_combat"] = kv["non_combat"] == "1"
            if "weak" in kv:
                item["weak"] = kv["weak"] == "1"
            out["units"].append(item)
        elif kind == "pack":
            kv = parse_kv(f[3], PACK_KEYS, where)
            item["kill"] = ints(kv.get("kill", ""), where)
            item["cc"] = entry_kinds(kv.get("cc", ""), where)
            if "min" in kv and not kv["min"].isdigit():
                raise OverrideError(f"{where}: min must be a number of units")
            item["min"] = int(kv["min"]) if "min" in kv else 0
            item["holds"] = -1
            if "holds" in kv:
                if kv["holds"] not in ("0", "1", "2"):
                    raise OverrideError(f"{where}: holds must be 0, 1 or 2")
                item["holds"] = int(kv["holds"])
            out["packs"].append(item)
        else:
            kv = parse_kv(f[3], BOSS_KEYS, where)
            if len(entries) != 1:
                raise OverrideError(f"{where}: a boss line has one entry")
            item["interrupt"] = ints(kv.get("interrupt", ""), where)
            item["adds_first"] = ints(kv.get("adds_first", ""), where)
            item["cc_adds"] = entry_kinds(kv.get("cc_adds", ""), where)
            out["bosses"].append(item)
    if out["map"] is None:
        raise OverrideError(f"{path.name}: no 'map' line")
    return out


def load_dir(path):
    path = Path(path)
    return [parse_file(p) for p in sorted(path.glob("*.tsv"))] if path.is_dir() else []


def check_names(parsed, templates):
    """Errors for entries that do not exist or whose name does not match the database."""
    errors = []
    for section in ("units", "packs", "bosses"):
        for item in parsed[section]:
            for e, name in zip(item["entries"], item["names"]):
                t = templates.get(e)
                if t is None:
                    errors.append(f"{item['where']}: entry {e} is not in the table data")
                elif norm_name(t["name"]) != norm_name(name):
                    errors.append(f"{item['where']}: entry {e} is '{t['name']}' in the data, not '{name}'")
    return errors


def apply(parsed_files, rows, sd=None):
    """Merges the override facts into the built rows. Returns (unit overrides by entry, plans, conflicts); a plan is a pack
    or a boss line with the override facts that survived the check against the data."""
    by_entry = {}
    for r in rows:
        by_entry.setdefault(r["normal_entry"], []).append(r)
    unit_ov, packs, conflicts = {}, [], []

    def rows_of(e):
        return by_entry.get(e, [])

    def cc_possible(e, kind):
        """The kind works on the normal row of the entry and on its heroic rows (the weaker case counts)."""
        idx = KIND_NAMES.index(kind)
        rs = rows_of(e)
        return bool(rs) and all(r["cc_mask_raw"] >> idx & 1 and not r["boss"] for r in rs)

    non_combat = {item["entries"][0] for pf in parsed_files for item in pf["units"] if item.get("non_combat")}

    def never_held(e):
        return e in non_combat or any(r["cc_never"] for r in rows_of(e))

    def variants(sid):
        """The spell id of each dungeon mode (the id an override fact names may be either)."""
        return {sid} | ({sd.heroic_variant(sid, False), sd.heroic_variant(sid, True)} if sd else set())

    def missing(e, sids):
        known = {sid for r in rows_of(e) for sid in r["spell_ids"]}
        return [sid for sid in sids if rows_of(e) and not variants(sid) & known]

    for pf in parsed_files:
        for item in pf["units"]:
            e = item["entries"][0]
            ov = unit_ov.setdefault(e, {})
            if "prio" in item:
                p = item["prio"]
                if p == 1 and not all(r["summary"]["heals_others"] for r in rows_of(e)):
                    conflicts.append(f"{item['where']}: override fact says '{item['names'][0]}' heals others, the data has no such spell: prio 1 not used")
                else:
                    ov["prio"] = p
            if item.get("goes_for_healer"):
                ov["goes_for_healer"] = True
            if item.get("non_combat"):
                ov["non_combat"] = True
            if item.get("weak"):
                if any(r["boss"] or r["rank"] not in WEAK_RANKS for r in rows_of(e)) or e in non_combat:
                    conflicts.append(f"{item['where']}: override fact says '{item['names'][0]}' is weak, the table rule is that a boss, a non combatant or a creature of another rank is never weak: not used")
                else:
                    ov["weak"] = True
            if "cc" in item:
                good = []
                for k in item["cc"]:
                    if k != "none" and never_held(e):
                        conflicts.append(f"{item['where']}: override fact wants {k} on '{item['names'][0]}', the table rule is that this unit is never held (a boss, weak, normal, totem, dummy or non combat unit): dropped")
                    elif k == "none" or cc_possible(e, k):
                        good.append(k)
                    else:
                        conflicts.append(f"{item['where']}: override fact wants {k} on '{item['names'][0]}', it does not work on this unit in the data: dropped")
                ov["cc"] = ",".join(good)
            if "interrupt" in item:
                ov["interrupt"] = item["interrupt"]
                for sid in missing(e, item["interrupt"]):
                    conflicts.append(f"{item['where']}: interrupt spell {sid} is not a spell the data has for '{item['names'][0]}'")
            if "kick" in item:
                ov["kick"] = item["kick"]
                if item["kick"] != "none":
                    # a heroic id that the client data does not link to its normal id is in no row (the core patches
                    # the link in its database): the id only has to be a spell
                    for sid in missing(e, item["kick"]):
                        if sd is None or sd.analyse(sid, 70) is None:
                            conflicts.append(f"{item['where']}: kick spell {sid} is not a spell the data has for '{item['names'][0]}'")
            if "damage" in item:
                ov["damage"] = item["damage"]
                for sid in missing(e, item["damage"]):
                    conflicts.append(f"{item['where']}: damage spell {sid} is not a spell the data has for '{item['names'][0]}'")
        for item in pf["packs"]:
            cc = []
            for e, k in item["cc"]:
                if never_held(e):
                    conflicts.append(f"{item['where']}: pack plan wants {k} on entry {e}, the table rule is that this unit is never held (a boss, weak, normal, totem, dummy or non combat unit): dropped")
                elif cc_possible(e, k):
                    cc.append((e, k))
                else:
                    conflicts.append(f"{item['where']}: pack plan wants {k} on entry {e}, it does not work on this unit in the data: dropped")
            holds = item["holds"] if item["holds"] >= 0 else (min(len(cc), 2) if cc else -1)
            packs.append({"kind": "pack", "map": pf["map"][0], "entries": sorted(item["entries"]), "kill": item["kill"],
                          "cc": cc, "interrupt": [], "min_units": item["min"], "holds": holds, "note": item["note"],
                          "where": item["where"]})
            for k in item["kill"]:
                if k not in item["entries"]:
                    conflicts.append(f"{item['where']}: kill order names {k}, which is not in the pack")
        for item in pf["bosses"]:
            e = item["entries"][0]
            cc = []
            for a, k in item["cc_adds"]:
                if never_held(a):
                    conflicts.append(f"{item['where']}: boss plan wants {k} on add {a}, the data never holds this unit (a boss, weak, normal, totem, dummy or non combat unit): dropped")
                elif cc_possible(a, k):
                    cc.append((a, k))
                else:
                    conflicts.append(f"{item['where']}: boss plan wants {k} on add {a}, it does not work on this unit in the data: dropped")
            for sid in missing(e, item["interrupt"]):
                conflicts.append(f"{item['where']}: interrupt spell {sid} is not a spell the data has for '{item['names'][0]}'")
            if item["interrupt"]:
                unit_ov.setdefault(e, {})["interrupt"] = item["interrupt"]
            # a plan serves both modes: it names the id of each
            both = sorted({v for sid in item["interrupt"] for v in variants(sid)})
            packs.append({"kind": "boss", "map": pf["map"][0], "entries": [e], "kill": item["adds_first"], "cc": cc,
                          "interrupt": both, "min_units": 0, "holds": -1, "note": item["note"], "where": item["where"]})
    return unit_ov, packs, conflicts
