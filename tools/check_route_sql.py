#!/usr/bin/env python3
"""Check that the route data agrees across its three places.

  tools/check_route_sql.py                      CSV == sql/playerbots_dungeon_route.sql, the notes
                                                 of routes.tsv == the CSV's, every route SQL file
                                                 (base, updates, rollbacks) is in the staged
                                                 transaction form of tools/route_sql.py, and every heroic
                                                 route equals its normal route apart from the heroic_only
                                                 rows and the allow-list of tools/route_parity.py, and every allowed
                                                 heroic pack row stands at a spawn of data/pack_spawns.tsv (offline)
  tools/check_route_sql.py --upgrade-from REV --mysql "CMD"
                                                 also: fresh install == the base SQL of git REV
                                                 plus every sql/updates/NNNN_*.sql in name order,
                                                 rehearsed in two disposable databases

CMD runs the mysql client with SQL on stdin (e.g. `mysql` or `ssh <db-host> mysql`); the databases
dln_route_check_fresh / dln_route_check_upgrade are created, compared and dropped - nothing else is
touched. Rows are compared on lfg_id, map_id, difficulty, step, kind, boss, entry and x/y/z
(rounded to 0.01); notes and names are not compared. Exit 1 on any difference.
"""
import csv
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import route_parity  # noqa: E402
import route_sql  # noqa: E402
from route_sql import COLUMNS, parse_values  # noqa: E402,F401

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSV = os.path.join(ROOT, "data", "dungeon_routes.csv")
BASE_SQL = os.path.join(ROOT, "sql", "playerbots_dungeon_route.sql")
UPDATES = os.path.join(ROOT, "sql", "updates")


def _num(v):
    return "" if v in ("", None, "NULL") else f"{float(v):.2f}"


def _int(v):
    return "" if v in ("", None, "NULL") else str(int(float(v)))


def row_key(lfg_id, map_id, difficulty, step, kind, boss, entry, x, y, z):
    return (int(lfg_id), int(map_id), int(difficulty), int(step), kind, boss, _int(entry), _num(x), _num(y), _num(z))


def csv_rows(path=CSV):
    with open(path, newline="") as f:
        return {row_key(r["lfg_id"], r["map"], r["difficulty"], r["step"], r["kind"], r["boss"], r["entry"],
                        r["x"], r["y"], r["z"]) for r in csv.DictReader(f)}


def tsv_note_mismatches(csv_path=CSV, tsv_path=os.path.join(ROOT, "data", "routes.tsv")):
    """routes.tsv lines whose step exists in the CSV with the same kind and name but another note
    (the CSV is the source of truth). TSV lines without such a CSV row are not compared."""
    with open(csv_path, newline="") as f:
        rows = {(r["lfg_id"], r["step"]): r for r in csv.DictReader(f)}
    bad = []
    with open(tsv_path) as f:
        for line in f.read().split("\n"):
            if not line.strip() or line.startswith("#"):
                continue
            p = line.split("\t")
            r = rows.get((p[0], p[2]))
            if r and (r["kind"], r["boss"]) == (p[3], p[4]) and r["note"] != (p[5] if len(p) > 5 else ""):
                bad.append((p[0], p[2], p[4], p[5] if len(p) > 5 else "", r["note"]))
    return bad


def sql_files():
    """Every route SQL file of the repository: the base file, then the numbered updates and their rollbacks."""
    out = [BASE_SQL]
    for dirpath, _, names in sorted(os.walk(UPDATES)):
        out += [os.path.join(dirpath, n) for n in sorted(names) if n.endswith(".sql")]
    return out


def form_problems(paths=None):
    """(file, problem) for every route SQL file that does not use the staged, transactional form of
    tools/route_sql.py, so that a load that fails keeps the previous routes."""
    out = []
    for path in paths or sql_files():
        with open(path, encoding="utf-8") as f:
            for problem in route_sql.form_problems(f.read(), path == BASE_SQL):
                out.append((os.path.relpath(path, ROOT), problem))
    return out


def sql_rows(path=BASE_SQL):
    rows = set()
    for v in parse_values(open(path, encoding="utf-8").read()):
        d = dict(zip(COLUMNS, v))
        rows.add(row_key(d["lfg_id"], d["map_id"], d["difficulty"], d["step"], d["kind"], d["boss"], d["entry"],
                         d["x"], d["y"], d["z"]))
    return rows


