/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonExtraPack.h
 *
 * Which units of a fight belong to the pack that was pulled and which joined from another pack, and
 * why (docs/telemetry-schema-v2.md, "extra pack"). Telemetry only: nothing in the module decides by
 * it. Dependency-free, so tests/ can exercise it; the live side (the creatures around the opener)
 * is DungeonExtraPackLive.cpp.
 *
 * The pack is the chain of creature home positions (every link at most 10 yd, the core's family
 * assistance radius) that starts at the first unit of the fight, closed over the creatures that are
 * alive when the fight opens (also the ones that never join), plus the units of one formation. A
 * unit without a spawn is a summon of the fight. Every other unit is EXTRA, with the first reason
 * that fits, in this order:
 *
 *   patrol          its default movement is a waypoint path
 *   away_from_home  it was more than 20 yd from its home when it joined
 *   flee_help       a unit of the fight ran for help within 35 yd of its home in the 12 s before
 *   pull_in_range   joined with the first units (2.5 s) and the leader was within its aggro range
 *   pull_linked     joined with the first units, the leader was not (called by a pulled unit)
 *   in_range_late   joined later, the leader was within its aggro range from the start
 *   tank_moved_in   joined later, the leader was out of range at the start and in range since
 *   member_or_pet   joined later, leader never in range, its victim is a member that is not the tank
 *   call_chain      joined later, no one in range, a unit of the fight stands within 12 yd of its home
 *   unexplained     none of the above
 *
 * All state is bounded: kMaxNodes creatures in the closure, kMaxUnits tracked units, kMaxSamples
 * leader positions and kMaxFlees flee notes.
 */

