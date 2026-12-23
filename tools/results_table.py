#!/usr/bin/env python3
"""Refresh the results table in README.md and docs/dungeons.md from campaign summaries.

  python3 -m tools.run_replay.cli summary validation_runs/campaigns/<id> -d sum/
  python3 tools/results_table.py sum/summary.json [more summary.json ...]
  python3 tools/results_table.py sum/summary.json --check

One row per dungeon, over the runs of all given summaries (a run listed twice counts once):
runs started, runs that reached the route end with every boss and required objective done (full
route), their share of the started runs, the median duration, wipes and deaths per run, and the share
of marked crowd control targets that were crowd controlled. A run whose result is unknown counts as
started and not full; minutes, wipes and deaths are over the runs with a known result. A run whose
result is excluded (the server ended it, e.g. the daily reset of the instance) is left out of every
figure, the started count included; the text says how many. The text
states the AzerothCore and mod-playerbots revisions, the module version, the party and how many
parties ran at the same time, as the summaries record them. Summaries of different revisions,
module builds, module versions or parties are refused: one table says one thing.

The text between the markers `<!-- results:begin -->` and `<!-- results:end -->` of each target file
is replaced; everything else in the file is kept. --check changes nothing and exits 1 when a target
is not up to date. Targets default to README.md and docs/dungeons.md of this repository.
"""
import argparse
import json
import statistics
import sys
import textwrap
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_TARGETS = ("README.md", "docs/dungeons.md")

BEGIN = "<!-- results:begin -->"
END = "<!-- results:end -->"
SUMMARY_VERSION = 1
WIDTH = 100
SHA_WIDTH = 9
KNOWN_RESULTS = ("FULL_ROUTE", "PARTIAL", "FAILED")  # any other result counts as unknown, but EXCLUDED
EXCLUDED_RESULT = "EXCLUDED"  # ended by the server: not a run of the party, left out of every figure

# The party of a validation campaign, as the campaign names it (DungeonValidationCampaign.cpp).
PROFILES = {
    "bot5-wtank-phealer-wmr-dps-lfg-target-level":
        "five bots of one faction (warrior tank, priest healer, and a warrior, a mage and a rogue "
        "for damage) at the level of the dungeon finder entry of the dungeon",
    "bot5-party-set-lfg-target-level":
        "five bots of one faction at the level of the dungeon finder entry of the dungeon, from a set of "
        "parties that take turns over the runs of a dungeon",
}

# The parties of the party set (DungeonValidationCampaign.cpp); the text names those that ran.
PARTY_SET_PROFILE = "bot5-party-set-lfg-target-level"
PARTY_SET = {
    "P1": "warrior and priest with warrior, mage and rogue",
    "P2": "paladin and shaman with hunter, warlock and warrior",
    "P3": "druid and paladin with druid, rogue and priest",
    "P4": "warrior and druid with paladin, shaman and warrior",
    "P5": "death knight and shaman with hunter, mage and death knight",
}

HEADER = ("| Dungeon | Runs started | Full route | Full / started | Minutes (median) | Wipes / run "
          "| Deaths / run | Crowd control landed |")
SEPARATOR = "|---|---|---|---|---|---|---|---|"


class ResultsError(Exception):
    pass


# -- reading -------------------------------------------------------------------------------------

def load_summary(path):
    try:
        with open(path, encoding="utf-8") as f:
            s = json.load(f)
    except (OSError, ValueError) as e:
        raise ResultsError(f"{path}: cannot read: {e}")
    if not isinstance(s, dict) or s.get("summary_version") != SUMMARY_VERSION:
        raise ResultsError(f"{path}: not a summary.json of version {SUMMARY_VERSION} "
                           f"(python3 -m tools.run_replay.cli summary ...)")
    if not isinstance(s.get("runs"), list) or not isinstance(s.get("campaigns"), list):
        raise ResultsError(f"{path}: no runs or campaigns in it")
    for c in s["campaigns"]:
        if not isinstance(c, dict):
            raise ResultsError(f"{path}: a campaign record is not an object")
        if c.get("parallelism") is not None and not _is_int(c["parallelism"]):
            raise ResultsError(f"{path}: parallelism {c['parallelism']!r} is not a whole number")
    for i, r in enumerate(s["runs"]):
        _check_run(path, i, r)
    return s


def _is_int(v):
    return isinstance(v, int) and not isinstance(v, bool)


def _is_num(v):
    return isinstance(v, (int, float)) and not isinstance(v, bool)


