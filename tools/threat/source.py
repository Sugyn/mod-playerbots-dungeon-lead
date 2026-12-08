"""The world database side: queries, the rows of creatures, immunities, class stats and SmartAI scripts.

Every statement is a read-only SELECT. `Runner` runs them through a command given by the caller (a
`mysql -N -B <world database>` that reads the statement from standard input, local or through ssh) or
answers them from a cache directory of earlier results, so the tool runs the same offline.
"""
import hashlib
import subprocess
from pathlib import Path

# SmartAI event flags of the core (SmartScriptMgr.h): the bit of the spawn mode is 1 << (mode + 1)
FLAG_DIFFICULTY_NORMAL, FLAG_DIFFICULTY_HEROIC, FLAG_DIFFICULTY_ALL = 0x02, 0x04, 0x1E
EVENT_LINK = 61
TEMPLATE_COLUMNS = ("entry", "difficulty_entry_1", "name", "minlevel", "maxlevel", "exp", "rank", "DamageModifier",
                    "BaseAttackTime", "RangeAttackTime", "unit_class", "unit_flags", "family", "type", "type_flags",
                    "AIName", "HealthModifier", "ManaModifier", "CreatureImmunitiesId", "flags_extra", "ScriptName",
                    "faction", "npcflag", "dmgschool")
SMART_COLUMNS = ("entryorguid", "source_type", "id", "link", "event_type", "event_phase_mask", "event_chance",
                 "event_flags", "event_param1", "event_param2", "event_param3", "event_param4", "event_param5",
                 "action_type", "action_param1", "action_param2", "action_param3", "action_param4", "action_param5",
                 "action_param6", "target_type", "target_param1", "target_param2", "target_param3")
IMMUNITY_COLUMNS = ("ID", "SchoolMask", "DispelTypeMask", "MechanicsMask", "Effects", "Auras", "ImmuneAoE", "ImmuneChain")
CHUNK = 1500


def unescape(field):
    """One field of `mysql -B` output: NULL, and the escapes \\t \\n \\\\ \\0."""
    if field == "NULL":
        return None
    if "\\" not in field:
        return field
    out, i = [], 0
    while i < len(field):
        c = field[i]
        if c == "\\" and i + 1 < len(field):
            out.append({"t": "\t", "n": "\n", "0": "\0"}.get(field[i + 1], field[i + 1]))
            i += 2
        else:
            out.append(c)
            i += 1
    return "".join(out)


def parse_rows(text):
    return [[unescape(f) for f in line.split("\t")] for line in text.split("\n") if line != ""]


class Runner:
    def __init__(self, command=None, cache_dir=None):
        self.command = command
        self.cache = Path(cache_dir) if cache_dir else None
        if self.cache:
            self.cache.mkdir(parents=True, exist_ok=True)
        self.statements = 0

    def rows(self, sql):
        path = self.cache / (hashlib.sha1(sql.encode()).hexdigest() + ".tsv") if self.cache else None
        if path and path.exists():
            return parse_rows(path.read_text(encoding="utf-8", errors="replace"))
        if not self.command:
            raise SystemExit("no database command and no cached answer for: " + sql[:120])
        if not sql.lstrip().upper().startswith("SELECT"):
            raise SystemExit("only SELECT statements are allowed")
        out = subprocess.run(self.command, shell=True, input=sql, capture_output=True, text=True)
        if out.returncode != 0:
            raise SystemExit("database command failed: " + out.stderr.strip()[:300])
        self.statements += 1
        if path:
            path.write_text(out.stdout, encoding="utf-8")
        return parse_rows(out.stdout)


def ids_in(values):
    return ",".join(str(int(v)) for v in sorted(set(values))) or "0"


def chunks(values, size=CHUNK):
    values = sorted(set(values))
    for i in range(0, len(values), size):
        yield values[i:i + size]


def as_dict(columns, row):
    return {c: v for c, v in zip(columns, row)}


