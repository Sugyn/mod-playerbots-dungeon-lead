"""Which spells a character of a class has at each level 1 to 80: a real player of a talent tree ("player"), and a
test pool bot made by PlayerbotFactory::Randomize with one of the premade specs ("pool").

The two share the trainer rules of the core (Trainer::GetDefaultSpellState): a spell is learned when the level is
reached, every spell it requires is known (the previous rank of its chain, `ReqAbility`, spell_required) and, for a teaching
spell, what it teaches is not known. They differ in where the other spells come from:
  player  the class skill spells, the spells of the skills a class can take, the rewards of the class quests at
          their level, every talent of the tree (from the level its row allows), the trainers
  pool    the class skill spells, the spells InitClassSpells hands out, the spells of the skills InitSkills sets, the
          talents of the premade link (as the factory spends the points of the level), the special spells of the
          configuration and of the test tool, the trainers; no quest (PreQuests is off, and the quest reward only
          covers attunements)
"""
from tools.threat.dbc import Dbc

from . import talents as T

LEVELS = range(1, 81)
ABILITY_ON_SKILL_VALUE, ABILITY_ON_SKILL_LEARN = 1, 2
SKILL_CATEGORY_CLASS, SKILL_CATEGORY_WEAPON = 7, 6


class SkillData:
    """SkillLineAbility.dbc, SkillLine.dbc and SkillRaceClassInfo.dbc."""

    def __init__(self, dbc_dir):
        lines = Dbc(f"{dbc_dir}/SkillLine.dbc")
        self.line_name = {r[0]: lines.string(r[3]) for r in lines.records()}
        self.line_category = {r[0]: r[1] for r in lines.records()}
        self.line_by_name = {}
        for lid, name in self.line_name.items():
            self.line_by_name.setdefault(name, lid)
        self.plain_spells = set()  # spells with a skill line ability with no race and acquire method 0
        self.abilities = {}      # skill line -> [(spell, class mask, min skill rank, acquire method)]
        self.class_spells = {}   # spell -> set of class ids with a skill line ability that names the class
        for r in Dbc(f"{dbc_dir}/SkillLineAbility.dbc").records():
            line, spell, race, mask, minrank, acquire = r[1], r[2], r[3], r[4], r[7], r[9]
            self.abilities.setdefault(line, []).append((spell, mask, minrank, acquire))
            if race == 0 and acquire == 0:
                self.plain_spells.add(spell)
        self.line_class_level = {}   # (skill line, class id) -> lowest level a class can have the skill
        for r in Dbc(f"{dbc_dir}/SkillRaceClassInfo.dbc").records():
            skill, mask, req_level = r[1], r[3], r[5]
            for cls in range(1, 12):
                if not mask or mask >> (cls - 1) & 1:
                    key = (skill, cls)
                    self.line_class_level[key] = min(self.line_class_level.get(key, 99), req_level)

    def line_grants(self, line, class_id, level):
        """The spells a character of the class learns together with a skill line at a level (skill value 5 a level)."""
        out = []
        value = level * 5
        for spell, mask, minrank, acquire in self.abilities.get(line, ()):
            if acquire not in (ABILITY_ON_SKILL_VALUE, ABILITY_ON_SKILL_LEARN):
                continue
            if mask and not mask >> (class_id - 1) & 1:
                continue
            if acquire == ABILITY_ON_SKILL_VALUE and value < minrank:
                continue
            out.append(spell)
        return out

    def class_lines(self, class_id):
        """The skill lines of the class itself (the talent trees and the class's other lines, not a pet's) that name the
        class in a spell they grant."""
        return [line for line, cat in self.line_category.items()
                if cat == SKILL_CATEGORY_CLASS and not self.line_name[line].startswith("Pet")
                and any(m and m >> (class_id - 1) & 1 for _s, m, _r, _a in self.abilities.get(line, ()))]


