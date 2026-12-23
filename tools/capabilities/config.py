"""The two inputs that decide what a test pool bot gets, read as text: the playerbots configuration (premade talent
specs, the odds of each, the special spells) and the source of the bot factory (the spells it hands out by level, the
skills it sets). Nothing here knows a spell: it returns ids and links as the files state them."""
import re
from collections import defaultdict

MAX_LEVEL = 80
MAX_SPECNO = 20
PREFIXES = ("Playerbots.", "AiPlayerbot.")


def read_conf(path):
    """key -> value of the active (not commented) lines of a configuration file; the prefix is dropped."""
    out = {}
    with open(path, encoding="utf-8", errors="replace") as f:
        lines = f.read().splitlines()
    for line in lines:
        line = line.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        key, value = line.split("=", 1)
        key, value = key.strip(), value.strip()
        if value.startswith('"') and value.endswith('"'):
            value = value[1:-1]
        for p in PREFIXES:
            if key.startswith(p):
                key = key[len(p):]
                break
        out[key] = value
    return out


class PoolConfig:
    """The talent specs of the bot factory for each class (index -> name and link per level) and the odds of each."""

    def __init__(self, conf):
        self.conf = conf
        self.names = defaultdict(dict)      # class -> index -> name
        self.links = defaultdict(lambda: defaultdict(dict))  # class -> index -> level -> link
        self.prob = defaultdict(dict)       # class -> slot -> odds
        self.index_of_slot = defaultdict(dict)
        for key, value in conf.items():
            m = re.fullmatch(r"PremadeSpecName\.(\d+)\.(\d+)", key)
            if m:
                self.names[int(m.group(1))][int(m.group(2))] = value
            m = re.fullmatch(r"PremadeSpecLink\.(\d+)\.(\d+)\.(\d+)", key)
            if m:
                self.links[int(m.group(1))][int(m.group(2))][int(m.group(3))] = value
            m = re.fullmatch(r"RandomClassSpecProb\.(\d+)\.(\d+)", key)
            if m:
                self.prob[int(m.group(1))][int(m.group(2))] = int(value)
            m = re.fullmatch(r"RandomClassSpecIndex\.(\d+)\.(\d+)", key)
            if m:
                self.index_of_slot[int(m.group(1))][int(m.group(2))] = int(value)
        self.limit_expansion = conf.get("LimitTalentsExpansion", "0") not in ("0", "false")
        self.pre_quests = conf.get("PreQuests", "0") not in ("0", "false")
        self.special_spells = [int(x) for x in re.findall(r"\d+", conf.get("RandomBotSpellIds", "54197"))]

    def slot_odds(self, class_id, slot):
        """The odds of a slot as the factory reads them: the configured value, else 33, 33, 34 and 0 for the others."""
        if slot in self.prob[class_id]:
            return self.prob[class_id][slot]
        return 33 if slot <= 1 else 34 if slot == 2 else 0

    def spec_of_slot(self, class_id, slot):
        return self.index_of_slot[class_id].get(slot, slot)

    def pool_indexes(self, class_id):
        """The premade spec indexes a pool bot of the class can have: those the random choice can give, and the three
        first ones of the class (a validation party's seat names one of them)."""
        out = set()
        for slot in range(MAX_SPECNO):
            if self.slot_odds(class_id, slot) > 0:
                out.add(self.spec_of_slot(class_id, slot))
        out |= {i for i in (0, 1, 2) if i in self.links[class_id]}
        return sorted(i for i in out if self.links[class_id].get(i))

    def link_for(self, class_id, index, level):
        """The link the factory uses for a bot of `level`: it starts at the level and goes down to the nearest link, and
        when there is none below it takes the lowest above (the loops of InitTalentsByTemplate); the links above that are
        applied after it while points are left. Returned as [(level, link)] in the order they are tried."""
        by_level = self.links[class_id][index]
        start = level
        while 1 < start < MAX_LEVEL and not by_level.get(start):
            start -= 1
        return [(lv, by_level[lv]) for lv in range(start, MAX_LEVEL + 1) if by_level.get(lv)]


CLASS_CASE = re.compile(r"case\s+CLASS_([A-Z_]+)\s*:")
LEARN = re.compile(r"learnSpell\(\s*(\d+)")
LEVEL_IF = re.compile(r"if\s*\(\s*level\s*>=\s*(\d+)\s*\)")
CLASS_IDS = {"WARRIOR": 1, "PALADIN": 2, "HUNTER": 3, "ROGUE": 4, "PRIEST": 5, "DEATH_KNIGHT": 6, "SHAMAN": 7, "MAGE": 8,
             "WARLOCK": 9, "DRUID": 11}


def factory_class_spells(source_text):
    """The spells PlayerbotFactory::InitClassSpells teaches: {class id: [(min level, spell id)]}. Read from the function's
    own text: `case CLASS_X:` opens a class, `if (level >= N)` sets the level of the statement or the block that follows."""
    start = source_text.index("void PlayerbotFactory::InitClassSpells()")
    end = source_text.index("\n}\n", start)
    out = defaultdict(list)
    cls = None
    level = 0                 # level of the open block (0 = none)
    block_depth = None        # brace depth at which that block ends
    depth = 0
    pending = None            # level of an `if` that has no brace yet: it covers the next block or statement
    for raw in source_text[start:end].splitlines():
        line = raw.split("//")[0]
        m = CLASS_CASE.search(line)
        if m:
            cls = CLASS_IDS.get(m.group(1))
            level, block_depth, pending = 0, None, None
            continue
        m = LEVEL_IF.search(line)
        if m:
            pending = int(m.group(1))
            line = line[m.end():]
        for sid in LEARN.findall(line):
            if cls:
                out[cls].append((pending if pending is not None else level, int(sid)))
        opens, closes = line.count("{"), line.count("}")
        if pending is not None and opens:
            level, block_depth, pending = pending, depth + 1, None
        elif pending is not None and LEARN.search(line):
            pending = None
        depth += opens - closes
        if block_depth is not None and depth < block_depth:
            level, block_depth = 0, None
    return dict(out)


SKILL_NAMES = {"SKILL_BOWS": "Bows", "SKILL_GUNS": "Guns", "SKILL_CROSSBOWS": "Crossbows", "SKILL_THROWN": "Thrown",
               "SKILL_WANDS": "Wands", "SKILL_DUAL_WIELD": "Dual Wield"}


def factory_class_skills(source_text):
    """The skills PlayerbotFactory::InitSkills sets per class: {class id: [SKILL_ name]}."""
    start = source_text.index("void PlayerbotFactory::InitSkills()")
    end = source_text.index("\n}\n", start)
    out = defaultdict(list)
    cls = None
    for raw in source_text[start:end].splitlines():
        line = raw.split("//")[0]
        m = CLASS_CASE.search(line)
        if m:
            cls = CLASS_IDS.get(m.group(1))
            continue
        for name in re.findall(r"(?:SetRandomSkill|SetSkill)\(\s*(SKILL_[A-Z0-9_]+)", line):
            if cls:
                out[cls].append(name)
    return dict(out)
