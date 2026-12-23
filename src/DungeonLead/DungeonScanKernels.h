/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonScanKernels.h
 *
 * Pure logic of the dungeon scan (DungeonScan.cpp): how a walked path is cut into rays, how the hits of
 * those rays are merged into blockers, which route row opens a blocker, which creatures a path comes
 * near enough to wake, and the waits of the scan's own steps. Plain data in, decision out, no
 * AzerothCore types, so tests/ run it without a worldserver.
 */

#ifndef MOD_DUNGEONLEAD_SCANKERNELS_H
#define MOD_DUNGEONLEAD_SCANKERNELS_H

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace DungeonLeadKernel
{
    struct ScanPoint
    {
        float x = 0.f, y = 0.f, z = 0.f;
    };

    inline float ScanDist(ScanPoint const& a, ScanPoint const& b)
    {
        float const dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    inline float ScanDist2d(ScanPoint const& a, ScanPoint const& b)
    {
        float const dx = a.x - b.x, dy = a.y - b.y;
        return std::sqrt(dx * dx + dy * dy);
    }

    inline float ScanPathLength(std::vector<ScanPoint> const& poly)
    {
        float len = 0.f;
        for (size_t i = 1; i < poly.size(); ++i)
            len += ScanDist(poly[i - 1], poly[i]);
        return len;
    }

    // The point `along` yards from the start of the polyline (the last point when it is shorter).
    inline ScanPoint ScanPointAlong(std::vector<ScanPoint> const& poly, float along)
    {
        if (poly.empty())
            return ScanPoint();
        float walked = 0.f;
        for (size_t i = 1; i < poly.size(); ++i)
        {
            float const seg = ScanDist(poly[i - 1], poly[i]);
            if (seg > 0.f && walked + seg >= along)
            {
                float const t = (along - walked) / seg;
                return {poly[i - 1].x + (poly[i].x - poly[i - 1].x) * t, poly[i - 1].y + (poly[i].y - poly[i - 1].y) * t,
                        poly[i - 1].z + (poly[i].z - poly[i - 1].z) * t};
            }
            walked += seg;
        }
        return poly.back();
    }

    // Where the scan bot stands while it covers a path: a point every `spacing` yards along it, and always the
    // path's end (never two points closer than a quarter of the spacing at the end). The first point is not the
    // start: the bot is already there.
    inline std::vector<ScanPoint> ScanHops(std::vector<ScanPoint> const& poly, float spacing)
    {
        std::vector<ScanPoint> out;
        if (poly.size() < 2 || spacing <= 0.f)
            return out;
        float const total = ScanPathLength(poly);
        for (float d = spacing; d < total - spacing * 0.25f; d += spacing)
            out.push_back(ScanPointAlong(poly, d));
        out.push_back(poly.back());
        return out;
    }

    // One ray of the passability test: a piece of the path, lifted to a height above the ground.
    struct ScanRay
    {
        ScanPoint a, b;
        float alongStart = 0.f;  // yards of the path before `a`
    };

    // The path cut into rays of at most maxLen yards, each lifted by `height`.
    inline std::vector<ScanRay> ScanRays(std::vector<ScanPoint> const& poly, float maxLen, float height)
    {
        std::vector<ScanRay> out;
        if (maxLen <= 0.f)
            return out;
        float walked = 0.f;
        for (size_t i = 1; i < poly.size(); ++i)
        {
            ScanPoint const& p = poly[i - 1];
            ScanPoint const& q = poly[i];
            float const seg = ScanDist(p, q);
            if (seg < 1e-4f)
                continue;
            int const parts = std::max(1, int(std::ceil(seg / maxLen)));
            for (int k = 0; k < parts; ++k)
            {
                float const t0 = float(k) / parts, t1 = float(k + 1) / parts;
                ScanRay r;
                r.a = {p.x + (q.x - p.x) * t0, p.y + (q.y - p.y) * t0, p.z + (q.z - p.z) * t0 + height};
                r.b = {p.x + (q.x - p.x) * t1, p.y + (q.y - p.y) * t1, p.z + (q.z - p.z) * t1 + height};
                r.alongStart = walked + seg * t0;
                out.push_back(r);
            }
            walked += seg;
        }
        return out;
    }

    // A ray that hit something goes on from just behind the hit, so a second thing behind the first is found
    // too. Returns false when nothing of the ray is left to test.
    inline bool ScanResumeAfterHit(ScanPoint const& hit, ScanPoint const& end, float behind, ScanPoint& next)
    {
        float const rest = ScanDist(hit, end);
        if (rest <= behind)
            return false;
        float const t = behind / rest;
        next = {hit.x + (end.x - hit.x) * t, hit.y + (end.y - hit.y) * t, hit.z + (end.z - hit.z) * t};
        return true;
    }

    // A hit of a path ray: where along the path it lies and what it is (a spawn id of the blocking game object,
    // 0 when none could be named).
    struct ScanHit
    {
        float along = 0.f;
        uint32_t key = 0;
        float x = 0.f, y = 0.f, z = 0.f;
    };

    struct ScanBlock
    {
        uint32_t key = 0;
        float firstAlong = 0.f, lastAlong = 0.f;
        uint32_t hits = 0;
        float x = 0.f, y = 0.f, z = 0.f;  // the first hit
    };

    // The hits of a path merged into blockers: hits of one thing within `gap` yards of each other (the two faces of
    // a door, the same door at two ray heights) are one blocker. Order: by first hit along the path.
    inline std::vector<ScanBlock> ScanMergeHits(std::vector<ScanHit> hits, float gap)
    {
        std::sort(hits.begin(), hits.end(), [](ScanHit const& a, ScanHit const& b) { return a.along < b.along; });
        std::vector<ScanBlock> out;
        for (ScanHit const& h : hits)
        {
            ScanBlock* open = nullptr;
            for (ScanBlock& b : out)
                if (b.key == h.key && h.along - b.lastAlong <= gap)
                    open = &b;
            if (open)
            {
                open->lastAlong = std::max(open->lastAlong, h.along);
                ++open->hits;
                continue;
            }
            ScanBlock b;
            b.key = h.key;
            b.firstAlong = b.lastAlong = h.along;
            b.hits = 1;
            b.x = h.x;
            b.y = h.y;
            b.z = h.z;
            out.push_back(b);
        }
        return out;
    }

    // ---------------------------------------------------------------------------------------
    // Which route row opens a blocker
    // ---------------------------------------------------------------------------------------

    struct ScanRouteRow
    {
        uint32_t step = 0;
        bool isDoor = false;  // kind `door`: the leader opens the game object of the row's entry
        uint32_t entry = 0;
        float x = 0.f, y = 0.f, z = 0.f;
    };

    enum class ScanCover : uint8_t
    {
        None,              // no door row opens it first: a player stands in front of it
        DoorRowBefore,     // a door row of the blocker was walked before the leg began
        DoorRowAtArrival,  // the leg ends at the blocker's own door row, which the leader opens on arrival
    };

    inline char const* ToString(ScanCover c)
    {
        switch (c)
        {
            case ScanCover::DoorRowBefore:    return "door_row_before";
            case ScanCover::DoorRowAtArrival: return "door_row_at_arrival";
            case ScanCover::None:             break;
        }
        return "none";
    }

    // A door row names its game object by entry and spot; it belongs to a blocker of that entry within this many
    // yards of the row's spot.
    constexpr float kScanDoorRowRange = 10.f;
    // A leg that ends at a door row is covered for hits within this many yards of its end.
    constexpr float kScanArrivalYd = 8.f;

    // A leg runs from the row `fromStep` to the row `toStep` (fromStep 0 = the entrance). `hitAlong` is where the
    // blocker's first hit lies along the leg, `legLength` the leg's length.
    inline ScanCover ScanJudgeBlock(uint32_t blockerEntry, float bx, float by, std::vector<ScanRouteRow> const& rows,
                                    uint32_t fromStep, uint32_t toStep, float hitAlong, float legLength)
    {
        ScanCover best = ScanCover::None;
        for (ScanRouteRow const& r : rows)
        {
            if (!r.isDoor || r.entry != blockerEntry)
                continue;
            float const dx = r.x - bx, dy = r.y - by;
            if (std::sqrt(dx * dx + dy * dy) > kScanDoorRowRange)
                continue;
            if (r.step <= fromStep)
                return ScanCover::DoorRowBefore;
            if (r.step == toStep && legLength - hitAlong <= kScanArrivalYd)
                best = ScanCover::DoorRowAtArrival;
        }
        return best;
    }

    // ---------------------------------------------------------------------------------------
    // Creatures a path comes near enough to wake
    // ---------------------------------------------------------------------------------------

    // A creature wakes for a player within its aggro range, and within the vertical reach of a ground creature.
    constexpr float kScanAggroZ = 3.f;

    // A spot of a path that lies within a creature's aggro range.
    struct ScanApproach
    {
        float along = 0.f;
        float dist = 0.f;
        ScanPoint at;
    };

    // Cheap pre-filter: whether a creature at (cx, cy) is within `reach` yards (in the plane) of any piece of the
    // path.
    inline bool ScanNearPath(std::vector<ScanPoint> const& poly, float cx, float cy, float reach)
    {
        if (poly.size() == 1)
        {
            float const dx = poly[0].x - cx, dy = poly[0].y - cy;
            return dx * dx + dy * dy <= reach * reach;
        }
        for (size_t i = 1; i < poly.size(); ++i)
        {
            float const ax = poly[i - 1].x, ay = poly[i - 1].y;
            float const vx = poly[i].x - ax, vy = poly[i].y - ay;
            float const len2 = vx * vx + vy * vy;
            float t = len2 > 0.f ? ((cx - ax) * vx + (cy - ay) * vy) / len2 : 0.f;
            t = std::max(0.f, std::min(1.f, t));
            float const px = ax + vx * t - cx, py = ay + vy * t - cy;
            if (px * px + py * py <= reach * reach)
                return true;
        }
        return false;
    }

    // The spots of the path (sampled every `stepYd`) within `range` of the creature (3D) and no more than
    // kScanAggroZ above or below it: the nearest first, at most `maxSpots`, none within `minSpacing` yards
    // along the path of one already named. Whether the creature sees such a spot is for the game to say.
    inline std::vector<ScanApproach> ScanApproaches(std::vector<ScanPoint> const& poly, ScanPoint const& creature,
                                                    float range, float stepYd, size_t maxSpots, float minSpacing)
    {
        std::vector<ScanApproach> all;
        if (poly.empty() || range <= 0.f || stepYd <= 0.f)
            return all;
        auto consider = [&](float along, ScanPoint const& p)
        {
            float const d = ScanDist(p, creature);
            if (d <= range && std::fabs(p.z - creature.z) <= kScanAggroZ)
                all.push_back({along, d, p});
        };
        // walked once, piece by piece: a point every stepYd of the path, and the end
        float walked = 0.f, next = 0.f;
        for (size_t i = 1; i < poly.size(); ++i)
        {
            float const seg = ScanDist(poly[i - 1], poly[i]);
            if (seg <= 0.f)
                continue;
            while (next <= walked + seg)
            {
                float const t = (next - walked) / seg;
                consider(next, {poly[i - 1].x + (poly[i].x - poly[i - 1].x) * t, poly[i - 1].y + (poly[i].y - poly[i - 1].y) * t,
                                poly[i - 1].z + (poly[i].z - poly[i - 1].z) * t});
                next += stepYd;
            }
            walked += seg;
        }
        consider(walked, poly.back());
        std::sort(all.begin(), all.end(), [](ScanApproach const& a, ScanApproach const& b) { return a.dist < b.dist; });
        std::vector<ScanApproach> out;
        for (ScanApproach const& c : all)
        {
            bool near = false;
            for (ScanApproach const& o : out)
                if (std::fabs(o.along - c.along) < minSpacing)
                    near = true;
            if (near)
                continue;
            out.push_back(c);
            if (out.size() >= maxSpots)
                break;
        }
        return out;
    }

    // ---------------------------------------------------------------------------------------
    // Steps of the scan itself
    // ---------------------------------------------------------------------------------------

    // A path that stops short of its target is walked on from where it stopped, a bounded number of times, as a
    // bot's long walk is; a path with no points is not.
    inline bool ScanPathContinues(ScanPoint const& pathEnd, ScanPoint const& target, size_t pathPoints, float tolerance,
                                  uint32_t attempts, uint32_t maxAttempts)
    {
        if (pathPoints == 0 || attempts >= maxAttempts)
            return false;
        return ScanDist(pathEnd, target) > tolerance;
    }

    // The start of the leg that follows a row: the row's own spot, or for an authored jump the landing.
    inline ScanPoint ScanLegStart(ScanPoint const& row, bool hasDrop, ScanPoint const& drop)
    {
        return hasDrop ? drop : row;
    }

    // The bot's hop to the next spot of the path.
    enum class ScanHop : uint8_t
    {
        Wait,     // ordered, the bot has not landed (or has not been given the time)
        Arrived,  // within reach of the spot
        Retry,    // not there in time: order it again
        Failed,   // out of retries
    };

    struct ScanHopFacts
    {
        bool beingTeleported = false;
        bool onMap = true;
        float distToSpot = 0.f;
        uint32_t msSinceOrder = 0;
        uint32_t retries = 0;
    };

    constexpr float kScanArriveYd = 3.f;
    constexpr uint32_t kScanHopTimeoutMs = 4000;
    constexpr uint32_t kScanHopMaxRetries = 2;

    inline ScanHop DecideScanHop(ScanHopFacts const& f)
    {
        if (f.onMap && !f.beingTeleported && f.distToSpot <= kScanArriveYd)
            return ScanHop::Arrived;
        if (f.msSinceOrder < kScanHopTimeoutMs)
            return ScanHop::Wait;
        return f.retries >= kScanHopMaxRetries ? ScanHop::Failed : ScanHop::Retry;
    }

    // The tick's work is bounded in time: whether another unit of work may start.
    inline bool ScanWithinBudget(uint32_t spentUs, uint32_t budgetUs) { return spentUs < budgetUs; }

    // The rank of an account for the next scan bot, lower is taken first: the accounts with the fewest entries in
    // the last hour, of those the one that entered longest ago (0 = never). One account can open only a few
    // instances an hour, so successive scans are spread over the accounts.
    inline uint64_t ScanAccountRank(uint32_t entriesLastHour, uint32_t lastEntrySec)
    {
        return (uint64_t(entriesLastHour) << 32) | lastEntrySec;
    }

    // Whether an account has used its hourly instance entries (limit 0 = no limit).
    inline bool ScanEntriesExhausted(uint32_t entriesLastHour, uint32_t limit)
    {
        return limit && entriesLastHour >= limit;
    }

    // Why a scan stopped; the names are the ones of the scan record's `end` field.
    enum class ScanEnd : uint8_t
    {
        Complete,
        NoBot,
        EntryFailed,
        WrongDifficulty,
        HopFailed,
        BotLost,
        Stopped,
        TimedOut,
    };

    inline char const* ToString(ScanEnd e)
    {
        switch (e)
        {
            case ScanEnd::Complete:        return "complete";
            case ScanEnd::NoBot:           return "no_bot";
            case ScanEnd::EntryFailed:     return "entry_failed";
            case ScanEnd::WrongDifficulty: return "wrong_difficulty";
            case ScanEnd::HopFailed:       return "hop_failed";
            case ScanEnd::BotLost:         return "bot_lost";
            case ScanEnd::Stopped:         return "stopped";
            case ScanEnd::TimedOut:        return "timed_out";
        }
        return "unknown";
    }

    // The creature entries a boss row stands for: its own entry, and those named by `encounter=<entry>[/<entry>...]`
    // in its note (a boss whose death script brings out another unit).
    inline std::vector<uint32_t> ScanBossEntries(uint32_t entry, std::string const& note)
    {
        std::vector<uint32_t> out{entry};
        size_t at = note.find("encounter=");
        if (at == std::string::npos)
            return out;
        at += 10;
        while (at < note.size() && std::isdigit(static_cast<unsigned char>(note[at])))
        {
            uint32_t v = 0;
            while (at < note.size() && std::isdigit(static_cast<unsigned char>(note[at])))
                v = v * 10 + uint32_t(note[at++] - '0');
            out.push_back(v);
            if (at < note.size() && note[at] == '/')
                ++at;
            else
                break;
        }
        return out;
    }
}

#endif