class ClassModel:
    def __init__(self, class_id, sdb, skills, talents, chains, required, trainers, quests, pool_cfg, factory_spells,
                 factory_skills, module_grants):
        self.cls = class_id
        self.sdb, self.skills, self.talents = sdb, skills, talents
        self.first, self.rank, self.prev = chains
        self.required = required
        self.trainers = trainers
        self.quests = [q for q in quests if q[3] >> (class_id - 1) & 1]
        self.cfg = pool_cfg
        self.factory_spells = factory_spells
        self.factory_skills = factory_skills
        self.module_grants = module_grants
        self.class_talents = talents.by_class.get(class_id, [])

    # ---- what a spell teaches -----------------------------------------------------------------------------
    def learned(self, spell):
        return self.sdb.learned_by(spell) or [spell]

    # ---- the trainers --------------------------------------------------------------------------------------
    def trainer_closure(self, known, level, src):
        """Walk the class trainers until nothing more is learned (Trainer::GetDefaultSpellState)."""
        changed = True
        while changed:
            changed = False
            for row in self.trainers:
                if row.req_level > level or row.req_skill:
                    continue
                teaches = self.sdb.learned_by(row.spell)
                learned = teaches or [row.spell]
                if row.spell in known or (teaches and all(x in known for x in teaches)):
                    continue
                if any(a not in known for a in row.req_abilities):
                    continue
                if any(self.prev.get(x) and self.prev[x] not in known for x in learned):
                    continue
                if any(r not in known for r in self.required.get(row.spell, ())):
                    continue
                for x in learned:
                    if x not in known:
                        known.add(x)
                        src.setdefault(x, "trainer:%d@%d" % (row.trainer, row.req_level))
                changed = True

    # ---- grants that are no trainer rows ------------------------------------------------------------------------
    def _base_level(self, spell):
        f = self.sdb.get(spell)
        return f["base_level"] if f else 0

    def _class_skill_grants(self, level, known, src):
        for line in self.skills.class_lines(self.cls):
            for spell in self.skills.line_grants(line, self.cls, level):
                if spell not in known and self._base_level(spell) <= level:
                    known.add(spell)
                    src.setdefault(spell, "skill:%s" % self.skills.line_name.get(line, line))

    def _talent_spells(self, talent, points):
        """The spells a talent rank gives: what its rank spell teaches, else the rank spell itself when it is in the
        spell book (not passive)."""
        spell = talent.ranks[points - 1] if 0 < points <= len(talent.ranks) else 0
        if not spell:
            return []
        teaches = self.sdb.learned_by(spell)
        if teaches:
            return list(teaches)
        if talent.add_to_book and not self.sdb.passive(spell):
            return [spell]
        return []

    # ---- a player --------------------------------------------------------------------------------------------
    def player_known(self, tab, level):
        """{spell: source} of a player of a talent tree at a level."""
        known, src = set(), {}
        self._class_skill_grants(level, known, src)
        for (skill, cls), req in self.skills.line_class_level.items():
            if cls == self.cls and req <= level and self.skills.line_category.get(skill) == SKILL_CATEGORY_WEAPON:
                for spell in self.skills.line_grants(skill, self.cls, level):
                    if spell not in known:
                        known.add(spell)
                        src.setdefault(spell, "skill:%s" % self.skills.line_name.get(skill, skill))
        for qid, _title, minlevel, _mask, reward, display, _items in self.quests:
            if minlevel <= level:
                for spell in (reward, display):
                    for x in self.learned(spell) if spell else ():
                        if x not in known and self.sdb.exists(x):
                            known.add(x)
                            src.setdefault(x, "quest:%d@%d" % (qid, minlevel))
        for t in self.class_talents:
            if t.tab != tab:
                continue
            for points in range(1, t.max_rank + 1):
                if self.talents.earliest_level(t, points) <= level:
                    for x in self._talent_spells(t, points):
                        if x not in known:
                            known.add(x)
                            src.setdefault(x, "talent:%d.%d.%d" % (t.tab, t.row, t.col))
        self.trainer_closure(known, level, src)
        return known, src

    # ---- a pool bot ----------------------------------------------------------------------------------------------
    def pool_known(self, index, level, links=None, by_spec_no=False):
        """{spell: source} of a pool bot of a premade spec index at a level; `links` replaces the configured links.
        `by_spec_no`: the talents come from InitTalentsBySpecNo (a seat's spec) and not from InitTalentsByTemplate."""
        known, src = set(), {}
        self._class_skill_grants(level, known, src)
        for min_level, spell in self.factory_spells.get(self.cls, ()):
            if min_level <= level:
                for x in [spell]:
                    known.add(x)
                    src.setdefault(x, "factory")
        for name in self.factory_skills.get(self.cls, ()):
            line_name = SKILL_LINE_NAME.get(name)
            line = self.skills.line_by_name.get(line_name) if line_name else None
            if line:
                for spell in self.skills.line_grants(line, self.cls, level):
                    if spell not in known:
                        known.add(spell)
                        src.setdefault(spell, "skill:%s" % line_name)
        for spell in self.cfg.special_spells + self.module_grants.get(self.cls, []):
            granted = spell in self.module_grants.get(self.cls, [])
            if granted and self._base_level(spell) > level:
                continue    # the module teaches it to a death knight, which starts at the spell's level
            known.add(spell)
            src.setdefault(spell, "module" if granted else "factory")
        if self.cfg.pre_quests:
            for qid, _title, minlevel, _mask, reward, display, _items in self.quests:
                if minlevel <= level:
                    for spell in (reward, display):
                        for x in self.learned(spell) if spell else ():
                            if x not in known and self.sdb.exists(x):
                                known.add(x)
                                src.setdefault(x, "quest:%d@%d" % (qid, minlevel))
        link_list = links if links is not None else self.cfg.link_for(self.cls, index, level)
        ranks, _left = T.run_links(self.talents, self.cls, level, link_list, self.cfg.limit_expansion, by_spec_no)
        by_id = self.talents.by_id
        for tid, points in ranks.items():
            t = by_id[tid]
            for x in self._talent_spells(t, points):
                if x not in known:
                    known.add(x)
                    src.setdefault(x, "talent:%d.%d.%d" % (t.tab, t.row, t.col))
        self.trainer_closure(known, level, src)
        return known, src

    def variant_tab(self, index):
        """The tree a premade spec spends most of its points in at its highest link."""
        links = self.cfg.links[self.cls][index]
        if not links:
            return 0
        link = links[max(links)]
        counts = [sum(int(c) for c in part) for part in link.split("-")] + [0, 0, 0]
        return max(range(3), key=lambda i: counts[i])


SKILL_LINE_NAME = {"SKILL_BOWS": "Bows", "SKILL_GUNS": "Guns", "SKILL_CROSSBOWS": "Crossbows", "SKILL_THROWN": "Thrown",
                   "SKILL_WANDS": "Wands", "SKILL_DUAL_WIELD": "Dual Wield"}
