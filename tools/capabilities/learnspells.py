"""The spells a server module that teaches a class its spells on level-up gives a character (LearnSpellsOnLevelUp: on
every level a character gains it learns each spell of its class's spell family whose base level is that level), as that
module's source says. A pool bot goes through that hook when the factory raises its level (Randomize gives it the
level), so what it has depends on the level it was raised from: the spells are `pool_any`, never `pool`.

The rules of the module, read from its source here:
  - a spell is a candidate when it is of the class's spell family, does not use focus (hunter pets), is not on the
    module's ignore list, is not disabled for players, and has a skill line ability with no race and acquire method 0
  - it is learned at its base level, when the previous rank of its chain is known; a spell a talent gives is learned
    only when it is a higher rank and the previous rank is known (so the first rank of a talent is never given)
  - a short list of spells is added at fixed levels per family
"""
import re

FAMILY_NAME = {1: "WARRIOR", 2: "PALADIN", 3: "HUNTER", 4: "ROGUE", 5: "PRIEST", 6: "DEATHKNIGHT", 7: "SHAMAN", 8: "MAGE",
               9: "WARLOCK", 11: "DRUID"}
FAMILY_ID = {"MAGE": 3, "WARRIOR": 4, "WARLOCK": 5, "PRIEST": 6, "DRUID": 7, "ROGUE": 8, "HUNTER": 9, "PALADIN": 10,
             "SHAMAN": 11, "DEATHKNIGHT": 15}
POWER_FOCUS = 2


def parse_source(text):
    """(ignored spell ids, {level: {family name: [spell ids]}}) from the module's source."""
    no_comments = re.sub(r"//[^\n]*", "", text)
    m = re.search(r"m_ignoreSpells\s*=\s*\{(.*?)\};", no_comments, re.S)
    ignored = {int(x) for x in re.findall(r"\d+", m.group(1))} if m else set()
    added = {}
    m = re.search(r"m_additionalSpells\s*=\s*\{(.*?)\n    \};", no_comments, re.S)
    if m:
        body = m.group(1)
        level = None
        family = None
        for tok in re.finditer(r"\{\s*(\d+)\s*,\s*\n|SPELLFAMILY_(\w+)|AddSpell\{\s*(\d+)(?:\s*,[^}]*)?\}", body):
            if tok.group(1):
                level = int(tok.group(1))
            elif tok.group(2):
                family = tok.group(2)
            elif tok.group(3) and level is not None and family:
                added.setdefault(level, {}).setdefault(family, []).append(int(tok.group(3)))
    return ignored, added


class LearnSpells:
    def __init__(self, text, sdb, skills, chains, talents, disabled):
        self.ignored, self.added = parse_source(text)
        self.prev = chains[2]
        self.talent_spells = {r for t in talents.by_id.values() for r in t.ranks if r}
        plain = skills.plain_spells
        self.candidates = {cls: [] for cls in FAMILY_NAME}
        by_family = {FAMILY_ID[n]: cls for cls, n in FAMILY_NAME.items()}
        for rec in sdb.spell.records():
            fam = rec[sdb_family()]
            cls = by_family.get(fam)
            if cls is None:
                continue
            spell = rec[0]
            if spell in self.ignored or spell in disabled or spell not in plain:
                continue
            f = sdb.get(spell)
            if f["power"] == POWER_FOCUS or f["base_level"] < 1:
                continue
            self.candidates[cls].append((f["base_level"], spell))
        for lst in self.candidates.values():
            lst.sort()

    def learned(self, cls, level, known):
        """{spell: "learn_spells"} a class's character of `level` can have learned on the way up, given what else it can
        have (`known`: the previous rank of a spell may come from anywhere)."""
        got = set()
        for base, spell in self.candidates[cls]:
            if base > level:
                break
            prev = self.prev.get(spell)
            if prev and prev not in got and prev not in known:
                continue
            if spell in self.talent_spells and not prev:
                continue
            got.add(spell)
        for lv, fams in self.added.items():
            if lv <= level:
                got.update(fams.get(FAMILY_NAME[cls], ()))
        return got


def sdb_family():
    from .spelldb import F_FAMILY
    return F_FAMILY