def _check_run(path, i, r):
    """A run row must carry what the figures need; a malformed one is an error, never a crash."""
    def bad(why):
        raise ResultsError(f"{path}: run {i + 1}: {why}")

    if not isinstance(r, dict):
        bad("not an object")
    if r.get("run_id") in (None, ""):
        bad("no run_id")
    if not isinstance(r.get("result"), str):
        bad("no result")
    if r["result"] in KNOWN_RESULTS:
        for key in ("duration_ms", "wipes", "deaths"):
            if not _is_num(r.get(key)):
                bad(f"{key} missing or not a number in a run with result {r['result']}")
        cc = r.get("cc")
        if cc is not None and not (isinstance(cc, dict) and _is_num(cc.get("landed")) and _is_num(cc.get("moons"))):
            bad("cc without numeric landed and moons")


def collect(summaries):
    """(rows, campaigns): the distinct runs of all summaries, and their campaigns."""
    rows, campaigns, seen = [], [], set()
    for s in summaries:
        campaigns += s["campaigns"]
        for r in s["runs"]:
            if r["run_id"] not in seen:
                seen.add(r["run_id"])
                rows.append(r)
    if not rows:
        raise ResultsError("no runs in the summaries")
    return rows, campaigns


def _one(what, values):
    """The single value of a set of recorded ones; unknown (None) is left out, differing ones refused."""
    distinct = sorted({str(v) for v in values if v})
    if len(distinct) > 1:
        raise ResultsError(f"the summaries differ in {what} ({', '.join(distinct)}); "
                           f"a table is made from one revision, one version and one party")
    return distinct[0] if distinct else None


def _sha(v):
    return v[:SHA_WIDTH] if v else None


def describe(rows, campaigns):
    """The facts the text states, from the run context and the campaign records."""
    contexts = [r.get("context") or {} for r in rows]
    complete = [c for c in contexts if not c.get("incomplete")]
    parallel = sorted({c["parallelism"] for c in campaigns if c.get("parallelism")})
    _one("the module build", [r.get("module_sha") or c.get("module_sha") for r, c in zip(rows, contexts)])
    return {
        "core": _sha(_one("the AzerothCore revision", [c.get("core_sha") for c in complete])),
        "playerbots": _sha(_one("the mod-playerbots revision", [c.get("playerbots_sha") for c in complete])),
        "module": _one("the module version", [c.get("module_version") for c in campaigns]),
        "profile": _one("the party", [r.get("profile") for r in rows]
                        + [c.get("validation_profile") for c in campaigns]),
        "parallel": parallel,
        "parties": sorted({r["party"] for r in rows if r.get("party")}),
    }


# -- aggregation ---------------------------------------------------------------------------------

def per_dungeon(rows):
    """One figures dict per dungeon (LFG id and name together, as the run replay summary groups them),
    ordered by name. Two LFG ids of one name are told apart in the name."""
    groups = {}
    for r in rows:
        if r["result"] != EXCLUDED_RESULT:
            groups.setdefault((r.get("lfg_id") or 0, r.get("dungeon") or "?"), []).append(r)
    names = [name for _, name in groups]
    out = []
    for (lfg, name) in sorted(groups, key=lambda k: (k[1].lower(), k[0])):
        rs = groups[(lfg, name)]
        known = [r for r in rs if r["result"] in KNOWN_RESULTS]
        full = [r for r in known if r["result"] == "FULL_ROUTE"]
        cc = [r["cc"] for r in known if r.get("cc")]
        moons = sum(c["moons"] for c in cc)
        out.append({
            "dungeon": f"{name} (LFG {lfg})" if names.count(name) > 1 else name,
            "started": len(rs),
            "full": len(full),
            "minutes": statistics.median(r["duration_ms"] for r in known) / 60000 if known else None,
            "wipes": sum(r["wipes"] for r in known) / len(known) if known else None,
            "deaths": sum(r["deaths"] for r in known) / len(known) if known else None,
            "cc": sum(c["landed"] for c in cc) / moons if moons else None,
        })
    return out


# -- text ----------------------------------------------------------------------------------------

def _num(v, fmt):
    return "-" if v is None else format(v, fmt)


def table(figures):
    lines = [HEADER, SEPARATOR]
    for f in figures:
        lines.append(f"| {f['dungeon']} | {f['started']} | {f['full']} | {f['full'] / f['started']:.0%} "
                     f"| {_num(f['minutes'], '.1f')} | {_num(f['wipes'], '.2f')} | {_num(f['deaths'], '.2f')} "
                     f"| {_num(f['cc'], '.0%')} |")
    return lines


def _revision(label, sha):
    return f"{label} `{sha}`" if sha else f"{label} (revision not recorded)"


