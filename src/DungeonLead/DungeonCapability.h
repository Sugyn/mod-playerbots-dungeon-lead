/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonCapability.h
 *
 * What a class, talent tree and level can do, and what a route asks of a party. The capability table
 * (data/capabilities.tsv, written by tools/gen_capabilities.py) lists, per class, tree and level, the spells that serve a
 * category (crowd control by creature type, interrupt, silence, stun, fear, root and snare, ranged pull, taunt, dispel by
 * type, area damage, heal, resurrection) with rank and source. The route needs (data/route_needs.tsv, written by
 * tools/gen_route_needs.py) state a step's needs as the same categories. This file reads both, resolves a need to a
 * concrete spell from the table and the spellbook of a member, and compares a bot's spellbook with the table. Dependency-
 * free, so tests/ can exercise it; the live side (DungeonLeadActions.cpp) hands it what a member has.
 */

#ifndef MOD_DUNGEONLEAD_CAPABILITY_H
#define MOD_DUNGEONLEAD_CAPABILITY_H

#include "DungeonGearBand.h"
#include "DungeonTelemetryV2.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace DungeonLeadKernel
{
    // ---- the table ----------------------------------------------------------------------------------------------
    // Levels as the file writes them: "12-80,63-80", a single level "5", "-" for never.
    struct CapSpans
    {
        std::vector<std::pair<uint32_t, uint32_t>> spans;

        bool Has(uint32_t level) const
        {
            for (auto const& s : spans)
                if (level >= s.first && level <= s.second)
                    return true;
            return false;
        }
        bool Empty() const { return spans.empty(); }
    };

    inline CapSpans ParseCapSpans(std::string_view text, bool* ok = nullptr)
    {
        CapSpans out;
        bool good = !text.empty();
        if (text == "-")
        {
            if (ok)
                *ok = true;
            return out;
        }
        size_t pos = 0;
        while (good && pos <= text.size())
        {
            size_t end = text.find(',', pos);
            if (end == std::string_view::npos)
                end = text.size();
            std::string_view part = text.substr(pos, end - pos);
            size_t const dash = part.find('-');
            uint32_t const lo = BandNumber(part.substr(0, dash));
            uint32_t const hi = dash == std::string_view::npos ? lo : BandNumber(part.substr(dash + 1));
            if (!lo || !hi || hi < lo)
                good = false;
            else
                out.spans.push_back({lo, hi});
            pos = end + 1;
        }
        if (ok)
            *ok = good;
        return good ? out : CapSpans();
    }

    enum class CapScope : uint8_t
    {
        Player,   // a real player of the tree can have it
        Pool,     // every test pool bot of the tree has it
        PoolAny   // some test pool bot of the tree has it
    };

    inline uint8_t CapClassFromName(std::string_view name)
    {
        static std::pair<char const*, uint8_t> const names[] = {{"warrior", 1}, {"paladin", 2}, {"hunter", 3},
                                                                 {"rogue", 4},   {"priest", 5},  {"death_knight", 6},
                                                                 {"shaman", 7},  {"mage", 8},    {"warlock", 9},
                                                                 {"druid", 11}};
        for (auto const& n : names)
            if (name == n.first)
                return n.second;
        return 0;
    }

    struct CapRow
    {
        uint8_t classId = 0;
        int spec = -1;  // the talent tree 0-2, -1 = every tree
        std::string category, subtype, tag;
        uint32_t spell = 0, rank = 0, chain = 0;
        std::string name;
        CapSpans player, pool, poolAny;
        bool viaModule = false;  // a level of pool_any is only the level-up module's (pool_source names it)
        std::string needs;  // ; separated: form:..., reagent:N, totem:N, ranged_weapon, ammo, melee_weapon, shield, via:...

        CapSpans const& Scope(CapScope s) const { return s == CapScope::Player ? player : s == CapScope::Pool ? pool : poolAny; }
    };

    struct CapTable
    {
        std::vector<CapRow> rows;
        bool Empty() const { return rows.empty(); }
    };

    // data/capabilities.tsv: `#` lines are comments, then a header line, then one row per spell and category: class, spec,
    // category, subtype, tag, spell, rank, chain, name, player, pool, pool_any, player_source, pool_source, needs. A line
    // that cannot be read is counted in `bad` and left out.
    inline CapTable ParseCapTable(std::string_view text, uint32_t* bad = nullptr)
    {
        CapTable out;
        uint32_t invalid = 0;
        bool header = false;
        size_t pos = 0;
        while (pos < text.size())
        {
            size_t end = text.find('\n', pos);
            if (end == std::string_view::npos)
                end = text.size();
            std::string_view line = text.substr(pos, end - pos);
            pos = end + 1;
            if (!line.empty() && line.back() == '\r')
                line.remove_suffix(1);
            if (line.empty() || line[0] == '#')
                continue;
            if (!header)
            {
                header = true;
                continue;
            }
            auto const f = SplitTabs(line);
            if (f.size() < 15)
            {
                ++invalid;
                continue;
            }
            CapRow r;
            r.classId = CapClassFromName(f[0]);
            r.spec = f[1] == "*" ? -1 : int(BandNumber(f[1]));
            bool const specOk = f[1] == "*" || f[1] == "0" || f[1] == "1" || f[1] == "2";
            r.category = std::string(f[2]);
            r.subtype = std::string(f[3]);
            r.tag = std::string(f[4]);
            r.spell = BandNumber(f[5]);
            r.rank = BandNumber(f[6]);
            r.chain = BandNumber(f[7]);
            r.name = std::string(f[8]);
            bool a = false, b = false, c = false;
            r.player = ParseCapSpans(f[9], &a);
            r.pool = ParseCapSpans(f[10], &b);
            r.poolAny = ParseCapSpans(f[11], &c);
            r.viaModule = f[13].find("learn_spells") != std::string_view::npos;
            r.needs = std::string(f[14]);
            if (!specOk || !r.classId || !r.spell || !a || !b || !c || r.category.empty())
            {
                ++invalid;
                continue;
            }
            out.rows.push_back(std::move(r));
        }
        if (bad)
            *bad = invalid;
        return out;
    }

    // The rows a class and tree has at a level in a scope, of one category (empty = all) and subtype (empty = all).
    inline std::vector<CapRow const*> CapAvailable(CapTable const& t, uint8_t classId, int tab, uint32_t level, CapScope scope,
                                                   std::string_view category = {}, std::string_view subtype = {})
    {
        std::vector<CapRow const*> out;
        for (CapRow const& r : t.rows)
        {
            if (r.classId != classId || (r.spec != -1 && r.spec != tab))
                continue;
            if ((!category.empty() && r.category != category) || (!subtype.empty() && r.subtype != subtype))
                continue;
            if (r.Scope(scope).Has(level))
                out.push_back(&r);
        }
        return out;
    }

    // ---- the needs of a route -----------------------------------------------------------------------------------
    struct CapNeed
    {
        uint32_t lfgId = 0, mapId = 0, step = 0;  // step 0 = the whole route
        std::string kind, boss, category, subtype;
        bool must = false;
        std::string fallback;  // kill_order, line_of_sight, tank_positioning, none
        std::string because;
    };

    // data/route_needs.tsv: `#` lines are comments, then a header line, one row per need: lfg_id, map, step, kind, boss,
    // category, subtype, severity, fallback, because.
    inline std::vector<CapNeed> ParseCapNeeds(std::string_view text, uint32_t* bad = nullptr)
    {
        std::vector<CapNeed> out;
        uint32_t invalid = 0;
        bool header = false;
        size_t pos = 0;
        while (pos < text.size())
        {
            size_t end = text.find('\n', pos);
            if (end == std::string_view::npos)
                end = text.size();
            std::string_view line = text.substr(pos, end - pos);
            pos = end + 1;
            if (!line.empty() && line.back() == '\r')
                line.remove_suffix(1);
            if (line.empty() || line[0] == '#')
                continue;
            if (!header)
            {
                header = true;
                continue;
            }
            auto const f = SplitTabs(line);
            if (f.size() < 10)
            {
                ++invalid;
                continue;
            }
            CapNeed n;
            n.lfgId = BandNumber(f[0]);
            n.mapId = BandNumber(f[1]);
            n.step = BandNumber(f[2]);
            n.kind = std::string(f[3]);
            n.boss = std::string(f[4]);
            n.category = std::string(f[5]);
            n.subtype = std::string(f[6]);
            n.must = f[7] == "must";
            n.fallback = std::string(f[8]);
            n.because = std::string(f[9]);
            if (!n.lfgId || n.category.empty())
            {
                ++invalid;
                continue;
            }
            out.push_back(std::move(n));
        }
        if (bad)
            *bad = invalid;
        return out;
    }

    // Does a spell of the table serve the need? A control need names a creature type: a spell of that type or of any type
    // does. A dispel need names the dispel type and means a friend's debuff. A heal is a direct or group heal of a friend, not one over time or of oneself.
    inline bool CapServes(CapNeed const& need, CapRow const& row)
    {
        if (row.category != need.category)
            return false;
        if (need.category == "cc")
            return row.subtype == need.subtype || row.subtype == "any";
        if (need.category == "dispel")
            return row.subtype == need.subtype && row.tag == "friend";
        if (need.category == "taunt")
            return row.subtype == "single";
        if (need.category == "heal")
            return row.subtype == "direct" || row.subtype == "group";
        if (need.category == "interrupt")
            return true;  // a melee interrupt serves as well: the member walks up to the caster
        return true;
    }

    // Roles a member can have for a need: the taunt and the pull are the tank's, the heal the healer's, the rest anyone's.
    enum class CapRole : uint8_t { Tank, Healer, Dps };

    inline bool CapRoleFits(std::string_view category, CapRole role)
    {
        if (category == "taunt" || category == "ranged_pull")
            return role == CapRole::Tank;
        if (category == "heal")
            return role == CapRole::Healer;
        return true;
    }

    // Which of two spells that serve a need is the pick: not the weak kind (a root for a control need, a taunt for a pull),
    // not a taunt that needs a melee weapon and a stance of its own (Mocking Blow next to Taunt), then the one learned
    // latest (the newest spell of the class), then the higher rank.
    inline std::tuple<bool, bool, uint32_t, uint32_t> CapPreference(CapRow const& r)
    {
        uint32_t first = 0;
        for (CapSpans const* s : {&r.player, &r.poolAny})
            for (auto const& span : s->spans)
                first = first ? std::min(first, span.first) : span.first;
        bool const meleeTaunt = r.category == "taunt" && ("; " + r.needs + ";").find("melee_weapon;") != std::string::npos;
        return {!(r.tag == "roots" || r.tag == "taunt"), !meleeTaunt, first, r.rank};
    }

    // Does the row ask for something a spellbook does not show: a ranged weapon, ammunition, a reagent or a shield? The plan
    // is resolved from the spellbook alone, so a pick of such a row may be a spell its member cannot cast now. Forms and
    // stances, a melee weapon and totems are not listed: a bot shifts or equips them itself.
    inline bool CapNeedsUnchecked(CapRow const& r)
    {
        std::string_view rest = r.needs;
        while (!rest.empty())
        {
            size_t const cut = rest.find(';');
            std::string_view const item = rest.substr(0, cut);
            if (item == "ranged_weapon" || item == "ammo" || item == "shield" || item.substr(0, 8) == "reagent:")
                return true;
            if (cut == std::string_view::npos)
                break;
            rest.remove_prefix(cut + 1);
        }
        return false;
    }

    // The member's spell for a need: from the table (a row of the member's class and tree at its level that a player or a
    // pool bot of the tree can have) and the member's spellbook (`has`), by CapPreference. Null when it has none.
    inline CapRow const* CapPick(CapTable const& t, uint8_t classId, int tab, uint32_t level, CapNeed const& need,
                                 std::function<bool(uint32_t)> const& has)
    {
        CapRow const* best = nullptr;
        for (CapRow const& r : t.rows)
        {
            if (r.classId != classId || (r.spec != -1 && r.spec != tab) || !CapServes(need, r))
                continue;
            if (!(r.player.Has(level) || r.poolAny.Has(level)) || !has(r.spell))
                continue;
            if (!best || CapPreference(r) > CapPreference(*best))
                best = &r;
        }
        return best;
    }

    struct CapMember
    {
        uint8_t classId = 0;
        int tab = 0;
        uint32_t level = 0;
        CapRole role = CapRole::Dps;
        std::function<bool(uint32_t)> has;  // the member's spellbook
    };

    struct CapResolution
    {
        CapNeed need;
        int member = -1;  // index into the members, -1 = no_tool
        CapRow const* row = nullptr;

        bool Resolved() const { return member >= 0; }
    };

    // One resolution per need: the first member (in the given order) with a spell for it. A need no member can fill is
    // `no_tool`: the plan carries it and uses its fallback.
    inline std::vector<CapResolution> CapResolve(CapTable const& t, std::vector<CapNeed> const& needs,
                                                 std::vector<CapMember> const& members)
    {
        std::vector<CapResolution> out;
        for (CapNeed const& n : needs)
        {
            CapResolution r;
            r.need = n;
            for (size_t i = 0; i < members.size() && !r.Resolved(); ++i)
            {
                CapMember const& m = members[i];
                if (!CapRoleFits(n.category, m.role))
                    continue;
                if (CapRow const* row = CapPick(t, m.classId, m.tab, m.level, n, m.has))
                {
                    r.member = int(i);
                    r.row = row;
                }
            }
            out.push_back(std::move(r));
        }
        return out;
    }

    // The needs a dungeon's run asks for: the whole route and every step.
    inline std::vector<CapNeed> CapNeedsOf(std::vector<CapNeed> const& all, uint32_t lfgId)
    {
        std::vector<CapNeed> out;
        for (CapNeed const& n : all)
            if (n.lfgId == lfgId)
                out.push_back(n);
        return out;
    }

    // The unresolved needs, one per category, type and fallback, with the steps they come from: what the plan logs as
    // `no_tool`.
    struct CapNoTool
    {
        std::string category, subtype, fallback;
        bool must = false;
        std::vector<uint32_t> steps;
    };

    inline std::vector<CapNoTool> CapNoTools(std::vector<CapResolution> const& resolved)
    {
        std::vector<CapNoTool> out;
        for (CapResolution const& r : resolved)
        {
            if (r.Resolved())
                continue;
            CapNoTool* found = nullptr;
            for (CapNoTool& o : out)
                if (o.category == r.need.category && o.subtype == r.need.subtype && o.fallback == r.need.fallback)
                    found = &o;
            if (!found)
            {
                out.push_back({r.need.category, r.need.subtype, r.need.fallback, false, {}});
                found = &out.back();
            }
            found->must = found->must || r.need.must;
            if (std::find(found->steps.begin(), found->steps.end(), r.need.step) == found->steps.end())
                found->steps.push_back(r.need.step);
        }
        return out;
    }

    // ---- the spellbook check ------------------------------------------------------------------------------------
    // What a bot has against what the table says a pool bot of its class, tree and level has. Per rank chain: the highest
    // rank every pool bot of the tree has at the level (`pool`) must be known, and no rank above the highest any pool bot
    // has (`pool_any`) may be. `missing` names the spell that is not known, `extra` the spell that is known and must not
    // be. A known rank above the pool's that a real player of the tree can have at the level (a quest reward, for one) is
    // `extra_known`: listed, not a difference, because a bot may well have got it by a quest.
    // `book` is what the bot has for each category: the highest known rank of every chain that serves it.
    struct SpellbookDiff
    {
        std::vector<uint32_t> missing, extra, extraKnown;
        std::map<std::string, std::vector<uint32_t>> book;

        // `extra_known` is no difference: see DiffSpellbook
        bool Differs() const { return !missing.empty() || !extra.empty(); }
    };

    inline SpellbookDiff DiffSpellbook(CapTable const& t, uint8_t classId, int tab, uint32_t level,
                                       std::function<bool(uint32_t)> const& has)
    {
        struct Chain
        {
            uint32_t expectedRank = 0, expectedSpell = 0, allowedRank = 0, playerRank = 0, moduleRank = 0, knownRank = 0,
                     knownSpell = 0;
        };
        std::map<uint32_t, Chain> chains;
        std::map<std::pair<std::string, uint32_t>, std::pair<uint32_t, uint32_t>> bookRank;  // (category, chain) -> rank, spell
        std::map<uint32_t, bool> hasCache;
        auto known = [&](uint32_t spell) {
            auto it = hasCache.find(spell);
            if (it == hasCache.end())
                it = hasCache.emplace(spell, has(spell)).first;
            return it->second;
        };
        for (CapRow const& r : t.rows)
        {
            if (r.classId != classId)
                continue;
            // a row of another tree says what a bot of that tree has: for this one it only tells what the bot has too many
            bool const own = r.spec == -1 || r.spec == tab;
            Chain& c = chains[r.chain];
            if (own && r.pool.Has(level) && r.rank >= c.expectedRank)
            {
                c.expectedRank = r.rank;
                c.expectedSpell = r.spell;
            }
            if (own && r.poolAny.Has(level))
                c.allowedRank = std::max(c.allowedRank, r.rank);
            if (own && r.viaModule && r.poolAny.Has(level) && !r.pool.Has(level))
                c.moduleRank = std::max(c.moduleRank, r.rank);
            if (own && r.player.Has(level))
                c.playerRank = std::max(c.playerRank, r.rank);
            if (!own && known(r.spell) && r.rank >= c.knownRank)
            {
                c.knownRank = r.rank;
                c.knownSpell = r.spell;
            }
            if (own && known(r.spell))
            {
                if (r.rank >= c.knownRank)
                {
                    c.knownRank = r.rank;
                    c.knownSpell = r.spell;
                }
                auto& b = bookRank[{r.category, r.chain}];
                if (r.rank >= b.first)
                    b = {r.rank, r.spell};
            }
        }
        SpellbookDiff out;
        for (auto const& [chain, c] : chains)
        {
            if (c.expectedRank && c.knownRank < c.expectedRank)
                out.missing.push_back(c.expectedSpell);
            if (c.knownRank && c.knownRank > c.allowedRank)
                (c.knownRank <= c.playerRank ? out.extraKnown : out.extra).push_back(c.knownSpell);
            else if (c.knownRank > c.expectedRank && c.knownRank <= c.moduleRank)
                out.extraKnown.push_back(c.knownSpell);  // what the level-up module gave on the way up
        }
        for (auto const& [key, b] : bookRank)
            out.book[key.first].push_back(b.second);
        for (auto& [category, spells] : out.book)
            std::sort(spells.begin(), spells.end());
        return out;
    }

    // The dump of a member's spellbook for the telemetry: a JSON object, the tree, a list of spell ids per category and the
    // differences (`missing`, `extra`) and `extra_known`.
    inline std::string SpellbookJson(SpellbookDiff const& d, int tab)
    {
        auto list = [](std::vector<uint32_t> const& v) {
            std::string s = "[";
            for (size_t i = 0; i < v.size(); ++i)
                s += (i ? "," : "") + std::to_string(v[i]);
            return s + "]";
        };
        std::string out = "{\"tab\":" + std::to_string(tab);
        for (auto const& [category, spells] : d.book)
            out += ",\"" + JsonEscape(category) + "\":" + list(spells);
        out += ",\"missing\":" + list(d.missing) + ",\"extra\":" + list(d.extra) + ",\"extra_known\":" + list(d.extraKnown) + "}";
        return out;
    }
}

#endif  // MOD_DUNGEONLEAD_CAPABILITY_H
