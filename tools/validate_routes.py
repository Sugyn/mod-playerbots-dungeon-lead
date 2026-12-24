#!/usr/bin/env python3
"""T0 fast validation for the resolved route data (data/dungeon_routes.csv), cross-checked against
data/lfg_dungeons.tsv. Server-independent, runs in well under a second - meant to be run after any
change to routes.tsv/dungeon_routes.csv, and by CI.

Checks:
  - every lfg_id exists in lfg_dungeons.tsv
  - map/difficulty on each row matches that lfg_id's LFD entry
  - kind is one of the values DungeonRouteStep/IsWalkable() actually understands
  - no duplicate (lfg_id, step) rows
  - step numbers per lfg_id are contiguous from 1 (warning, not an error - not load-bearing)
  - a mandatory row (kind boss/required/door/use/talk - see DungeonRouteStep::IsMandatory(), which
    derives from ClassifyRequirement() in DungeonRouteTypes.h) always has a resolved position; the
    runtime would otherwise fail it through the objective policy. heroic_only is deliberately NOT in
    this set: ClassifyRequirement() classifies it Optional, and its unresolved-position gap has its
    own warning below - resolve_routes.py doesn't resolve that kind yet (a known limitation).
    This is the single most valuable check here.
  - x/y/z parse as finite numbers
  - a `stand=<x>/<y>/<z>` note token (the spot where the party holds a fight, DungeonLeadKernel::ParseStandNote)
    is on a boss, required, event or heroic_only row only, is three numbers, and puts the spot in the world, on the
    row's floor and within a pull (60 yd; a warning beyond the default PullRange of 30)
  - a `drop=<x>/<y>/<z>` note token (the landing of an authored jump, DungeonLeadKernel::ParseDropNote) is on a path
    anchor row (entry 1) only, is three numbers, in the world, at least 100 yd below the row and within 30 yd of it
    sideways, and appears once
  - a `first=<entry>[/<entry>...]` note token (creatures the party kills before the row's own unit,
    DungeonLeadKernel::ParseFirstNote) is on a boss, required or event row only, is one to eight creature
    entries separated by slashes, and appears once
  - a `team=alliance` / `team=horde` note token (a row for one faction's party only, DungeonLeadKernel::ParseTeamNote)
    is on a row with a creature or object entry (not a path anchor), has one of those two values and appears once
  - a `fight=spot` note token (the tank and the melee stay at the stand spot, DungeonLeadKernel::ParseFightNote) is on a
    row with a `stand=` token, has that value and appears once
  - flags rows whose source is "script" (creature template exists but isn't spawned on that map -
    resolve_routes.py's own ambiguity marker) as a warning, not an error

Exit code is 0 only if there are zero ERRORs (warnings don't fail the run). Do not loosen the
mandatory-row position check to force a clean exit: fix the route data instead, with a verified
in-game/DB position, not a guess.
"""
import csv
import re
import math
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / "data"

VALID_KINDS = {"boss", "optional", "required", "heroic_only", "event", "door", "use", "talk", "skip"}

# Kinds DungeonRouteStep::IsMandatory() reports true for (ClassifyRequirement() in
# DungeonRouteTypes.h returns Boss for "boss" and Required - "nothing past it is reachable" - for
# required/door/use/talk). Must stay in sync with ClassifyRequirement(); heroic_only is
# intentionally excluded (classifies Optional - see the heroic_only warning below) and so is any
# path-anchor row (entry==1), which the C++ side exempts regardless of kind but which never appears
# with one of these kinds in the shipped CSV.
MANDATORY_KINDS = {"boss", "required", "door", "use", "talk"}


def load_lfg_dungeons(data_dir=DATA):
    lfg = {}
    with open(data_dir / "lfg_dungeons.tsv") as f:
        next(f)
        for line in f:
            p = line.rstrip("\n").split("\t")
            lfg[int(p[0])] = dict(name=p[1], map=int(p[4]), diff=int(p[5]))
    return lfg


def is_finite_float(s):
    try:
        return math.isfinite(float(s))
    except (ValueError, TypeError):
        return False


