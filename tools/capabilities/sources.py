"""What the world database says: the class trainers, the rank chains, the quests that teach a spell, the traps and the
totems. Every statement is a read-only SELECT through tools.threat.source.Runner (a command given by the caller, or the
cache of an earlier run)."""
from collections import defaultdict

from tools.threat.source import Runner  # noqa: F401  (re-exported)

QUEST_SORT_CLASS = {-61: 9, -81: 1, -82: 7, -141: 2, -161: 8, -162: 4, -261: 3, -262: 5, -263: 11, -372: 6}


class TrainerRow:
    __slots__ = ("trainer", "spell", "req_level", "req_skill", "req_rank", "req_abilities")

    def __init__(self, trainer, spell, req_level, req_skill, req_rank, req_abilities):
        self.trainer, self.spell, self.req_level = trainer, spell, req_level
        self.req_skill, self.req_rank, self.req_abilities = req_skill, req_rank, req_abilities


class World:
    def __init__(self, runner):
        self.r = runner

    def class_trainers(self):
        """{class id: [TrainerRow]} of the class trainers (trainer type 0) that a creature template has by default: the
        trainers the bot factory's InitAvailableSpells walks."""
        rows = self.r.rows(
            "SELECT t.Requirement, t.Id, ts.SpellId, ts.ReqLevel, ts.ReqSkillLine, ts.ReqSkillRank, ts.ReqAbility1, "
            "ts.ReqAbility2, ts.ReqAbility3 FROM trainer t JOIN trainer_spell ts ON ts.TrainerId = t.Id "
            "WHERE t.Type = 0 AND t.Id IN (SELECT cd.TrainerId FROM creature_default_trainer cd JOIN creature_template ct "
            "ON ct.entry = cd.CreatureId) ORDER BY t.Requirement, t.Id, ts.SpellId")
        out = defaultdict(list)
        for cls, tid, spell, lvl, skill, rank, a1, a2, a3 in rows:
            out[int(cls)].append(TrainerRow(int(tid), int(spell), int(lvl), int(skill), int(rank),
                                            [int(x) for x in (a1, a2, a3) if int(x)]))
        return dict(out)

    def disabled_spells(self):
        """The spells the `disables` table switches off for players (flag 1)."""
        return {int(r[0]) for r in self.r.rows("SELECT entry FROM disables WHERE sourceType = 0 AND (flags & 1) = 1")}

    def rank_chains(self):
        """(first spell of the chain of each spell, rank of each spell, previous spell of each) from spell_ranks."""
        rows = self.r.rows("SELECT first_spell_id, spell_id, `rank` FROM spell_ranks ORDER BY first_spell_id, `rank`")
        first, rank, prev = {}, {}, {}
        last = {}
        for f, s, rk in rows:
            f, s, rk = int(f), int(s), int(rk)
            first[s], rank[s] = f, rk
            if f in last:
                prev[s] = last[f]
            last[f] = s
        return first, rank, prev

    def spell_required(self):
        out = defaultdict(list)
        for s, req in self.r.rows("SELECT spell_id, req_spell FROM spell_required"):
            out[int(s)].append(int(req))
        return dict(out)

    def class_quests(self):
        """[(quest id, title, min level, class mask, reward spell, display spell, [reward items])] of the quests that
        reward a spell and are for a class (a class sort or the class mask of the addon table)."""
        rows = self.r.rows(
            "SELECT q.ID, q.LogTitle, q.MinLevel, q.QuestSortID, COALESCE(a.AllowableClasses, 0), q.RewardSpell, "
            "q.RewardDisplaySpell, q.RewardItem1, q.RewardItem2, q.RewardItem3, q.RewardItem4, q.RewardChoiceItemID1, "
            "q.RewardChoiceItemID2, q.RewardChoiceItemID3 FROM quest_template q LEFT JOIN quest_template_addon a "
            "ON a.ID = q.ID WHERE (q.RewardSpell > 0 OR q.RewardDisplaySpell > 0 OR q.RewardItem1 > 0 OR "
            "q.RewardChoiceItemID1 > 0) AND (q.QuestSortID IN (%s) OR COALESCE(a.AllowableClasses, 0) > 0) "
            "ORDER BY q.ID" % ",".join(str(k) for k in sorted(QUEST_SORT_CLASS)))
        out = []
        for row in rows:
            qid, title, minlevel, sort, mask, rew, disp = row[:7]
            mask = int(mask) or (1 << (QUEST_SORT_CLASS[int(sort)] - 1) if int(sort) in QUEST_SORT_CLASS else 0)
            out.append((int(qid), title, int(minlevel), mask, int(rew), int(disp), [int(x) for x in row[7:] if int(x)]))
        return out

    def trap_spells(self):
        """{gameobject entry: the spell a trap object casts} (type 6, the spell is its third data field)."""
        return {int(e): int(s) for e, s in self.r.rows("SELECT entry, Data3 FROM gameobject_template WHERE type = 6 AND Data3 > 0")}

    def totem_spells(self):
        """{creature entry: [spells]} of the totems (creature type 11) from creature_template_spell."""
        out = defaultdict(list)
        for c, s in self.r.rows("SELECT cts.CreatureID, cts.Spell FROM creature_template_spell cts JOIN creature_template ct "
                                "ON ct.entry = cts.CreatureID WHERE ct.type = 11 AND cts.Spell > 0"):
            out[int(c)].append(int(s))
        return dict(out)
