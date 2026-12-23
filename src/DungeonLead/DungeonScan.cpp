/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonScan.cpp
 *
 * The dungeon scan, see DungeonScan.h and docs/scan.md. The decisions are pure functions in
 * DungeonScanKernels.h; this file gathers the facts from the game and writes them down.
 *
 * Why the bot is safe to walk the route: it is a pool bot that is immune to creatures (the state the pool puts
 * an idle bot in; a creature's attack check refuses a target immune to creatures) and its AI is held still
 * every update, so it never fights, loots, follows or wanders. The scan never casts, uses or opens anything.
 * It moves the bot only by near teleports inside the instance, from spot to spot of the walked way, because
 * a creature moves only while a player is near (a patrol far from the bot stands still), and because the
 * placement is exact and costs no walking time.
 */

#include "DungeonScan.h"

#include "Creature.h"
#include "DBCStores.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadCanary.h"
#include "DungeonLeadConfig.h"
#include "DungeonLeadKernels.h"
#include "DungeonRouteMgr.h"
#include "DungeonScanKernels.h"
#include "DungeonTelemetryV2.h"
#include "DungeonTestBotPool.h"
#include "DungeonValidationCampaign.h"
#include "GameObject.h"
#include "GameObjectModel.h"
#include "InstanceSaveMgr.h"
#include "Log.h"
#include "Map.h"
#include "MotionMaster.h"
#include "MapMgr.h"
#include "ModelIgnoreFlags.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "PathGenerator.h"
#include "Player.h"
#include "Playerbots.h"
#include "Timer.h"
#include "World.h"
#include <G3D/Ray.h>

#include <algorithm>
#include <chrono>
#include <deque>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>

using DungeonLeadKernel::JsonLine;
using DungeonLeadKernel::ScanPoint;

namespace
{
    enum class Stage : uint8
    {
        Idle,
        Acquire,   // a pool bot is asked for
        WaitBot,   // ... and logs in and is prepared
        Enter,     // sent into a fresh instance
        WaitMap,   // ... and lands
        Snapshot,  // game objects, creatures and the database's spawns written down
        Probes,    // the given sight lines tested
        Walk,      // the route, row by row
        Exit,      // out of the dungeon, the bot released
    };

    // One row's walk: the leg to it is analysed from where the bot stands, then the bot goes there in hops.
    enum class Leg : uint8
    {
        Init,    // the leg's facts are cleared
        Path,    // the walked way is searched
        Rays,    // ... tested against the models of game objects
        Aggro,   // ... and against the creatures that would wake
        Emit,    // the leg is written
        Hops,    // the bot goes along the way
        Arrive,  // at the row: states written
        Dwell,   // ... and the moving creatures sampled
    };

    constexpr uint32 kTickMs = 100;
    constexpr uint32 kBotWaitMs = 150 * 1000;
    constexpr uint32 kEnterWaitMs = 60 * 1000;
    constexpr uint32 kEnterRetryMs = 12 * 1000;
    constexpr uint32 kEnterTries = 3;
    constexpr uint32 kExitWaitMs = 45 * 1000;
    constexpr uint32 kTeleportStuckMs = 30 * 1000;  // a bot that stays "being teleported" this long is not going to land
    constexpr uint32 kDeadWaitMs = 15 * 1000;
    constexpr uint32 kAutostartDelayMs = 150 * 1000;
    constexpr float kEyeHeight = 2.0f;         // sight lines are tested between points this far above the floor
    constexpr float kRayHeights[2] = {0.6f, 1.6f};
    constexpr float kRayMaxYd = 12.f;
    constexpr float kBehindHit = 0.6f;
    constexpr float kMergeGapYd = 6.f;
    constexpr uint32 kMaxHitsPerRay = 8;
    constexpr uint32 kMaxPathCalls = 8;
    constexpr float kPathTolerance = 4.f;
    constexpr size_t kChunk = 48;               // objects written per piece of the snapshot
    constexpr float kStateRadius = 40.f;        // the states of doors and buttons written at a row
    constexpr size_t kAggroSpots = 3;
    constexpr float kAggroStepYd = 1.0f;
    constexpr float kAggroSpacingYd = 6.f;

    struct RowPlan
    {
        uint32 step = 0;
        DungeonRouteKind kind = DungeonRouteKind::Unknown;
        uint32 entry = 0;
        std::string name;
        ScanPoint at;
        bool hasDrop = false;
        ScanPoint drop;
    };

    struct Probe
    {
        std::string id;
        ScanPoint a, b;
    };

    struct Conflict
    {
        uint32 spawnId = 0;
        uint32 entry = 0;
        std::string name;
        float dist = 0.f, along = 0.f, range = 0.f;
        bool losStatic = false, losCore = false, moving = false;
    };

    struct Run
    {
        Stage stage = Stage::Idle;
        uint32 stageTs = 0;
        uint32 startedTs = 0;
        uint32 lfgId = 0;
        uint32 mapId = 0;
        int wantedDifficulty = DungeonLeadKernel::kNoExpectedDifficulty;
        uint32 level = 0;
        std::string botName;
        ObjectGuid bot;
        uint32 enterTries = 0;
        uint32 enterTs = 0;
        uint32 teleportSeenTs = 0;  // since when the bot has been seen in a teleport (0 = not in one)
        uint32 exitTs = 0;          // when the bot was last sent out of the dungeon
        uint32 account = 0;
        ScanPoint entrance;
        float entranceO = 0.f;
        std::vector<RowPlan> rows;
        std::vector<DungeonLeadKernel::ScanRouteRow> doorRows;
        std::vector<Probe> probes;

        // output
        FILE* file = nullptr;
        std::string path;
        std::string buf;
        bool ended = false;
        DungeonLeadKernel::ScanEnd end = DungeonLeadKernel::ScanEnd::Complete;
        std::string endNote;

        // snapshot
        int snapPart = 0;
        std::vector<ObjectGuid::LowType> goIds, creatureIds;
        size_t cursor = 0;
        std::vector<ObjectGuid::LowType> modelGos;  // spawns of game objects that have a collision model
        std::vector<ObjectGuid::LowType> stateGos;  // doors, buttons and models: those whose state is written at a row
        std::vector<ObjectGuid::LowType> movers;    // creatures that patrol or wander
        size_t probeCursor = 0;

        // walk
        size_t rowIdx = 0;
        Leg leg = Leg::Init;
        ScanPoint legFrom;
        uint32 legFromStep = 0;
        std::vector<ScanPoint> poly;
        uint32 pathType = 0;
        uint32 pathCalls = 0;
        bool pathDone = false;
        std::vector<DungeonLeadKernel::ScanRay> rays;
        size_t rayCursor = 0;
        std::vector<DungeonLeadKernel::ScanHit> hits;
        uint32 unnamedHits = 0;
        std::vector<ObjectGuid::LowType> aggroIds;
        size_t aggroCursor = 0;
        std::vector<Conflict> conflicts;
        std::vector<ScanPoint> hops;
        size_t hopIdx = 0;
        uint32 hopTs = 0;
        uint32 hopRetries = 0;
        uint32 hopsDone = 0;
        uint32 dwellTs = 0;
        uint32 sampleTs = 0;
        uint32 sampleN = 0;

        // counters of the end record
        uint32 legs = 0, legsBlocked = 0, legsUncovered = 0, legsNoPath = 0, conflictsTotal = 0;
    };

    Run g;
    // When each account last entered an instance for a scan (seconds), the last hour only: an account can open
    // only so many instances an hour (MaxInstancesPerHour), so successive scans take other accounts.
    std::map<uint32, std::vector<uint32>> g_entries;
    std::deque<uint32> g_queue;
    bool g_active = false;
    uint32 g_lastTick = 0;
    uint32 g_done = 0;

    // ---------------------------------------------------------------------------------------
    // Helpers
    // ---------------------------------------------------------------------------------------

    void SLog(std::string const& line) { LOG_INFO("playerbots.dungeonlead", "[DungeonLead][Scan] {}", line); }

    std::string F1(float v)
    {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.1f", v);
        return buf;
    }

    std::string Pt(float x, float y, float z) { return "[" + F1(x) + "," + F1(y) + "," + F1(z) + "]"; }
    std::string Pt(ScanPoint const& p) { return Pt(p.x, p.y, p.z); }

    std::string UtcStamp()
    {
        time_t const now = time(nullptr);
        struct tm tmBuf {};
        gmtime_r(&now, &tmBuf);
        char buf[32];
        strftime(buf, sizeof(buf), "%Y%m%dT%H%M%SZ", &tmBuf);
        return buf;
    }

    void Emit(JsonLine const& line)
    {
        g.buf += line.Done();
        g.buf += '\n';
    }

    void Flush()
    {
        if (g.buf.empty() || !g.file)
            return;
        std::fwrite(g.buf.data(), 1, g.buf.size(), g.file);
        std::fflush(g.file);
        g.buf.clear();
    }

    // A tick's work is cut into pieces; this says whether another may start.
    struct Budget
    {
        std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
        uint32 limitUs = sDungeonLeadConfig.dungeonLeadScanTickBudgetMs * 1000;
        bool More() const
        {
            auto const spent = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0);
            return DungeonLeadKernel::ScanWithinBudget(uint32(spent.count()), limitUs);
        }
    };

    uint32 TargetLevel(uint32 lfgId)
    {
        LFGDungeonEntry const* d = sLFGDungeonStore.LookupEntry(lfgId);
        if (!d)
            return 0;
        return d->TargetLevel ? d->TargetLevel : (d->MinLevel + d->MaxLevel) / 2;
    }

    Player* BotPlayer() { return g.bot ? ObjectAccessor::FindPlayer(g.bot) : nullptr; }

    Map* BotMap(Player* bot) { return bot && bot->IsInWorld() ? bot->GetMap() : nullptr; }

    Creature* FindCreature(Map* map, ObjectGuid::LowType spawnId)
    {
        auto const range = map->GetCreatureBySpawnIdStore().equal_range(spawnId);
        return range.first != range.second ? range.first->second : nullptr;
    }

    GameObject* FindGo(Map* map, ObjectGuid::LowType spawnId)
    {
        auto const range = map->GetGameObjectBySpawnIdStore().equal_range(spawnId);
        return range.first != range.second ? range.first->second : nullptr;
    }

    // The sight lines of the game: the static models, the models of game objects, and the core's own test
    // (what a creature's aggro check uses).
    struct Sight
    {
        bool stat = false, dyn = false, core = false;
    };

    Sight SightBetween(Map* map, uint32 phase, ScanPoint a, ScanPoint b)
    {
        a.z += kEyeHeight;
        b.z += kEyeHeight;
        Sight s;
        s.stat = map->GetMapCollisionData().GetStaticTree().isInLineOfSight(a.x, a.y, a.z, b.x, b.y, b.z,
                                                                                VMAP::ModelIgnoreFlags::Nothing);
        s.dyn = map->GetMapCollisionData().GetDynamicTree().isInLineOfSight(a.x, a.y, a.z, b.x, b.y, b.z, phase,
                                                                              VMAP::ModelIgnoreFlags::Nothing);
        s.core = map->isInLineOfSight(a.x, a.y, a.z, b.x, b.y, b.z, phase, LINEOFSIGHT_ALL_CHECKS,
                                       VMAP::ModelIgnoreFlags::Nothing);
        return s;
    }

    // ---------------------------------------------------------------------------------------
    // Records
    // ---------------------------------------------------------------------------------------

    void WriteGo(Map* map, ObjectGuid::LowType id)
    {
        GameObjectData const* d = sObjectMgr->GetGameObjectData(id);
        if (!d)
            return;
        GameObject* go = FindGo(map, id);
        JsonLine l;
        l.Str("record", "go").Num("spawn_id", uint32(id)).Num("entry", d->id).Bool("present", go != nullptr);
        l.Num("db_x", d->posX).Num("db_y", d->posY).Num("db_z", d->posZ).Num("db_phase", d->phaseMask)
            .Num("db_state", uint32(d->go_state));
        if (go)
        {
            GameObjectTemplate const* info = go->GetGOInfo();
            l.Str("name", go->GetName())
                .Num("type", uint32(info ? info->type : 0))
                .Num("state", uint32(go->GetGoState()))
                .Num("lock_id", uint32(info ? info->GetLockId() : 0))
                .Num("flags", uint32(go->GetGameObjectFlags()))
                .Num("display_id", go->GetDisplayId())
                .Bool("has_model", go->m_model != nullptr)
                .Bool("model_on", go->m_model && go->m_model->isEnabled())
                .Bool("spawned", go->isSpawned())
                .Num("x", go->GetPositionX())
                .Num("y", go->GetPositionY())
                .Num("z", go->GetPositionZ())
                .Num("o", go->GetOrientation())
                .Num("phase", go->GetPhaseMask());
            if (go->m_model)
                g.modelGos.push_back(id);
            if (go->m_model || (info && (info->type == GAMEOBJECT_TYPE_DOOR || info->type == GAMEOBJECT_TYPE_BUTTON)))
                g.stateGos.push_back(id);
        }
        Emit(l);
    }

    void WriteCreature(Map* map, Player* bot, ObjectGuid::LowType id)
    {
        CreatureData const* d = sObjectMgr->GetCreatureData(id);
        if (!d)
            return;
        Creature* c = FindCreature(map, id);
        JsonLine l;
        l.Str("record", "creature").Num("spawn_id", uint32(id)).Num("entry", d->id).Bool("present", c != nullptr);
        l.Num("db_x", d->posX).Num("db_y", d->posY).Num("db_z", d->posZ).Num("db_phase", d->phaseMask)
            .Num("db_move", uint32(d->movementType)).Num("db_wander", d->wander_distance);
        if (c)
        {
            bool const visible = (c->GetPhaseMask() & bot->GetPhaseMask()) != 0;
            l.Str("name", c->GetName())
                .Num("level", uint32(c->GetLevel()))
                .Bool("alive", c->IsAlive())
                .Bool("in_world", c->IsInWorld())
                .Num("phase", c->GetPhaseMask())
                .Bool("visible", visible)
                .Num("x", c->GetPositionX())
                .Num("y", c->GetPositionY())
                .Num("z", c->GetPositionZ())
                .Num("move", uint32(c->GetDefaultMovementType()))
                .Num("react", uint32(c->GetReactState()))
                .Bool("hostile", c->IsHostileTo(bot))
                .Bool("civilian", c->IsCivilian())
                .Num("unit_flags", uint32(c->GetUnitFlags()))
                .Num("faction", c->GetFaction())
                .Num("aggro_range", c->GetAggroRange(bot));
            if (c->GetDefaultMovementType() != IDLE_MOTION_TYPE)
                g.movers.push_back(id);
        }
        Emit(l);
    }

    // A creature a path can wake: alive, seen in the bot's phase, hostile and aggressive.
    bool WakesForBot(Creature* c, Player* bot)
    {
        return c && c->IsAlive() && c->IsInWorld() && (c->GetPhaseMask() & bot->GetPhaseMask()) &&
               c->HasReactState(REACT_AGGRESSIVE) && !c->IsCivilian() && c->IsHostileTo(bot) && !c->IsNeutralToAll();
    }

    // ---------------------------------------------------------------------------------------
    // Ending
    // ---------------------------------------------------------------------------------------

    void EnterStage(Stage s)
    {
        g.stage = s;
        g.stageTs = getMSTime();
    }

    void Finish(DungeonLeadKernel::ScanEnd why, std::string const& note)
    {
        if (g.ended)
            return;
        g.ended = true;
        g.end = why;
        g.endNote = note;
        JsonLine l;
        l.Str("record", "scan_end")
            .Str("end", DungeonLeadKernel::ToString(why))
            .Str("note", note)
            .Num("ms", uint32(GetMSTimeDiffToNow(g.startedTs)))
            .Num("legs", g.legs)
            .Num("legs_blocked", g.legsBlocked)
            .Num("legs_uncovered", g.legsUncovered)
            .Num("legs_no_path", g.legsNoPath)
            .Num("aggro_conflicts", g.conflictsTotal)
            .Num("hops", g.hopsDone)
            .Num("rows_total", uint32(g.rows.size()))
            .Num("rows_done", uint32(g.rowIdx));
        Emit(l);
        Flush();
        SLog("lfg " + std::to_string(g.lfgId) + ": " + DungeonLeadKernel::ToString(why) + (note.empty() ? "" : " (" + note + ")") +
             ", " + std::to_string(g.legs) + " legs, " + std::to_string(g.legsBlocked) + " blocked, " +
             std::to_string(g.legsUncovered) + " with no door row, file " + g.path);
        // the bot is sent out in the exit stage, once any teleport it is in has landed
        EnterStage(Stage::Exit);
    }

    void CloseRun()
    {
        Flush();
        if (g.file)
            std::fclose(g.file);
        g.file = nullptr;
        if (!g.botName.empty())
            DungeonLead::ReleaseTestBot(g.botName);
        ++g_done;
        g = Run();
    }

    // ---------------------------------------------------------------------------------------
    // Beginning
    // ---------------------------------------------------------------------------------------

    std::vector<Probe> LoadProbes()
    {
        std::vector<Probe> out;
        std::string const& path = sDungeonLeadConfig.dungeonLeadScanProbeFile;
        if (path.empty())
            return out;
        std::ifstream in(path);
        if (!in)
        {
            SLog("probe file " + path + " cannot be read, no probes");
            return out;
        }
        std::string line;
        while (std::getline(in, line))
        {
            if (line.empty() || line[0] == '#')
                continue;
            std::istringstream ss(line);
            Probe p;
            if (ss >> p.id >> p.a.x >> p.a.y >> p.a.z >> p.b.x >> p.b.y >> p.b.z)
                out.push_back(p);
        }
        return out;
    }

    std::string BeginRun(uint32 lfgId)
    {
        DungeonRoute const* route = sDungeonRouteMgr.GetByLfgId(lfgId);
        if (!route)
            return "No route data for lfgId " + std::to_string(lfgId);
        DungeonRouteMgr::Entrance entrance;
        if (!sDungeonRouteMgr.GetEntrance(*route, entrance))
            return "Route for lfgId " + std::to_string(lfgId) + " has no entrance";
        LFGDungeonEntry const* entry = sLFGDungeonStore.LookupEntry(lfgId);
        if (!entry || !TargetLevel(lfgId))
            return "Unknown LFG dungeon id " + std::to_string(lfgId);

        g = Run();
        g.lfgId = lfgId;
        g.mapId = route->mapId;
        g.level = TargetLevel(lfgId);
        g.wantedDifficulty = DungeonLeadKernel::ExpectedDungeonDifficulty(entry->TypeID, entry->Difficulty);
        g.entrance = {entrance.x, entrance.y, entrance.z};
        g.entranceO = entrance.o;
        for (DungeonRouteStep const& s : route->steps)
        {
            if (!s.IsWalkable())
                continue;
            if (s.kind == DungeonRouteKind::HeroicOnly && g.wantedDifficulty != int(DungeonLeadKernel::kDungeonDifficultyHeroic))
                continue;
            RowPlan r;
            r.step = s.step;
            r.kind = s.kind;
            r.entry = s.entry;
            r.name = s.boss;
            r.at = {s.x, s.y, s.z};
            r.hasDrop = s.hasDrop;
            r.drop = {s.dropX, s.dropY, s.dropZ};
            g.rows.push_back(r);
            DungeonLeadKernel::ScanRouteRow rr;
            rr.step = s.step;
            rr.isDoor = s.IsDoorObject();
            rr.entry = s.entry;
            rr.x = s.x;
            rr.y = s.y;
            rr.z = s.z;
            g.doorRows.push_back(rr);
        }
        if (g.rows.empty())
            return "The route of lfgId " + std::to_string(lfgId) + " has no walkable row";
        g.probes = LoadProbes();

        std::string const dir = sLog->GetLogsDir();
        g.path = dir + "DungeonLeadScan_lfg" + std::to_string(lfgId) + "_" + UtcStamp() + ".jsonl";
        g.file = std::fopen(g.path.c_str(), "w");
        if (!g.file)
        {
            std::string const why = "Cannot write " + g.path;
            g = Run();
            return why;
        }
        g.startedTs = getMSTime();
        EnterStage(Stage::Acquire);
        return std::string();
    }

    // ---------------------------------------------------------------------------------------
    // The stages
    // ---------------------------------------------------------------------------------------

    uint32 NowSec() { return uint32(time(nullptr)); }

    // The entries of an account in the last hour (older ones are dropped), and when the last one was.
    uint32 RecentEntries(uint32 account, uint32& last)
    {
        last = 0;
        auto it = g_entries.find(account);
        if (it == g_entries.end())
            return 0;
        uint32 const now = NowSec();
        std::vector<uint32>& v = it->second;
        v.erase(std::remove_if(v.begin(), v.end(), [&](uint32 t) { return now - t >= 3600; }), v.end());
        if (!v.empty())
            last = v.back();
        return uint32(v.size());
    }

    void TickAcquire()
    {
        // every scan entry counts towards the account's instances of the hour: the character taken is one of
        // the account with the fewest scan entries in the last hour, of those the one that entered longest ago
        std::map<uint32, uint64> rank;
        for (auto const& entry : g_entries)
        {
            uint32 last = 0;
            uint32 const count = RecentEntries(entry.first, last);
            if (count)
                rank[entry.first] = DungeonLeadKernel::ScanAccountRank(count, last);
        }
        std::string msg, name;
        if (!DungeonLead::AcquireDpsTestBot(CLASS_WARRIOR, g.level, msg, &name, TEAM_NEUTRAL, &rank))
        {
            Finish(DungeonLeadKernel::ScanEnd::NoBot, msg);
            return;
        }
        g.botName = name;
        g.account = DungeonLead::TestBotAccount(name);
        uint32 last = 0;
        uint32 const used = RecentEntries(g.account, last);
        uint32 const limit = sWorld->getIntConfig(CONFIG_MAX_INSTANCES_PER_HOUR);
        if (DungeonLeadKernel::ScanEntriesExhausted(used, limit))
        {
            Finish(DungeonLeadKernel::ScanEnd::NoBot,
                   "every account has entered " + std::to_string(used) + " instances for scans in the last hour (the limit is " +
                       std::to_string(limit) + " an hour), wait before the next scan");
            return;
        }
        EnterStage(Stage::WaitBot);
    }

    void TickWaitBot()
    {
        std::vector<std::string> const names{g.botName};
        if (DungeonLead::TestBotsPending(names))
        {
            if (GetMSTimeDiffToNow(g.stageTs) > kBotWaitMs)
                Finish(DungeonLeadKernel::ScanEnd::NoBot, "the bot was not prepared in time");
            return;
        }
        g.bot = DungeonLead::TestBotGuid(g.botName);
        Player* bot = BotPlayer();
        if (!bot || !bot->IsInWorld() || !DungeonLead::TestBotReady(g.botName))
        {
            Finish(DungeonLeadKernel::ScanEnd::NoBot, "the bot is not ready");
            return;
        }
        EnterStage(Stage::Enter);
    }

    void HoldBot(Player* bot)
    {
        // held still: its AI is made to wait again before it can act
        if (PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot))
            botAI->YieldThread(bot, 3000);
        if (!bot->IsImmuneToNPC())
            bot->SetImmuneToNPC(true);
    }

    void TickEnter()
    {
        Player* bot = BotPlayer();
        if (!bot || !bot->IsInWorld())
        {
            Finish(DungeonLeadKernel::ScanEnd::BotLost, "the bot left the world before entering");
            return;
        }
        if (!bot->IsAlive())
        {
            if (GetMSTimeDiffToNow(g.stageTs) > kDeadWaitMs)
                Finish(DungeonLeadKernel::ScanEnd::BotLost, "the bot is dead");
            return;
        }
        // held still from the start: the bot's own AI must not take it anywhere, and no creature may reach it
        HoldBot(bot);
        // a group left over from an earlier test is left first: the scan bot walks alone, and a group would
        // decide which instance it enters
        if (bot->GetGroup())
        {
            SLog(bot->GetName() + " leaves its old group before the scan");
            bot->RemoveFromGroup();
        }
        if (bot->IsBeingTeleported())
        {
            if (!g.teleportSeenTs)
                g.teleportSeenTs = getMSTime();
            if (GetMSTimeDiffToNow(g.teleportSeenTs) <= kTeleportStuckMs)
                return;
            // in a teleport for too long: ordered again once, then given up
            g.teleportSeenTs = 0;
            if (++g.enterTries >= kEnterTries)
            {
                Finish(DungeonLeadKernel::ScanEnd::EntryFailed, "the bot stayed in a teleport");
                return;
            }
        }
        g.teleportSeenTs = 0;
        // somebody left inside from an earlier run comes out first: a teleport within a map does not change
        // the instance
        if (bot->GetMapId() == g.mapId)
        {
            if (GetMSTimeDiffToNow(g.stageTs) > kEnterWaitMs)
            {
                Finish(DungeonLeadKernel::ScanEnd::EntryFailed, "the bot did not leave its old instance");
                return;
            }
            if (!g.enterTs || GetMSTimeDiffToNow(g.enterTs) > 5000)
            {
                g.enterTs = getMSTime();
                bot->TeleportToEntryPoint();
            }
            return;
        }
        for (uint8 diff = 0; diff < MAX_DIFFICULTY; ++diff)
            sInstanceSaveMgr->PlayerUnbindInstance(bot->GetGUID(), g.mapId, Difficulty(diff), /*deleteFromDB*/ true, bot);
        if (g.wantedDifficulty != DungeonLeadKernel::kNoExpectedDifficulty)
            bot->SetDungeonDifficulty(Difficulty(g.wantedDifficulty));
        bot->SetImmuneToNPC(true);
        if (!bot->TeleportTo(g.mapId, g.entrance.x, g.entrance.y, g.entrance.z, g.entranceO))
        {
            Finish(DungeonLeadKernel::ScanEnd::EntryFailed,
                   "the teleport was refused, entry check " + std::to_string(uint32(sMapMgr->PlayerCannotEnter(g.mapId, bot, false))));
            return;
        }
        g.enterTs = getMSTime();
        EnterStage(Stage::WaitMap);
    }

    void StartSnapshot(Map* map, Player* bot)
    {
        // the spawns of this map and mode only, as the core keeps them by cell: never the whole world's
        for (auto const& cell : sObjectMgr->GetMapObjectGuids(uint16(g.mapId), uint8(map->GetSpawnMode())))
        {
            g.creatureIds.insert(g.creatureIds.end(), cell.second.creatures.begin(), cell.second.creatures.end());
            g.goIds.insert(g.goIds.end(), cell.second.gameobjects.begin(), cell.second.gameobjects.end());
        }
        std::sort(g.creatureIds.begin(), g.creatureIds.end());
        std::sort(g.goIds.begin(), g.goIds.end());

        JsonLine l;
        l.Str("record", "scan_start")
            .Num("schema", 1u)
            .Num("lfg_id", g.lfgId)
            .Num("map_id", g.mapId)
            .Num("instance_id", map->GetInstanceId())
            .Num("difficulty", uint32(map->GetDifficulty()))
            .Str("bot", bot->GetName())
            .Num("account", g.account)
            .Num("bot_level", uint32(bot->GetLevel()))
            .Num("bot_phase", bot->GetPhaseMask())
            .Num("aggro_rate", sWorld->getRate(RATE_CREATURE_AGGRO))
            .Num("step_yd", sDungeonLeadConfig.dungeonLeadScanStepYards)
            .Num("eye_height", kEyeHeight)
            .Num("rows", uint32(g.rows.size()))
            .Num("db_creatures", uint32(g.creatureIds.size()))
            .Num("db_gameobjects", uint32(g.goIds.size()))
            .Num("probes", uint32(g.probes.size()))
            .Raw("entrance", Pt(g.entrance));
        Emit(l);
        for (size_t i = 0; i < g.rows.size(); ++i)
        {
            RowPlan const& r = g.rows[i];
            JsonLine rl;
            rl.Str("record", "row")
                .Num("step", r.step)
                .Str("kind", r.kind == DungeonRouteKind::Door ? "door" : r.kind == DungeonRouteKind::Boss ? "boss" : "other")
                .Num("entry", r.entry)
                .Str("name", r.name)
                .Raw("at", Pt(r.at));
            Emit(rl);
        }
        g.snapPart = 0;
        g.cursor = 0;
    }

    void TickSnapshot(Map* map, Player* bot, Budget& budget)
    {
        if (g.snapPart == 0)
        {
            StartSnapshot(map, bot);
            g.snapPart = 1;
            return;
        }
        if (g.snapPart == 1)
        {
            for (size_t n = 0; g.cursor < g.goIds.size() && n < kChunk && budget.More(); ++n)
                WriteGo(map, g.goIds[g.cursor++]);
            if (g.cursor >= g.goIds.size())
            {
                g.snapPart = 2;
                g.cursor = 0;
            }
            return;
        }
        if (g.snapPart == 2)
        {
            for (size_t n = 0; g.cursor < g.creatureIds.size() && n < kChunk && budget.More(); ++n)
                WriteCreature(map, bot, g.creatureIds[g.cursor++]);
            if (g.cursor >= g.creatureIds.size())
            {
                g.snapPart = 3;
                g.cursor = 0;
            }
            return;
        }
        // the creatures a path can wake, taken once: their positions are read again at each leg
        for (size_t n = 0; g.cursor < g.creatureIds.size() && n < kChunk && budget.More(); ++n)
        {
            ObjectGuid::LowType const id = g.creatureIds[g.cursor++];
            if (WakesForBot(FindCreature(map, id), bot))
                g.aggroIds.push_back(id);
        }
        if (g.cursor >= g.creatureIds.size())
        {
            g.cursor = 0;
            EnterStage(Stage::Probes);
        }
    }

    void TickProbes(Map* map, Player* bot, Budget& budget)
    {
        for (size_t n = 0; g.probeCursor < g.probes.size() && n < 100 && budget.More(); ++n)
        {
            Probe const& p = g.probes[g.probeCursor++];
            Sight const s = SightBetween(map, bot->GetPhaseMask(), p.a, p.b);
            JsonLine l;
            l.Str("record", "probe")
                .Str("id", p.id)
                .Bool("los_static", s.stat)
                .Bool("los_dynamic", s.dyn)
                .Bool("los_core", s.core);
            Emit(l);
        }
        if (g.probeCursor < g.probes.size())
            return;
        g.rowIdx = 0;
        g.legFrom = g.entrance;
        g.legFromStep = 0;
        g.leg = Leg::Init;
        EnterStage(Stage::Walk);
    }

    // ---------------------------------------------------------------------------------------
    // The walk
    // ---------------------------------------------------------------------------------------

    RowPlan const& CurrentRow() { return g.rows[g.rowIdx]; }

    void ResetLeg()
    {
        g.poly.clear();
        g.pathType = 0;
        g.pathCalls = 0;
        g.pathDone = false;
        g.rays.clear();
        g.rayCursor = 0;
        g.hits.clear();
        g.unnamedHits = 0;
        g.aggroCursor = 0;
        g.conflicts.clear();
        g.hops.clear();
        g.hopIdx = 0;
        g.hopRetries = 0;
        g.hopTs = 0;
    }

    // One search of the walked way: from where the last search ended (or from the leg's start) towards the row.
    // A long way is searched in several pieces, as a bot's walk is.
    void StepPath(Player* bot)
    {
        RowPlan const& row = CurrentRow();
        ScanPoint from = g.poly.empty() ? g.legFrom : g.poly.back();
        PathGenerator path(bot);
        path.CalculatePath(from.x, from.y, from.z, row.at.x, row.at.y, row.at.z, false);
        ++g.pathCalls;
        g.pathType |= uint32(path.GetPathType());
        Movement::PointsArray const& pts = path.GetPath();
        if (g.poly.empty())
            g.poly.push_back(g.legFrom);
        for (size_t i = 0; i < pts.size(); ++i)
        {
            ScanPoint p{pts[i].x, pts[i].y, pts[i].z};
            if (i == 0 && DungeonLeadKernel::ScanDist(p, g.poly.back()) < 0.2f)
                continue;
            g.poly.push_back(p);
        }
        bool const proceed = DungeonLeadKernel::ScanPathContinues(
            g.poly.back(), row.at, pts.size(), kPathTolerance, g.pathCalls, kMaxPathCalls) &&
                             !(path.GetPathType() & PATHFIND_NOPATH);
        if (!proceed)
            g.pathDone = true;
    }

    // Names the game object whose model a ray runs into: of those with a model, the one whose model the ray
    // meets first.
    bool NameBlocker(Map* map, Player* bot, ScanPoint const& a, ScanPoint const& b, ObjectGuid::LowType& spawnId)
    {
        float const len = DungeonLeadKernel::ScanDist(a, b);
        if (len < 1e-4f)
            return false;
        G3D::Vector3 const origin(a.x, a.y, a.z);
        G3D::Vector3 const dir((b.x - a.x) / len, (b.y - a.y) / len, (b.z - a.z) / len);
        G3D::Ray const ray = G3D::Ray::fromOriginAndDirection(origin, dir);
        float best = len + 1.f;
        bool found = false;
        for (ObjectGuid::LowType id : g.modelGos)
        {
            GameObject* go = FindGo(map, id);
            if (!go || !go->m_model || !go->m_model->isEnabled())
                continue;
            float dist = len + 0.5f;
            if (go->m_model->intersectRay(ray, dist, false, bot->GetPhaseMask(), VMAP::ModelIgnoreFlags::Nothing) && dist < best)
            {
                best = dist;
                spawnId = id;
                found = true;
            }
        }
        return found;
    }

    // One ray (at both heights) against the dynamic collision tree; every hit is named and noted, the ray goes on
    // from behind it.
    void StepRay(Map* map, Player* bot, DungeonLeadKernel::ScanRay const& ray)
    {
        for (size_t hi = 0; hi < 2; ++hi)
        {
            // the rays are lifted by the first height already; the second is a shift of the difference
            float const shift = hi ? kRayHeights[1] - kRayHeights[0] : 0.f;
            ScanPoint const a{ray.a.x, ray.a.y, ray.a.z + shift};
            ScanPoint const b{ray.b.x, ray.b.y, ray.b.z + shift};
            ScanPoint from = a;
            for (uint32 n = 0; n < kMaxHitsPerRay; ++n)
            {
                float rx = 0.f, ry = 0.f, rz = 0.f;
                if (!map->GetMapCollisionData().GetDynamicTree().GetObjectHitPos(bot->GetPhaseMask(), from.x, from.y, from.z,
                                                                                 b.x, b.y, b.z, rx, ry, rz, 0.0f))
                    break;
                ScanPoint const hit{rx, ry, rz};
                DungeonLeadKernel::ScanHit sh;
                sh.along = ray.alongStart + DungeonLeadKernel::ScanDist(a, hit);
                sh.x = rx;
                sh.y = ry;
                sh.z = rz - kRayHeights[0] - shift;
                ObjectGuid::LowType id = 0;
                if (NameBlocker(map, bot, from, b, id))
                    sh.key = uint32(id);
                else
                    ++g.unnamedHits;
                g.hits.push_back(sh);
                ScanPoint next;
                if (!DungeonLeadKernel::ScanResumeAfterHit(hit, b, kBehindHit, next))
                    break;
                from = next;
            }
        }
    }

    void StepAggro(Map* map, Player* bot)
    {
        Creature* c = FindCreature(map, g.aggroIds[g.aggroCursor++]);
        if (!WakesForBot(c, bot))
            return;
        float const range = c->GetAggroRange(bot);
        if (range <= 0.f)
            return;
        ScanPoint const at{c->GetPositionX(), c->GetPositionY(), c->GetPositionZ()};
        if (!DungeonLeadKernel::ScanNearPath(g.poly, at.x, at.y, range + 2.f))
            return;
        std::vector<DungeonLeadKernel::ScanApproach> const spots =
            DungeonLeadKernel::ScanApproaches(g.poly, at, range, kAggroStepYd, kAggroSpots, kAggroSpacingYd);
        for (DungeonLeadKernel::ScanApproach const& s : spots)
        {
            Sight const sight = SightBetween(map, bot->GetPhaseMask(), s.at, at);
            if (!sight.stat && !sight.core)
                continue;
            Conflict k;
            k.spawnId = uint32(c->GetSpawnId());
            k.entry = c->GetEntry();
            k.name = c->GetName();
            k.dist = s.dist;
            k.along = s.along;
            k.range = range;
            k.losStatic = sight.stat;
            k.losCore = sight.core;
            k.moving = c->GetDefaultMovementType() != IDLE_MOTION_TYPE;
            g.conflicts.push_back(k);
            return;  // the nearest spot with sight is enough for one creature
        }
    }

    void EmitLeg(Map* map)
    {
        RowPlan const& row = CurrentRow();
        float const legLen = DungeonLeadKernel::ScanPathLength(g.poly);
        std::vector<DungeonLeadKernel::ScanBlock> const blocks = DungeonLeadKernel::ScanMergeHits(g.hits, kMergeGapYd);
        std::string blocksJson = "[";
        uint32 uncovered = 0;
        for (size_t i = 0; i < blocks.size(); ++i)
        {
            DungeonLeadKernel::ScanBlock const& b = blocks[i];
            GameObject* go = b.key ? FindGo(map, b.key) : nullptr;
            uint32 const entry = go ? go->GetEntry() : 0;
            DungeonLeadKernel::ScanCover const cover =
                go ? DungeonLeadKernel::ScanJudgeBlock(entry, go->GetPositionX(), go->GetPositionY(), g.doorRows, g.legFromStep,
                                                       row.step, b.firstAlong, legLen)
                   : DungeonLeadKernel::ScanCover::None;
            if (cover == DungeonLeadKernel::ScanCover::None)
                ++uncovered;
            JsonLine j;
            j.Num("spawn_id", b.key)
                .Num("entry", entry)
                .Str("name", go ? go->GetName() : std::string())
                .Num("type", uint32(go && go->GetGOInfo() ? go->GetGOInfo()->type : 0))
                .Num("state", uint32(go ? go->GetGoState() : 0))
                .Num("along", b.firstAlong)
                .Num("hits", b.hits)
                .Raw("at", Pt(b.x, b.y, b.z))
                .Str("cover", DungeonLeadKernel::ToString(cover));
            if (go)
                j.Raw("go_at", Pt(go->GetPositionX(), go->GetPositionY(), go->GetPositionZ()));
            blocksJson += (i ? "," : "") + j.Done();
        }
        blocksJson += "]";
        std::string polyJson = "[";
        for (size_t i = 0; i < g.poly.size(); ++i)
            polyJson += (i ? "," : "") + Pt(g.poly[i]);
        polyJson += "]";
        std::string conflictJson = "[";
        for (size_t i = 0; i < g.conflicts.size(); ++i)
        {
            Conflict const& k = g.conflicts[i];
            JsonLine j;
            j.Num("spawn_id", k.spawnId)
                .Num("entry", k.entry)
                .Str("name", k.name)
                .Num("dist", k.dist)
                .Num("along", k.along)
                .Num("range", k.range)
                .Bool("los_static", k.losStatic)
                .Bool("los_core", k.losCore)
                .Bool("moving", k.moving);
            conflictJson += (i ? "," : "") + j.Done();
        }
        conflictJson += "]";

        uint32 const nopath = (g.pathType & PATHFIND_NOPATH) ? 1u : 0u;
        float const endGap = g.poly.empty() ? -1.f : DungeonLeadKernel::ScanDist(g.poly.back(), row.at);
        JsonLine l;
        l.Str("record", "leg")
            .Num("from_step", g.legFromStep)
            .Num("to_step", row.step)
            .Num("path_type", g.pathType)
            .Bool("no_path", nopath != 0)
            .Num("path_calls", g.pathCalls)
            .Num("points", uint32(g.poly.size()))
            .Num("length", legLen)
            .Num("end_gap", endGap)
            .Num("unnamed_hits", g.unnamedHits)
            .Raw("poly", polyJson)
            .Raw("blocks", blocksJson)
            .Raw("aggro", conflictJson);
        Emit(l);
        ++g.legs;
        if (!blocks.empty())
            ++g.legsBlocked;
        if (uncovered)
            ++g.legsUncovered;
        if (nopath)
            ++g.legsNoPath;
        g.conflictsTotal += uint32(g.conflicts.size());
    }

    void WriteArrival(Map* map, Player* bot)
    {
        RowPlan const& row = CurrentRow();
        std::string states = "[";
        bool first = true;
        // only the doors, buttons and models listed by the snapshot, never the whole store
        for (ObjectGuid::LowType const id : g.stateGos)
        {
            GameObject* go = FindGo(map, id);
            if (!go || !go->GetGOInfo())
                continue;
            if (go->GetExactDist(row.at.x, row.at.y, row.at.z) > kStateRadius)
                continue;
            states += std::string(first ? "" : ",") + "[" + std::to_string(uint32(id)) + "," + std::to_string(uint32(go->GetGoState())) + "," +
                      (go->m_model && go->m_model->isEnabled() ? "1" : "0") + "]";
            first = false;
        }
        states += "]";
        JsonLine l;
        l.Str("record", "arrive")
            .Num("step", row.step)
            .Raw("row", Pt(row.at))
            .Raw("bot", Pt(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()))
            .Bool("alive", bot->IsAlive())
            .Num("bot_off", bot->GetExactDist(row.at.x, row.at.y, row.at.z))
            .Raw("go_states", states);
        Emit(l);
    }

    void WriteSample(Map* map, Player* bot, uint32 tMs)
    {
        std::string u = "[";
        bool first = true;
        float const radius = sDungeonLeadConfig.dungeonLeadScanSampleRadius;
        for (ObjectGuid::LowType id : g.movers)
        {
            Creature* c = FindCreature(map, id);
            if (!c || !c->IsInWorld() || !c->IsAlive() || bot->GetExactDist(c) > radius)
                continue;
            u += std::string(first ? "" : ",") + "[" + std::to_string(uint32(id)) + "," + F1(c->GetPositionX()) + "," + F1(c->GetPositionY()) +
                 "," + F1(c->GetPositionZ()) + "]";
            first = false;
        }
        u += "]";
        JsonLine l;
        l.Str("record", "sample").Num("step", CurrentRow().step).Num("t_ms", tMs).Raw("u", u);
        Emit(l);
    }

    void TickWalk(Map* map, Player* bot, Budget& budget)
    {
        if (g.rowIdx >= g.rows.size())
        {
            Finish(DungeonLeadKernel::ScanEnd::Complete, std::string());
            return;
        }
        HoldBot(bot);
        switch (g.leg)
        {
            case Leg::Init:
                ResetLeg();
                g.leg = Leg::Path;
                return;
            case Leg::Path:
                // a long way is searched in pieces, as many as the budget allows
                do
                    StepPath(bot);
                while (!g.pathDone && budget.More());
                if (g.pathDone)
                {
                    g.rays = DungeonLeadKernel::ScanRays(g.poly, kRayMaxYd, kRayHeights[0]);
                    g.rayCursor = 0;
                    g.leg = Leg::Rays;
                }
                return;
            case Leg::Rays:
                while (g.rayCursor < g.rays.size() && budget.More())
                    StepRay(map, bot, g.rays[g.rayCursor++]);
                if (g.rayCursor >= g.rays.size())
                    g.leg = Leg::Aggro;
                return;
            case Leg::Aggro:
                while (g.aggroCursor < g.aggroIds.size() && budget.More())
                    StepAggro(map, bot);
                if (g.aggroCursor >= g.aggroIds.size())
                    g.leg = Leg::Emit;
                return;
            case Leg::Emit:
                EmitLeg(map);
                g.hops = DungeonLeadKernel::ScanHops(g.poly, sDungeonLeadConfig.dungeonLeadScanStepYards);
                if (g.hops.empty())
                    g.hops.push_back(CurrentRow().at);
                g.hopIdx = 0;
                g.hopTs = 0;
                g.hopRetries = 0;
                g.leg = Leg::Hops;
                return;
            case Leg::Hops:
            {
                ScanPoint const spot = g.hops[g.hopIdx];
                if (!g.hopTs)
                {
                    g.hopTs = getMSTime();
                    bot->NearTeleportTo(spot.x, spot.y, spot.z + 0.3f, bot->GetOrientation());
                    return;
                }
                DungeonLeadKernel::ScanHopFacts f;
                f.beingTeleported = bot->IsBeingTeleported();
                f.onMap = bot->GetMapId() == g.mapId;
                f.distToSpot = bot->GetExactDist(spot.x, spot.y, spot.z);
                f.msSinceOrder = GetMSTimeDiffToNow(g.hopTs);
                f.retries = g.hopRetries;
                switch (DungeonLeadKernel::DecideScanHop(f))
                {
                    case DungeonLeadKernel::ScanHop::Wait:
                        return;
                    case DungeonLeadKernel::ScanHop::Retry:
                        ++g.hopRetries;
                        g.hopTs = 0;
                        return;
                    case DungeonLeadKernel::ScanHop::Failed:
                        Finish(DungeonLeadKernel::ScanEnd::HopFailed,
                               "the bot did not land near row " + std::to_string(CurrentRow().step));
                        return;
                    case DungeonLeadKernel::ScanHop::Arrived:
                        ++g.hopsDone;
                        g.hopTs = 0;
                        g.hopRetries = 0;
                        if (++g.hopIdx >= g.hops.size())
                            g.leg = Leg::Arrive;
                        return;
                }
                return;
            }
            case Leg::Arrive:
                WriteArrival(map, bot);
                g.dwellTs = getMSTime();
                g.sampleTs = 0;
                g.sampleN = 0;
                g.leg = Leg::Dwell;
                return;
            case Leg::Dwell:
            {
                uint32 const dwellMs = sDungeonLeadConfig.dungeonLeadScanDwellSeconds * 1000;
                uint32 const every = sDungeonLeadConfig.dungeonLeadScanSampleSeconds * 1000;
                uint32 const spent = GetMSTimeDiffToNow(g.dwellTs);
                if (dwellMs && (!g.sampleTs || GetMSTimeDiffToNow(g.sampleTs) >= every) && spent <= dwellMs)
                {
                    g.sampleTs = getMSTime();
                    WriteSample(map, bot, spent);
                    ++g.sampleN;
                }
                if (spent >= dwellMs)
                {
                    RowPlan const& row = CurrentRow();
                    g.legFrom = DungeonLeadKernel::ScanLegStart(row.at, row.hasDrop, row.drop);
                    g.legFromStep = row.step;
                    ++g.rowIdx;
                    g.leg = Leg::Init;
                }
                return;
            }
        }
    }
}