def parse_coord(s):
    """Parses a CSV coordinate cell, treating '', '0' and the literal sentinel 'NULL' (this
    project's convention for "no static position, script/quest-spawned - see resolve_routes.py's
    'source' column) the same way the runtime does: the SQL loader wraps every column in
    IFNULL(x, 0), so an actual SQL NULL becomes 0.0 by the time DungeonRouteStep sees it."""
    if s is None or s.strip().upper() in ("", "NULL"):
        return 0.0, True  # (value, was_unresolved)
    try:
        return float(s), False
    except ValueError:
        return float("nan"), False


def validate(data_dir=DATA):
    """Core checks, factored out of main() so tests/test_validate_routes.py can run them against a
    fixture data dir instead of the real data/dungeon_routes.csv - same logic either way, no
    duplicated rules. Returns (rows, errors, warnings, steps_by_lfg, lfg); main() below owns
    printing and the exit code."""
    lfg = load_lfg_dungeons(data_dir)
    with open(data_dir / "dungeon_routes.csv") as f:
        rows = list(csv.DictReader(f))

    errors = []
    warnings = []
    seen_steps = {}  # (lfg_id, step) -> row number, for duplicate detection
    steps_by_lfg = {}  # lfg_id -> set(step)

    for i, r in enumerate(rows, start=2):  # start=2: header is line 1
        lfg_id = int(r["lfg_id"])
        step = int(r["step"])
        kind = r["kind"]
        boss = r["boss"]
        entry = r["entry"]
        loc = f"line {i} (lfg_id={lfg_id} step={step} '{boss}')"

        if lfg_id not in lfg:
            errors.append(f"{loc}: lfg_id {lfg_id} not found in lfg_dungeons.tsv")
        else:
            d = lfg[lfg_id]
            if int(r["map"]) != d["map"]:
                errors.append(f"{loc}: map {r['map']} != lfg_dungeons.tsv map {d['map']} for lfg_id {lfg_id}")
            if int(r["difficulty"]) != d["diff"]:
                errors.append(
                    f"{loc}: difficulty {r['difficulty']} != lfg_dungeons.tsv diff {d['diff']} for lfg_id {lfg_id}"
                )

        if kind not in VALID_KINDS:
            errors.append(f"{loc}: unknown kind '{kind}' (valid: {sorted(VALID_KINDS)})")

        if not boss.strip():
            errors.append(f"{loc}: empty boss/step name")

        # the route table's columns: name and boss varchar(64), note varchar(255) - a longer value makes
        # the SQL fail to load (the previous routes then stay, but the new ones are not in)
        for col, limit in (("boss", 64), ("note", 255)):
            if len((r.get(col) or "").encode("utf-8")) > limit:
                errors.append(f"{loc}: {col} is {len((r.get(col) or '').encode('utf-8'))} bytes, the column holds {limit}")

        key = (lfg_id, step)
        if key in seen_steps:
            errors.append(f"{loc}: duplicate step {step} for lfg_id {lfg_id} (first seen at line {seen_steps[key]})")
        else:
            seen_steps[key] = i
        steps_by_lfg.setdefault(lfg_id, set()).add(step)

        # Mirrors DungeonRouteStep::HasPosition() exactly: entry != 0 && !(x==0 && y==0 && z==0).
        # The SQL loader wraps every coordinate column in IFNULL(x, 0), so an unresolved ('NULL')
        # coordinate becomes 0.0 by the time the runtime sees it - same as this parse_coord().
        try:
            entry_val = int(entry) if entry.strip() and entry.strip().upper() != "NULL" else 0
        except ValueError:
            entry_val = 0
            errors.append(f"{loc}: entry={entry!r} does not parse as an integer")
        xv, x_unresolved = parse_coord(r["x"])
        yv, y_unresolved = parse_coord(r["y"])
        zv, z_unresolved = parse_coord(r["z"])
        any_unresolved = x_unresolved or y_unresolved or z_unresolved
        has_position = entry_val != 0 and not (xv == 0 and yv == 0 and zv == 0)

        if kind in MANDATORY_KINDS and not has_position:
            errors.append(
                f"{loc}: mandatory '{kind}' step has no resolved position (HasPosition() would be "
                f"false at runtime) - DungeonLeadNextAction::Execute will now run it through "
                f"FailObjective (retry, then stop the run as Partial) instead of silently skipping "
                f"it or reporting the run Complete without it; fix by supplying a verified "
                f"position, not by removing this check"
            )

        for name, v in (("x", xv), ("y", yv), ("z", zv)):
            if not math.isfinite(v):
                errors.append(f"{loc}: {name} does not parse as a finite number")

        if kind == "heroic_only" and not has_position:
            # Unlike a genuinely optional boss (fine to be unresolved - nobody claimed it works), a
            # heroic_only row exists specifically to represent supported heroic content.
            # resolve_routes.py only resolves kind in (boss, optional, event), so every heroic_only
            # row is unresolved by construction, and IsWalkable() treats it as "not walkable" at
            # runtime: it shows up in coverage/route-length reports but can never be navigated to
            # or verified. Surfaced as its own warning (not folded into the general
            # any_unresolved/has_position pass-through below) so it doesn't read as the same
            # "fine, expected" case as a real optional gap.
            warnings.append(
                f"{loc}: heroic_only step has no resolved position - resolve_routes.py doesn't "
                f"resolve this kind yet, so this row is silently inert at runtime "
                f"despite counting toward this dungeon's reported route coverage"
            )
        elif any_unresolved and not has_position:
            # legitimate and already covered by the boss-mandatory check above if it matters;
            # for optional/event this is just "not walkable", which is fine and expected (see
            # 'source=script' below) - not worth a second warning of its own
            pass
        elif has_position and (xv == 0 or yv == 0 or zv == 0) and r.get("source") == "spawn":
            # NOT the same as "no position" (HasPosition() only excludes all-three-zero), but a
            # single axis sitting at exactly 0.0 from a real DB spawn (not a script/NULL sentinel)
            # is unusual enough in practice to be worth a human glance
            warnings.append(f"{loc}: x={xv} y={yv} z={zv} - one axis is exactly 0, worth double-checking")

        if r.get("source") == "script":
            warnings.append(f"{loc}: source=script - creature template exists but has no static spawn on this map")

    # A door row names the NPCs whose talk opens it as `opener=<entry>[/<entry>]` in its note
    # (DungeonLeadKernel::DoorOpenedBy): only a door row has one, and each must be a talk row of the
    # same route.
    talk_entries = {}
    for r in rows:
        if r["kind"] == "talk" and r["entry"].strip().isdigit():
            talk_entries.setdefault(int(r["lfg_id"]), set()).add(int(r["entry"]))
    for i, r in enumerate(rows, start=2):
        if r["kind"] != "door":
            if "opener=" in r["note"]:
                errors.append(
                    f"line {i} (lfg_id={r['lfg_id']} step={r['step']} '{r['boss']}'): opener= is for door rows, "
                    f"this row is '{r['kind']}'"
                )
            continue
        for token in re.findall(r"opener=([0-9/]*)", r["note"]):
            for part in token.split("/"):
                if not part.isdigit() or int(part) not in talk_entries.get(int(r["lfg_id"]), set()):
                    errors.append(
                        f"line {i} (lfg_id={r['lfg_id']} step={r['step']} '{r['boss']}'): opener={token!r} "
                        f"does not name a talk row of this route"
                    )

    encounter_errors, encounter_warnings = check_boss_encounters(rows, data_dir)
    errors.extend(encounter_errors)
    warnings.extend(encounter_warnings)
    # A use row says its effect is read from the object's state with `confirm=state`
    # (DungeonLeadKernel::UseConfirmsByState): only a use row has it, and `confirm=` has no other value.
    for i, r in enumerate(rows, start=2):
        for value in re.findall(r"confirm=(\w*)", r["note"]):
            where = f"line {i} (lfg_id={r['lfg_id']} step={r['step']} '{r['boss']}')"
            if value != "state":
                errors.append(f"{where}: confirm={value!r} is not a known value (only confirm=state)")
            elif r["kind"] != "use":
                errors.append(f"{where}: confirm=state is for use rows, this row is '{r['kind']}'")

    stand_errors, stand_warnings = check_stand_spots(rows)
    errors.extend(stand_errors)
    warnings.extend(stand_warnings)
    errors.extend(check_near_zones(rows))
    drop_errors, drop_warnings = check_drop_landings(rows)
    errors.extend(drop_errors)
    warnings.extend(drop_warnings)
    first_errors, first_warnings = check_first_entries(rows)
    errors.extend(first_errors)
    warnings.extend(first_warnings)
    errors.extend(check_team_rows(rows))
    errors.extend(check_fight_rows(rows))

    for lfg_id, steps in steps_by_lfg.items():
        expected = set(range(1, len(steps) + 1))
        if steps != expected:
            warnings.append(
                f"lfg_id {lfg_id} ({lfg.get(lfg_id, {}).get('name', '?')}): step numbers {sorted(steps)} "
                f"are not contiguous from 1 (not load-bearing, but usually means a gap/typo)"
            )

    return rows, errors, warnings, steps_by_lfg, lfg