class World:
    """The creatures of the route maps and everything the table needs about them."""

    def __init__(self, runner, maps, extra_entries=(), extra_maps=None):
        self.runner = runner
        self.maps = sorted(set(maps))
        self.spawns = {}        # entry -> {map: count}
        self.spawn_mask = {}    # entry -> OR of the spawn masks
        self.templates = {}     # entry -> dict of TEMPLATE_COLUMNS (ints where numeric)
        self.immunities = {}    # id -> dict
        self.class_stats = {}   # (level, class) -> dict
        self.smart = {}         # (source_type, entryorguid) -> [row dict]
        self.template_spells = {}   # entry -> [spell id]
        self.summoned = {}      # entry -> set of entries whose script summons it
        self.extra = set(extra_entries)
        self.extra_maps = {e: set(m) for e, m in (extra_maps or {}).items()}   # entry -> maps of the extra entries file
        self._load()

    def _select(self, sql):
        return self.runner.rows(sql)

    def _load(self):
        maps = ids_in(self.maps)
        for m, entry, mask, n in self._select(
                f"SELECT map, id, spawnMask, COUNT(*) FROM creature WHERE map IN ({maps}) GROUP BY map, id, spawnMask"):
            self.spawns.setdefault(int(entry), {})
            self.spawns[int(entry)][int(m)] = self.spawns[int(entry)].get(int(m), 0) + int(n)
            self.spawn_mask[int(entry)] = self.spawn_mask.get(int(entry), 0) | int(mask)
        self.extend(set(self.spawns) | self.extra)

    def extend(self, wanted, owners=None):
        """Loads the templates of `wanted` (and what they lead to); `owners` maps an entry to the entry whose
        spells summon it."""
        wanted = set(wanted) - set(self.templates)
        for e in wanted:
            if owners and e in owners:
                self.summoned.setdefault(e, set()).add(owners[e])
        self._load_templates(wanted)
        for _ in range(4):
            more = set()
            for t in list(self.templates.values()):
                if t["difficulty_entry_1"]:
                    more.add(t["difficulty_entry_1"])
            self._load_smart(set(self.templates))
            for own, entries in self._summons().items():
                for e in entries:
                    self.summoned.setdefault(e, set()).add(own)
                    more.add(e)
            more -= set(self.templates)
            if not more:
                break
            self._load_templates(more)
        self._load_immunities()
        self._load_class_stats()
        self._load_template_spells()

    def _load_templates(self, entries):
        cols = ", ".join("`%s`" % c for c in TEMPLATE_COLUMNS)
        for part in chunks(entries):
            for row in self._select(f"SELECT {cols} FROM creature_template WHERE entry IN ({ids_in(part)})"):
                d = as_dict(TEMPLATE_COLUMNS, row)
                for k, v in list(d.items()):
                    if k not in ("name", "AIName", "ScriptName") and v is not None:
                        try:
                            d[k] = int(v) if k not in ("DamageModifier", "HealthModifier", "ManaModifier") else float(v)
                        except ValueError:
                            pass
                self.templates[d["entry"]] = d

    def _load_smart(self, entries):
        cols = ", ".join("`%s`" % c for c in SMART_COLUMNS)
        pending = {e for e in entries if (0, e) not in self.smart}
        lists = set()
        for part in chunks(pending):
            got = set()
            for row in self._select(f"SELECT {cols} FROM smart_scripts WHERE source_type = 0 AND entryorguid IN ({ids_in(part)}) ORDER BY entryorguid, id"):
                d = as_dict(SMART_COLUMNS, row)
                d = {k: int(v) for k, v in d.items()}
                self.smart.setdefault((0, d["entryorguid"]), []).append(d)
                got.add(d["entryorguid"])
            for e in part:
                self.smart.setdefault((0, e), [])
        # scripts bound to one spawn (negative id) belong to the entry of that spawn
        for part in chunks(pending):
            q = (f"SELECT c.id, {', '.join('s.`%s`' % c for c in SMART_COLUMNS)} FROM smart_scripts s JOIN creature c "
                 f"ON s.entryorguid = -c.guid WHERE s.source_type = 0 AND c.id IN ({ids_in(part)}) AND c.map IN ({ids_in(self.maps)}) "
                 f"ORDER BY c.id, s.entryorguid, s.id")
            for row in self._select(q):
                d = {k: int(v) for k, v in as_dict(SMART_COLUMNS, row[1:]).items()}
                d["spawn_entry"] = int(row[0])
                self.smart.setdefault((0, int(row[0])), []).append(d)
        todo = set()
        for rows in self.smart.values():
            for d in rows:
                todo |= action_lists(d)
        while todo:
            todo = {t for t in todo if (9, t) not in self.smart}
            if not todo:
                break
            for part in chunks(todo):
                for t in part:
                    self.smart.setdefault((9, t), [])
                for row in self._select(f"SELECT {cols} FROM smart_scripts WHERE source_type = 9 AND entryorguid IN ({ids_in(part)}) ORDER BY entryorguid, id"):
                    d = {k: int(v) for k, v in as_dict(SMART_COLUMNS, row).items()}
                    self.smart[(9, d["entryorguid"])].append(d)
            nxt = set()
            for (st, _), rows in self.smart.items():
                if st == 9:
                    for d in rows:
                        nxt |= action_lists(d)
            todo = nxt

    def _summons(self):
        out = {}
        for (st, owner), rows in self.smart.items():
            if st != 0:
                continue
            for d in self.rows_of(owner):
                if d["action_type"] == 12 and d["action_param1"]:
                    out.setdefault(owner, set()).add(d["action_param1"])
        # summon groups of the world database (a boss script summons a group by its id)
        for part in chunks(self.templates):
            for owner, entry in self._select(
                    f"SELECT summonerId, entry FROM creature_summon_groups WHERE summonerType = 0 AND summonerId IN ({ids_in(part)})"):
                out.setdefault(int(owner), set()).add(int(entry))
        return out

    def active_rows(self, entry, heroic):
        """The SmartAI rows of an entry that run in a dungeon mode (SmartScript::FillScript of the core): a row with
        difficulty flags is loaded only when the flag of the spawn mode is there (0x02 normal, 0x04 heroic); a row
        without any is loaded in every mode. A linked row (event 61) and the rows of a timed action list belong to
        the row that calls them and run in its modes. Several scripts (the entry's, those of single spawns) are all
        read."""
        out = []
        groups = {}
        for d in self.smart.get((0, entry), []):
            groups.setdefault(d["entryorguid"], []).append(d)
        for rows in groups.values():
            out += self._active(rows, heroic)
        return out

    def _active(self, rows, heroic):
        by_id = {d["id"]: d for d in rows}
        bit = FLAG_DIFFICULTY_HEROIC if heroic else FLAG_DIFFICULTY_NORMAL
        active, queue, seen = [], [], set()
        for d in rows:
            if d["event_type"] == EVENT_LINK:
                continue
            if d["event_flags"] & FLAG_DIFFICULTY_ALL and not d["event_flags"] & bit:
                continue
            queue.append((d, by_id))
        while queue:
            d, ids = queue.pop()
            key = (d["entryorguid"], d["source_type"], d["id"])
            if key in seen:
                continue
            seen.add(key)
            active.append(d)
            nxt = ids.get(d["link"]) if d["link"] and d["link"] != d["id"] else None
            if nxt is not None and nxt["event_type"] == EVENT_LINK:
                queue.append((nxt, ids))
            for lst in action_lists(d):
                lrows = self.smart.get((9, lst), [])
                lids = {e["id"]: e for e in lrows}
                for e in lrows:
                    queue.append((e, lids))
        return active

    def rows_of(self, entry):
        """Every SmartAI row of an entry: its own script and the timed action lists it calls."""
        seen, out, queue = set(), [], [(0, entry)]
        while queue:
            key = queue.pop()
            if key in seen:
                continue
            seen.add(key)
            for d in self.smart.get(key, []):
                out.append(d)
                for lst in action_lists(d):
                    queue.append((9, lst))
        return out

    def _load_immunities(self):
        ids = {t["CreatureImmunitiesId"] for t in self.templates.values() if t["CreatureImmunitiesId"]}
        cols = ", ".join("`%s`" % c for c in IMMUNITY_COLUMNS)
        for part in chunks(ids):
            for row in self._select(f"SELECT {cols} FROM creature_immunities WHERE ID IN ({ids_in(part)})"):
                d = as_dict(IMMUNITY_COLUMNS, row)
                self.immunities[int(d["ID"])] = {
                    "school": int(d["SchoolMask"]), "dispel": int(d["DispelTypeMask"]), "mechanic": int(d["MechanicsMask"]),
                    "effects": {int(x) for x in (d["Effects"] or "").replace(",", " ").split() if x.lstrip("-").isdigit()},
                    "auras": {int(x) for x in (d["Auras"] or "").replace(",", " ").split() if x.lstrip("-").isdigit()},
                    "aoe": int(d["ImmuneAoE"]), "chain": int(d["ImmuneChain"])}

    def _load_class_stats(self):
        for row in self._select("SELECT level, class, basehp0, basehp1, basehp2, basemana, damage_base, damage_exp1, "
                                "damage_exp2 FROM creature_classlevelstats"):
            v = [int(float(x)) if i < 6 else float(x) for i, x in enumerate(row)]
            self.class_stats[(v[0], v[1])] = {"hp": v[2:5], "mana": v[5], "dmg": v[6:9]}

    def _load_template_spells(self):
        for part in chunks(self.templates):
            for entry, idx, spell in self._select(
                    f"SELECT CreatureID, `Index`, Spell FROM creature_template_spell WHERE CreatureID IN ({ids_in(part)}) ORDER BY CreatureID, `Index`"):
                self.template_spells.setdefault(int(entry), []).append(int(spell))

    def custom_spells(self, ids):
        """Spell ids that the world database redefines (table spell_dbc): the client DBC does not describe them."""
        found = set()
        for part in chunks(ids):
            found |= {int(r[0]) for r in self._select(f"SELECT ID FROM spell_dbc WHERE ID IN ({ids_in(part)})")}
        return found


def action_lists(d):
    """Timed action list ids called by a SmartAI row (actions 80, 87 and 88)."""
    t = d["action_type"]
    if t == 80:
        return {d["action_param1"]}
    if t == 87:
        return {d[f"action_param{i}"] for i in range(1, 7) if d[f"action_param{i}"]}
    if t == 88 and d["action_param2"] >= d["action_param1"]:
        return set(range(d["action_param1"], d["action_param2"] + 1))
    return set()