// -------------------------------------------------------------------------------------------
// Public
// -------------------------------------------------------------------------------------------

bool DungeonLead::ScanActive() { return g_active; }

bool DungeonLead::IsScanBot(ObjectGuid guid) { return g_active && g.bot && g.bot == guid; }

std::string DungeonLead::StartScan(std::vector<uint32> const& lfgIds)
{
    if (!sDungeonLeadConfig.dungeonLeadScanEnabled)
        return "The scan is off (AiPlayerbot.DungeonLead.ScanEnabled = 0)";
    if (g_active)
        return "A scan is already running - " + ScanStatus();
    if (lfgIds.empty())
        return "No dungeons given";
    // (a solo queue fill of a real player is no test session)
    if (DungeonLead::ValidationRunning() || DungeonLead::ActiveCanaryCount(/*withQueueFills*/ false) > 0)
        return "A validation campaign or a test session is running - wait for it or stop it first";
    for (uint32 id : lfgIds)
        if (!TargetLevel(id) || !sDungeonRouteMgr.GetByLfgId(id))
            return "No LFG dungeon with a route for id " + std::to_string(id);
    g_queue.assign(lfgIds.begin(), lfgIds.end());
    g_active = true;
    g_done = 0;
    return "Scanning " + std::to_string(lfgIds.size()) + " dungeon(s); the files go to the log directory";
}