# A row's `stand=<x>/<y>/<z>` note token names the spot where the party holds that fight
# (DungeonLeadKernel::ParseStandNote). The limits mirror CheckStandPlacement in DungeonLeadKernels.h.
STAND_KINDS = {"boss", "required", "optional", "event", "heroic_only"}
STAND_NUMBER = r"-?[0-9]{1,7}(?:\.[0-9]{1,6})?"
STAND_TOKEN = re.compile(r"(?<![A-Za-z0-9_])stand=([^\s;,)]*)")
STAND_FULL = re.compile(rf"({STAND_NUMBER})/({STAND_NUMBER})/({STAND_NUMBER})")
WORLD_LIMIT_YD = 17066.0
STAND_MAX_FROM_ROW_YD = 60.0   # the largest AiPlayerbot.DungeonLead.PullRange
STAND_WARN_FROM_ROW_YD = 30.0  # its default: farther than this needs a raised PullRange
STAND_MAX_FLOOR_DIFF_YD = 15.0


# A path anchor row's `near=<x>/<y>/<z>/<r>` note token names the one place the row is walked from
# (DungeonLeadKernel::ParseNearNote); the radius is kNearZoneMinYd..kNearZoneMaxYd.
NEAR_TOKEN = re.compile(r"(?<![A-Za-z0-9_])near=([^\s;,)]*)")
NEAR_FULL = re.compile(rf"({STAND_NUMBER})/({STAND_NUMBER})/({STAND_NUMBER})/({STAND_NUMBER})")
NEAR_MIN_YD = 5.0
NEAR_MAX_YD = 300.0


