"""What the module's own runs say about a creature: who was in the fight when a party member died, and what it cast.

The input is the v2 event stream (one JSON object per line, as large as a few gigabytes: the file is read
line by line and never held). Four event types are used, the rest is skipped before it is parsed:

  combat_unit_joined   payload.fight_id, payload.unit.guid, payload.unit.entry
  mob_died             payload.unit.guid
  member_died          payload.fight_id, payload.role
  enemy_casts          the cast telemetry of a fight (see below); optional

The stream does not name who dealt the killing blow. A member death is therefore counted for every unit of
the fight that was alive at that moment (`deaths`), and for the healer role again (`healer_deaths`). It is an
exposure figure, not a cause: the table uses it as a hint (a unit present in most deaths of healers) and says so.

ENEMY_CASTS (one event per fight with at least one noted cast, written when the fight ends)

  {"event_type": "enemy_casts", "payload": {
      "fight_id": 3, "started": 9, "completed": 8, ...        totals of the fight (not read)
      "spells": [ {"entry": 17309, "spell_id": 12039,
                   "started": 4, "completed": 3, "instant": 0, "interrupted": 1, "controlled": 0,
                   "cut": 0, "cut_interrupted": 0, "cut_controlled": 0, "before_death": 1,
                   "interrupted_by": [{"name": "..", "how": "interrupt", "n": 1}] }, ... ]}}

A row is one caster entry and one spell in the fight (at most 12 rows an event; the writer leaves out the
rest). `before_death` counts the completed harmful casts shortly before a member's death was seen: it is an
UPPER BOUND, since the death can have another cause, so it is never taken as proof. It is a hint only for a
spell that has at least MIN_BEFORE_DEATH of them and where they are at least BEFORE_DEATH_SHARE of the casts that
went off, summed over all fights (`deadly` in the stats, read by the classifier). A row without an entry or a
spell id is ignored.
"""
import json
from collections import defaultdict

TYPES = (b'"event_type":"combat_unit_joined"', b'"event_type":"mob_died"', b'"event_type":"member_died"',
         b'"event_type":"enemy_casts"')
MIN_BEFORE_DEATH = 5
BEFORE_DEATH_SHARE = 0.25
MAX_OPEN_FIGHTS = 4000


def new_spell():
    return {"started": 0, "completed": 0, "instant": 0, "interrupted": 0, "controlled": 0, "before_death": 0}


def new_stats():
    return {"fights": 0, "deaths": 0, "healer_deaths": 0, "casts": 0, "interrupted": 0, "controlled": 0,
            "before_death": 0, "spells": defaultdict(new_spell)}


def deadly_spells(stats):
    """[(spell id, before_death, casts that went off)] of the spells the hint rule picks, worst first."""
    out = []
    for sid, sp in stats.get("spells", {}).items():
        went_off, before = sp.get("completed", 0) + sp.get("instant", 0), sp.get("before_death", 0)
        if before >= MIN_BEFORE_DEATH and went_off and before >= BEFORE_DEATH_SHARE * went_off:
            out.append((int(sid), before, went_off))
    return sorted(out, key=lambda x: (-x[1], x[0]))


def scan(path, heroic_lfgs=frozenset(), limit_lines=0):
    """{(entry, difficulty): stats} from the event stream at `path`."""
    stats = defaultdict(new_stats)
    open_fights = {}
    n = 0
    with open(path, "rb") as f:
        for line in f:
            if not any(t in line for t in TYPES):
                continue
            n += 1
            if limit_lines and n > limit_lines:
                break
            try:
                ev = json.loads(line)
            except ValueError:
                continue
            handle(ev, stats, open_fights, heroic_lfgs)
    return stats


def handle(ev, stats, open_fights, heroic_lfgs):
    kind = ev.get("event_type")
    p = ev.get("payload") or {}
    run = ev.get("run_id")
    fight = p.get("fight_id")
    lfg = (ev.get("dungeon") or {}).get("lfg_id")
    diff = 1 if lfg in heroic_lfgs else 0
    key = (run, fight)
    if kind == "combat_unit_joined":
        unit = p.get("unit") or {}
        entry, guid = unit.get("entry"), unit.get("guid")
        if entry is None or guid is None:
            return
        fi = open_fights.get(key)
        if fi is None:
            if len(open_fights) >= MAX_OPEN_FIGHTS:
                open_fights.pop(next(iter(open_fights)))
            fi = open_fights[key] = {"units": {}, "dead": set(), "diff": diff, "seen": set()}
        if guid not in fi["units"]:
            fi["units"][guid] = entry
            if entry not in fi["seen"]:
                fi["seen"].add(entry)
                stats[(entry, diff)]["fights"] += 1
    elif kind == "mob_died":
        fi = open_fights.get(key)
        guid = (p.get("unit") or {}).get("guid")
        if fi is not None and guid is not None:
            fi["dead"].add(guid)
            fi.setdefault("dead_ms", {})[guid] = ev.get("run_ms", 0)
    elif kind == "member_died":
        fi = open_fights.get(key)
        if fi is None:
            return
        fi.setdefault("member_deaths", []).append((ev.get("run_ms", 0), p.get("role")))
        alive = {e for g, e in fi["units"].items() if g not in fi["dead"]}
        for entry in alive:
            s = stats[(entry, fi["diff"])]
            s["deaths"] += 1
            if p.get("role") == "healer":
                s["healer_deaths"] += 1
    elif kind == "enemy_casts":
        for row in p.get("spells") or []:
            if not isinstance(row, dict):
                continue
            entry, spell = row.get("entry"), row.get("spell_id")
            if not entry or not spell:
                continue
            s = stats[(entry, diff)]
            sp = s["spells"][spell]
            n = lambda k: int(row.get(k) or 0)
            for k in ("started", "completed", "instant", "interrupted", "controlled", "before_death"):
                sp[k] += n(k)
            s["casts"] += n("started") + n("instant")
            s["interrupted"] += n("interrupted") + n("cut_interrupted")
            s["controlled"] += n("controlled") + n("cut_controlled")
            s["before_death"] += n("before_death")


def to_plain(stats):
    """JSON-ready form: {"entry:difficulty": {...}}."""
    out = {}
    for (entry, diff), s in stats.items():
        d = dict(s)
        d["spells"] = {str(k): v for k, v in s["spells"].items()}
        out[f"{entry}:{diff}"] = d
    return out


def from_plain(data):
    out = {}
    for k, s in data.items():
        entry, diff = map(int, k.split(":"))
        s = dict(s)
        s["spells"] = {int(k2): v for k2, v in s.get("spells", {}).items()}
        out[(entry, diff)] = s
    return out
