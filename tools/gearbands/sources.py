"""Where an item can come from for a player: the quest rewards, the crafts and the loot of the world database, and the
facts of an item row. Every statement is a read-only SELECT through tools.threat.source.Runner.

A source is a tuple (kind, text, profession, class mask): kind `quest`, `craft` or `loot`; the text names where it
comes from (quest title, recipe and trade skill rank, creature and place with its drop chance); the profession a
crafted item needs ("" otherwise); the class mask of the classes the source is open to (0 = every class).
"""
import re
import struct
from collections import defaultdict

from tools.threat.dbc import Dbc, as_float, signed

ITEM_COLUMNS = ("entry,class,subclass,name,Quality,Flags,FlagsExtra,InventoryType,AllowableClass,AllowableRace,"
                "ItemLevel,RequiredLevel,RequiredSkill,RequiredSkillRank,requiredspell,requiredhonorrank,"
                "RequiredCityRank,RequiredReputationFaction,ScalingStatDistribution,RandomProperty,RandomSuffix,"
                "armor,delay,dmg_min1,dmg_max1,HolidayId,area,Map,"
                + ",".join(f"stat_type{i},stat_value{i}" for i in range(1, 11)) + ","
                + ",".join(f"spellid_{i},spelltrigger_{i}" for i in range(1, 6)))
ITEM_FIELDS = ITEM_COLUMNS.split(",")

FLAG_DEPRECATED = 0x10
FLAG_ACCOUNT_BOUND = 0x8000000
EXTRA_FACTION_ONLY = 0x3  # horde only, alliance only
BAD_NAME = re.compile(r"^\[|\[PH\]|\b(?:Test|TEST|OLD|Old)\b|^(?:Monster|NPC|zz|ZZ|Deprecated|DEPRECATED|DEBUG|QA)\b|\bUNUSED\b|"
                      r"\(old\)|Reward ", re.I)
ALL_RACES = 1791
PROFESSIONS = {164: "blacksmithing", 165: "leatherworking", 197: "tailoring", 202: "engineering"}
SPELL_EFFECT_CREATE_ITEM, SPELL_EFFECT_CREATE_ITEM_2, SPELL_EFFECT_APPLY_AURA = 24, 157, 6
F_EFFECT, F_DIE_SIDES, F_BASE_POINTS, F_AURA, F_ITEM_TYPE, F_MISC, F_NAME = 71, 74, 80, 95, 107, 110, 136
SIDE_ALLIANCE, SIDE_HORDE = 2, 4  # FactionTemplate group bits
QUEST_SORT_CLASS = {-61: 9, -81: 1, -82: 7, -141: 2, -161: 8, -162: 4, -261: 3, -262: 5, -263: 11, -372: 6}
# quest sorts of seasons and professions, and the class sorts above are read from the quest's own class mask first
QUEST_SORT_SKIP = {-1, -22, -24, -25, -41, -101, -121, -181, -182, -201, -241, -264, -284, -304, -324, -344, -364,
                   -365, -366, -367, -368, -369, -370, -371, -373, -374, -375, -376}
QUEST_FLAG_DAILY, QUEST_FLAG_WEEKLY = 0x1000, 0x8000
QUEST_SPECIAL_REPEATABLE, QUEST_SPECIAL_MONTHLY = 0x1, 0x10
# the dungeon maps of the finder: the level a party can enter at, lfg_dungeons.tsv


def max_skill(level):
    """The trade skill rank a character of the level can plausibly have: the rank the trainers allow at the level, and
    ten ranks a level at most."""
    cap = 75 if level < 10 else 150 if level < 20 else 225 if level < 35 else 300
    return min(cap, 10 * level)


def int0(v):
    return int(v) if v not in (None, "") else 0


def float0(v):
    return float(v) if v not in (None, "") else 0.0