def check_near_zones(rows):
    """`near=` is for path anchor rows (entry 1) only; it is four numbers, slash-separated: a point in the world
    and a radius of 5 to 300 yd. A malformed token, a second token, a token on another row, a point outside the
    world or a radius outside the limits are errors."""
    errors = []
    for i, r in enumerate(rows, start=2):
        tokens = NEAR_TOKEN.findall(r.get("note") or "")
        if not tokens:
            continue
        loc = f"line {i} (lfg_id={r['lfg_id']} step={r['step']} '{r['boss']}')"
        if r["entry"].strip() != PATH_ANCHOR_ENTRY:
            errors.append(f"{loc}: near= is for path anchor rows (entry 1), this row has entry '{r['entry']}'")
            continue
        if len(tokens) > 1:
            errors.append(f"{loc}: near= appears {len(tokens)} times, a row has one zone")
            continue
        m = NEAR_FULL.fullmatch(tokens[0])
        if not m:
            errors.append(f"{loc}: near={tokens[0]!r} is not four numbers as <x>/<y>/<z>/<r>")
            continue
        vals = [float(g) for g in m.groups()]
        if any(abs(v) > WORLD_LIMIT_YD for v in vals[:3]):
            errors.append(f"{loc}: near={tokens[0]} is outside the world (more than {WORLD_LIMIT_YD:.0f} yd from the origin)")
        elif not NEAR_MIN_YD <= vals[3] <= NEAR_MAX_YD:
            errors.append(f"{loc}: near={tokens[0]} has a radius of {vals[3]:g} yd, the limits are "
                          f"{NEAR_MIN_YD:g} to {NEAR_MAX_YD:g}")
    return errors


