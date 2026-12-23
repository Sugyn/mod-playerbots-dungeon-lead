#!/usr/bin/env python3
"""Rewrite heroic routes from their normal routes (a heroic run takes its route by the heroic id alone).

  tools/heroic_sync.py <update name> "<why>" <normal id>:<heroic id> [<normal id>:<heroic id> ...]

For each pair the heroic route becomes the current normal route, relabelled for heroic (the heroic id and
dungeon name, difficulty 1), with the steps numbered 1..N. The heroic route's `heroic_only` rows and its rows
listed in ALLOWED_DIFFERENCES of tools/route_parity.py (the heroic pack rows) stay where they are: each one follows the row it follows now (rows that do not exist in the normal route are not
matched, the tool stops), or opens the route when nothing precedes it. To change a `heroic_only` row, edit
it in data/dungeon_routes.csv first, then run the tool.

<update name>: NNNN_<topic>, the next free number in sql/updates. Updates data/dungeon_routes.csv and
sql/playerbots_dungeon_route.sql and writes sql/updates/<update name>.sql (replaces the heroic routes) and
sql/updates/<update name>.rollback.sql (puts the routes of the base SQL back); both in the staged,
transactional form of tools/route_sql.py. data/routes.tsv lists normal ids only and is not touched. Run
tools/routes_md.py, tools/validate_routes.py and tools/check_route_sql.py afterwards.
"""
import csv
import io
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import route_parity  # noqa: E402
import route_sql  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
q = route_sql.q


def sync_route(normal_rows, heroic_rows, heroic_id, allowed=None, stand_only=None):
    """The heroic route (CSV rows, steps 1..N) for `heroic_id`: `normal_rows` relabelled, with the
    `heroic_only` rows and allowed rows (route_parity.ALLOWED_DIFFERENCES) of `heroic_rows` kept after the row they follow. A row is found by its kind, name
    and entry and, when the route repeats that, by which of the repeats it is (the 2nd "Pack" row)."""
    head = heroic_rows[0]
    allowed = route_parity.ALLOWED_DIFFERENCES if allowed is None else allowed
    stand_only = route_parity.STAND_ONLY_NOTES if stand_only is None else stand_only
    extra = lambda r: r["kind"] == "heroic_only" or route_parity.is_allowed(allowed, heroic_id, "heroic", r, normal_rows)
    ident = lambda r: (r["kind"], r["boss"], r["entry"])

    def keyed(rows):
        seen, out = {}, []
        for r in rows:
            seen[ident(r)] = seen.get(ident(r), 0) + 1
            out.append(((ident(r), seen[ident(r)]), r))
        return out

    normal = keyed([r for r in normal_rows if r["kind"] != "heroic_only"])
    known = {k for k, _ in normal}
    after, before, previous = {}, [], None
    seen = {}
    for r in heroic_rows:
        if not extra(r):
            seen[ident(r)] = seen.get(ident(r), 0) + 1
            previous = (ident(r), seen[ident(r)])
            if previous not in known:
                sys.exit(f"lfg {heroic_id}: the heroic row {r['boss']!r} is not in the normal route, so an extra (heroic_only or allowed) "
                         f"row cannot be placed after it")
        elif previous is None:
            before.append(r)
        else:
            after.setdefault(previous, []).append(r)
    out = list(before)
    for k, r in normal:
        out.append(r)
        out += after.get(k, [])
    # a row of STAND_ONLY_NOTES keeps the `stand=` token its heroic row has
    stands = {}
    for r in heroic_rows:
        token = route_parity.STAND_TOKEN.search(r["note"])
        if token and (heroic_id, r["boss"]) in stand_only:
            stands[(r["kind"], r["boss"], r["entry"])] = token.group(0).lstrip("; ").strip()
    result = []
    for step, r in enumerate(out, 1):
        n = dict(r)
        token = stands.get(ident(r))
        if token and (heroic_id, r["boss"]) in stand_only and not route_parity.STAND_TOKEN.search(n["note"]):
            n["note"] = n["note"] + ("; " if n["note"] else "") + token
        n.update(lfg_id=str(heroic_id), lfg_name=head["lfg_name"], map=head["map"], difficulty="1",
                 expansion=head["expansion"], step=str(step))
        result.append(n)
    return result