def parse_item(row, spell_bonus):
    """An item dict from a row of ITEM_COLUMNS; spell_bonus: spell id -> [(bucket, value)]."""
    r = dict(zip(ITEM_FIELDS, row))
    stats = defaultdict(float)
    for i in range(1, 11):
        t, v = int0(r[f"stat_type{i}"]), int0(r[f"stat_value{i}"])
        if v:
            from tools.gearbands.rules import STAT_BUCKET
            b = STAT_BUCKET.get(t)
            if b:
                stats[b] += v
    for i in range(1, 6):
        if int0(r[f"spelltrigger_{i}"]) == 1:  # on equip
            for bucket, value in spell_bonus.get(int0(r[f"spellid_{i}"]), ()):
                stats[bucket] += value
    delay = int0(r["delay"])
    dps = 0.0
    if int0(r["class"]) == 2 and delay:
        dps = (float0(r["dmg_min1"]) + float0(r["dmg_max1"])) / 2.0 / (delay / 1000.0)
    from tools.gearbands.rules import INV_KIND
    return {"entry": int0(r["entry"]), "item_class": int0(r["class"]), "subclass": int0(r["subclass"]),
            "name": r["name"] or "", "quality": int0(r["Quality"]), "flags": int0(r["Flags"]),
            "flags_extra": int0(r["FlagsExtra"]), "inv_type": int0(r["InventoryType"]),
            "slot_kind": INV_KIND.get(int0(r["InventoryType"]), ""),
            "allowable_class": int(r["AllowableClass"]) if r["AllowableClass"] not in (None, "") else -1,
            "allowable_race": int(r["AllowableRace"]) if r["AllowableRace"] not in (None, "") else -1,
            "ilevel": int0(r["ItemLevel"]), "req_level": int0(r["RequiredLevel"]),
            "req_skill": int0(r["RequiredSkill"]), "req_spell": int0(r["requiredspell"]),
            "honor": int0(r["requiredhonorrank"]) or int0(r["RequiredCityRank"]),
            "rep": int0(r["RequiredReputationFaction"]), "scaling": int0(r["ScalingStatDistribution"]),
            "random": int0(r["RandomProperty"]) or int0(r["RandomSuffix"]), "holiday": int0(r["HolidayId"]),
            "area": int0(r["area"]) or int0(r["Map"]), "armor": int0(r["armor"]), "dps": round(dps, 2),
            "stats": dict(stats), "sources": []}


def item_ok(it):
    """An item a real player could wear at all: not a test, deprecated, event, faction, reputation, PvP, scaled,
    random-stat or skill-bound item; quality 2 or 3 (green, blue)."""
    if it["quality"] not in (2, 3) or not it["slot_kind"]:
        return False
    if it["item_class"] not in (2, 4) or BAD_NAME.search(it["name"]):
        return False
    if it["flags"] & (FLAG_DEPRECATED | FLAG_ACCOUNT_BOUND) or it["flags_extra"] & EXTRA_FACTION_ONLY:
        return False
    if it["holiday"] or it["honor"] or it["rep"] or it["scaling"] or it["random"] or it["area"] or it["req_spell"]:
        return False
    if it["req_skill"]:  # worn only with a trade skill or a proficiency the test characters do not have
        return False
    if it["allowable_race"] not in (-1, 0, ALL_RACES):
        return False
    return True


def spell_bonuses(dbc_dir):
    """spell id -> [(bucket, value)] of the on-equip auras that matter for gear (`Equip:` lines of older items), and the
    create-item spells: spell id -> item id. Read from Spell.dbc."""
    from tools.gearbands.rules import AURA_BUCKET
    dbc = Dbc(f"{dbc_dir}/Spell.dbc")
    bonus, creates = {}, {}
    for s in dbc.records():
        sid = s[0]
        out = []
        for i in range(3):
            eff = s[F_EFFECT + i]
            if eff in (SPELL_EFFECT_CREATE_ITEM, SPELL_EFFECT_CREATE_ITEM_2) and s[F_ITEM_TYPE + i]:
                creates.setdefault(sid, s[F_ITEM_TYPE + i])
            if eff != SPELL_EFFECT_APPLY_AURA:
                continue
            aura = s[F_AURA + i]
            if aura not in AURA_BUCKET:
                continue
            value = signed(s[F_BASE_POINTS + i]) + 1
            if value <= 0:
                continue
            if aura == 13 and s[F_MISC + i] not in (126, 127):  # one school only: half of it counts
                value = value / 2.0
            out.append((AURA_BUCKET[aura], value))
        if out:
            bonus[sid] = out
    return bonus, creates


def load_items(runner, bonus, max_level):
    rows = runner.rows(
        f"SELECT {ITEM_COLUMNS} FROM item_template WHERE class IN (2,4) AND InventoryType>0 "
        f"AND InventoryType NOT IN (4,18,19,24,27) AND Quality IN (2,3) AND RequiredLevel<={max_level}")
    items = {}
    for row in rows:
        it = parse_item(row, bonus)
        if item_ok(it):
            items[it["entry"]] = it
    return items


