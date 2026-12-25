#!/usr/bin/env python3
"""The gate before a dungeon goes to a campaign: fails when a player would be stopped on the route's way.

  tools/scan_check.py SCAN.jsonl [--routes CSV] [--doors TSV] [--json] [--allow-incomplete]

A dungeon scan (docs/scan.md) walks the route in a live instance and writes, for every leg between two route rows, what
the game itself puts in a player's way: the game objects whose models the walked way runs into (a closed door above
all; bots walk through it on the navigation mesh, a player does not). This tool judges each such blocker against the
route:

  door_row_before       a door row of the blocker's entry (within 10 yd of it) was walked before the leg began
  door_row_at_arrival   the leg ends at the blocker's own door row (the leader opens it on arrival)
  use_row_object        the leg ends or starts at the `use` row of the blocker itself (an altar the leader stops beside)
  boss_row_before       the door's data names a creature whose death opens it, and a boss row of that creature
                        (or of the unit its note names with encounter=) was walked before the leg began
  (none)                a hit: nothing on the route opens it first - exit 1

It also fails when the scan did not run to its end, when it is not the scan of this route (the route's rows changed
since), for a blocker the scan could not name, for a leg with no navigation path and for a leg whose path ends more
than 10 yd from its row: such a leg was not judged at all. --allow-incomplete turns the last two (and the scan that
did not run to its end) into warnings. A bot that stood far from a row and a door that was not closed at the start are
listed as warnings.

ACCEPTED below names a blocker (lfg id, spawn id of the game object) that is meant to stay: the reason is printed.
Exit 0 = pass, 1 = fail, 2 = unreadable input (a file that cannot be read, or lacks a key the tool needs).
"""
import argparse
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from tools import scan_file as S  # noqa: E402

# (lfg id, spawn id of the blocking game object) -> why a player may be stopped by it
ACCEPTED = {}

END_GAP_FAIL = 10.0
UNJUDGED = ('scan_incomplete', 'no_path', 'end_gap')
BOT_OFF_WARN = 6.0


