#!/usr/bin/env python3
"""Writes the threat table: data/threat_table.tsv, data/threat_packs.tsv and sql/playerbots_dungeon_threat.sql.

  tools/gen_threat_table.py --mysql "<cmd>" --dbc-dir <dir> --core-scripts <dir> [--telemetry <events file>]
                            [--telemetry-summary <json>] [--cache <dir>] [--conflicts <file>] [--report]

  --mysql CMD            runs the mysql client with `-N -B` against the WORLD database and the statement on stdin
                         (local, or through ssh to the database host). Only SELECT statements are sent.
  --cache DIR            keeps the answer of every statement; later runs need no database (a run with only
                         --cache and no --mysql replays them)
  --dbc-dir DIR          the DBC folder of the server: Spell.dbc, SpellCastTimes.dbc, SpellDuration.dbc, SpellDifficulty.dbc
                         and SpellRange.dbc (without the last one a silence never counts as control from range)
  --core-scripts DIR     the script sources of the core (server/scripts) for the C++ boss scripts
  --telemetry FILE       the v2 event stream of the module's runs (read line by line, may be many gigabytes)
  --telemetry-summary F  the aggregated telemetry as JSON: read when it exists, written after a scan otherwise
  --overrides DIR        the override facts (default data/threat_overrides)
  --extra-entries FILE   entries that get a row though no spawn names them (script summons, swapped-in entries), and
                         entries that stay without one on purpose (default data/threat_extra_entries.tsv)
  --check                parse the override files and compare their names with the data, write nothing
  --verify               build the three files in a temporary folder and compare them byte for byte with the
                         committed ones (exit 1 on a difference), write nothing to the repository
  --conflicts FILE       where the override-versus-database conflicts are written
  --report               print the rows per priority class for every dungeon

See docs/threat-table.md for what the table contains and how a row is decided.
"""
import argparse
import csv
import json
import sys
import tempfile
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from tools.threat import emit, overrides as ovr, table, telemetry  # noqa: E402
from tools.threat.classify import CLASS_NAMES  # noqa: E402
from tools.threat.scripts import ScriptTree  # noqa: E402
from tools.threat.source import Runner, World  # noqa: E402
from tools.threat.spells import SpellData  # noqa: E402


BOSS_KINDS = ("boss", "event")


def read_routes(path):
    """(maps, every entry a row names, heroic lfg ids, map names, entries of boss and event rows)."""
    maps, entries, heroic_lfgs, names, bosses = set(), set(), set(), {}, set()
    with open(path, newline="") as f:
        for r in csv.DictReader(f):
            maps.add(int(r["map"]))
            names.setdefault(int(r["map"]), r["lfg_name"])
            if r["difficulty"] == "1":
                heroic_lfgs.add(int(r["lfg_id"]))
            if r["entry"] and r["entry"] != "1":
                entries.add(int(r["entry"]))
                if r["kind"] in BOSS_KINDS:
                    bosses.add(int(r["entry"]))
    return maps, entries, heroic_lfgs, names, bosses


def read_encounter_bosses(path):
    out = set()
    with open(path) as f:
        for line in f:
            if line.startswith("#") or line.startswith("map\t"):
                continue
            p = line.rstrip("\n").split("\t")
            if len(p) >= 4 and p[3].isdigit():
                out.add(int(p[3]))
    return out