def quest_sources(runner, items, level, want_side=SIDE_ALLIANCE | SIDE_HORDE):
    """item id -> [source] of the quest rewards a character of `level` can take: a quest with a giver, not a daily,
    weekly, seasonal, trade skill or reputation quest, whose giver is open to the faction bits of `want_side` (both by
    default: a band for parties of either faction)."""
    cols = ["q.ID", "q.LogTitle", "q.MinLevel", "q.Flags", "q.AllowableRaces", "q.QuestSortID",
            "IFNULL(a.AllowableClasses,0)", "IFNULL(a.SpecialFlags,0)", "IFNULL(a.RequiredSkillID,0)",
            "IFNULL(a.RequiredMinRepFaction,0)"]
    cols += [f"q.RewardItem{i}" for i in range(1, 5)] + [f"q.RewardChoiceItemID{i}" for i in range(1, 7)]
    rows = runner.rows(
        f"SELECT {','.join(cols)} FROM quest_template q LEFT JOIN quest_template_addon a ON a.ID=q.ID "
        f"WHERE q.MinLevel<={level}")
    # the factions that can take a quest: a creature that gives it is friendly to the Alliance (group bit 2) or the
    # Horde (bit 4) by its faction template; an object or an item gives it to both
    sides = defaultdict(int)
    for quest, group, friend in runner.rows(
            "SELECT s.quest,f.FactionGroup,f.FriendGroup FROM creature_queststarter s "
            "JOIN creature_template c ON c.entry=s.id JOIN factiontemplate_dbc f ON f.ID=c.faction"):
        sides[int(quest)] |= (int(group) | int(friend)) & (SIDE_ALLIANCE | SIDE_HORDE)
    for (quest,) in runner.rows("SELECT quest FROM gameobject_queststarter UNION SELECT startquest FROM item_template "
                                "WHERE startquest>0"):
        sides[int(quest)] = SIDE_ALLIANCE | SIDE_HORDE
    started = {q for q, side in sides.items() if side & want_side == want_side}
    seasonal = {int(r[0]) for r in runner.rows(
        "SELECT quest FROM game_event_creature_quest UNION SELECT quest FROM game_event_gameobject_quest "
        "UNION SELECT questId FROM game_event_seasonal_questrelation")}
    out = defaultdict(list)
    for r in rows:
        qid, title, minlevel, flags, races, sort, classes, special, skill, rep = (
            int(r[0]), r[1], int(r[2]), int(r[3]), int(r[4]), int(r[5]), int(r[6]), int(r[7]), int(r[8]), int(r[9]))
        if qid not in started or qid in seasonal or sort in QUEST_SORT_SKIP:
            continue
        if flags & (QUEST_FLAG_DAILY | QUEST_FLAG_WEEKLY) or special & (QUEST_SPECIAL_REPEATABLE | QUEST_SPECIAL_MONTHLY):
            continue
        if skill or rep or races not in (0, ALL_RACES):
            continue
        if not classes and sort in QUEST_SORT_CLASS:
            classes = 1 << (QUEST_SORT_CLASS[sort] - 1)
        for col in r[10:]:
            item = int(col)
            if item in items:
                out[item].append(("quest", f"{title} (quest {qid}, from level {minlevel})", "", classes))
    return out


def craft_sources(runner, items, creates, level):
    """item id -> [source] of the crafts of the gear trade skills a character of `level` can have the skill for: a
    spell with a create-item effect that a trainer teaches, or that a recipe item teaches."""
    cap = max_skill(level)
    out = defaultdict(list)
    for sid, skill, rank, req in runner.rows(
            "SELECT SpellId,ReqSkillLine,ReqSkillRank,MIN(ReqLevel) FROM trainer_spell "
            f"WHERE ReqSkillLine IN ({','.join(map(str, PROFESSIONS))}) GROUP BY SpellId,ReqSkillLine,ReqSkillRank"):
        sid, skill, rank, req = int(sid), int(skill), int(rank), int(req)
        item = creates.get(sid)
        if item in items and rank <= cap and req <= level:
            out[item].append(("craft", f"{PROFESSIONS[skill]} {rank}, trainer", PROFESSIONS[skill], 0))
    for entry, spell, skill, rank, req in runner.rows(
            "SELECT entry,spellid_2,RequiredSkill,RequiredSkillRank,RequiredLevel FROM item_template "
            f"WHERE class=9 AND spellid_1=483 AND RequiredSkill IN ({','.join(map(str, PROFESSIONS))})"):
        spell, skill, rank, req = int(spell), int(skill), int(rank), int(req)
        item = creates.get(spell)
        if item in items and rank <= cap and req <= level:
            out[item].append(("craft", f"{PROFESSIONS[skill]} {rank}, recipe {entry}", PROFESSIONS[skill], 0))
    return out


# --- loot --------------------------------------------------------------------------------------------------------
def loot_templates(rows):
    """entry -> [(item, reference, chance, group, quest_required, mode, mincount, maxcount)] from a loot table dump."""
    out = defaultdict(list)
    for r in rows:
        out[int(r[0])].append((int(r[1]), int(r[2]), float(r[3]), int(r[4]), int(r[5]), int(r[6]), int(r[7]), int(r[8])))
    return out