def check(scan, routes, doors):
    """(failures, warnings), each a list of dicts with a `kind` and a `text`."""
    fails, warns = [], []

    def fail(kind, text, **extra):
        fails.append(dict(kind=kind, text=text, **extra))

    def warn(kind, text, **extra):
        warns.append(dict(kind=kind, text=text, **extra))

    if scan.start is None:
        fail("bad_file", "the file has no scan_start record")
        return fails, warns
    lfg, map_id = scan.start["lfg_id"], scan.start["map_id"]
    if scan.bad_lines:
        warn("bad_lines", f"{scan.bad_lines} line(s) of the file could not be read")
    if scan.end is None:
        fail("scan_incomplete", "the scan has no scan_end record (the server stopped, or the scan is still running)")
    elif scan.end.get("end") != "complete":
        fail("scan_incomplete", f"the scan ended as {scan.end.get('end')}: {scan.end.get('note', '')}".rstrip(": "))

    rows = routes.get(lfg)
    if not rows:
        fail("route_missing", f"no route data for lfg {lfg}")
        return fails, warns
    heroic = scan.start.get("difficulty", 0) == 1
    want = S.walked_steps(rows, heroic)
    got = [int(r["step"]) for r in scan.rows]
    if got != want:
        fail("route_changed", f"the scan walked route steps {got}, the route table now has {want}: scan it again")
    by_step = {int(r["step"]): r for r in rows}
    if not scan.legs:
        fail("no_legs", "the scan has no leg records")
    walked = [(l["from_step"], l["to_step"]) for l in scan.legs]
    for a, b in zip([0] + want, want):
        if (a, b) not in walked and scan.end and scan.end.get("end") == "complete":
            fail("leg_missing", f"no leg record for steps {a} -> {b}")

    door_table = doors.get(map_id, {})
    for leg in scan.legs:
        name = f"steps {leg['from_step']} -> {leg['to_step']}"
        to_row = by_step.get(leg["to_step"], {})
        label = f"{name} ({to_row.get('boss', '?')})"
        if leg.get("no_path"):
            fail("no_path", f"{label}: no navigation path, the leg was not judged", leg=name)
        if leg.get("end_gap", 0) > END_GAP_FAIL:
            fail("end_gap", f"{label}: the path ends {leg['end_gap']:.0f} yd short of the row, the rest of the leg was not "
                 f"judged", leg=name)
        if leg.get("unnamed_hits"):
            fail("unnamed_blocker", f"{label}: {leg['unnamed_hits']} ray hit(s) no game object could be named for", leg=name)
        for b in leg.get("blocks", []):
            why = S.judge_block(b, leg, rows, door_table.get(b.get("spawn_id")))
            if why is None and (lfg, b.get("spawn_id")) in ACCEPTED:
                why = "accepted: " + ACCEPTED[(lfg, b["spawn_id"])]
            if why is not None and b.get("cover", "none") == "none" and not why.startswith(("boss_row", "use_row", "accepted")):
                warn("cover_differs", f"{label}: {b.get('name')} guid {b.get('spawn_id')} is {why} here but the scan "
                     f"wrote cover none", leg=name)
            if why is None:
                at = b.get("go_at") or b.get("at")
                fail("blocked", f"{label}: {b.get('name') or 'game object'} entry {b.get('entry')} guid {b.get('spawn_id')} "
                     f"at {at[0]:.1f}/{at[1]:.1f}/{at[2]:.1f} (state {b.get('state')}) stops a player {b['along']:.0f} yd "
                     f"into the leg and no door row opens it first", leg=name, guid=b.get("spawn_id"))
    stale = [k for k in ACCEPTED if k[0] == lfg and not any(
        b.get("spawn_id") == k[1] for leg in scan.legs for b in leg.get("blocks", []))]
    for k in stale:
        fail("stale_accept", f"ACCEPTED entry {k} matches no blocker of the scan")

    for a in scan.arrives:
        if a.get("bot_off", 0) > BOT_OFF_WARN:
            warn("bot_off", f"step {a['step']}: the bot stood {a['bot_off']:.0f} yd from the row", step=a["step"])
    for g in scan.gos:
        info = door_table.get(g["spawn_id"])
        if info and g.get("present") and g.get("state") != info["state"] and g.get("type") == 0:
            warn("door_state", f"door {g.get('name')} guid {g['spawn_id']} is in state {g['state']} at the start, "
                 f"the data says {info['state']}", guid=g["spawn_id"])
    return fails, warns


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("scan", help="the .jsonl file of a scan")
    ap.add_argument("--routes", default=S.ROUTES)
    ap.add_argument("--doors", default=S.DOORS)
    ap.add_argument("--json", action="store_true", help="print the result as one JSON object")
    ap.add_argument("--allow-incomplete", action="store_true",
                    help="do not fail for a scan that did not run to its end; only the legs it walked are judged")
    args = ap.parse_args(argv)
    try:
        scan = S.load(args.scan)
        routes = S.load_routes(args.routes)
        doors = S.load_doors(args.doors)
        fails, warns = check(scan, routes, doors)
    except (OSError, ValueError) as e:
        print(f"cannot read the input: {e}", file=sys.stderr)
        return 2
    except (KeyError, TypeError, IndexError) as e:
        print(f"the input lacks something the tool needs ({type(e).__name__}: {e}): is it a scan file of this version, "
              f"and the route and door tables whole?", file=sys.stderr)
        return 2
    if args.allow_incomplete:
        for f in fails:
            if f["kind"] in UNJUDGED:
                warns.append(f)
        fails = [f for f in fails if f["kind"] not in UNJUDGED]
    if args.json:
        print(json.dumps({"failures": fails, "warnings": warns, "ok": not fails,
                          "legs_no_path": sum(1 for l in scan.legs if l.get("no_path")),
                          "legs_end_gap": sum(1 for l in scan.legs if l.get("end_gap", 0) > END_GAP_FAIL)}, indent=1))
    else:
        for w in warns:
            print("warning: " + w["text"])
        for f in fails:
            print("FAIL: " + f["text"])
        legs = len(scan.legs)
        blocked = sum(1 for l in scan.legs if l.get("blocks"))
        no_path = sum(1 for l in scan.legs if l.get("no_path"))
        far = sum(1 for l in scan.legs if l.get("end_gap", 0) > END_GAP_FAIL)
        print(("FAIL" if fails else "ok") + f": {legs} legs, {blocked} with a blocker, {no_path} with no path, "
              f"{far} ending more than {END_GAP_FAIL:.0f} yd from the row, {len(fails)} failure(s), {len(warns)} warning(s)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