def render(summaries):
    """The generated region, markers included, ending in a newline."""
    rows, campaigns = collect(summaries)
    facts = describe(rows, campaigns)
    party = PROFILES.get(facts["profile"]) or (f"the party `{facts['profile']}`" if facts["profile"]
                                               else "a party that the summaries do not name")
    if facts["profile"] == PARTY_SET_PROFILE and facts["parties"]:
        named = [f"{p} {PARTY_SET[p]}" if p in PARTY_SET else p for p in facts["parties"]]
        party += f" ({'; '.join(named)})"
    if not facts["parallel"]:
        parallel = "How many parties ran at the same time is not recorded."
    elif len(facts["parallel"]) == 1:
        parallel = f"Up to {facts['parallel'][0]} parties ran at the same time."
    else:
        parallel = f"Between {facts['parallel'][0]} and {facts['parallel'][-1]} parties ran at the same time."
    module = f"Dungeon Lead {facts['module']}" if facts["module"] else "Dungeon Lead (version not recorded)"
    intro = (f"Bot-only test parties: {party}. Recorded on {_revision('AzerothCore', facts['core'])}, "
             f"{_revision('mod-playerbots', facts['playerbots'])} and {module}. {parallel}")
    excluded = sum(1 for r in rows if r["result"] == EXCLUDED_RESULT)
    legend = ("Runs started counts every run, also one whose result is unknown. Full route: the party "
              "reached the end of the route with every boss and required step done (for a dungeon whose "
              "route leaves out parts, only the modeled route). Minutes, wipes and deaths are over the "
              "runs with a known result. Crowd control landed: the share of the targets marked for "
              "crowd control that were crowd controlled.")
    if excluded:
        legend += (f" {excluded} run{' was' if excluded == 1 else 's were'} ended by the server (the daily reset "
                   f"of the instance) and {'is' if excluded == 1 else 'are'} left out of the table.")
    lines = [
        BEGIN,
        "<!-- Generated by tools/results_table.py from campaign summaries; do not edit by hand. -->",
        "",
        textwrap.fill(intro, WIDTH, break_on_hyphens=False),
        "",
        *table(per_dungeon(rows)),
        "",
        textwrap.fill(legend, WIDTH, break_on_hyphens=False),
        END,
    ]
    return "\n".join(lines) + "\n"


# -- files ---------------------------------------------------------------------------------------

def replace_region(text, region, name):
    """`text` with the region between its markers replaced; ResultsError when the markers are not
    there exactly once, in order."""
    if text.count(BEGIN) != 1 or text.count(END) != 1:
        raise ResultsError(f"{name}: needs exactly one {BEGIN} and one {END}")
    start, stop = text.index(BEGIN), text.index(END)
    if stop < start:
        raise ResultsError(f"{name}: {END} comes before {BEGIN}")
    return text[:start] + region.rstrip("\n") + text[stop + len(END):]


def main(argv=None):
    ap = argparse.ArgumentParser(description="Refresh the results table in README.md and docs/dungeons.md.")
    ap.add_argument("summaries", nargs="+", help="summary.json files (python3 -m tools.run_replay.cli summary)")
    ap.add_argument("--check", action="store_true", help="change nothing; exit 1 when a target is out of date")
    ap.add_argument("--target", action="append", metavar="FILE",
                    help=f"file with the markers (repeatable; default {' and '.join(DEFAULT_TARGETS)})")
    a = ap.parse_args(argv)
    targets = [Path(t) for t in a.target] if a.target else [ROOT / t for t in DEFAULT_TARGETS]
    try:
        region = render([load_summary(p) for p in a.summaries])
        updates = []
        for path in targets:
            try:
                old = path.read_text(encoding="utf-8")
            except OSError as e:
                raise ResultsError(f"{path}: cannot read: {e}")
            new = replace_region(old, region, str(path))
            if new != old:
                updates.append((path, new))
        stale = [str(path) for path, _ in updates]
        if not a.check:
            for path, new in updates:  # nothing is written unless every target could be computed
                try:
                    path.write_text(new, encoding="utf-8")
                except OSError as e:
                    raise ResultsError(f"{path}: cannot write: {e}")
    except ResultsError as e:
        print(f"error: {e}", file=sys.stderr)
        return 2
    except (KeyError, TypeError, ValueError, AttributeError) as e:
        print(f"error: the summaries are not in the expected shape ({type(e).__name__}: {e})", file=sys.stderr)
        return 2
    if a.check:
        for p in stale:
            print(f"{p}: results table is out of date", file=sys.stderr)
        return 1 if stale else 0
    for p in stale:
        print(f"updated {p}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
