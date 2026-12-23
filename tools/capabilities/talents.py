"""Talents: the trees of Talent.dbc and TalentTab.dbc, the premade spec links of the bot factory and what a bot of a
level has learned from one (an emulation of the loops of PlayerbotFactory::InitTalentsByTemplate and of the core's
Player::LearnTalent), and the earliest level a player can take a talent."""
from tools.threat.dbc import Dbc

MAX_RANK = 5
ROW_POINTS = MAX_RANK       # points to spend in a tree for each row above (Player::LearnTalent)
FIRST_TALENT_LEVEL = 10     # the first talent point (Player::CalculateTalentsPoints)


class Talent:
    def __init__(self, rec, tab_page):
        self.id, self.tab_id, self.row, self.col = rec[0], rec[1], rec[2], rec[3]
        self.ranks = [r for r in rec[4:4 + MAX_RANK]]   # spell id of each rank, 0 = none
        self.depends_on, self.depends_rank = rec[13], rec[16]
        self.add_to_book = bool(rec[19])
        self.tab = tab_page

    @property
    def max_rank(self):
        return sum(1 for r in self.ranks if r)


class Talents:
    def __init__(self, dbc_dir):
        tabs = Dbc(f"{dbc_dir}/TalentTab.dbc")
        self.tab_class = {}      # tab id -> (class id, tab page)
        self.tab_name = {}
        for r in tabs.records():
            mask, page = r[20], r[22]
            if mask:
                self.tab_class[r[0]] = (mask.bit_length(), page)
                self.tab_name[r[0]] = tabs.string(r[1])
        self.by_id = {}
        self.by_class = {}       # class id -> [Talent]
        for r in Dbc(f"{dbc_dir}/Talent.dbc").records():
            if r[1] not in self.tab_class:
                continue
            cls, page = self.tab_class[r[1]]
            t = Talent(r, page)
            self.by_id[t.id] = t
            self.by_class.setdefault(cls, []).append(t)

    def tab_names(self, class_id):
        out = {}
        for tab_id, (cls, page) in self.tab_class.items():
            if cls == class_id:
                out[page] = self.tab_name[tab_id]
        return out

    def earliest_level(self, talent, rank=1):
        """The lowest level at which a player can have `rank` points in the talent: the points of the rows above it and
        the points of the talent itself (one point from level 10 on)."""
        return FIRST_TALENT_LEVEL - 1 + talent.row * ROW_POINTS + rank


def parse_link(talents, class_id, link):
    """PlayerbotAIConfig::ParseTempTalentsOrder: the premade link as an ordered list [(tab, row, col, rank)]: the trees in
    order of how many talents they take (the most first, a tie keeps the order), each by row and column."""
    tab_links = link.split("-") if link else []
    per_tab = {}
    for t in talents.by_class.get(class_id, []):
        per_tab.setdefault(t.tab, []).append(t)
    orders = [[], [], []]
    for tab in range(3):
        if tab >= len(tab_links):
            break
        ordered = sorted(per_tab.get(tab, []), key=lambda t: (t.row, t.col))
        for i, ch in enumerate(tab_links[tab]):
            if i >= len(ordered):
                break
            rank = int(ch)
            if rank:
                orders[tab].append((tab, ordered[i].row, ordered[i].col, rank))
    orders.sort(key=lambda o: -len(o))   # stable: the same as the factory's sort of three
    return [x for o in orders for x in o]


class Bot:
    """The few things of a character the talent loops read."""

    def __init__(self, talents, class_id, level):
        self.talents, self.class_id, self.level = talents, class_id, level
        self.free = 0 if level < FIRST_TALENT_LEVEL else level - FIRST_TALENT_LEVEL + 1
        self.rank = {}          # talent id -> points

    def spent_in_tab(self, tab_id):
        return sum(r for tid, r in self.rank.items() if self.talents.by_id[tid].tab_id == tab_id)

    def learn(self, talent_id, rank_index):
        """Player::LearnTalent(talent, rank index) for a character that is not a command."""
        t = self.talents.by_id.get(talent_id)
        if not t or not self.free or rank_index < 0 or rank_index >= MAX_RANK:
            return
        current = self.rank.get(talent_id, 0)
        if current >= rank_index + 1:
            return
        change = rank_index - current + 1
        if self.free < change:
            return
        if t.depends_on:
            dep = self.talents.by_id.get(t.depends_on)
            if dep and self.rank.get(dep.id, 0) < t.depends_rank + 1:
                return
        if t.row > 0 and self.spent_in_tab(t.tab_id) < t.row * ROW_POINTS:
            return
        if not t.ranks[rank_index]:
            return
        self.rank[talent_id] = rank_index + 1
        self.free -= change


def run_links(talents, class_id, level, links, limit_expansion=False, by_spec_no=False):
    """What a bot of `level` has after the factory worked through the links [(level, link)] (as returned by
    PoolConfig.link_for): {talent id: points}. Points that no link spends are left (the factory spends them at
    random in the other trees; `left` says how many).

    Two loops of the factory do this: InitTalentsByTemplate (the randomizer's, `by_spec_no` false) and InitTalentsBySpecNo
    (the test tool's seat spec and the damage spec rule, `by_spec_no` true). They differ in the rank asked of a talent that
    already has points (a dependency learned first): the template loop adds the points the talent has to the free ones, the
    spec loop does not."""
    bot = Bot(talents, class_id, level)
    by_cell = {}
    for t in talents.by_class.get(class_id, []):
        by_cell[(t.tab, t.row, t.col)] = t
    for _lv, link in links:
        for tab, row, col, rank in parse_link(talents, class_id, link):
            if limit_expansion and level <= 60 and (row > 6 or (row == 6 and col != 1)):
                continue
            if limit_expansion and level <= 70 and (row > 8 or (row == 8 and col != 1)):
                continue
            t = by_cell.get((tab, row, col))
            if not t:
                continue
            if t.depends_on:
                bot.learn(t.depends_on, min(t.depends_rank, bot.free - 1) if bot.free else t.depends_rank)
            current = bot.rank.get(t.id, 0)
            if by_spec_no:
                bot.learn(t.id, min(rank, bot.free) - 1)
            else:
                bot.learn(t.id, min(rank, bot.free + current) - 1 if bot.free + current else 0)
            if bot.free == 0:
                break
        if bot.free == 0:
            break
    return bot.rank, bot.free