def read_extra_entries(path):
    """({entry: {map ids}} of the entries that get a row although no spawn names them, {entry} that stay without a row
    on purpose, {entry: name}, {entry} that are bosses, {entry} that are not) from the extra entries file; its fourth
    field is `row`, `boss` (a row for a boss), `none` (no row, on purpose: a pet of the player) or `notboss` (the
    entry has a row anyway; a route row of the kind `event` names it, but it is no boss)."""
    rows, none, names, bosses, notbosses = {}, set(), {}, set(), set()
    if not Path(path).exists():
        return rows, none, names, bosses, notbosses
    for n, line in enumerate(Path(path).read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip() or line.startswith("#") or line.startswith("map\t"):
            continue
        f = line.split("\t")
        if len(f) < 5 or f[3] not in ("row", "boss", "none", "notboss"):
            raise SystemExit(f"{Path(path).name}:{n}: expected map, entry, name, row|boss|none|notboss, note")
        entry = int(f[1])
        names[entry] = f[2]
        if f[3] == "none":
            none.add(entry)
        elif f[3] == "notboss":
            notbosses.add(entry)
        else:
            rows.setdefault(entry, set()).add(int(f[0]))
            if f[3] == "boss":
                bosses.add(entry)
    return rows, none, names, bosses, notbosses


def load_telemetry(args, heroic_lfgs):
    if args.telemetry_summary and Path(args.telemetry_summary).exists():
        return telemetry.from_plain(json.loads(Path(args.telemetry_summary).read_text()))
    if not args.telemetry:
        return {}
    stats = telemetry.scan(args.telemetry, heroic_lfgs)
    if args.telemetry_summary:
        Path(args.telemetry_summary).write_text(json.dumps(telemetry.to_plain(stats), sort_keys=True))
    return stats


def build(args):
    maps, route_entries, heroic_lfgs, map_names, route_bosses = read_routes(args.routes)
    runner = Runner(args.mysql, args.cache)
    extra_rows, extra_none, extra_names, extra_bosses, extra_notbosses = read_extra_entries(args.extra_entries)
    world = World(runner, maps, set(route_entries) | set(extra_rows), extra_rows)
    db_names = {int(e): n for e, n in runner.rows(
        "SELECT entry, name FROM creature_template WHERE entry IN (%s)" % ",".join(map(str, sorted(extra_names or [0]))))}
    for e, name in extra_names.items():
        if e not in db_names:
            raise SystemExit(f"{Path(args.extra_entries).name}: entry {e} is not in the data")
        if ovr.norm_name(db_names[e]) != ovr.norm_name(name):
            raise SystemExit(f"{Path(args.extra_entries).name}: entry {e} is '{db_names[e]}' in the data, not '{name}'")
    d = Path(args.dbc_dir)
    sd = SpellData(d / "Spell.dbc", d / "SpellCastTimes.dbc", d / "SpellDuration.dbc", d / "SpellDifficulty.dbc",
                   d / "SpellRange.dbc" if (d / "SpellRange.dbc").exists() else None)
    if not (d / "SpellRange.dbc").exists():
        print("warning: SpellRange.dbc is not in the dbc folder: a silence is then never counted as control from range",
              file=sys.stderr)
    tree = ScriptTree(args.core_scripts) if args.core_scripts else None
    bosses = (read_encounter_bosses(args.encounters) | route_bosses | extra_bosses) - extra_notbosses
    tele = load_telemetry(args, heroic_lfgs)
    rows = table.build_table(world, sd, tree, bosses, tele)
    for _ in range(3):
        pending = table.pending_summons(rows, world)
        if not pending:
            break
        world.extend(set(pending), pending)
        rows = table.build_table(world, sd, tree, bosses, tele)
    parsed = ovr.load_dir(args.overrides)
    errors = []
    for pf in parsed:
        errors += ovr.check_names(pf, world.templates)
    if errors:
        raise SystemExit("override files do not match the data:\n  " + "\n  ".join(errors))
    unit_ov, packs, conflicts = ovr.apply(parsed, rows, sd)
    table.apply_overrides(rows, unit_ov, sd)
    records = [table.to_record(r) for r in rows]
    known = {r["entry"] for r in rows} | {r["normal_entry"] for r in rows} | extra_none
    missing = sorted({(e, diff) for (e, diff) in tele if e not in known})
    args.missing_entries = missing
    return records, packs, conflicts, map_names


def report(records, map_names):
    per = defaultdict(Counter)
    for r in records:
        for m in r["maps"].split(","):
            if m:
                key = (int(m), "heroic" if r["difficulty"] else "normal")
                per[key][CLASS_NAMES[r["prio"]] + ("+weak" if r["weak"] else "")] += 1
    for (m, mode), c in sorted(per.items()):
        print(f"{map_names.get(m, m):32s} {mode:7s} " + ", ".join(f"{k}={v}" for k, v in sorted(c.items())))


def differing(pairs):
    """The names of the files of `pairs` (built path, committed path) whose bytes differ or that are missing."""
    return [Path(b).name for b, c in pairs if not Path(c).exists() or Path(b).read_bytes() != Path(c).read_bytes()]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--mysql")
    ap.add_argument("--cache")
    ap.add_argument("--dbc-dir", required=True)
    ap.add_argument("--core-scripts")
    ap.add_argument("--telemetry")
    ap.add_argument("--telemetry-summary")
    ap.add_argument("--routes", default=str(ROOT / "data" / "dungeon_routes.csv"))
    ap.add_argument("--encounters", default=str(ROOT / "data" / "boss_encounters.tsv"))
    ap.add_argument("--overrides", default=str(ROOT / "data" / "threat_overrides"))
    ap.add_argument("--out-tsv", default=str(ROOT / "data" / "threat_table.tsv"))
    ap.add_argument("--out-packs", default=str(ROOT / "data" / "threat_packs.tsv"))
    ap.add_argument("--out-sql", default=str(ROOT / "sql" / "playerbots_dungeon_threat.sql"))
    ap.add_argument("--extra-entries", default=str(ROOT / "data" / "threat_extra_entries.tsv"))
    ap.add_argument("--conflicts")
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--verify", action="store_true")
    ap.add_argument("--report", action="store_true")
    args = ap.parse_args()
    records, packs, conflicts, map_names = build(args)
    if args.conflicts:
        Path(args.conflicts).write_text("\n".join(conflicts) + ("\n" if conflicts else ""))
    for c in conflicts:
        print("conflict: " + c, file=sys.stderr)
    if args.missing_entries:
        print("telemetry entries without a row: " + ", ".join(f"{e} (difficulty {d})" for e, d in args.missing_entries),
              file=sys.stderr)
    if args.report:
        report(records, map_names)
    if args.check:
        print(f"{len(records)} rows, {len(packs)} packs, {len(conflicts)} conflicts; nothing written")
        return
    if args.verify:
        with tempfile.TemporaryDirectory() as tmp:
            built = [Path(tmp) / Path(p).name for p in (args.out_tsv, args.out_packs, args.out_sql)]
            emit.write_tsv(built[0], records)
            emit.write_packs_tsv(built[1], packs)
            emit.write_sql(built[2], records, packs)
            bad = differing(zip(built, (args.out_tsv, args.out_packs, args.out_sql)))
        print(f"{len(records)} rows, {len(packs)} packs, {len(conflicts)} conflicts; "
              + ("the committed files are what the generator writes" if not bad else "differ: " + ", ".join(bad)))
        if bad:
            sys.exit(1)
        return
    emit.write_tsv(args.out_tsv, records)
    emit.write_packs_tsv(args.out_packs, packs)
    emit.write_sql(args.out_sql, records, packs)
    print(f"{len(records)} rows, {len(packs)} packs, {len(conflicts)} conflicts")


if __name__ == "__main__":
    main()
