#!/usr/bin/env python3
"""The shape of every route SQL file, in one place: the writer (tools/route_insert.py), the reader
and the form check (tools/check_route_sql.py) all use it.

A route SQL file replaces rows of `playerbots_dungeon_route` and must never leave the table emptied
by a load that failed half way. Its shape (the base file starts with the CREATE TABLE statement):

    DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
    CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
    INSERT INTO `playerbots_dungeon_route_load` (...) VALUES ...;     -- the new rows, staged first
    START TRANSACTION;
    DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id` IN (...) AND (SELECT COUNT(*) FROM `..._load`) = N;
    INSERT INTO `playerbots_dungeon_route` (...) SELECT ... FROM `..._load` ORDER BY `id`;
    COMMIT;
    DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;

The DELETE removes nothing unless all N staged rows are there, so a client that goes on after a failed
INSERT (a graphical tool) still keeps the old rows; a client that stops at the error (the mysql
program) ends the connection and the server rolls the open transaction back.
"""
import re

TABLE = "playerbots_dungeon_route"
STAGE = "playerbots_dungeon_route_load"
COLUMNS = ("lfg_id", "map_id", "difficulty", "name", "wing", "step", "kind", "boss", "entry", "x", "y", "z", "note")
COLUMN_LIST = ",".join(f"`{c}`" for c in COLUMNS)

NOTE = ("-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,\n"
        "-- so a load that fails leaves the previous routes in place.")


def q(s):
    return "'" + s.replace("\\", "\\\\").replace("'", "\\'") + "'"


def parse_values(sql):
    """The value tuples of the INSERT statements in `sql`, as lists of strings (None for NULL)."""
    out, i, n = [], 0, len(sql)
    while True:
        i = sql.find("VALUES", i)
        if i < 0:
            return out
        i += len("VALUES")
        while i < n:
            while i < n and sql[i] in " \t\r\n,":
                i += 1
            if i >= n or sql[i] != "(":
                break
            i += 1
            vals, cur, quoted = [], "", False
            while i < n:
                c = sql[i]
                if quoted:
                    if c == "\\" and i + 1 < n:
                        cur += sql[i + 1]
                        i += 2
                        continue
                    if c == "'":
                        quoted = False
                    else:
                        cur += c
                elif c == "'":
                    quoted = True
                elif c in ",)":
                    vals.append(None if cur.strip() == "NULL" else cur.strip())
                    cur = ""
                    if c == ")":
                        i += 1
                        break
                else:
                    cur += c
                i += 1
            out.append(vals)


def statements(sql):
    """The statements of `sql` without comments, each without its closing `;`. Quotes may hold
    `;` and `--`; a backslash escapes inside a quote."""
    out, cur, i, n, quoted = [], [], 0, len(sql), False
    while i < n:
        c = sql[i]
        if quoted:
            cur.append(c)
            if c == "\\" and i + 1 < n:
                cur.append(sql[i + 1])
                i += 1
            elif c == "'":
                quoted = False
        elif c == "'":
            quoted = True
            cur.append(c)
        elif sql.startswith("--", i):
            while i < n and sql[i] != "\n":
                i += 1
            continue
        elif c == ";":
            out.append("".join(cur).strip())
            cur = []
        else:
            cur.append(c)
        i += 1
    rest = "".join(cur).strip()
    if rest:
        out.append(rest)
    return out


def stage_insert(value_lines):
    """One INSERT into the staging table; `value_lines` are the "(...)" tuples without separators."""
    return f"INSERT INTO `{STAGE}` ({COLUMN_LIST}) VALUES\n" + ",\n".join(value_lines) + ";\n"


def guard_delete(lfg_ids, count):
    """The DELETE of the replaced rows, which removes nothing unless all `count` rows were staged.
    `lfg_ids` None replaces the whole table."""
    scope = ""
    if lfg_ids is not None:
        ids = sorted(set(lfg_ids))
        scope = f"`lfg_id`={ids[0]} AND " if len(ids) == 1 else "`lfg_id` IN (" + ",".join(map(str, ids)) + ") AND "
    return f"DELETE FROM `{TABLE}` WHERE {scope}(SELECT COUNT(*) FROM `{STAGE}`) = {count};\n"


