/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonPrePull.h
 *
 * The decision before a pull order: what the pull would bring, and whether to give the order now
 * (docs/architecture.md, "Before the pull"). Dependency-free, so tests/ can exercise it; the live side
 * (the creatures around the pull target, the leader's position) is DungeonPrePullLive.cpp, the caller
 * DungeonPullController.cpp.
 *
 * A pack is the row's own units plus the chain of creatures that stand within the family assistance radius of
 * each other, from the pull target (a creature joins the chain the way the core's call for help would take it: the
 * same faction, one that answers calls). A JOINER is a creature outside the pack that would join the fight, with the
 * first cause that fits (what the core asks of it, Creature::CanStartAttack and Creature::CanAssistTo):
 *
 *   aggro    hostile to the leader, react state aggressive, not held (stunned, asleep, ...), the height difference
 *            within what it attacks across (3 yd unless it flies), its detection range (Creature::GetAggroRange
 *            for the leader, the server's aggro rate included) plus a slack reaches the spot the pull is made
 *            from, and it has sight of the spot
 *   assist   the same faction as a unit of the pack, or of a joiner already counted (up to kAssistDepth links),
 *            one that answers calls, within the assistance radius of it and in sight of it: a unit that is
 *            pulled calls for help there
 *   patrol   it walks a waypoint path: the way it takes within kPatrolLookMs (the next nodes of the path, with
 *            their delays and speeds) comes within the reach of the aggro or the assist test; where its path is
 *            not known, only a unit that stands within the assistance radius plus its walk of a unit of the pack
 *            and has sight of it
 *   passing  the pull target itself walks a waypoint path (a patrol that is pulled when it comes by): a creature that
 *            stands still and is no part of its formation or of the row is no part of the pack, however near the patrol
 *            passes it. It joins when the patrol is within the assistance radius of it at the time the shot lands
 *            (kShotFromMs to kShotToMs from now), with the units its own call takes. Counted as a patrol joiner: the
 *            wait lets the patrol walk on to where it is alone
 *
 * A patrol that is pulled from a stand spot and walks out of the pull range before the shot lands is waited for too
 * (LeavesReach): the leader would follow it off the spot, into what the patrol passes on its way.
 *
 * The decision acts when there is at least one joiner and the pack plus the joiners is above maxUnits; a pack that
 * is above it on its own is pulled as before (crowd control is for that). It never skips or fails a row: every
 * branch has a bound and the end of a bound is PullAnyway (the order as it is given without the decision).
 */

#ifndef MOD_DUNGEONLEAD_PREPULL_H
#define MOD_DUNGEONLEAD_PREPULL_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <vector>

namespace DungeonPrePull
{
    constexpr uint32_t kOff = 0;
    constexpr uint32_t kHeroic = 1;
    constexpr uint32_t kAll = 2;

    constexpr uint32_t kMaxUnitsDefault = 4;     // units alive at once that a party of five takes on without crowd control
    constexpr uint32_t kMaxUnitsMax = 20;
    constexpr float kAggroSlackDefaultYd = 3.0f;
    constexpr float kAggroSlackMaxYd = 15.0f;
    constexpr float kBackMaxDefaultYd = 20.0f;   // the longest walk to a spot to pull from
    constexpr float kBackMaxMaxYd = 40.0f;
    constexpr uint32_t kWaitMaxDefaultSeconds = 20;
    constexpr uint32_t kWaitMaxMaxSeconds = 120;
    constexpr uint32_t kBudgetDefaultSeconds = 30;
    constexpr uint32_t kBudgetMaxSeconds = 300;
    constexpr uint32_t kBackWalkMaxMs = 15000;   // a walk to the spot that is not there by now is over
    constexpr uint32_t kBackMaxMoves = 1;        // spots a row may be moved to per round
    constexpr uint32_t kPatrolLookMs = 8000;     // how far ahead a patrol is looked at
    constexpr float kAssistYd = 10.0f;           // the core's family assistance radius
    constexpr uint32_t kAssistDepth = 3;
    constexpr uint32_t kShotFromMs = 2000;       // from the decision to the order (the mark is set in between)
    constexpr uint32_t kShotToMs = 4000;         // ... and to the hit at the latest
    constexpr uint32_t kShotStepMs = 500;
    constexpr uint32_t kFactsEveryMs = 1000;     // the facts of a leader are read at most this often
    constexpr std::size_t kMaxCands = 64;
    constexpr std::size_t kMaxIds = 8;           // joiners named in the record
    constexpr float kSpotReachedYd = 2.5f;

    inline bool Covers(uint32_t mode, bool heroicMap)
    {
        return mode >= kAll || (mode == kHeroic && heroicMap);
    }

    struct Pt
    {
        float x = 0, y = 0, z = 0;
    };

    inline float Dist3(Pt const& a, Pt const& b)
    {
        float const dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    constexpr std::size_t kPatrolPoints = 10;    // points of a predicted way

    // A creature that is looked at. `aggroYd` is Creature::GetAggroRange for the leader (what the core tests).
    struct Cand
    {
        uint64_t id = 0;
        Pt pos;
        float aggroYd = 0;
        bool patrol = false;       // its movement is a waypoint path (or it follows one that is)
        float speedYdPerS = 0;     // its walking speed
        uint64_t formation = 0;
        bool inPack = false;       // a unit of the row's own pack: always of the pack, never a joiner
        bool aggressive = true;    // hostile to the leader, react state aggressive, not civilian: can start an attack
        float zReachYd = 1e9f;     // the height difference it attacks across (a flier has no limit)
        bool calls = true;         // it calls for help when it fights
        bool answers = true;       // it answers a call for help (Creature::CanAssistTo without the caller)
        uint32_t faction = 0;      // calls are answered by the same faction
        bool held = false;         // stunned, asleep, ...: it takes no part now
        bool pathKnown = false;    // `path` is the way it takes within kPatrolLookMs (a waypoint walker)
        std::vector<Pt> path;      // its position now, then the points of its way
        std::vector<Pt> atShot;    // a waypoint walker whose way is known: where it is from kShotFromMs to kShotToMs
    };

    // The point of the segment a-b nearest to p.
    inline Pt ClosestOnSegment(Pt const& p, Pt const& a, Pt const& b)
    {
        float const abx = b.x - a.x, aby = b.y - a.y, abz = b.z - a.z;
        float const len2 = abx * abx + aby * aby + abz * abz;
        if (len2 <= 1e-6f)
            return a;
        float t = ((p.x - a.x) * abx + (p.y - a.y) * aby + (p.z - a.z) * abz) / len2;
        t = std::max(0.0f, std::min(1.0f, t));
        return Pt{a.x + abx * t, a.y + aby * t, a.z + abz * t};
    }

    // A node of a waypoint path a patrol is going to: where, the delay there, the speed it is walked to at.
    struct WpNode
    {
        Pt pos;
        uint32_t delayMs = 0;
        float speedYdPerS = 0;
    };

    // Where a creature that is at `from` goes within `lookMs`: `from`, the nodes it reaches, and the point it is at
    // when the time is up. A node's delay is spent there. A leg with no speed is not walked.
    inline std::vector<Pt> PatrolTrack(Pt const& from, std::vector<WpNode> const& next, uint32_t lookMs)
    {
        std::vector<Pt> out{from};
        float left = float(lookMs) / 1000.0f;
        Pt cur = from;
        for (WpNode const& n : next)
        {
            if (out.size() >= kPatrolPoints || left <= 0.0f || n.speedYdPerS <= 0.01f)
                break;
            float const t = Dist3(cur, n.pos) / n.speedYdPerS;
            if (t >= left)
            {
                float const f = left / t;
                out.push_back(Pt{cur.x + (n.pos.x - cur.x) * f, cur.y + (n.pos.y - cur.y) * f, cur.z + (n.pos.z - cur.z) * f});
                break;
            }
            left -= t;
            out.push_back(n.pos);
            cur = n.pos;
            left -= float(n.delayMs) / 1000.0f;
        }
        return out;
    }

    // Where that creature is from kShotFromMs to kShotToMs, in steps of kShotStepMs.
    inline std::vector<Pt> ShotPlaces(Pt const& from, std::vector<WpNode> const& next)
    {
        std::vector<Pt> out;
        for (uint32_t ms = kShotFromMs; ms <= kShotToMs; ms += kShotStepMs)
            out.push_back(PatrolTrack(from, next, ms).back());
        return out;
    }

    // Whether the pull target is out of `reachYd` of the spot at any time from the order to the hit. Never for a target
    // that stands still or whose way is not known.
    inline bool LeavesReach(Cand const& target, Pt const& spot, float reachYd)
    {
        for (Pt const& at : target.atShot)
            if (Dist3(at, spot) > reachYd)
                return true;
        return false;
    }

    struct Policy
    {
        uint32_t maxUnits = kMaxUnitsDefault;
        float aggroSlackYd = kAggroSlackDefaultYd;
        float backMaxYd = kBackMaxDefaultYd;
        uint32_t waitMaxMs = kWaitMaxDefaultSeconds * 1000;
        uint32_t budgetMs = kBudgetDefaultSeconds * 1000;
    };

    // Sight between two points (eye heights are the caller's).
    using SightFn = std::function<bool(Pt const&, Pt const&)>;

    struct Count
    {
        uint32_t pack = 0;       // creatures of the chain, the pull target included
        uint32_t aggro = 0;
        uint32_t assist = 0;
        uint32_t patrol = 0;
        std::vector<uint64_t> ids;  // the joiners, at most kMaxIds, aggro first
        uint32_t Static() const { return aggro + assist; }
        uint32_t Joiners() const { return aggro + assist + patrol; }
    };

    // `a` calls for help and `u` answers it: the same faction, and one that answers (Creature::CanAssistTo).
    inline bool CanCall(Cand const& a, Cand const& u)
    {
        return a.calls && u.answers && a.faction == u.faction;
    }

    // The pack of the pull target (`cands[target]`, one of `cands`): the units that are the row's own, and the chain
    // of units that a call for help from one in it would take, within kAssistYd, and the units of one formation.
    // Returns the indexes.
    inline std::vector<std::size_t> PackChain(std::vector<Cand> const& cands, std::size_t target)
    {
        std::vector<std::size_t> out;
        std::size_t const n = std::min(cands.size(), kMaxCands);
        if (target >= n)
            return out;
        std::vector<bool> in(n, false);
        bool const passing = !cands[target].atShot.empty();
        out.push_back(target);
        in[target] = true;
        for (std::size_t i = 0; i < n; ++i)
            if (!in[i] && cands[i].inPack)
            {
                in[i] = true;
                out.push_back(i);
            }
        for (std::size_t q = 0; q < out.size(); ++q)
        {
            Cand const& a = cands[out[q]];
            for (std::size_t i = 0; i < n; ++i)
                if (!in[i] && ((a.formation && a.formation == cands[i].formation) ||
                               ((!passing || cands[i].patrol) && Dist3(a.pos, cands[i].pos) <= kAssistYd && CanCall(a, cands[i]))))
                {
                    in[i] = true;
                    out.push_back(i);
                }
        }
        return out;
    }

    // Whether `u`, standing at `from`, starts an attack on something at `at` (Creature::CanStartAttack: the state, the
    // height, the detection range with the slack, sight).
    inline bool WouldAggro(Cand const& u, Pt const& from, Pt const& at, Policy const& policy, SightFn const& sight)
    {
        return u.aggressive && !u.held && std::fabs(from.z - at.z) <= u.zReachYd &&
               Dist3(from, at) <= u.aggroYd + policy.aggroSlackYd && sight(from, at);
    }

    // What a pull from `spot` would bring besides the pack of `cands[target]`. Creatures that cannot take part
    // (dead, in combat already, unattackable, a critter) are left out of `cands` by the caller.
    inline Count CountJoiners(std::vector<Cand> const& cands, std::size_t target, Pt const& spot, Policy const& policy,
                              SightFn const& sight)
    {
        Count c;
        std::size_t const n = std::min(cands.size(), kMaxCands);
        std::vector<std::size_t> const chain = PackChain(cands, target);
        c.pack = uint32_t(chain.size());
        if (chain.empty())
            return c;
        // 0 = free, 1 = pack, 2 = joiner
        std::vector<uint8_t> mark(n, 0);
        for (std::size_t i : chain)
            mark[i] = 1;
        std::vector<std::size_t> callers;   // units whose call for help is looked at
        bool const passing = !cands[target].atShot.empty();
        for (std::size_t i : chain)
            if (cands[i].calls && !(passing && !cands[i].atShot.empty()))   // (a passing unit calls from where it will be)
                callers.push_back(i);
        auto name = [&](std::size_t i)
        {
            if (c.ids.size() < kMaxIds)
                c.ids.push_back(cands[i].id);
        };
        // passing: a group that stands where the patrol is when the shot lands
        if (passing)
        {
            std::vector<std::size_t> reached;
            for (std::size_t i = 0; i < n; ++i)
            {
                if (mark[i] || cands[i].patrol || cands[i].held)
                    continue;
                bool near = false;
                for (std::size_t f = 0; f < chain.size() && !near; ++f)
                    if (CanCall(cands[chain[f]], cands[i]))
                        for (Pt const& at : cands[chain[f]].atShot)
                            if (Dist3(at, cands[i].pos) <= kAssistYd && sight(at, cands[i].pos))
                            {
                                near = true;
                                break;
                            }
                if (near)
                    reached.push_back(i);
            }
            for (std::size_t i : reached)
                mark[i] = 2;
            for (std::size_t q = 0; q < reached.size(); ++q)
            {
                ++c.patrol;
                name(reached[q]);
                for (std::size_t i = 0; i < n; ++i)
                    if (!mark[i] && !cands[i].patrol && !cands[i].held && CanCall(cands[reached[q]], cands[i]) &&
                        Dist3(cands[reached[q]].pos, cands[i].pos) <= kAssistYd && sight(cands[reached[q]].pos, cands[i].pos))
                    {
                        mark[i] = 2;
                        reached.push_back(i);
                    }
            }
        }
        // aggro: the spot is inside the unit's detection range and the unit sees it
        for (std::size_t i = 0; i < n; ++i)
        {
            if (mark[i])
                continue;
            Cand const& u = cands[i];
            if (u.patrol)
                continue;   // its own pass below: it walks
            if (WouldAggro(u, u.pos, spot, policy, sight))
            {
                mark[i] = 2;
                ++c.aggro;
                name(i);
                if (u.calls)
                    callers.push_back(i);
            }
        }
        // assist: within the radius of a unit of the pack or of a joiner already counted, depth-limited
        std::vector<std::size_t> frontier = callers;
        for (uint32_t depth = 0; depth < kAssistDepth && !frontier.empty(); ++depth)
        {
            std::vector<std::size_t> next;
            for (std::size_t i = 0; i < n; ++i)
            {
                if (mark[i] || cands[i].patrol || cands[i].held)
                    continue;
                for (std::size_t f : frontier)
                    if (CanCall(cands[f], cands[i]) && Dist3(cands[f].pos, cands[i].pos) <= kAssistYd &&
                        sight(cands[f].pos, cands[i].pos))
                    {
                        mark[i] = 2;
                        ++c.assist;
                        name(i);
                        if (cands[i].calls)
                            next.push_back(i);
                        break;
                    }
            }
            frontier.swap(next);
        }
        // patrol: the way it takes within the look-ahead comes within the reach of the aggro test at the spot or of
        // the assist test at a unit of the pack
        for (std::size_t i = 0; i < n; ++i)
        {
            Cand const& u = cands[i];
            if (mark[i] || !u.patrol || u.held)
                continue;
            bool join = false;
            if (u.pathKnown && !u.path.empty())
            {
                std::size_t const legs = std::max<std::size_t>(1, u.path.size() - 1);
                for (std::size_t k = 0; k < legs && !join; ++k)
                {
                    Pt const& a = u.path[k];
                    Pt const& b = u.path[std::min(k + 1, u.path.size() - 1)];
                    Pt const at = ClosestOnSegment(spot, a, b);
                    if (WouldAggro(u, at, spot, policy, sight))
                        join = true;
                    for (std::size_t f = 0; f < chain.size() && !join; ++f)
                    {
                        Cand const& caller = cands[chain[f]];
                        if (!CanCall(caller, u))
                            continue;
                        Pt const near = ClosestOnSegment(caller.pos, a, b);
                        join = Dist3(near, caller.pos) <= kAssistYd && sight(near, caller.pos);
                    }
                }
            }
            else
            {
                // its way is not known: near the pack within its walk, with sight of it
                float const walk = u.speedYdPerS * float(kPatrolLookMs) / 1000.0f;
                for (std::size_t f = 0; f < chain.size() && !join; ++f)
                {
                    Cand const& caller = cands[chain[f]];
                    join = CanCall(caller, u) && Dist3(u.pos, caller.pos) <= kAssistYd + walk && sight(u.pos, caller.pos);
                }
            }
            if (join)
            {
                mark[i] = 2;
                ++c.patrol;
                name(i);
            }
        }
        return c;
    }

    // ---------------------------------------------------------------------------------------
    // Another spot to pull from
    // ---------------------------------------------------------------------------------------

    inline float DistToPack(std::vector<Cand> const& cands, std::vector<std::size_t> const& chain, Pt const& p)
    {
        float best = 1e9f;
        for (std::size_t i : chain)
            if (i < cands.size())
                best = std::min(best, Dist3(cands[i].pos, p));
        return best;
    }

    // Whether `at` is in the way of a creature that would start an attack (no sight is asked: the walk is held to be
    // seen): inside its detection range, or inside the slack past it and nearer to it than `from`, where the leader
    // stands now (a leader that stands in the slack band is not stopped from walking out of it). The pack's units
    // are among the creatures. A patrol is not looked at here.
    inline bool InReachOfAny(std::vector<Cand> const& cands, Pt const& at, Pt const& from, Policy const& policy)
    {
        for (std::size_t i = 0; i < std::min(cands.size(), kMaxCands); ++i)
        {
            Cand const& u = cands[i];
            if (u.patrol || !u.aggressive || u.held || std::fabs(u.pos.z - at.z) > u.zReachYd)
                continue;
            float const d = Dist3(u.pos, at);
            if (d <= u.aggroYd || (d <= u.aggroYd + policy.aggroSlackYd && d < Dist3(u.pos, from)))
                return true;
        }
        return false;
    }

    // A way (the straight line, or the points of a path from where the leader stands) that stays out of everybody's
    // reach, looked at in steps of `kWalkStepYd`.
    constexpr float kWalkStepYd = 3.0f;

    inline bool WalkClear(std::vector<Cand> const& cands, std::vector<Pt> const& pts, Policy const& policy)
    {
        if (pts.empty())
            return true;
        Pt const from = pts.front();
        for (std::size_t j = 1; j < pts.size(); ++j)
        {
            float const len = Dist3(pts[j - 1], pts[j]);
            for (float t = kWalkStepYd; t < len + kWalkStepYd * 0.5f; t += kWalkStepYd)
            {
                float const f = std::min(1.0f, t / std::max(len, 0.001f));
                Pt const at{pts[j - 1].x + (pts[j].x - pts[j - 1].x) * f, pts[j - 1].y + (pts[j].y - pts[j - 1].y) * f,
                            pts[j - 1].z + (pts[j].z - pts[j - 1].z) * f};
                if (InReachOfAny(cands, at, from, policy))
                    return false;
            }
        }
        return true;
    }

    // Whether a spot can be pulled from at all as far as the creatures go: out of reach of all of them, the pack's
    // included, with the slack, and not nearer to the pack than the leader stands now.
    inline bool SpotClear(std::vector<Cand> const& cands, std::vector<std::size_t> const& chain, Pt const& spot, Pt const& from,
                          Policy const& policy)
    {
        return !InReachOfAny(cands, spot, from, policy) && DistToPack(cands, chain, spot) >= DistToPack(cands, chain, from);
    }

    // The order of spots: the shorter walk first, and the one on the side the party stands on (it came from there).
    inline float SpotCost(float walkYd, float toPartyYd)
    {
        return walkYd + toPartyYd;
    }

    // ---------------------------------------------------------------------------------------
    // The decision
    // ---------------------------------------------------------------------------------------

    enum class Verdict : uint8_t
    {
        Pull,        // the order, as it is given without the decision
        Wait,        // a patrol (one that would join, or the target that walks away): hold, ready, and ask again
        Back,        // walk to the spot found and ask again from there
        PullAnyway,  // the decision ends: the order, as it is given without the decision
    };

    enum class Why : uint8_t
    {
        Off,          // switched off or a dungeon it does not cover
        Clear,        // nothing would join
        Small,        // pack plus joiners is within maxUnits
        Large,        // the pack alone is above maxUnits (crowd control's, not the decision's)
        Patrol,       // only a patrol makes it too many
        Leaving,      // the pull target is a patrol that walks out of the pull range before the shot lands
        Static,       // a creature stands in reach of the spot
        PlayerAhead,  // a real player pulls or stands ahead
        MemberFight,  // a member of the party fights
        LeaderFight,  // the leader is in combat
        WaitBound,    // the wait for the patrol is spent
        Budget,       // the whole decision is spent
        NoSpot,       // no spot to walk to (none found, none allowed here, or the one move was made)
    };

    inline char const* ToString(Verdict v)
    {
        switch (v)
        {
            case Verdict::Pull:       return "pull";
            case Verdict::Wait:       return "wait";
            case Verdict::Back:       return "back";
            case Verdict::PullAnyway: return "pull_anyway";
        }
        return "pull";
    }

    inline char const* ToString(Why w)
    {
        switch (w)
        {
            case Why::Off:         return "off";
            case Why::Clear:       return "clear";
            case Why::Small:       return "small";
            case Why::Large:       return "large";
            case Why::Patrol:      return "patrol";
            case Why::Leaving:     return "leaving";
            case Why::Static:      return "static";
            case Why::PlayerAhead: return "player_ahead";
            case Why::MemberFight: return "member_fight";
            case Why::LeaderFight: return "leader_fight";
            case Why::WaitBound:   return "wait_bound";
            case Why::Budget:      return "budget";
            case Why::NoSpot:      return "no_spot";
        }
        return "off";
    }

    struct Facts
    {
        bool covered = false;          // Covers(mode, heroic)
        bool playerAhead = false;      // a real player of the party is in combat or stands nearer the target than the leader
        bool memberFights = false;     // a member of the party fights something
        bool leaderInCombat = false;
        bool targetLeaves = false;     // a pull from a stand spot whose target LeavesReach
        Count count;
        bool backAllowed = false;      // a row pull without a stand spot: the leader can be walked to another spot
        bool spotFound = false;        // such a spot exists (searched only when it would be used)
        uint32_t movesDone = 0;        // spots walked to for this row in this round
        uint32_t waitedMs = 0;         // waited for a patrol so far
        uint32_t spentMs = 0;          // since the first wait or walk of the row in this round
    };

    struct Decision
    {
        Verdict verdict = Verdict::Pull;
        Why why = Why::Off;
    };

    inline Decision Decide(Facts const& f, Policy const& p)
    {
        if (!f.covered)
            return {Verdict::Pull, Why::Off};
        // a real player in the party who pulls or stands ahead is the one who pulls; a fight in the party is
        // the party's first: the decision ends at once, whatever its clocks say
        if (f.playerAhead)
            return {Verdict::PullAnyway, Why::PlayerAhead};
        if (f.memberFights)
            return {Verdict::PullAnyway, Why::MemberFight};
        if (f.leaderInCombat)
            return {Verdict::PullAnyway, Why::LeaderFight};
        if (f.targetLeaves)
        {
            if (f.spentMs >= p.budgetMs)
                return {Verdict::PullAnyway, Why::Budget};
            if (f.waitedMs >= p.waitMaxMs)
                return {Verdict::PullAnyway, Why::WaitBound};
            return {Verdict::Wait, Why::Leaving};
        }
        uint32_t const joiners = f.count.Joiners();
        if (joiners == 0)
            return {Verdict::Pull, Why::Clear};
        if (f.count.pack > p.maxUnits)
            return {Verdict::Pull, Why::Large};
        if (f.count.pack + joiners <= p.maxUnits)
            return {Verdict::Pull, Why::Small};
        if (f.spentMs >= p.budgetMs)
            return {Verdict::PullAnyway, Why::Budget};
        if (f.count.pack + f.count.Static() > p.maxUnits)
        {
            // creatures stand in reach of the spot: a wait does not move them, another spot may
            if (f.backAllowed && f.spotFound && f.movesDone < kBackMaxMoves)
                return {Verdict::Back, Why::Static};
            return {Verdict::PullAnyway, Why::NoSpot};
        }
        // only a patrol makes it too many: it passes
        if (f.waitedMs >= p.waitMaxMs)
            return {Verdict::PullAnyway, Why::WaitBound};
        return {Verdict::Wait, Why::Patrol};
    }

    // Whether the decision has anything to look at: the facts are read only when a pull is about to be ordered.
    // `msSinceLast` is the time since the facts of this leader were read (UINT32_MAX: never).
    inline bool FactsDue(uint32_t msSinceLast)
    {
        return msSinceLast >= kFactsEveryMs;
    }

    // A real player is ahead when it is in combat, or is nearer to the target than the leader by more than 3 yd.
    inline bool PlayerAhead(bool playerInCombat, float playerToTargetYd, float leaderToTargetYd)
    {
        return playerInCombat || playerToTargetYd + 3.0f < leaderToTargetYd;
    }

    // A walk to the spot that has reached it, or has gone on for too long.
    inline bool BackEnded(float toSpotYd, uint32_t walkedMs)
    {
        return toSpotYd <= kSpotReachedYd || walkedMs >= kBackWalkMaxMs;
    }

    // The clock of the whole decision: starts at the first wait or walk of the row in this round (Start), the wait
    // grows while the verdict was Wait.
    struct Clock
    {
        uint32_t startedMs = 0;        // 0 = not started
        uint32_t waitedMs = 0;
        uint32_t lastTickMs = 0;
        bool Started() const { return startedMs != 0; }
    };

    inline void Start(Clock& c, uint32_t now)
    {
        if (c.startedMs)
            return;
        c.startedMs = now ? now : 1;
        c.lastTickMs = now;
    }

    // Advance the clock to `now`; `waiting` = the verdict since the last tick was Wait. Does nothing before Start.
    inline void Tick(Clock& c, uint32_t now, bool waiting)
    {
        if (!c.startedMs)
            return;
        uint32_t const dt = now - c.lastTickMs;   // unsigned wrap is fine
        c.lastTickMs = now;
        if (waiting)
            c.waitedMs += std::min<uint32_t>(dt, 10000);
    }
}

#endif  // MOD_DUNGEONLEAD_PREPULL_H