def check_stand_spots(rows):
    """`stand=` is for boss, required, optional (not path anchors), event and heroic_only rows; it is three numbers, slash-separated, in the world,
    on the row's own floor and within a pull of the row's unit. Returns (errors, warnings): a malformed
    token, a second token, a token on another kind, a row without a position or a spot that is out of the
    world, too far from the row (60 yd, the largest PullRange) or on another floor are errors; a spot
    farther than 30 yd from the row (the default PullRange) is a warning."""
    errors, warnings = [], []
    for i, r in enumerate(rows, start=2):
        note = r.get("note") or ""
        tokens = STAND_TOKEN.findall(note)
        if not tokens:
            continue
        loc = f"line {i} (lfg_id={r['lfg_id']} step={r['step']} '{r['boss']}')"
        if r["kind"] not in STAND_KINDS or r["entry"].strip() == PATH_ANCHOR_ENTRY:
            errors.append(f"{loc}: stand= is for boss, required, optional (not path anchors), event and heroic_only rows, "
                          f"this row is '{r['kind']}' with entry '{r['entry']}'")
            continue
        if len(tokens) > 1:
            errors.append(f"{loc}: stand= appears {len(tokens)} times, a row has one spot")
            continue
        m = STAND_FULL.fullmatch(tokens[0])
        if not m:
            errors.append(f"{loc}: stand={tokens[0]!r} is not three numbers as <x>/<y>/<z>")
            continue
        sx, sy, sz = (float(g) for g in m.groups())
        if any(abs(v) > WORLD_LIMIT_YD for v in (sx, sy, sz)):
            errors.append(f"{loc}: stand={tokens[0]} is outside the world (more than {WORLD_LIMIT_YD:.0f} yd from the origin)")
            continue
        x, y, z = (parse_coord(r[k])[0] for k in "xyz")
        if not all(math.isfinite(v) for v in (x, y, z)):
            continue  # reported by the coordinate check
        if not r["entry"].strip() or r["entry"].strip() == "0" or (x == 0.0 and y == 0.0 and z == 0.0):
            errors.append(f"{loc}: stand= needs the row's own position to be checked against, this row has none")
            continue
        dist = math.hypot(sx - x, sy - y)
        if dist > STAND_MAX_FROM_ROW_YD:
            errors.append(f"{loc}: stand={tokens[0]} is {dist:.0f} yd from the row's position, more than any pull "
                          f"reaches ({STAND_MAX_FROM_ROW_YD:.0f} yd)")
        elif abs(sz - z) > STAND_MAX_FLOOR_DIFF_YD:
            errors.append(f"{loc}: stand={tokens[0]} is {abs(sz - z):.1f} yd above or below the row's position, "
                          f"another floor (limit {STAND_MAX_FLOOR_DIFF_YD:.0f} yd)")
        elif dist > STAND_WARN_FROM_ROW_YD:
            warnings.append(f"{loc}: stand={tokens[0]} is {dist:.0f} yd from the row's position, beyond the default "
                            f"PullRange ({STAND_WARN_FROM_ROW_YD:.0f} yd)")
    return errors, warnings


# A path anchor row's `drop=<x>/<y>/<z>` note token names the landing of an authored jump: the row's own position is the
# take-off (DungeonLeadKernel::ParseDropNote, CheckDropPlacement).
DROP_TOKEN = re.compile(r"(?<![A-Za-z0-9_])drop=([^\s;,)]*)")
DROP_MIN_FALL_YD = 100.0
DROP_MAX_HORIZONTAL_YD = 30.0
PATH_ANCHOR_ENTRY = "1"