#ifndef MOD_DUNGEONLEAD_EXTRAPACK_H
#define MOD_DUNGEONLEAD_EXTRAPACK_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace DungeonExtraPack
{
    constexpr float kChainYd = 10.0f;          // the core's family assistance radius
    constexpr float kAwayFromHomeYd = 20.0f;
    constexpr float kFleeRadiusYd = 35.0f;
    constexpr float kCallYd = 12.0f;
    constexpr float kAggroSlackYd = 3.0f;
    constexpr uint32_t kFleeWindowMs = 12000;
    constexpr uint32_t kPullWindowMs = 2500;   // joins this soon after the first unit came with the pull
    constexpr uint32_t kLeaderWindowMs = 4500;
    constexpr std::size_t kMaxNodes = 48;
    constexpr std::size_t kMaxUnits = 64;
    constexpr std::size_t kMaxSamples = 8;
    constexpr std::size_t kMaxFlees = 8;

    enum class Role : uint8_t
    {
        OwnPack,
        OwnSummon,
        Extra,
    };

    enum class Reason : uint8_t
    {
        None,
        Patrol,
        AwayFromHome,
        FleeHelp,
        PullInRange,
        PullLinked,
        InRangeLate,
        TankMovedIn,
        MemberOrPet,
        CallChain,
        Unexplained,
        Count
    };

    inline char const* RoleName(Role r)
    {
        return r == Role::OwnPack ? "own" : r == Role::OwnSummon ? "summon" : "extra";
    }

    inline char const* ReasonName(Reason r)
    {
        static char const* const names[] = {"",           "patrol",      "away_from_home", "flee_help",
                                            "pull_in_range", "pull_linked", "in_range_late", "tank_moved_in",
                                            "member_or_pet", "call_chain", "unexplained"};
        return static_cast<std::size_t>(r) < static_cast<std::size_t>(Reason::Count) ? names[static_cast<std::size_t>(r)] : "";
    }

    // A creature's home position and formation (0: none).
    struct Node
    {
        uint64_t id = 0;
        float x = 0, y = 0, z = 0;
        uint64_t formation = 0;
    };

    inline float Dist3(Node const& a, Node const& b)
    {
        float const dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    inline float Dist2(float ax, float ay, float bx, float by)
    {
        return std::hypot(ax - bx, ay - by);
    }

    // The detection range of a creature for a player: 20 yd plus the level difference, 5 to 45 yd.
    inline float AggroYd(uint32_t creatureLevel, uint32_t partyLevel)
    {
        float const r = 20.0f + float(int(creatureLevel) - int(partyLevel));
        return std::max(5.0f, std::min(45.0f, r));
    }

    // The ids of the chain that starts at `nodes[seed]`: a node joins when it is within kChainYd of a node
    // already in, or shares its formation. At most kMaxNodes nodes are looked at.
    inline std::vector<uint64_t> ChainClosure(std::vector<Node> const& nodes, std::size_t seed)
    {
        std::vector<uint64_t> out;
        std::size_t const n = std::min(nodes.size(), kMaxNodes);
        if (seed >= n)
            return out;
        std::vector<bool> in(n, false);
        std::vector<std::size_t> queue{seed};
        in[seed] = true;
        for (std::size_t q = 0; q < queue.size(); ++q)
        {
            Node const& a = nodes[queue[q]];
            out.push_back(a.id);
            for (std::size_t i = 0; i < n; ++i)
                if (!in[i] && (Dist3(a, nodes[i]) <= kChainYd || (a.formation && a.formation == nodes[i].formation)))
                {
                    in[i] = true;
                    queue.push_back(i);
                }
        }
        return out;
    }

    // What the live side knows when a unit joins the fight.
    struct JoinFacts
    {
        uint64_t id = 0;
        bool hasSpawn = false;       // false: a summon
        Node home;
        bool waypoint = false;       // the default movement is a waypoint path
        float fromHomeYd = 0;        // distance from its home position now
        uint32_t ms = 0;             // since the fight opened
        float aggroYd = 20;
        bool victimIsMember = false; // the unit's victim is a party member ...
        bool victimIsTank = false;   // ... and the tank
    };

    struct Verdict
    {
        Role role = Role::OwnPack;
        Reason reason = Reason::None;
    };

    struct Summary
    {
        uint32_t ownPack = 0;
        uint32_t ownSummons = 0;
        uint32_t extras = 0;
        uint32_t peakAlive = 0;
        int32_t firstExtraMs = -1;
        uint32_t byReason[static_cast<std::size_t>(Reason::Count)] = {};
    };

    class Tracker
    {
    public:
        void Reset() { *this = Tracker(); }

        // The fight opened with `opener` (an id in `nodes`): the chain of home positions that starts there is
        // the pack. `leaderX/Y` is the tank's position now.
        void Open(std::vector<Node> const& nodes, uint64_t openerId, float leaderX, float leaderY)
        {
            Reset();
            open_ = true;
            opener_ = openerId;
            for (std::size_t i = 0; i < nodes.size() && i < kMaxNodes; ++i)
                if (nodes[i].id == openerId)
                {
                    closure_ = ChainClosure(nodes, i);
                    break;
                }
            startX_ = leaderX;
            startY_ = leaderY;
            NoteLeader(0, leaderX, leaderY);
        }

        bool IsOpen() const { return open_; }

        void NoteLeader(uint32_t ms, float x, float y)
        {
            if (samples_.size() >= kMaxSamples)
                samples_.erase(samples_.begin());
            samples_.push_back({ms, x, y});
        }

        void NoteFlee(uint32_t ms, float x, float y)
        {
            if (flees_.size() >= kMaxFlees)
                flees_.erase(flees_.begin());
            flees_.push_back({ms, x, y});
        }

        Verdict Join(JoinFacts const& j)
        {
            Verdict v;
            if (!open_ || Known(j.id))
                return v;
            if (!j.hasSpawn)
                v.role = Role::OwnSummon;
            else if (j.id == opener_ || InClosure(j.id) || ChainsToOwn(j))
                v.role = Role::OwnPack;
            else
            {
                v.role = Role::Extra;
                v.reason = Why(j);
            }
            if (units_.size() < kMaxUnits)
                units_.push_back({j.id, j.home, j.hasSpawn && v.role == Role::OwnPack, true, v.role});
            ++alive_;
            summary_.peakAlive = std::max(summary_.peakAlive, alive_);
            if (v.role == Role::OwnPack)
                ++summary_.ownPack;
            else if (v.role == Role::OwnSummon)
                ++summary_.ownSummons;
            else
            {
                ++summary_.extras;
                ++summary_.byReason[static_cast<std::size_t>(v.reason)];
                if (summary_.firstExtraMs < 0)
                    summary_.firstExtraMs = int32_t(j.ms);
            }
            return v;
        }

        void NoteDeath(uint64_t id)
        {
            for (Unit& u : units_)
                if (u.id == id && u.alive)
                {
                    u.alive = false;
                    if (alive_)
                        --alive_;
                    return;
                }
        }

        Summary const& Totals() const { return summary_; }

        // The role the unit got when it joined (Join); false when it was never judged (not seen, or past the unit limit).
        bool RoleOf(uint64_t id, Role& role) const
        {
            for (Unit const& u : units_)
                if (u.id == id)
                {
                    role = u.role;
                    return true;
                }
            return false;
        }

        // How many of the fight's flee notes of the caller (DungeonLeadState::fleeReported) have been passed on.
        std::size_t FleeCursor() const { return fleeCursor_; }
        void SetFleeCursor(std::size_t n) { fleeCursor_ = n; }

    private:
        struct Sample { uint32_t ms; float x, y; };
        struct Unit { uint64_t id; Node home; bool ownPack; bool alive; Role role; };

        bool Known(uint64_t id) const
        {
            for (Unit const& u : units_)
                if (u.id == id)
                    return true;
            return false;
        }

        bool InClosure(uint64_t id) const { return std::find(closure_.begin(), closure_.end(), id) != closure_.end(); }

        // Not in the closure that was taken at the opening (a creature that came into the grid later, or past the
        // node limit): it still belongs when it chains to a unit that is already in the pack.
        bool ChainsToOwn(JoinFacts const& j) const
        {
            for (Unit const& u : units_)
                if (u.ownPack && (Dist3(u.home, j.home) <= kChainYd || (j.home.formation && j.home.formation == u.home.formation)))
                    return true;
            return false;
        }

        Reason Why(JoinFacts const& j) const
        {
            if (j.waypoint)
                return Reason::Patrol;
            if (j.fromHomeYd > kAwayFromHomeYd)
                return Reason::AwayFromHome;
            for (Flee const& f : flees_)
                if (f.ms <= j.ms && j.ms - f.ms <= kFleeWindowMs && Dist2(f.x, f.y, j.home.x, j.home.y) <= kFleeRadiusYd)
                    return Reason::FleeHelp;
            float const range = j.aggroYd + kAggroSlackYd;
            float const d0 = Dist2(startX_, startY_, j.home.x, j.home.y);
            if (j.ms <= kPullWindowMs)
                return d0 <= range ? Reason::PullInRange : Reason::PullLinked;
            float dj = d0;
            for (Sample const& s : samples_)
                if (s.ms <= j.ms && j.ms - s.ms <= kLeaderWindowMs)
                    dj = std::min(dj, Dist2(s.x, s.y, j.home.x, j.home.y));
            if (dj <= range)
                return d0 > range ? Reason::TankMovedIn : Reason::InRangeLate;
            if (j.victimIsMember && !j.victimIsTank)
                return Reason::MemberOrPet;
            for (Unit const& u : units_)
                if (Dist2(u.home.x, u.home.y, j.home.x, j.home.y) <= kCallYd)
                    return Reason::CallChain;
            return Reason::Unexplained;
        }

        struct Flee { uint32_t ms; float x, y; };
        bool open_ = false;
        uint64_t opener_ = 0;
        std::vector<uint64_t> closure_;
        float startX_ = 0, startY_ = 0;
        std::vector<Sample> samples_;
        std::vector<Flee> flees_;
        std::vector<Unit> units_;
        uint32_t alive_ = 0;
        std::size_t fleeCursor_ = 0;
        Summary summary_;
    };

    // {"patrol":2,"in_range_late":1}: the extras by reason, only the reasons that happened ("{}" for none).
    inline std::string ReasonsJson(Summary const& s)
    {
        std::string out = "{";
        for (std::size_t i = 1; i < static_cast<std::size_t>(Reason::Count); ++i)
            if (s.byReason[i])
            {
                if (out.size() > 1)
                    out += ",";
                out += "\"" + std::string(ReasonName(static_cast<Reason>(i))) + "\":" + std::to_string(s.byReason[i]);
            }
        return out + "}";
    }
}

#endif  // MOD_DUNGEONLEAD_EXTRAPACK_H
