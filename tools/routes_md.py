#!/usr/bin/env python3
"""Render dungeon_routes.csv into a readable Markdown overview (normal routes, then the heroic-only steps and the heroic pack rows; a heroic route is its normal route plus those steps)."""
import csv, os, sys
here = os.path.dirname(os.path.abspath(__file__))
data = os.path.join(os.path.dirname(here), "data")  # inputs/outputs live in ../data, not next to the script
rows = list(csv.DictReader(open(f"{data}/dungeon_routes.csv")))
sys.path.insert(0, here)
import route_parity  # ALLOWED_DIFFERENCES: the heroic rows that the normal route does not have
by_id = route_parity.routes(rows)
normal_of = {h: n for n, h in route_parity.pairs(rows)}

exp_name = {"0": "Vanilla", "1": "The Burning Crusade", "2": "Wrath of the Lich King"}
kind_mark = {"boss": "", "optional": " *(optional)*", "heroic_only": " *(heroic only)*",
             "event": " **[event]**", "door": " **[door]**", "skip": " **[UNSUPPORTED]**"}

# group normal entries by expansion, then lfg name; note heroic ids
by_map_heroic = {}
for r in rows:
    if r["difficulty"] == "1":
        by_map_heroic.setdefault(r["map"], r["lfg_id"])

out = ["# Dungeon routes (LFD 3.3.5a) — boss order per LFD entry", "",
       "Legend: `spawn` = static spawn in `creature` table (entry + x/y/z resolved), `script` = template exists but is "
       "spawned by instance script/summon, `unknown` = no template match. A heroic run takes its route by its "
       "heroic LFD id alone; that route is the normal route below plus the `heroic only` steps and the heroic pack rows, which are listed "
       "at the end (`tools/check_route_sql.py` checks it). Sources per dungeon are in `routes.tsv` comments.", ""]

def step_line(r):
    if r["entry"] and r["x"] not in ("", "NULL"):
        pos = f" — entry {r['entry']} @ ({r['x']}, {r['y']}, {r['z']})"
    elif r["entry"]:
        pos = f" — entry {r['entry']} (no static spawn)"
    else:
        pos = ""
    src = "" if r["source"] in ("spawn", "-") else f" `{r['source']}`"
    note = f" — {r['note']}" if r["note"] else ""
    wing = f"[{r['wing']}] " if r["wing"] != "-" else ""
    return f"{r['step']}. {wing}**{r['boss']}**{kind_mark.get(r['kind'], '')}{src}{pos}{note}"


cur_exp, cur_lfg = None, None
heroic_only, heroic_packs = [], []
for r in rows:
    if r["difficulty"] == "1":
        if r["kind"] == "heroic_only":
            heroic_only.append(r)
        elif route_parity.is_allowed(route_parity.ALLOWED_DIFFERENCES, int(r["lfg_id"]), "heroic", r,
                                       by_id.get(normal_of.get(int(r["lfg_id"])), [])):
            heroic_packs.append(r)
        continue                    # the other heroic rows equal the normal route's
    if r["expansion"] != cur_exp:
        cur_exp = r["expansion"]; out += [f"## {exp_name[cur_exp]}", ""]
    if r["lfg_id"] != cur_lfg:
        cur_lfg = r["lfg_id"]
        h = by_map_heroic.get(r["map"])
        htxt = f", heroic LFD {h}" if h else ""
        out += [f"### {r['lfg_name']} (LFD {r['lfg_id']}, map {r['map']}{htxt})", ""]
    out.append(step_line(r))
out += ["", "## Heroic-only steps", ""]
out += [f"- {r['lfg_name']} (heroic LFD {r['lfg_id']}), step {r['step']}: " + step_line(r).split(". ", 1)[1]
        for r in heroic_only]
if heroic_packs:
    out += ["", "## Heroic pack rows", "",
            "The walks to the first bosses of these heroic dungeons, and in part to Vazruden, Keli'dan and Ghaz'an, are cut into "
            "packs of one to eight units where the spawn groups allow it; the normal route has no such rows (`ALLOWED_DIFFERENCES` in `tools/route_parity.py`). "
            "A row stands where one unit of the pack spawns.", ""]
    out += [f"- {r['lfg_name']} (heroic LFD {r['lfg_id']}), step {r['step']}: " + step_line(r).split(". ", 1)[1]
            for r in heroic_packs]
out.append("")
open(f"{data}/dungeon_routes.md", "w").write("\n".join(out))
print(f"wrote dungeon_routes.md ({len(out)} lines)")