def check_drop_landings(rows):
    """`drop=` is for path anchor rows (entry 1) with a position; it is three numbers, slash-separated, in the
    world, at least 100 yd below the row and not more than 30 yd from it sideways (a shorter fall is the staged
    drop's), and appears once. Returns (errors, warnings); there are no warnings."""
    errors = []
    for i, r in enumerate(rows, start=2):
        tokens = DROP_TOKEN.findall(r.get("note") or "")
        if not tokens:
            continue
        loc = f"line {i} (lfg_id={r['lfg_id']} step={r['step']} '{r['boss']}')"
        if r["entry"].strip() != PATH_ANCHOR_ENTRY:
            errors.append(f"{loc}: drop= is for path anchor rows (entry 1), this row has entry '{r['entry']}'")
            continue
        if len(tokens) > 1:
            errors.append(f"{loc}: drop= appears {len(tokens)} times, a row has one landing")
            continue
        m = STAND_FULL.fullmatch(tokens[0])
        if not m:
            errors.append(f"{loc}: drop={tokens[0]!r} is not three numbers as <x>/<y>/<z>")
            continue
        lx, ly, lz = (float(g) for g in m.groups())
        if any(abs(v) > WORLD_LIMIT_YD for v in (lx, ly, lz)):
            errors.append(f"{loc}: drop={tokens[0]} is outside the world (more than {WORLD_LIMIT_YD:.0f} yd from the origin)")
            continue
        x, y, z = (parse_coord(r[k])[0] for k in "xyz")
        if not all(math.isfinite(v) for v in (x, y, z)) or (x == 0.0 and y == 0.0 and z == 0.0):
            errors.append(f"{loc}: drop= needs the row's own position (the take-off), this row has none")
            continue
        if z - lz < DROP_MIN_FALL_YD:
            errors.append(f"{loc}: drop={tokens[0]} is {z - lz:.1f} yd below the take-off, a jump step falls at least "
                          f"{DROP_MIN_FALL_YD:.0f} yd (a shorter fall is the staged drop's)")
        elif math.hypot(lx - x, ly - y) > DROP_MAX_HORIZONTAL_YD:
            errors.append(f"{loc}: drop={tokens[0]} is {math.hypot(lx - x, ly - y):.0f} yd from the take-off sideways, "
                          f"more than {DROP_MAX_HORIZONTAL_YD:.0f} yd")
    return errors, []


# A row's `first=<entry>[/<entry>...]` note token names creatures the party kills before the row's own unit
# (DungeonLeadKernel::ParseFirstNote).
FIRST_KINDS = {"boss", "required", "event"}
FIRST_TOKEN = re.compile(r"(?<![A-Za-z0-9_])first=([^\s;,)]*)")
FIRST_FULL = re.compile(r"[0-9]{1,10}(?:/[0-9]{1,10})*")
FIRST_MAX_ENTRIES = 8  # kFirstMaxEntries


def check_first_entries(rows):
    """`first=` is for boss, required and event rows; it is one to eight creature entries (positive numbers
    below 2^32), separated by slashes, listed once, and appears once in the note. Returns (errors,
    warnings); there are no warnings."""
    errors = []
    for i, r in enumerate(rows, start=2):
        tokens = FIRST_TOKEN.findall(r.get("note") or "")
        if not tokens:
            continue
        loc = f"line {i} (lfg_id={r['lfg_id']} step={r['step']} '{r['boss']}')"
        if r["kind"] not in FIRST_KINDS:
            errors.append(f"{loc}: first= is for boss, required and event rows, this row is '{r['kind']}'")
            continue
        if len(tokens) > 1:
            errors.append(f"{loc}: first= appears {len(tokens)} times, a row has one list")
            continue
        if not FIRST_FULL.fullmatch(tokens[0]):
            errors.append(f"{loc}: first={tokens[0]!r} is not creature entries separated by slashes")
            continue
        entries = [int(e) for e in tokens[0].split("/")]
        if any(e == 0 or e > 0xFFFFFFFF for e in entries):
            errors.append(f"{loc}: first={tokens[0]} has an entry that is not a creature entry (1 to 4294967295)")
        elif len(entries) > FIRST_MAX_ENTRIES:
            errors.append(f"{loc}: first= names {len(entries)} entries, at most {FIRST_MAX_ENTRIES}")
        elif len(set(entries)) != len(entries):
            errors.append(f"{loc}: first={tokens[0]} names an entry twice")
    return errors, []