std::string DungeonLead::StopScan()
{
    if (!g_active)
        return "No scan running";
    g_queue.clear();
    if (g.stage == Stage::Idle)
    {
        g_active = false;
        return "Scan stopped";
    }
    Finish(DungeonLeadKernel::ScanEnd::Stopped, "stopped on request");
    return "Scan stopped";
}

std::string DungeonLead::ScanStatus()
{
    if (!g_active)
        return g_done ? "Last scan: " + std::to_string(g_done) + " dungeon(s) done" : "No scan running";
    static char const* const names[] = {"idle", "acquire", "wait_bot", "enter", "wait_map", "snapshot", "probes", "walk", "exit"};
    std::string out = "Scan lfg " + std::to_string(g.lfgId) + " " + names[int(g.stage)];
    if (g.stage == Stage::Walk)
        out += " row " + std::to_string(std::min(g.rowIdx + 1, g.rows.size())) + "/" + std::to_string(g.rows.size()) + ", " +
               std::to_string(g.legsBlocked) + " blocked legs, " + std::to_string(g.legsUncovered) + " with no door row";
    out += ", " + std::to_string(g_queue.size()) + " queued, " + std::to_string(GetMSTimeDiffToNow(g.startedTs) / 1000) + " s";
    return out;
}

void DungeonLead::ScanTick()
{
    static uint32 const firstTick = getMSTime();
    static bool autostartDone = false;
    static bool tried = false;
    static uint32 firstTry = 0, lastTry = 0, tries = 0;
    if (!autostartDone && GetMSTimeDiffToNow(firstTick) >= kAutostartDelayMs)
    {
        // a try at the start, then every 30 s while a campaign or a test session stands in the way, for 15 minutes at most
        uint32 const now = getMSTime();
        switch (DungeonLeadKernel::JudgeAutostart(tried, tried ? getMSTimeDiff(firstTry, now) : 0,
                                                  tried ? getMSTimeDiff(lastTry, now) : 0))
        {
            case DungeonLeadKernel::AutostartStep::Wait:
                break;
            case DungeonLeadKernel::AutostartStep::GiveUp:
                autostartDone = true;
                SLog("autostart: given up after " + std::to_string(tries) + " tries");
                break;
            case DungeonLeadKernel::AutostartStep::Try:
            {
                if (!tried)
                {
                    tried = true;
                    firstTry = now ? now : 1;
                }
                lastTry = now ? now : 1;
                ++tries;
                std::vector<uint32> ids;
                std::stringstream ss(sDungeonLeadConfig.dungeonLeadScanAutostart);
                std::string tok;
                while (std::getline(ss, tok, ','))
                    try
                    {
                        ids.push_back(static_cast<uint32>(std::stoul(tok)));
                    }
                    catch (std::exception const&)
                    {
                        // a blank or non-numeric entry is skipped
                    }
                if (ids.empty())
                {
                    autostartDone = true;
                    break;
                }
                if (DungeonLead::ValidationRunning() || DungeonLead::ActiveCanaryCount(/*withQueueFills*/ false) > 0)
                {
                    SLog("autostart: waiting (try " + std::to_string(tries) + "): a validation campaign or a test session is running - next try in " +
                         std::to_string(DungeonLeadKernel::kAutostartRetryMs / 1000) + " s, given up after " +
                         std::to_string(DungeonLeadKernel::kAutostartGiveUpMs / 60000) + " min");
                    break;
                }
                autostartDone = true;
                SLog("autostart: " + StartScan(ids));
                break;
            }
        }
    }

    if (!g_active)
        return;
    if (g_lastTick && GetMSTimeDiffToNow(g_lastTick) < kTickMs)
        return;
    g_lastTick = getMSTime();
    Budget budget;

    if (g.stage == Stage::Idle)
    {
        if (g_queue.empty())
        {
            g_active = false;
            return;
        }
        uint32 const next = g_queue.front();
        g_queue.pop_front();
        std::string const why = BeginRun(next);
        if (!why.empty())
            SLog("lfg " + std::to_string(next) + " not scanned: " + why);
        return;
    }

    if (!g.ended && GetMSTimeDiffToNow(g.startedTs) > sDungeonLeadConfig.dungeonLeadScanTimeoutMinutes * 60 * 1000)
        Finish(DungeonLeadKernel::ScanEnd::TimedOut, "the scan took too long");

    Player* bot = BotPlayer();
    if (g.stage == Stage::Exit)
    {
        // The bot is sent out once any teleport it is in has landed (a character between two maps is found
        // by the connected lookup only), held still meanwhile; the lease ends when it is out.
        Player* const conn = g.bot ? ObjectAccessor::FindConnectedPlayer(g.bot) : nullptr;
        bool const late = GetMSTimeDiffToNow(g.stageTs) > kExitWaitMs;
        if (conn && !late)
        {
            if (conn->IsInWorld())
                HoldBot(conn);
            if (conn->IsBeingTeleported())
            {
                Flush();
                return;
            }
            if (conn->IsInWorld() && conn->GetMapId() == g.mapId)
            {
                if (!g.exitTs || GetMSTimeDiffToNow(g.exitTs) > 5000)
                {
                    g.exitTs = getMSTime();
                    conn->TeleportToEntryPoint();
                }
                Flush();
                return;
            }
        }
        CloseRun();
        Flush();
        return;
    }

    switch (g.stage)
    {
        case Stage::Acquire:
            TickAcquire();
            break;
        case Stage::WaitBot:
            TickWaitBot();
            break;
        case Stage::Enter:
            TickEnter();
            break;
        case Stage::WaitMap:
        {
            if (!bot || !bot->IsInWorld())
            {
                if (GetMSTimeDiffToNow(g.stageTs) > kEnterWaitMs)
                    Finish(DungeonLeadKernel::ScanEnd::EntryFailed, "the bot did not arrive");
                break;
            }
            HoldBot(bot);
            if (bot->GetMapId() == g.mapId && !bot->IsBeingTeleported() && bot->GetMap()->IsDungeon())
            {
                Map* map = bot->GetMap();
                if (DungeonLeadKernel::VerifyDungeonDifficulty(g.wantedDifficulty, uint32(map->GetDifficulty())) ==
                    DungeonLeadKernel::DifficultyVerdict::Mismatch)
                {
                    Finish(DungeonLeadKernel::ScanEnd::WrongDifficulty, "the instance runs on another difficulty");
                    break;
                }
                g_entries[g.account].push_back(NowSec());
                EnterStage(Stage::Snapshot);
                break;
            }
            // a teleport can silently not land: ordered again, a few times
            if (!bot->IsBeingTeleported() && GetMSTimeDiffToNow(g.enterTs) > kEnterRetryMs && ++g.enterTries < kEnterTries)
            {
                EnterStage(Stage::Enter);
                break;
            }
            if (GetMSTimeDiffToNow(g.stageTs) > kEnterWaitMs)
                Finish(DungeonLeadKernel::ScanEnd::EntryFailed,
                       "the bot did not arrive, entry check " + std::to_string(uint32(sMapMgr->PlayerCannotEnter(g.mapId, bot, false))));
            break;
        }
        case Stage::Snapshot:
        case Stage::Probes:
        case Stage::Walk:
        {
            Map* map = BotMap(bot);
            if (!map || bot->GetMapId() != g.mapId)
            {
                Finish(DungeonLeadKernel::ScanEnd::BotLost, "the bot left the dungeon");
                break;
            }
            if (!bot->IsAlive())
            {
                if (GetMSTimeDiffToNow(g.stageTs) > kDeadWaitMs)
                    Finish(DungeonLeadKernel::ScanEnd::BotLost, "the bot died");
                break;
            }
            HoldBot(bot);
            if (g.stage == Stage::Snapshot)
                TickSnapshot(map, bot, budget);
            else if (g.stage == Stage::Probes)
                TickProbes(map, bot, budget);
            else
                TickWalk(map, bot, budget);
            break;
        }
        default:
            break;
    }
    Flush();
}
