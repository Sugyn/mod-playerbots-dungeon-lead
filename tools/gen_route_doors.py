#!/usr/bin/env python3
"""Writes data/route_doors.tsv: the door game objects on the maps of the routes, and what opens each one.

  tools/gen_route_doors.py --mysql "<cmd>" --core-scripts <dir> [--out FILE] [--cache DIR]
  tools/gen_route_doors.py --verify ...      build in memory and compare with the committed file (exit 1 on a difference)

  --mysql CMD         runs the mysql client with `-N -B` against the WORLD database, the statement on stdin
                      (local, or through ssh to the database host). Only SELECT statements are sent.
  --cache DIR         keeps the answer of every statement; a later run without --mysql replays them
  --core-scripts DIR  the script sources of the core (server/scripts), to read the instance script of a map

One line per spawn of a game object of type 0 (door) on a route map:
map, guid, entry, name, x, y, z, state (the spawn state: 1 closed, 0 open), opened_by.

opened_by is empty for a door that nothing in the data opens. Otherwise it names what does:
  smart:<source_type>/<entry or -guid>/<row id>   a SmartAI action that activates the door (action 9) or sets its
                                                   state to something else than ready (action 118), by spawn guid
                                                   or by entry; several rows are joined with +
  dbscript:<table>/<id>                            an event or spell script row with the open-door command
  goscript:<name>                                  a C++ game object script is bound to the door entry
  goai                                             the door has a SmartAI script of its own
  script:<name>                                    the instance script of the map names the door entry in code that is
                                                   not a bare case label: what it does is not decided offline
tools/check_route_doors.py reads the file.
"""
import argparse
import re
import sys
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from tools.threat.source import Runner, ids_in  # noqa: E402
from tools.threat.scripts import ScriptTree  # noqa: E402

OUT = ROOT / "data" / "route_doors.tsv"
ROUTES = ROOT / "data" / "dungeon_routes.csv"
HEADER = ["map", "guid", "entry", "name", "x", "y", "z", "state", "opened_by"]
COMMENT = ("# Door game objects (type 0) of the route maps and what opens each one; written by tools/gen_route_doors.py,\n"
           "# read by tools/check_route_doors.py. state: spawn state, 1 closed. opened_by: see the generator's header.\n")

# SmartAI: the actions that open a game object, the targets that name a game object by guid or by entry
ACTIVATE, SET_GO_STATE = 9, 118
TARGET_RANGE, TARGET_GUID, TARGET_DISTANCE, TARGET_CLOSEST = 13, 14, 15, 20
GO_STATE_READY = 1

DEF_RE = re.compile(r"\b([A-Z][A-Z0-9_]*)\s*=\s*(\d+)\b")
CASE_RE = re.compile(r"\bcase\s+[\w:]+\s*:")
COMMENT_RE = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)


def route_maps(path):
    import csv
    with open(path, newline="") as f:
        return sorted({int(r["map"]) for r in csv.DictReader(f)})


def _q(runner, sql):
    return runner.rows(sql)


def smart_openers(runner, doors):
    """guid -> [row keys] of the SmartAI rows that open the door, by spawn guid or by entry."""
    guids = {d["guid"] for d in doors}
    entries = {d["entry"] for d in doors}
    opened = defaultdict(list)
    sql = ("SELECT entryorguid, source_type, id, action_type, action_param1, target_type, target_param1, target_param2 "
           "FROM smart_scripts WHERE (action_type = %d OR (action_type = %d AND action_param1 <> %d)) AND target_type IN (%d, %d, %d, %d)"
           % (ACTIVATE, SET_GO_STATE, GO_STATE_READY, TARGET_RANGE, TARGET_GUID, TARGET_DISTANCE, TARGET_CLOSEST))
    for row in _q(runner, sql):
        eog, st, rid, _, _, ttype, p1, p2 = (int(v) for v in row)
        key = f"smart:{st}/{eog}/{rid}"
        if ttype == TARGET_GUID:
            if p1 in guids:
                opened[p1].append(key)
        elif p1 in entries:
            for d in doors:
                if d["entry"] == p1:
                    opened[d["guid"]].append(key)
    return opened


def db_script_openers(runner, doors):
    """guid -> [keys] of event and spell script rows with the open-door command (11) on the door's guid."""
    guids = {d["guid"] for d in doors}
    opened = defaultdict(list)
    for table in ("event_scripts", "spell_scripts", "waypoint_scripts"):
        for sid, guid in _q(runner, f"SELECT id, datalong FROM {table} WHERE command = 11"):
            if int(guid) in guids:
                opened[int(guid)].append(f"dbscript:{table}/{sid}")
    return opened


def has_own_ai(runner, doors):
    """guids of doors whose entry or spawn has a SmartAI script of its own (source type 1)."""
    entries = ids_in(d["entry"] for d in doors)
    guids = ids_in(-d["guid"] for d in doors)
    hit = set()
    for row in _q(runner, f"SELECT entryorguid FROM smart_scripts WHERE source_type = 1 AND entryorguid IN ({entries}, {guids})"):
        v = int(row[0])
        for d in doors:
            if v == d["entry"] or v == -d["guid"]:
                hit.add(d["guid"])
    return hit