def value_line(r):
    num = lambda v: v if v not in ("", None) else "NULL"
    return (f"({r['lfg_id']},{r['map']},{r['difficulty']},{q(r['lfg_name'])},{q(r['wing'])},{r['step']},{q(r['kind'])},"
            f"{q(r['boss'])},{num(r['entry'])},{num(r['x'])},{num(r['y'])},{num(r['z'])},{q(r['note'])})")


def base_rows(sql_text, lfg_id):
    """The value tuples of one id in the base SQL as lines."""
    return [l.rstrip(",;") for l in sql_text.split("\n") if l.startswith(f"({lfg_id},")]


def script(lfg_ids, lines_by_id):
    groups = [(None, i, lines_by_id[i]) for i in lfg_ids]
    return route_sql.NOTE + "\n" + route_sql.load_script(groups)


def main(argv=None, root=ROOT):
    argv = sys.argv[1:] if argv is None else argv
    if len(argv) < 3:
        sys.exit(__doc__)
    update, why, pair_args = argv[0], argv[1], argv[2:]
    pairs = [tuple(int(x) for x in p.split(":")) for p in pair_args]

    csv_path = os.path.join(root, "data", "dungeon_routes.csv")
    with open(csv_path, newline="") as f:
        raw = f.read().split("\n")
    if raw[-1] == "":
        raw.pop()
    fields = next(csv.reader([raw[0]]))
    rows = [dict(zip(fields, next(csv.reader([line])))) for line in raw[1:]]
    by_id = route_parity.routes(rows)
    sql_path = os.path.join(root, "sql", "playerbots_dungeon_route.sql")
    sql_text = open(sql_path).read()

    new, previous, names = {}, {}, {}
    for n, h in pairs:
        if n not in by_id or h not in by_id:
            sys.exit(f"{n}:{h}: no route under one of the ids")
        new[h] = sync_route(by_id[n], by_id[h], h)
        previous[h] = base_rows(sql_text, h)
        if not previous[h]:
            sys.exit(f"lfg {h}: not in the base SQL")
        names[h] = by_id[h][0]["lfg_name"]
    heroic_ids = [h for _, h in pairs]
    lines = {h: [value_line(r) for r in new[h]] for h in heroic_ids}

    # base SQL: each heroic route replaced line by line (checked first, so a failure leaves nothing written)
    sql_lines = sql_text.split("\n")
    for h in heroic_ids:
        idx = [i for i, l in enumerate(sql_lines) if l.startswith(f"({h},")]
        if idx[-1] - idx[0] + 1 != len(idx):
            sys.exit(f"lfg {h}: its rows are not contiguous in the base SQL")
        end = sql_lines[idx[-1]][-1]
        newl = [v + "," for v in lines[h]]
        newl[-1] = newl[-1][:-1] + end
        sql_lines[idx[0]:idx[-1] + 1] = newl
    new_sql = route_sql.with_guard_count("\n".join(sql_lines))

    # CSV: untouched rows stay as they are; each heroic route is replaced in the place of its first row
    def csv_line(r):
        buf = io.StringIO()
        csv.writer(buf, lineterminator="").writerow([r[c] for c in fields])
        return buf.getvalue()

    out, placed = [raw[0]], set()
    for line, r in zip(raw[1:], rows):
        h = int(r["lfg_id"])
        if h not in new:
            out.append(line)
        elif h not in placed:
            placed.add(h)
            out += [csv_line(n) for n in new[h]]
    with open(csv_path, "w") as f:
        f.write("\n".join(out) + "\n")
    open(sql_path, "w").write(new_sql)

    label = ", ".join(sorted({names[h] for h in heroic_ids}))
    updates = os.path.join(root, "sql", "updates")
    with open(os.path.join(updates, update + ".sql"), "w") as f:
        f.write("".join(f"-- {ln}\n" for ln in why.splitlines()) + f"-- Replaces the heroic routes of {label}.\n" +
                script(heroic_ids, lines))
    with open(os.path.join(updates, update + ".rollback.sql"), "w") as f:
        f.write(f"-- Rollback of {update}: puts the previous heroic routes of {label} back.\n" +
                script(heroic_ids, previous))
    return [f"lfg {h}: {len(previous[h])} rows before, {len(new[h])} after" for h in heroic_ids]


if __name__ == "__main__":
    print("\n".join(main()))
