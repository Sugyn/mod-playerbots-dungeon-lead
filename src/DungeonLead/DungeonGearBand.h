/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonGearBand.h
 *
 * The party fit of a validation run: the level tiers of a dungeon, the gear band of a tier (data/gear_bands.tsv, written
 * by tools/gen_gear_bands.py), the outfit of a class and role from it, valid random party compositions, and the check
 * whether a member fits its tier. Dependency-free, so tests/ can exercise it; the live side (DungeonTestBotPool.cpp,
 * DungeonLeadActions.cpp, DungeonValidationCampaign.cpp) reads the facts off the players and hands them here.
 */

#ifndef MOD_DUNGEONLEAD_GEARBAND_H
#define MOD_DUNGEONLEAD_GEARBAND_H

#include "DungeonGearSummary.h"
#include "DungeonTelemetryV2.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace DungeonLeadKernel
{
    // ---- level tiers --------------------------------------------------------------------------------------------
    // ValidationLevelTiers: "15,20,25", or "min,mid,max" for the lowest, the middle and the highest level the dungeon
    // finder admits (the dungeon's own range), or a mix; "min+2" is two levels above the lowest. A level outside the dungeon's range is not a tier of it (the
    // finder would refuse the party) and counts in `bad`; so does an entry that is none of these. Order is kept, a
    // level named twice counts once.
    inline std::vector<uint32_t> ParseLevelTiers(std::string_view text, uint32_t minLevel, uint32_t maxLevel,
                                                 uint32_t* bad = nullptr)
    {
        std::vector<uint32_t> tiers;
        uint32_t invalid = 0;
        size_t i = 0;
        while (i < text.size())
        {
            while (i < text.size() && (text[i] == ' ' || text[i] == ',' || text[i] == '\t'))
                ++i;
            size_t const start = i;
            while (i < text.size() && text[i] != ' ' && text[i] != ',' && text[i] != '\t')
                ++i;
            std::string_view const tok = text.substr(start, i - start);
            if (tok.empty())
                continue;
            uint32_t level = 0;
            if (tok == "min")
                level = minLevel;
            else if (tok == "mid")
                level = (minLevel + maxLevel) / 2;
            else if (tok == "max")
                level = maxLevel;
            else if (tok.size() >= 5 && tok.size() <= 6 && tok.substr(0, 4) == "min+" &&
                     std::all_of(tok.begin() + 4, tok.end(), [](char c) { return c >= '0' && c <= '9'; }))
                level = minLevel + uint32_t(std::atoi(std::string(tok.substr(4)).c_str()));
            else if (tok.size() <= 3 && std::all_of(tok.begin(), tok.end(), [](char c) { return c >= '0' && c <= '9'; }))
                level = uint32_t(std::atoi(std::string(tok).c_str()));
            if (level < minLevel || level > maxLevel || level == 0)
            {
                ++invalid;
                continue;
            }
            if (std::find(tiers.begin(), tiers.end(), level) == tiers.end())
                tiers.push_back(level);
        }
        if (bad)
            *bad = invalid;
        return tiers;
    }

    // The tier of one run: the run's turn (its pass number, shifted by the dungeon's place in the campaign's list, as
    // the party of the set is) over the `slotCount` parties of the set, so that over passes every party meets every
    // tier equally often whatever the sizes (a set of four and two tiers does not tie a party to a tier). 0 = no tiers.
    inline uint32_t TierForRun(std::vector<uint32_t> const& tiers, uint32_t slotCount, uint32_t pass,
                               uint32_t dungeonIndex)
    {
        if (tiers.empty())
            return 0;
        uint32_t const turn = (pass ? pass - 1 : 0) + dungeonIndex;
        return tiers[(turn / (slotCount ? slotCount : 1)) % tiers.size()];
    }

    // ---- the band file -----------------------------------------------------------------------------------------
    enum class BandRole : uint8_t { Tank, Healer, Melee, Caster, Hunter, Count };

    inline char const* BandRoleName(BandRole r)
    {
        static char const* const names[] = {"tank", "healer", "melee", "caster", "hunter"};
        return r < BandRole::Count ? names[uint8_t(r)] : "?";
    }

    inline bool BandRoleFromName(std::string_view s, BandRole& out)
    {
        for (uint8_t i = 0; i < uint8_t(BandRole::Count); ++i)
            if (s == BandRoleName(BandRole(i)))
            {
                out = BandRole(i);
                return true;
            }
        return false;
    }

    // The gear role of a class that is a tank or a healer by its spec (PlayerbotAI::IsTank / IsHeal with bySpec), or by
    // the talent tab (AiFactory::GetPlayerSpecTab) for a damage dealer: melee for a warrior, rogue, death knight, a
    // Retribution paladin, an Enhancement shaman and a Feral druid that is not a bear; the hunter its own; every other
    // damage dealer a caster (what PlayerbotAI::IsRanged says of a priest, mage, warlock, Elemental shaman, Balance druid).
    inline BandRole BandRoleFor(uint8_t classId, int tab, bool tanking, bool healing)
    {
        if (tanking)
            return BandRole::Tank;
        if (healing)
            return BandRole::Healer;
        switch (classId)
        {
            case 3:
                return BandRole::Hunter;
            case 1:
            case 4:
            case 6:
                return BandRole::Melee;
            case 2:
                return tab == 2 ? BandRole::Melee : BandRole::Caster;
            case 7:
                return tab == 1 ? BandRole::Melee : BandRole::Caster;
            case 11:
                return tab == 1 ? BandRole::Melee : BandRole::Caster;
            default:
                return BandRole::Caster;
        }
    }

    inline uint8_t BandClassFromName(std::string_view s)
    {
        static std::pair<char const*, uint8_t> const names[] = {
            {"warrior", 1}, {"paladin", 2}, {"hunter", 3}, {"rogue", 4}, {"priest", 5}, {"death_knight", 6},
            {"shaman", 7}, {"mage", 8}, {"warlock", 9}, {"druid", 11}};
        for (auto const& n : names)
            if (s == n.first)
                return n.second;
        return 0;
    }

    // The core's equipment slot index of a slot name of the file; finger and trinket are the first of the two.
    inline int BandSlotIndex(std::string_view s)
    {
        static std::pair<char const*, int> const slots[] = {
            {"head", 0}, {"neck", 1}, {"shoulder", 2}, {"chest", 4}, {"waist", 5}, {"legs", 6}, {"feet", 7},
            {"wrist", 8}, {"hands", 9}, {"finger", 10}, {"trinket", 12}, {"back", 14}, {"mainhand", 15},
            {"offhand", 16}, {"ranged", 17}};
        for (auto const& sl : slots)
            if (s == sl.first)
                return sl.second;
        return -1;
    }

    struct BandRow
    {
        uint32_t item = 0;
        int slot = -1;         // equipment slot of the core; a second finger or trinket is slot + 1 (see OutfitFor)
        uint32_t rank = 0;
        bool pick = false;     // part of the outfit
        uint32_t itemLevel = 0;
        uint32_t reqLevel = 0;
        uint8_t quality = 0;
        std::string name;
        std::string source;    // quest, craft, loot
        double score = 0.0;
    };

    struct BandTier
    {
        uint32_t level = 0;
        uint32_t ilvlLo = 0;
        uint32_t ilvlHi = 0;
        uint32_t maxBlue = 0;   // most slots with a blue (quality 3) item
        uint32_t minItems = 0;  // fewest slots filled (the shirt and the tabard do not count)
    };

    struct GearBands
    {
        std::map<uint32_t, BandTier> tiers;
        // (tier level, class id, role) -> rows in the order of the file
        std::map<std::tuple<uint32_t, uint8_t, uint8_t>, std::vector<BandRow>> rows;
        std::map<uint32_t, std::set<uint32_t>> items;  // tier level -> every item of the tier's band (any class and role)

        bool Empty() const { return tiers.empty() || rows.empty(); }
        BandTier const* Tier(uint32_t level) const
        {
            auto const it = tiers.find(level);
            return it == tiers.end() ? nullptr : &it->second;
        }
    };

    inline std::vector<std::string_view> SplitTabs(std::string_view line)
    {
        std::vector<std::string_view> out;
        size_t start = 0;
        while (true)
        {
            size_t const tab = line.find('\t', start);
            if (tab == std::string_view::npos)
            {
                out.push_back(line.substr(start));
                break;
            }
            out.push_back(line.substr(start, tab - start));
            start = tab + 1;
        }
        return out;
    }

    inline uint32_t BandNumber(std::string_view s)
    {
        uint32_t v = 0;
        for (char c : s)
        {
            if (c < '0' || c > '9')
                return 0;
            v = v * 10 + uint32_t(c - '0');
        }
        return v;
    }

    // data/gear_bands.tsv: `#tier<TAB>level<TAB>ilvl lo<TAB>ilvl hi<TAB>max blue<TAB>min items` lines, other `#` lines
    // are comments, then a header line and one row per candidate (columns in the order tools/gen_gear_bands.py writes:
    // class, role, tier, slot, rank, pick, item, name, ilvl, req, quality, source, from, score). A line that cannot be
    // read is counted in `bad` and left out; a tier line without a row is dropped; a file without a tier or a row is Empty().
    inline GearBands ParseGearBands(std::string_view text, uint32_t* bad = nullptr)
    {
        GearBands out;
        uint32_t invalid = 0;
        size_t pos = 0;
        bool header = false;
        while (pos < text.size())
        {
            size_t end = text.find('\n', pos);
            if (end == std::string_view::npos)
                end = text.size();
            std::string_view line = text.substr(pos, end - pos);
            pos = end + 1;
            if (!line.empty() && line.back() == '\r')
                line.remove_suffix(1);
            if (line.empty())
                continue;
            if (line[0] == '#')
            {
                if (line.substr(0, 6) == "#tier\t")
                {
                    auto const f = SplitTabs(line);
                    BandTier t;
                    if (f.size() >= 6)
                    {
                        t.level = BandNumber(f[1]);
                        t.ilvlLo = BandNumber(f[2]);
                        t.ilvlHi = BandNumber(f[3]);
                        t.maxBlue = BandNumber(f[4]);
                        t.minItems = BandNumber(f[5]);
                    }
                    if (t.level && t.ilvlHi >= t.ilvlLo)
                        out.tiers[t.level] = t;
                    else
                        ++invalid;
                }
                continue;
            }
            if (!header)
            {
                header = true;  // the column names
                continue;
            }
            auto const f = SplitTabs(line);
            if (f.size() < 14)
            {
                ++invalid;
                continue;
            }
            uint8_t const cls = BandClassFromName(f[0]);
            BandRole role = BandRole::Tank;
            uint32_t const tier = BandNumber(f[2]);
            int const slot = BandSlotIndex(f[3]);
            BandRow row;
            row.item = BandNumber(f[6]);
            if (!cls || !BandRoleFromName(f[1], role) || !tier || slot < 0 || !row.item)
            {
                ++invalid;
                continue;
            }
            row.slot = slot;
            row.rank = BandNumber(f[4]);
            row.pick = f[5] == "1";
            row.name = std::string(f[7]);
            row.itemLevel = BandNumber(f[8]);
            row.reqLevel = BandNumber(f[9]);
            row.quality = uint8_t(BandNumber(f[10]));
            row.source = std::string(f[11]);
            row.score = std::atof(std::string(f[13]).c_str());
            out.rows[{tier, cls, uint8_t(role)}].push_back(row);
            out.items[tier].insert(row.item);
        }
        // a tier line without a row names no band
        for (auto it = out.tiers.begin(); it != out.tiers.end();)
            it = out.items.count(it->first) ? std::next(it) : out.tiers.erase(it);
        if (bad)
            *bad = invalid;
        return out;
    }

    // One piece of an outfit: the item and the equipment slot it goes in.
    struct OutfitPiece
    {
        uint32_t item;
        int slot;
        uint32_t itemLevel;
        uint32_t reqLevel;
        uint8_t quality;
    };

    // The outfit of a class and role at a tier for a character of `level`: the rows marked as the outfit, whose
    // required level the character has and whose quality is green or blue; the second ring and the second trinket go in
    // the slot after the first. A slot filled twice (a rank beyond the count of the slot) is left out. Empty when the
    // file has no rows for it.
    inline std::vector<OutfitPiece> OutfitFor(GearBands const& bands, uint8_t classId, BandRole role, uint32_t tier,
                                              uint32_t level)
    {
        std::vector<OutfitPiece> out;
        auto const it = bands.rows.find({tier, classId, uint8_t(role)});
        if (it == bands.rows.end())
            return out;
        std::map<int, int> used;  // slot -> pieces so far
        std::set<uint32_t> seen;
        for (BandRow const& r : it->second)
        {
            if (!r.pick || r.reqLevel > level || r.quality < 2 || r.quality > 3 || seen.count(r.item))
                continue;
            bool const pair = r.slot == 10 || r.slot == 12;
            int const nth = used[r.slot];
            if (nth >= (pair ? 2 : 1))
                continue;
            ++used[r.slot];
            seen.insert(r.item);
            out.push_back({r.item, r.slot + nth, r.itemLevel, r.reqLevel, r.quality});
        }
        return out;
    }

    // ---- party fit -----------------------------------------------------------------------------------------------
    // What a member is, as numbers: the level and what it wears (SummarizeGear: item level average, quality counts),
    // the highest required level over its equipment and, when the band file is in use, how many items of its equipment
    // are in no row of the tier's band (-1 = not asked).
    struct FitFacts
    {
        uint32_t level = 0;
        GearSummary gear;
        uint32_t maxReqLevel = 0;
        int offBand = -1;
        int spellbook = -1;  // how many spells of its spellbook differ from the capability table (-1 = not asked)
    };

    // Why a member does not fit its tier, as short words for the log and the telemetry:
    //   level       it is not at the tier's level
    //   req_level   an item needs more than its level
    //   epic        an epic or better item (heirlooms and the like count too)
    //   blue        more blue items than the band allows
    //   quality     fewer than half of its items are green or blue
    //   item_level  the average item level is outside the band
    //   items       fewer slots filled than the band's least
    //   off_band    an item that no row of the band names
    //   spellbook   the spellbook differs from the capability table for the member's class, tree and level
    // `tier` is null when the file has no band for the level: the member then cannot fit.
    inline std::vector<std::string> FitReasons(FitFacts const& f, uint32_t tierLevel, BandTier const* tier)
    {
        std::vector<std::string> out;
        if (f.level != tierLevel)
            out.push_back("level");
        if (f.spellbook > 0)
            out.push_back("spellbook");
        if (!tier)
        {
            out.push_back("no_band");
            return out;
        }
        if (f.maxReqLevel > f.level)
            out.push_back("req_level");
        if (f.gear.epic + f.gear.higher > 0)
            out.push_back("epic");
        if (f.gear.rare > tier->maxBlue)
            out.push_back("blue");
        if (f.gear.items && (f.gear.uncommon + f.gear.rare) * 2 < f.gear.items)
            out.push_back("quality");
        if (f.gear.items && (f.gear.avgItemLevel + 1e-9 < double(tier->ilvlLo) || f.gear.avgItemLevel > double(tier->ilvlHi) + 1e-9))
            out.push_back("item_level");
        if (f.gear.items < tier->minItems)
            out.push_back("items");
        if (f.offBand > 0)
            out.push_back("off_band");
        return out;
    }

    inline bool Fits(FitFacts const& f, uint32_t tierLevel, BandTier const* tier)
    {
        return FitReasons(f, tierLevel, tier).empty();
    }

    // ---- random party compositions -------------------------------------------------------------------------------
    // A seat a generated party can have: the role, the class (SharedDefines.h id), the premade spec index of the
    // seat (kKeepSpec: the randomizer's, for a class every spec of which deals damage) and the lowest level at which the
    // class and spec can fill it. The facts are those mod-playerbots reads (PlayerbotAI::IsTank, IsHeal, IsDps, by the
    // talent tab) and the pool's own limits:
    //   tanks    Protection warrior (Defensive Stance and Taunt from 10), Protection paladin (Righteous Fury and Hand of
    //            Reckoning from 16, the trainers' level), a bear (Bear Form and Growl from 10), a Blood death knight (55)
    //   healers  Holy priest, Holy paladin, Restoration shaman and druid (their healing spells come with the first
    //            levels; totems and the heal rotations are in use from 10)
    //   damage   Arms and Fury warrior, Retribution paladin, hunter, rogue, Shadow priest, Enhancement shaman, mage,
    //            warlock, Balance druid, Unholy death knight (55); no Feral druid as a damage dealer: below 20 there is
    //            no cat form and above it the premade build has Thick Hide, so mod-playerbots plays a bear
    // Only the specs the party set already uses are listed: their premade talent links are known to be configured (a
    // spec without a link applies no talents and the pool refuses the bot).
    struct MixSeat
    {
        uint8_t role;      // 0 tank, 1 healer, 2 damage
        uint8_t classId;
        int specNo;
        uint32_t minLevel;
    };

    constexpr int kMixKeepSpec = -1;

    inline std::vector<MixSeat> const& MixCatalog()
    {
        static std::vector<MixSeat> const catalog = {
            {0, 1, 2, 10},  {0, 2, 1, 16},  {0, 11, 1, 10}, {0, 6, 0, 55},
            {1, 5, 1, 10},  {1, 2, 0, 10},  {1, 7, 2, 10},  {1, 11, 2, 10},
            {2, 1, 0, 10},  {2, 1, 1, 10},  {2, 2, 2, 10},  {2, 3, kMixKeepSpec, 10}, {2, 4, kMixKeepSpec, 10},
            {2, 5, 2, 10},  {2, 7, 1, 10},  {2, 8, kMixKeepSpec, 10}, {2, 9, kMixKeepSpec, 10},
            {2, 11, 0, 10}, {2, 6, 2, 55},
        };
        return catalog;
    }

    inline uint32_t MixNext(uint64_t& state)
    {
        // splitmix64: the same sequence on every platform, no library generator
        state += 0x9e3779b97f4a7c15ULL;
        uint64_t z = state;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return uint32_t((z ^ (z >> 31)) >> 16);
    }

    // The seed of a run's composition: a function of the campaign's seed, the dungeon's place in the list and the run's
    // pass alone (no order in which runs end, and no retry, changes it).
    inline uint64_t MixSeed(uint32_t baseSeed, uint32_t dungeonIndex, uint32_t pass)
    {
        return (uint64_t(baseSeed) << 40) ^ (uint64_t(dungeonIndex) << 20) ^ uint64_t(pass) * 0x2545f4914f6cdd1dULL;
    }

    // Whether a run takes a generated composition: `percent` of the runs do (0 = none, 100 = all), decided by the seed.
    inline bool MixRun(uint32_t percent, uint64_t seed)
    {
        if (percent == 0)
            return false;
        if (percent >= 100)
            return true;
        uint64_t s = seed ^ 0x51ed270b0b0f2d3dULL;
        return MixNext(s) % 100 < percent;
    }

    struct MixedSeat
    {
        uint8_t role;
        uint8_t classId;
        int specNo;
    };

    // A valid composition for a character level: one tank, one healer and three damage dealers, tank first, from the
    // seats that can be filled at the level, with at most two of one class and no damage seat twice (class and spec).
    // Deterministic for a seed.
    inline std::vector<MixedSeat> MixComposition(uint64_t seed, uint32_t level)
    {
        std::vector<MixSeat> byRole[3];
        for (MixSeat const& s : MixCatalog())
            if (s.minLevel <= level)
                byRole[s.role].push_back(s);
        std::vector<MixedSeat> out;
        if (byRole[0].empty() || byRole[1].empty() || byRole[2].size() < 3)
            return out;
        uint64_t state = seed;
        std::map<uint8_t, int> perClass;
        auto take = [&](MixSeat const& s) {
            out.push_back({s.role, s.classId, s.specNo});
            ++perClass[s.classId];
        };
        take(byRole[0][MixNext(state) % byRole[0].size()]);
        take(byRole[1][MixNext(state) % byRole[1].size()]);
        std::set<std::pair<uint8_t, int>> used;
        while (out.size() < 5)
        {
            std::vector<MixSeat> open;
            for (MixSeat const& s : byRole[2])
                if (perClass[s.classId] < 2 && !used.count({s.classId, s.specNo}))
                    open.push_back(s);
            if (open.empty())
                return {};
            MixSeat const& s = open[MixNext(state) % open.size()];
            used.insert({s.classId, s.specNo});
            take(s);
        }
        return out;
    }

    // A short stable name of a composition for `party_id` and the scenario: "MX" and the hash of its seats, so equal
    // compositions pool together. FNV-1a over class and spec of each seat in order.
    inline std::string MixPartyId(std::vector<MixedSeat> const& seats)
    {
        uint32_t h = 2166136261u;
        auto mixIn = [&](uint32_t v) {
            h ^= v;
            h *= 16777619u;
        };
        for (MixedSeat const& s : seats)
        {
            mixIn(s.role);
            mixIn(s.classId);
            mixIn(uint32_t(s.specNo + 1));
        }
        static char const hex[] = "0123456789abcdef";
        std::string out = "MX";
        for (int shift = 20; shift >= 0; shift -= 4)
            out += hex[(h >> shift) & 15];
        return out;
    }

    // ---- telemetry fields -------------------------------------------------------------------------------------------
    // The party fit fields join a record only when a party fit setting is on (or, for a session's start event, when the
    // run is held to a tier), so that with every setting off the records are what they always were.
    inline bool PartyFitOn(std::string const& levelTiers, uint32_t partyMix, bool gearBands, bool fitCheck)
    {
        return !levelTiers.empty() || partyMix > 0 || gearBands || fitCheck;
    }

    // The `start` event's tier and fit: only for a run with a tier or a fit record (`fitJson` empty = none).
    inline JsonLine& AddStartFit(JsonLine& line, uint32_t tier, std::string const& fitJson)
    {
        if (tier || !fitJson.empty())
        {
            line.Num("tier", tier);
            line.Raw("fit", fitJson.empty() ? std::string("null") : fitJson);
        }
        return line;
    }

    // The campaign's `campaign_started` fields.
    inline JsonLine& AddCampaignFit(JsonLine& line, bool on, std::string const& levelTiers, uint32_t partyMix,
                                    uint32_t partyMixSeed, bool gearBands, bool fitCheck)
    {
        if (on)
        {
            line.Str("level_tiers", levelTiers).Num("party_mix", partyMix).Num("party_mix_seed", partyMixSeed);
            line.Bool("gear_bands", gearBands).Bool("fit_check", fitCheck);
        }
        return line;
    }

    // The campaign's `run_result` fields.
    inline JsonLine& AddResultFit(JsonLine& line, bool on, uint32_t level, uint32_t tier)
    {
        if (on)
            line.Num("level", level).Num("tier", tier);
        return line;
    }
}

#endif  // MOD_DUNGEONLEAD_GEARBAND_H