# A row's `team=alliance` / `team=horde` note token says its unit exists for that faction's party only
# (DungeonLeadKernel::ParseTeamNote): the other faction's party passes the row at once.
TEAM_TOKEN = re.compile(r"(?<![A-Za-z0-9_])team=([^\s;,)]*)")
TEAM_VALUES = {"alliance", "horde"}


def check_team_rows(rows):
    """`team=` is for rows with a creature or object entry (a path anchor, entry 1, has no unit to be for one faction),
    takes `alliance` or `horde`, and appears once in the note. Returns the errors."""
    errors = []
    for i, r in enumerate(rows, start=2):
        tokens = TEAM_TOKEN.findall(r.get("note") or "")
        if not tokens:
            continue
        loc = f"line {i} (lfg_id={r['lfg_id']} step={r['step']} '{r['boss']}')"
        entry = r["entry"].strip()
        if not entry or entry in ("0", "1"):
            errors.append(f"{loc}: team= is for rows with a unit or object of their own, this row has entry {entry or '-'!r}")
        elif len(tokens) > 1:
            errors.append(f"{loc}: team= appears {len(tokens)} times, a row is for one faction")
        elif tokens[0] not in TEAM_VALUES:
            errors.append(f"{loc}: team={tokens[0]!r} is not 'alliance' or 'horde'")
    return errors


# A row's `fight=spot` note token keeps the tank and the melee damage dealers at the row's stand spot
# (DungeonLeadKernel::ParseFightNote).
FIGHT_TOKEN = re.compile(r"(?<![A-Za-z0-9_])fight=([^\s;,)]*)")


def check_fight_rows(rows):
    """`fight=` goes with a `stand=` token, takes the value `spot` and appears once in the note. Returns the errors."""
    errors = []
    for i, r in enumerate(rows, start=2):
        note = r.get("note") or ""
        tokens = FIGHT_TOKEN.findall(note)
        if not tokens:
            continue
        loc = f"line {i} (lfg_id={r['lfg_id']} step={r['step']} '{r['boss']}')"
        if len(tokens) > 1:
            errors.append(f"{loc}: fight= appears {len(tokens)} times")
        elif tokens[0] != "spot":
            errors.append(f"{loc}: fight={tokens[0]!r} is not 'spot'")
        elif not STAND_TOKEN.search(note):
            errors.append(f"{loc}: fight=spot needs a stand= spot on the same row")
    return errors


def load_boss_encounters(data_dir=DATA):
    """(map, difficulty, credit entry) -> bit, from data/boss_encounters.tsv (tools/gen_boss_encounters.py):
    the instance's kill-credit encounters of the route maps, as the worldserver resolves them at route
    load. Empty when the file is absent."""
    path = data_dir / "boss_encounters.tsv"
    out = {}
    if not path.exists():
        return out
    with open(path) as f:
        lines = [l for l in f.read().splitlines() if l and not l.startswith("#")]
    for line in lines[1:]:  # the first line is the column header
        p = line.split("\t")
        if len(p) >= 4:
            out[(int(p[0]), int(p[1]), int(p[3]))] = int(p[2])
    return out