def report(name_a, a, name_b, b):
    only_a, only_b = sorted(a - b), sorted(b - a)
    print(f"{name_a}: {len(a)} rows, {name_b}: {len(b)} rows, only in {name_a}: {len(only_a)}, "
          f"only in {name_b}: {len(only_b)}")
    for r in only_a[:20]:
        print(f"  only {name_a}: {r}")
    for r in only_b[:20]:
        print(f"  only {name_b}: {r}")
    return not only_a and not only_b


def mysql(cmd, sql):
    p = subprocess.run(cmd, shell=True, input=sql, capture_output=True, text=True)
    if p.returncode:
        raise SystemExit(f"mysql failed: {p.stderr.strip()}")
    return p.stdout


def db_rows(cmd, db):
    out = mysql(cmd, f"SELECT lfg_id,map_id,difficulty,step,kind,boss,IFNULL(entry,'NULL'),IFNULL(x,'NULL'),"
                     f"IFNULL(y,'NULL'),IFNULL(z,'NULL') FROM `{db}`.`playerbots_dungeon_route`;\n")
    rows = set()
    for line in out.splitlines()[1:]:
        p = line.split("\t")
        rows.add(row_key(*p))
    return rows


def upgrade_check(rev, cmd):
    old_base = subprocess.run(["git", "-C", ROOT, "show", f"{rev}:sql/playerbots_dungeon_route.sql"],
                              capture_output=True, text=True, check=True).stdout
    updates = sorted(f for f in os.listdir(UPDATES) if f.endswith(".sql") and not f.endswith(".rollback.sql"))
    fresh, upgrade = "dln_route_check_fresh", "dln_route_check_upgrade"
    try:
        mysql(cmd, f"DROP DATABASE IF EXISTS `{fresh}`; DROP DATABASE IF EXISTS `{upgrade}`; "
                   f"CREATE DATABASE `{fresh}`; CREATE DATABASE `{upgrade}`;\n")
        mysql(cmd, f"USE `{fresh}`;\n" + open(BASE_SQL, encoding="utf-8").read())
        mysql(cmd, f"USE `{upgrade}`;\n" + old_base)
        for u in updates:
            mysql(cmd, f"USE `{upgrade}`;\n" + open(os.path.join(UPDATES, u), encoding="utf-8").read())
        print(f"upgrade path: base SQL of {rev} + {len(updates)} update(s)")
        return report("fresh", db_rows(cmd, fresh), "upgrade", db_rows(cmd, upgrade))
    finally:
        mysql(cmd, f"DROP DATABASE IF EXISTS `{fresh}`; DROP DATABASE IF EXISTS `{upgrade}`;\n")


def main():
    ok = report("csv", csv_rows(), "base_sql", sql_rows())
    problems = form_problems()
    for path, problem in problems[:20]:
        print(f"  {path}: {problem}")
    print(f"{len(sql_files())} route SQL files, {len(problems)} not in the transaction form")
    ok = ok and not problems
    bad = tsv_note_mismatches()
    for lfg, step, boss, tsv_note, csv_note in bad[:20]:
        print(f"  routes.tsv note differs from the CSV: lfg {lfg} step {step} {boss}: {tsv_note!r} != {csv_note!r}")
    ok = ok and not bad
    parity = route_parity.parity_problems(route_parity.load(CSV), dungeon_list=route_parity.lfg_pairs())
    for problem in parity[:20]:
        print(f"  heroic route differs from its normal route: {problem}")
    print(f"{len(route_parity.pairs(route_parity.load(CSV)))} normal/heroic pairs, {len(parity)} difference(s)")
    ok = ok and not parity
    packs = route_parity.pack_row_problems(route_parity.load(CSV), route_parity.load_spawns())
    for problem in packs[:20]:
        print(f"  heroic pack row: {problem}")
    print(f"{len(packs)} heroic pack row problem(s)")
    ok = ok and not packs
    if "--upgrade-from" in sys.argv:
        rev = sys.argv[sys.argv.index("--upgrade-from") + 1]
        cmd = sys.argv[sys.argv.index("--mysql") + 1]
        ok = upgrade_check(rev, cmd) and ok
    print("OK" if ok else "MISMATCH")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