class InstanceScripts:
    """What the instance script of a map says about a door entry."""

    def __init__(self, tree):
        self.tree = tree
        self.by_name = {}

    def dir_text(self, script):
        """The text of every source file in the folder that defines the instance script `script`, or None."""
        if script in self.by_name:
            return self.by_name[script]
        needle = re.compile(r'"%s"|\b(?:class|struct)\s+%s\b' % (re.escape(script), re.escape(script)))
        text = None
        for p in self.tree.files:
            if p.suffix == ".cpp" and needle.search(self.tree.text(p)):
                text = "\n".join(self.tree.text(q) for q in self.tree.files if q.parent == p.parent)
                break
        self.by_name[script] = text
        return text

    @staticmethod
    def active_use(text, entry):
        """Whether `text` uses the door entry (by its enum name or by the number) in a way that is not a bare case label
        whose group of labels does nothing but AllowSaveToDB."""
        text = COMMENT_RE.sub("", text)
        names = {m.group(1) for m in DEF_RE.finditer(text) if int(m.group(2)) == entry}
        pattern = r"\b(?:%s)\b" % "|".join(sorted(names) + [str(entry)]) if names else r"(?<![\w.])%d(?![\w.])" % entry
        for m in re.finditer(pattern, text):
            before = text[max(0, text.rfind("\n", 0, m.start()) + 1):m.start()]
            if re.search(r"\b[A-Z][A-Z0-9_]*\s*=\s*$", before) or re.match(r"\s*=\s*\d", text[m.end():m.end() + 40]):
                continue    # the definition of the constant
            line_end = text.find("\n", m.end())
            line = text[text.rfind("\n", 0, m.start()) + 1: line_end if line_end >= 0 else len(text)]
            if not re.match(r"\s*case\s+\w+\s*:\s*$", line):
                return True
            rest = text[m.end() + 1:]
            stop = re.search(r"\bbreak\s*;|\breturn\b", rest)
            body = CASE_RE.sub("", rest[: stop.start() if stop else len(rest)])
            body = re.sub(r"\b\w+(?:->|\.)AllowSaveToDB\s*\(\s*true\s*\)\s*;", "", body)
            if body.strip():
                return True
        return False


def build(args):
    runner = Runner(args.mysql, args.cache)
    maps = route_maps(args.routes)
    rows = _q(runner, "SELECT g.map, g.guid, g.id, t.name, g.position_x, g.position_y, g.position_z, g.state, t.ScriptName "
                      "FROM gameobject g JOIN gameobject_template t ON t.entry = g.id "
                      f"WHERE t.type = 0 AND g.map IN ({ids_in(maps)}) ORDER BY g.map, g.guid")
    doors = [{"map": int(r[0]), "guid": int(r[1]), "entry": int(r[2]), "name": r[3], "x": r[4], "y": r[5], "z": r[6],
              "state": int(r[7]), "script": r[8] or ""} for r in rows]
    smart = smart_openers(runner, doors)
    dbs = db_script_openers(runner, doors)
    own = has_own_ai(runner, doors)
    instance = {int(m): s for m, s in _q(runner, f"SELECT map, script FROM instance_template WHERE map IN ({ids_in(maps)}) AND script <> ''")}
    scripts = InstanceScripts(ScriptTree(args.core_scripts))
    out = []
    for d in doors:
        why = sorted(set(smart.get(d["guid"], []) + dbs.get(d["guid"], [])))
        if d["script"]:
            why.append("goscript:" + d["script"])
        if d["guid"] in own:
            why.append("goai")
        name = instance.get(d["map"])
        if name:
            text = scripts.dir_text(name)
            if text is None:
                raise SystemExit(f"instance script {name} of map {d['map']} is not in the script tree")
            if InstanceScripts.active_use(text, d["entry"]):
                why.append("script:" + name)
        out.append([str(d["map"]), str(d["guid"]), str(d["entry"]), d["name"], d["x"], d["y"], d["z"], str(d["state"]), "+".join(why)])
    return out


def render(rows):
    return COMMENT + "# " + "\t".join(HEADER) + "\n" + "".join("\t".join(r) + "\n" for r in rows)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--mysql")
    ap.add_argument("--cache")
    ap.add_argument("--core-scripts", required=True)
    ap.add_argument("--routes", default=str(ROUTES))
    ap.add_argument("--out", default=str(OUT))
    ap.add_argument("--verify", action="store_true")
    args = ap.parse_args()
    text = render(build(args))
    if args.verify:
        if Path(args.out).read_text() != text:
            print("data/route_doors.tsv differs from the database", file=sys.stderr)
            return 1
        return 0
    Path(args.out).write_text(text)
    print(f"{len(text.splitlines()) - 3} doors written to {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
