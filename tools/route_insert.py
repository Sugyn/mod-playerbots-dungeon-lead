#!/usr/bin/env python3
"""Insert route steps into one dungeon's route, before a given step, and renumber the rest.

  tools/route_insert.py <lfg_id> <before_step> <rows.tsv> <update name> "<why>"

rows.tsv: kind<TAB>name<TAB>entry<TAB>x<TAB>y<TAB>z<TAB>note, one row per new step, in walk order.
<update name>: NNNN_<topic>, the next free number in sql/updates (see sql/updates/README.md).
A dungeon that has a heroic id needs the same change there: run tools/heroic_sync.py afterwards
(tools/check_route_sql.py fails while the routes differ).
Updates data/dungeon_routes.csv, data/routes.tsv, sql/playerbots_dungeon_route.sql and writes
sql/updates/<update name>.sql (replaces the dungeon's route) plus
sql/updates/<update name>.rollback.sql (puts the previous route back); every SQL file is written in the
staged, transactional form of tools/route_sql.py, so a failed load keeps the previous routes. Run
tools/routes_md.py and tools/validate_routes.py afterwards.
"""
import csv
import io
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import route_sql  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
q = route_sql.q


def csv_line(values):
    """One CSV line, a field with a comma quoted as the file has it."""
    buf = io.StringIO()
    csv.writer(buf, lineterminator="").writerow(list(values))
    return buf.getvalue()


def num(v):
    return v if v not in ("", None) else "NULL"


def tsv_block(lfg, route, old_lines):
    """The dungeon's routes.tsv lines for `route` (CSV rows, new numbering). A row that was already in
    the route keeps the note its TSV line had, found by its old step number and only when kind and
    name still agree; a new row, or one the TSV did not have, takes the CSV note. A TSV line whose
    step the CSV route did not have (a heroic-only row the CSV leaves out) stays, renumbered like the
    rows around it."""
    old = {}
    for l in old_lines:
        p = l.split("\t")
        old[p[2]] = (p[3], p[4], p[5] if len(p) > 5 else "")
    csv_steps = {r["old_step"] for r in route if r.get("old_step")}
    inserted = [int(r["step"]) for r in route if not r.get("old_step")]
    out = []
    for r in route:
        kept = old.get(r.get("old_step", ""))
        note = kept[2] if kept and kept[:2] == (r["kind"], r["boss"]) else r["note"]
        out.append((int(r["step"]), f"{lfg}\t{r['wing']}\t{r['step']}\t{r['kind']}\t{r['boss']}" + (f"\t{note}" if note else "")))
    for l in old_lines:
        p = l.split("\t")
        if p[2] in csv_steps:
            continue
        step = int(p[2])
        if inserted and step >= min(inserted):
            step += len(inserted)
        p[2] = str(step)
        out.append((step, "\t".join(p)))
    return [line for _, line in sorted(out, key=lambda e: e[0])]


def write_csv(lfg, route):
    """Replaces the dungeon's lines in data/dungeon_routes.csv with `route` (CSV field dicts, in step order), at the place
    of its first line."""
    path = os.path.join(ROOT, "data", "dungeon_routes.csv")
    text = open(path).read().splitlines()
    fields = text[0].split(",")
    out, put = [text[0]], False
    for line in text[1:]:
        if next(csv.reader([line]))[0] == str(lfg):
            if not put:
                out += [csv_line(r[f] for f in fields) for r in route]
                put = True
            continue
        out.append(line)
    if not put:
        sys.exit(f"lfg {lfg}: no route in {path}")
    open(path, "w").write("\n".join(out) + "\n")


def route_values(rows):
    """The "(...)" value tuples of a route's rows (CSV field dicts), in step order, for the route SQL files."""
    return [f"({r['lfg_id']},{r['map']},{r['difficulty']},{q(r['lfg_name'])},{q(r['wing'])},{r['step']},{q(r['kind'])},"
            f"{q(r['boss'])},{num(r['entry'])},{num(r['x'])},{num(r['y'])},{num(r['z'])},{q(r['note'])})"
            for r in sorted(rows, key=lambda r: int(r["step"]))]