def check_boss_encounters(rows, data_dir=DATA):
    """A boss row's instance encounter (DungeonLeadKernel::ParseEncounterNote and
    EncounterCreditEntry): derived from the row's own entry, or named by `encounter=<credit entry>`
    in the note. `encounter=-` is documentation for this check - a switch-off note for a boss that has
    no encounter row anyway, so it is not reported. Returns (errors, warnings): a malformed token,
    a token on a row that is not a boss row, or a named credit entry that no encounter has, are errors;
    a boss row whose map is listed in boss_encounters.tsv and that resolves to no encounter and does not
    say `encounter=-` is a warning (the runtime then has no instance state for it and works as before)."""
    known = load_boss_encounters(data_dir)
    maps = {m for m, _, _ in known}
    errors, warnings = [], []
    for i, r in enumerate(rows, start=2):
        loc = f"line {i} (lfg_id={r['lfg_id']} step={r['step']} '{r['boss']}')"
        tokens = re.findall(r"encounter=([^\s;,)]*)", r.get("note") or "")
        if tokens and r["kind"] != "boss":
            errors.append(f"{loc}: encounter= is for boss rows, this row is '{r['kind']}'")
            continue
        for t in tokens:
            if t != "-" and not (re.fullmatch(r"[0-9]+", t) and int(t) > 0):
                errors.append(f"{loc}: encounter={t!r} is neither a creature entry nor '-'")
        if r["kind"] != "boss" or int(r["map"]) not in maps:
            continue
        if tokens and tokens[0] == "-":
            continue
        entry = int(r["entry"]) if re.fullmatch(r"[0-9]+", r["entry"].strip()) else 0
        named = bool(tokens) and re.fullmatch(r"[0-9]+", tokens[0]) is not None
        credit = int(tokens[0]) if named else entry
        if (int(r["map"]), int(r["difficulty"]), credit) in known:
            continue
        message = (f"{loc}: no instance encounter has creature {credit} as its kill credit on map {r['map']} - "
                   f"name the credit creature with encounter=<entry>, or write encounter=- if the instance has "
                   f"no state for this boss")
        (errors if named else warnings).append(message)
    return errors, warnings


PATH_ANCHOR_ENTRY = "1"


def route_scopes(rows):
    """Same rule as DungeonRouteScope in DungeonRouteTypes.h: per lfg_id "full",
    "partial_model" (some skip / event / unknown-kind / unpositioned heroic_only row) or
    "no_mandatory", with the unmodeled rows by name."""
    by = {}
    for r in rows:
        by.setdefault(r["lfg_id"], []).append(r)
    out = {}
    for lfg_id, rs in by.items():
        has_pos = lambda r: bool(r["entry"]) and r["entry"] != "0" and any(r[k] not in ("", "0", "0.0") for k in "xyz")
        mandatory = any(r["kind"] in MANDATORY_KINDS and r["entry"] != PATH_ANCHOR_ENTRY for r in rs)
        unmodeled = [r["boss"] for r in rs
                     if r["kind"] in ("skip", "event") or r["kind"] not in VALID_KINDS
                     or (r["kind"] == "heroic_only" and not has_pos(r))]
        scope = "no_mandatory" if not mandatory else "partial_model" if unmodeled else "full"
        out[lfg_id] = (rs[0].get("lfg_name", ""), scope, unmodeled)
    return out


def main():
    rows, errors, warnings, steps_by_lfg, _lfg = validate()

    print(f"rows: {len(rows)}  lfg entries: {len(steps_by_lfg)}")
    print(f"ERRORS: {len(errors)}")
    for e in errors:
        print(f"  ERROR: {e}")
    print(f"WARNINGS: {len(warnings)}")
    for w in warnings:
        print(f"  WARN: {w}")
    scopes = route_scopes(rows)
    counts = {k: sum(1 for v in scopes.values() if v[1] == k) for k in ("full", "partial_model", "no_mandatory")}
    print(f"ROUTE SCOPE: {counts['full']} full, {counts['partial_model']} partial_model, "
          f"{counts['no_mandatory']} no_mandatory")
    if "--scope" in sys.argv:
        for lfg_id, (name, scope, unmodeled) in sorted(scopes.items(), key=lambda kv: int(kv[0])):
            if scope != "full":
                print(f"  {scope}: lfg_id {lfg_id} ({name}): {', '.join(unmodeled) or '-'}")

    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