def load_script(groups, whole_table=False):
    """The statements that replace rows, from `groups`: [(label or None, lfg_id, value_lines)].
    A label is written as a comment above the group's staged INSERT. With `whole_table` the
    table is emptied, otherwise only the groups' dungeons are replaced."""
    out = [f"DROP TEMPORARY TABLE IF EXISTS `{STAGE}`;\n", f"CREATE TEMPORARY TABLE `{STAGE}` LIKE `{TABLE}`;\n"]
    total = 0
    for k, (label, lfg, vals) in enumerate(groups):
        if label and k:
            out.append("\n")
        out.append((f"-- {label}\n" if label else "") + stage_insert(vals))
        total += len(vals)
    ids = None if whole_table else [g[1] for g in groups]
    out += ["START TRANSACTION;\n", guard_delete(ids, total),
            f"INSERT INTO `{TABLE}` ({COLUMN_LIST}) SELECT {COLUMN_LIST} FROM `{STAGE}` ORDER BY `id`;\n",
            "COMMIT;\n", f"DROP TEMPORARY TABLE `{STAGE}`;\n"]
    return "".join(out)


def with_guard_count(sql):
    """`sql` with the row count of its DELETE guard set to the number of staged rows."""
    n = len(parse_values(sql))
    return re.sub(r"(\(SELECT COUNT\(\*\) FROM `" + STAGE + r"`\) = )\d+;", lambda m: f"{m.group(1)}{n};", sql, count=1)


_COLS = re.escape(COLUMN_LIST)
_STAGE_INSERT = re.compile(rf"INSERT INTO `{STAGE}` \({_COLS}\) VALUES\s*\(", re.S)
_DELETE = re.compile(rf"DELETE FROM `{TABLE}` WHERE (?:`lfg_id`(?:=(\d+)| IN \(([\d,]+)\)) AND )?"
                     rf"\(SELECT COUNT\(\*\) FROM `{STAGE}`\) = (\d+)", re.S)
_COPY = f"INSERT INTO `{TABLE}` ({COLUMN_LIST}) SELECT {COLUMN_LIST} FROM `{STAGE}` ORDER BY `id`"


def form_problems(sql, base):
    """What is wrong with the shape of a route SQL file (see the module text); [] when it is right.
    `base` is True for the base file, which starts with the CREATE TABLE statement and replaces the
    whole table. The number of staged rows must equal the guard's count, and an update's
    dungeons must be those of the staged rows."""
    stmts = statements(sql)
    problems = []
    i = 0

    def expect(text, what):
        nonlocal i
        if i < len(stmts) and stmts[i] == text:
            i += 1
            return True
        problems.append(f"statement {i + 1}: expected {what}, found {stmts[i][:60]!r}" if i < len(stmts)
                        else f"missing {what}")
        return False

    if base:
        if stmts and stmts[0].startswith(f"CREATE TABLE IF NOT EXISTS `{TABLE}`"):
            if "ENGINE=InnoDB" not in stmts[0]:
                problems.append("the table is not ENGINE=InnoDB, so START TRANSACTION would not protect it")
            i = 1
        else:
            problems.append("the base file must start with CREATE TABLE IF NOT EXISTS")
    if not expect(f"DROP TEMPORARY TABLE IF EXISTS `{STAGE}`", "DROP TEMPORARY TABLE IF EXISTS of the staging table") or \
            not expect(f"CREATE TEMPORARY TABLE `{STAGE}` LIKE `{TABLE}`", "CREATE TEMPORARY TABLE ... LIKE"):
        return problems
    staged = ""
    while i < len(stmts) and _STAGE_INSERT.match(stmts[i]):
        staged += stmts[i] + ";\n"
        i += 1
    rows = parse_values(staged)
    if not rows:
        problems.append("no INSERT into the staging table")
    if not expect("START TRANSACTION", "START TRANSACTION"):
        return problems
    m = _DELETE.fullmatch(stmts[i]) if i < len(stmts) else None
    if not m:
        problems.append(f"statement {i + 1}: expected the guarded DELETE, found "
                        f"{stmts[i][:60] if i < len(stmts) else 'nothing'!r}")
        return problems
    i += 1
    if int(m.group(3)) != len(rows):
        problems.append(f"the DELETE guard counts {m.group(3)} rows, the file stages {len(rows)}")
    ids = m.group(1) or m.group(2)
    if base == (ids is not None):
        problems.append("the base file must replace the whole table, an update only its dungeons")
    elif ids is not None and sorted({int(x) for x in ids.split(",")}) != sorted({int(r[0]) for r in rows}):
        problems.append(f"the DELETE names lfg_id {ids}, the staged rows belong to "
                        f"{sorted({int(r[0]) for r in rows})}")
    if expect(_COPY, "INSERT ... SELECT from the staging table") and expect("COMMIT", "COMMIT"):
        expect(f"DROP TEMPORARY TABLE `{STAGE}`", "DROP TEMPORARY TABLE of the staging table")
    if i < len(stmts):
        problems.append(f"statement {i + 1}: unexpected {stmts[i][:60]!r}")
    return problems