def script(groups):
    """A route SQL update from [(label or None, lfg id, value tuples)]."""
    return route_sql.NOTE + "\n" + route_sql.load_script(groups)


def write_base_sql(lfg, vals):
    """Replaces the dungeon's rows in sql/playerbots_dungeon_route.sql with `vals`."""
    sql = os.path.join(ROOT, "sql", "playerbots_dungeon_route.sql")
    lines = open(sql).read().split("\n")
    idx = [i for i, l in enumerate(lines) if l.startswith(f"({lfg},")]
    end = lines[idx[-1]][-1]
    newl = [v + "," for v in vals]
    newl[-1] = newl[-1][:-1] + end
    lines[idx[0]:idx[-1] + 1] = newl
    open(sql, "w").write(route_sql.with_guard_count("\n".join(lines)))


def write_tsv(lfg, route):
    """Replaces the dungeon's lines in data/routes.tsv (see tsv_block)."""
    tsv = os.path.join(ROOT, "data", "routes.tsv")
    lines = open(tsv).read().split("\n")
    ti = [i for i, l in enumerate(lines) if l.startswith(f"{lfg}\t")]
    if ti:  # a heroic id the TSV does not list has no block to rewrite
        lines[ti[0]:ti[-1] + 1] = tsv_block(lfg, route, [lines[i] for i in ti])
        open(tsv, "w").write("\n".join(lines))


def main():
    lfg, before, rows_path, update, why = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4], sys.argv[5]
    new = []
    for line in open(rows_path):
        if line.strip() and not line.startswith("#"):
            kind, name, entry, x, y, z, *note = line.rstrip("\n").split("\t")
            if "," in name or (note and "," in note[0]):
                sys.exit(f"no commas in names or notes: {line}")
            new.append({"kind": kind, "boss": name, "entry": entry, "x": x, "y": y, "z": z, "note": note[0] if note else ""})

    path = os.path.join(ROOT, "data", "dungeon_routes.csv")
    text = open(path).read().splitlines()
    head, body = text[0], text[1:]
    fields = head.split(",")
    out, route, previous = [], [], []
    for line in body:
        r = dict(zip(fields, next(csv.reader([line]))))
        if r["lfg_id"] != lfg:
            out.append(line)
            continue
        previous.append(dict(r))
        step = int(r["step"])
        r["old_step"] = str(step)
        if step == before:
            tmpl = r
            for i, n in enumerate(new):
                row = dict(tmpl, step=str(before + i), kind=n["kind"], boss=n["boss"], entry=n["entry"], x=n["x"], y=n["y"],
                           z=n["z"], source="spawn", note=n["note"], old_step="")
                out.append(csv_line(row[f] for f in fields))
                route.append(row)
        if step >= before:
            r["step"] = str(step + len(new))
            line = csv_line(r[f] for f in fields)
        out.append(line)
        route.append(r)
    if not route:
        sys.exit(f"lfg {lfg}: no route")
    open(path, "w").write("\n".join([head] + out) + "\n")

    name = route[0]["lfg_name"]
    vals = route_values(route)
    with open(os.path.join(ROOT, "sql", "updates", update + ".sql"), "w") as f:
        f.write("".join(f"-- {ln}\n" for ln in why.splitlines()) + f"-- Replaces the {name} route.\n" + script([(None, int(lfg), vals)]))
    with open(os.path.join(ROOT, "sql", "updates", update + ".rollback.sql"), "w") as f:
        f.write(f"-- Rollback of {update}: puts the previous {name} route back.\n" + script([(None, int(lfg), route_values(previous))]))
    write_base_sql(lfg, vals)
    write_tsv(lfg, route)
    print(f"lfg {lfg}: {len(new)} steps inserted before step {before}; route has {len(route)} steps")


if __name__ == "__main__":
    main()