def expand_loot(entry, templates, refs, depth=0):
    """item id -> the chance (0-1) that one kill of a creature with this loot entry drops it, and the chances of the
    items inside references, with the explicit chances of a group read as written and the rest shared equally."""
    probs = defaultdict(lambda: 1.0)  # item -> chance of NOT dropping

    def add(item, p):
        if p > 0:
            probs[item] *= 1.0 - min(1.0, p)

    rows = templates.get(entry, ())
    groups = defaultdict(list)
    for item, ref, chance, group, qreq, mode, mincount, maxcount in rows:
        if qreq or not mode & 1:
            continue
        if group:
            groups[group].append((item, ref, chance, mincount, maxcount))
            continue
        if ref:
            if depth < 4:
                rolls = max(1, maxcount or 1)
                for it, p in expand_loot(ref, refs, refs, depth + 1).items():
                    add(it, chance / 100.0 * min(1.0, p * rolls))
        else:
            add(item, chance / 100.0)
    for members in groups.values():
        explicit = sum(c for _, _, c, _, _ in members if c > 0)
        zero = [m for m in members if m[2] <= 0]
        share = max(0.0, 100.0 - explicit) / 100.0 / len(zero) if zero else 0.0
        for item, ref, chance, mincount, maxcount in members:
            p = chance / 100.0 if chance > 0 else share
            if ref:
                if depth < 4:
                    for it, pi in expand_loot(ref, refs, refs, depth + 1).items():
                        add(it, p * pi)
            else:
                add(item, p)
    return {item: 1.0 - v for item, v in probs.items()}


OPEN_WORLD = {0: "Eastern Kingdoms", 1: "Kalimdor"}  # the creature rows carry no zone for the open world


def loot_sources(runner, items, level, dungeons, min_chance):
    """item id -> [source] from creatures and chests a party of `level` meets (`dungeons`: map id -> (lowest finder
    level, name)): the creatures of the dungeons the finder
    opens at that level (every normal dungeon whose lowest level is at most `level`), and the creatures of the open
    world (Eastern Kingdoms, Kalimdor) that a character of `level` can kill (level at most two above, an elite at most the
    level), with a drop chance of at least `min_chance` percent."""
    ct = runner.rows("SELECT entry,name,minlevel,maxlevel,`rank`,lootid FROM creature_template WHERE lootid>0")
    spawns = defaultdict(lambda: defaultdict(int))
    for cid, mp, n in runner.rows(
            "SELECT id,map,COUNT(*) FROM creature WHERE guid NOT IN (SELECT guid FROM game_event_creature) "
            "GROUP BY id,map"):
        spawns[int(cid)][int(mp)] += int(n)
    ctemp = loot_templates(runner.rows(
        "SELECT Entry,Item,Reference,Chance,GroupId,QuestRequired,LootMode,MinCount,MaxCount FROM creature_loot_template"))
    refs = loot_templates(runner.rows(
        "SELECT Entry,Item,Reference,Chance,GroupId,QuestRequired,LootMode,MinCount,MaxCount FROM reference_loot_template"))
    best = {}  # item -> (chance, text)
    for entry, name, minlevel, maxlevel, rank, lootid in ct:
        entry, maxlevel, rank, lootid = int(entry), int(maxlevel), int(rank), int(lootid)
        place = None
        for mp, _n in sorted(spawns.get(entry, {}).items(), key=lambda kv: -kv[1]):
            if mp in dungeons and dungeons[mp][0] <= level:
                place = dungeons[mp][1]
                break
            if mp in (0, 1) and rank != 3 and maxlevel <= level + (0 if rank in (1, 2, 4) else 2):
                place = OPEN_WORLD[mp]
                break
        if place is None:
            continue
        for item, p in expand_loot(lootid, ctemp, refs).items():
            if item in items and p * 100.0 >= min_chance:
                if item not in best or p > best[item][0]:
                    best[item] = (p, f"{name} in {place}, {p * 100:.1f}%")
    chests = runner.rows("SELECT g.entry,g.name,g.Data1,s.map FROM gameobject_template g JOIN gameobject s ON s.id=g.entry "
                         "WHERE g.type=3 AND g.Data1>0 GROUP BY g.entry,s.map")
    gtemp = loot_templates(runner.rows(
        "SELECT Entry,Item,Reference,Chance,GroupId,QuestRequired,LootMode,MinCount,MaxCount FROM gameobject_loot_template"))
    for entry, name, lootid, mp in chests:
        mp = int(mp)
        if mp not in dungeons or dungeons[mp][0] > level:
            continue
        for item, p in expand_loot(int(lootid), gtemp, refs).items():
            if item in items and p * 100.0 >= min_chance and (item not in best or p > best[item][0]):
                best[item] = (p, f"{name} in {dungeons[mp][1]}, {p * 100:.1f}%")
    out = defaultdict(list)
    for item, (p, text) in best.items():
        out[item].append(("loot", text, "", 0))
    return out
