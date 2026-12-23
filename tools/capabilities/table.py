"""Reads data/capabilities.tsv and answers what a class, talent tree and level has (the same rules as
src/DungeonLead/DungeonCapability.h)."""
from collections import namedtuple
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_PATH = ROOT / "data" / "capabilities.tsv"

COLUMNS = ("class", "spec", "category", "subtype", "tag", "spell", "rank", "chain", "name", "player", "pool", "pool_any",
           "player_source", "pool_source", "needs")
Row = namedtuple("Row", ("cls",) + COLUMNS[1:])

SCOPES = ("player", "pool", "pool_any")


def parse_ranges(text):
    """'12-80,63-80' -> [(12, 80), (63, 80)]; '-' (never) -> []."""
    if text in ("", "-"):
        return []
    out = []
    for part in text.split(","):
        lo, _, hi = part.partition("-")
        out.append((int(lo), int(hi or lo)))
    return out


def in_ranges(ranges, level):
    return any(lo <= level <= hi for lo, hi in ranges)


def load(path=DEFAULT_PATH):
    rows = []
    with open(path, encoding="utf-8") as f:
        header = None
        for line in f:
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            fields = line.split("\t")
            if header is None:
                header = fields
                continue
            rows.append(Row(fields[0], fields[1], fields[2], fields[3], fields[4], int(fields[5]), int(fields[6]),
                            int(fields[7]), fields[8], fields[9], fields[10], fields[11], fields[12], fields[13],
                            fields[14]))
    return Table(rows)


class Table:
    def __init__(self, rows):
        self.rows = rows
        self._ranges = {}

    def _in(self, row, scope, level):
        key = (id(row), scope)
        if key not in self._ranges:
            self._ranges[key] = parse_ranges(getattr(row, scope))
        return in_ranges(self._ranges[key], level)

    def available(self, cls, tab, level, scope="pool", category=None, subtype=None, tag=None):
        """The rows of a class and talent tree (0-2) that are there at the level: scope `player` (a real player can have it),
        `pool` (every test pool bot of the tree has it) or `pool_any` (some have it)."""
        out = []
        for r in self.rows:
            if r.cls != cls:
                continue
            if r.spec not in ("*", str(tab)):
                continue
            if category and r.category != category:
                continue
            if subtype and r.subtype != subtype:
                continue
            if tag and r.tag != tag:
                continue
            if self._in(r, scope, level):
                out.append(r)
        return out

    def first_level(self, cls, tab, spell, scope="player"):
        """The lowest level at which the spell is there, None when never."""
        best = None
        for r in self.rows:
            if r.cls == cls and r.spell == spell and r.spec in ("*", str(tab)):
                for lo, _hi in parse_ranges(getattr(r, scope)):
                    best = lo if best is None else min(best, lo)
        return best
