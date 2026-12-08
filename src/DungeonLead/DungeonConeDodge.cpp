/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

// A named boss cast's frontal cone (DungeonLeadKernels.h, "A boss's cast frontal cone"). The cast is read
// from the creature in the bot's own AI tick (a map thread, the map the boss is on); what leaves the tick
// is a record per member and cast under a lock, written to the telemetry by the world thread.

#include "DungeonConeDodge.h"

#include "Creature.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonRouteMgr.h"
#include "DungeonTelemetryV2.h"
#include "GenericSpellActions.h"
#include "Group.h"
#include "Map.h"
#include "MotionMaster.h"
#include "MovementActions.h"
#include "ObjectAccessor.h"
#include "PathGenerator.h"
#include "Player.h"
#include "Playerbots.h"
#include "ScriptMgr.h"
#include "Spell.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Timer.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace
{
    using DungeonLeadKernel::ConeZone;

    // A bot's own objects read the creature at most this often.
    constexpr uint32 kReadTtlMs = 100;
    // The point id of the dodge's walk (MotionMaster::MovePoint).
    constexpr uint32 kDodgePointId = 0xD0D6E;
    // A cast no bot has been seen in for this long is closed out by the world thread.
    constexpr uint32 kStaleMs = 12000;
    constexpr size_t kMaxPending = 512;
    // The candidate's way must not be much longer than the straight line.
    constexpr float kPathSlackFactor = 2.0f;
    constexpr float kPathSlackYd = 4.0f;
    // A spot on another floor is no spot.
    constexpr float kSpotMaxStepZ = 6.0f;

    // A bot of a running session: its group's leader has the session's state.
    bool InSession(Player* bot)
    {
        Group* group = bot->GetGroup();
        return group && sDungeonRouteMgr.HasState(group->GetLeaderGUID());
    }

    uint32 FightIdOf(ObjectGuid leader)
    {
        return sDungeonRouteMgr.HasState(leader) ? sDungeonRouteMgr.State(leader).fightId : 0;
    }

    char const* RoleOf(Player* p)
    {
        return PlayerbotAI::IsTank(p) ? "tank" : PlayerbotAI::IsHeal(p) ? "healer" : "dps";
    }

    // One member's cast: where it stood when the cast was first seen and when it was last seen.
    struct Dodge
    {
        uint64 bossGuid = 0;
        uint32 spellId = 0;
        uint32 bossEntry = 0;
        std::string bossName;
        uint32 castMs = 0;
        uint32 firstMs = 0;      // getMSTime() of the first sight
        uint32 lastMs = 0;
        uint32 leftAtFirst = 0;  // of the cast, at the first sight
        bool inStart = false;
        bool inLast = false;
        bool alive = true;
        bool tried = false;      // a walk was ordered
        uint8 moves = 0;
        uint8 failedSearches = 0;
        uint32 lastMoveMs = 0;
        int32 outAfterMs = -1;   // from the first sight to the first sight outside the zone after a walk order
        float startDist = 0.f, startAngle = 0.f, endDist = 0.f, endAngle = 0.f;
        std::string name, role;
        bool leader = false;
        uint64 memberGuid = 0;
        uint64 leaderGuid = 0;   // the group's leader at the first sight, whose session the event belongs to
        uint32 fightId = 0;      // the leader's fight at the first sight
    };

    // The member's closed-out casts, for the world thread.
    struct Pending
    {
        Dodge d;
        char const* outcome = "";
    };

    std::mutex g_dodgeMtx;
    std::unordered_map<uint64, Dodge> g_dodges;   // by member guid
    std::vector<Pending> g_pending;
    std::atomic<uint32> g_open{0};                // g_dodges.size(), readable without the lock

    // One reader per bot (see ConeReaderFor); the map's nodes do not move.
    std::mutex g_readersMtx;
    std::unordered_map<uint64, DungeonLead::ConeCastReader> g_readers;

    void ClosePending(Dodge const& d)
    {
        // caller holds g_dodgeMtx
        if (g_pending.size() >= kMaxPending)
            return;
        Pending p;
        p.d = d;
        p.outcome = DungeonLeadKernel::ConeOutcome(d.inStart, d.inLast, d.alive, d.tried);
        g_pending.push_back(std::move(p));
    }

    // The tick sees no cast any more: a record that is open is the cast that has ended.
    void CloseIfOpen(Player* bot)
    {
        if (!g_open.load(std::memory_order_relaxed))
            return;
        std::lock_guard<std::mutex> lock(g_dodgeMtx);
        auto const it = g_dodges.find(bot->GetGUID().GetRawValue());
        if (it == g_dodges.end())
            return;
        it->second.alive = bot->IsAlive();
        ClosePending(it->second);
        g_dodges.erase(it);
        g_open.store(uint32(g_dodges.size()), std::memory_order_relaxed);
    }

    // Whether the dodge has given up on a member: no open way out found, or its walk orders used up.
    // Caller holds g_dodgeMtx.
    bool GivenUpLocked(Player* bot, Dodge const& d, uint32 now)
    {
        return DungeonLeadKernel::ConeGivenUp(d.moves, d.moves ? getMSTimeDiff(d.lastMoveMs, now) : 0, d.failedSearches,
                                              bot->isMoving());
    }

    bool CanWalk(Player* bot)
    {
        // rooted, stunned, feared, confused, charmed, in flight, jumping or knocked back, charging, in a vehicle
        return !bot->HasUnitState(UNIT_STATE_LOST_CONTROL | UNIT_STATE_NOT_MOVE | UNIT_STATE_IN_FLIGHT) && !bot->IsCharmed() &&
               !bot->GetVehicle() && !bot->Unit::IsFalling();
    }

    DungeonLeadKernel::ConeFacts FactsFor(Player* bot, DungeonLead::ConeCast const& c)
    {
        DungeonLeadKernel::ConeFacts f;
        f.applies = c.applies;
        f.alive = bot->IsAlive();
        f.canMove = CanWalk(bot);
        f.inZone = DungeonLeadKernel::InConeZone(c.zone, bot->GetPositionX(), bot->GetPositionY());
        f.distToCaster = DungeonLeadKernel::ConeDistance(c.zone, bot->GetPositionX(), bot->GetPositionY());
        f.radius = c.zone.radius;
        f.leftMs = c.leftMs;
        {
            std::lock_guard<std::mutex> lock(g_dodgeMtx);
            auto const it = g_dodges.find(bot->GetGUID().GetRawValue());
            f.givenUp = it != g_dodges.end() && GivenUpLocked(bot, it->second, getMSTime());
        }
        return f;
    }

    // The record of this member's cast: opened at the first sight, updated at every one.
    void Observe(Player* bot, DungeonLead::ConeCast const& c, DungeonLeadKernel::ConeFacts const& f)
    {
        uint32 const now = getMSTime();
        uint64 const key = bot->GetGUID().GetRawValue();
        float const angle = DungeonLeadKernel::ConeAngleDeg(c.zone, bot->GetPositionX(), bot->GetPositionY());
        std::lock_guard<std::mutex> lock(g_dodgeMtx);
        auto it = g_dodges.find(key);
        // a record of another cast (the boss cast again before this bot's AI saw the gap): closed out
        if (it != g_dodges.end() && (it->second.bossGuid != c.bossGuid || it->second.spellId != c.spellId ||
                                     getMSTimeDiff(it->second.lastMs, now) > 2000 ||
                                     getMSTimeDiff(it->second.firstMs, now) > c.castMs + 1500))
        {
            ClosePending(it->second);
            g_dodges.erase(it);
            it = g_dodges.end();
        }
        if (it == g_dodges.end())
        {
            Dodge d;
            d.bossGuid = c.bossGuid;
            d.bossEntry = c.bossEntry;
            d.bossName = c.bossName;
            d.spellId = c.spellId;
            d.castMs = c.castMs;
            d.firstMs = now;
            d.leftAtFirst = c.leftMs;
            d.inStart = f.inZone;
            d.startDist = f.distToCaster;
            d.startAngle = angle;
            d.name = bot->GetName();
            d.role = RoleOf(bot);
            Group* group = bot->GetGroup();
            d.leaderGuid = group ? group->GetLeaderGUID().GetRawValue() : 0;
            d.leader = d.leaderGuid == key;
            d.fightId = group ? FightIdOf(group->GetLeaderGUID()) : 0;
            d.memberGuid = key;
            it = g_dodges.emplace(key, std::move(d)).first;
        }
        Dodge& d = it->second;
        d.lastMs = now;
        d.inLast = f.inZone;
        d.alive = f.alive;
        d.endDist = f.distToCaster;
        d.endAngle = angle;
        if (d.tried && !f.inZone && d.outAfterMs < 0)
            d.outAfterMs = int32(getMSTimeDiff(d.firstMs, now));
        g_open.store(uint32(g_dodges.size()), std::memory_order_relaxed);
    }

    // The ground under a spot, or INVALID_HEIGHT.
    float GroundAt(Player* bot, float x, float y)
    {
        Map* map = bot->GetMap();
        if (!map)
            return INVALID_HEIGHT;
        float const z = map->GetHeight(bot->GetPhaseMask(), x, y, bot->GetPositionZ() + 2.0f);
        if (z <= INVALID_HEIGHT + 1.0f || std::fabs(z - bot->GetPositionZ()) > kSpotMaxStepZ)
            return INVALID_HEIGHT;
        return z;
    }

    // Whether a cast time of the action would stop a walk: the bot's own cast of a spell with a cast time,
    // by the spell the action casts (also for the actions that name a target, like a heal on a party member).
    bool TakesCastTime(PlayerbotAI* botAI, Action* action)
    {
        CastSpellAction* cast = dynamic_cast<CastSpellAction*>(action);
        if (!cast)
            return false;
        uint32 const spellId = botAI->GetAiObjectContext()->GetValue<uint32>("spell id", cast->getSpell())->Get();
        SpellInfo const* info = spellId ? sSpellMgr->GetSpellInfo(spellId) : nullptr;
        return info && info->CalcCastTime(botAI->GetBot()) != 0;
    }

    // The zone of a named cast: the cone of the spell's own target type and radius, from the caster.
    ConeZone ZoneOf(Unit* caster, SpellInfo const* info)
    {
        uint32 targetType = 0;
        float radius = 0.0f;
        for (SpellEffectInfo const& effect : info->Effects)
        {
            if (!effect.IsEffect())
                continue;
            for (uint32 t : {uint32(effect.TargetA.GetTarget()), uint32(effect.TargetB.GetTarget())})
                if (t == 24 || t == 54 || t == 104)
                {
                    targetType = t;
                    radius = effect.CalcRadius(caster);
                    break;
                }
            if (targetType)
                break;
        }
        if (radius <= 0.0f)
            radius = 10.0f;  // a named spell whose data say no cone: the reach of Smash
        // the cast's own cone angle, as the core takes it
        SpellCone const* row = sSpellMgr->GetSpellCone(info->Id);
        float const degrees = DungeonLeadKernel::ConeDegreesFor(targetType, row ? int(row->cone_degrees) : 0);
        return DungeonLeadKernel::MakeConeZone(caster->GetPositionX(), caster->GetPositionY(), caster->GetOrientation(),
                                               radius, degrees);
    }

    // The named cast the creature is in the middle of preparing, or null.
    Spell* NamedCastOf(Creature* c, uint32 mode, uint32 mapId)
    {
        if (!c || !c->IsAlive() || !c->HasUnitState(UNIT_STATE_CASTING))
            return nullptr;
        Spell* spell = c->GetCurrentSpell(CURRENT_GENERIC_SPELL);
        if (!spell || spell->getState() != SPELL_STATE_PREPARING || !spell->GetSpellInfo())
            return nullptr;
        return DungeonLeadKernel::ConeCastApplies(mode, mapId, spell->GetSpellInfo()->Id) ? spell : nullptr;
    }

    // Among the units this player is in combat with.
    Creature* NamedCasterAmong(Player* who, uint32 mode, uint32 mapId, Spell*& spell)
    {
        for (auto const& entry : who->GetCombatManager().GetPvECombatRefs())
        {
            Unit* other = entry.second->GetOther(who);
            Creature* c = other ? other->ToCreature() : nullptr;
            if (Spell* s = NamedCastOf(c, mode, mapId))
            {
                spell = s;
                return c;
            }
        }
        return nullptr;
    }
}

DungeonLead::ConeCastReader& DungeonLead::ConeReaderFor(Player* bot)
{
    std::lock_guard<std::mutex> lock(g_readersMtx);
    return g_readers[bot->GetGUID().GetRawValue()];
}

DungeonLead::ConeCast const& DungeonLead::ConeCastReader::Get(PlayerbotAI* botAI)
{
    uint32 const now = getMSTime();
    if (m_read && getMSTimeDiff(m_readAt, now) < kReadTtlMs)
        return m_cast;
    m_read = true;
    m_readAt = now;
    m_cast = ConeCast();

    // the cheap questions first: the switch, the bot, the map
    uint32 const mode = sDungeonLeadConfig.dungeonLeadConeDodge;
    Player* bot = botAI->GetBot();
    if (mode == DungeonLeadKernel::kConeDodgeOff || !bot || !bot->IsAlive() || !bot->IsInCombat())
        return m_cast;
    Map* map = bot->GetMap();
    if (!map || !DungeonLeadKernel::ConeMapHasNamedCast(map->GetId()))
        return m_cast;
    // never for a real player's character or a simulated player
    if (!DungeonLead::IsBotActor(bot) || !InSession(bot))
        return m_cast;

    // the caster is among the units the bot, or else someone of its group, is in combat with
    Spell* spell = nullptr;
    Creature* boss = NamedCasterAmong(bot, mode, map->GetId(), spell);
    if (!boss)
        if (Group* group = bot->GetGroup())
            for (Group::MemberSlot const& slot : group->GetMemberSlots())
            {
                Player* member = slot.guid == bot->GetGUID() ? nullptr : ObjectAccessor::FindPlayer(slot.guid);
                if (!member || !member->IsInWorld() || member->GetMap() != map || !member->IsAlive())
                    continue;
                boss = NamedCasterAmong(member, mode, map->GetId(), spell);
                if (boss)
                    break;
            }
    if (!boss || !spell)
        return m_cast;

    SpellInfo const* info = spell->GetSpellInfo();
    m_cast.applies = true;
    m_cast.bossGuid = boss->GetGUID().GetRawValue();
    m_cast.bossEntry = boss->GetEntry();
    m_cast.bossName = boss->GetName();
    m_cast.spellId = info->Id;
    m_cast.castMs = uint32(std::max<int32>(0, spell->GetCastTime()));
    m_cast.leftMs = uint32(std::max<int32>(0, spell->GetCastTimeRemaining()));
    m_cast.zone = ZoneOf(boss, info);
    return m_cast;
}

std::vector<NextAction> DungeonLeadConeDodgeStrategy::getDefaultActions()
{
    // above everything a class does in a fight, like mod-playerbots' own `avoid aoe`
    return {NextAction("dungeon lead cone dodge", ACTION_EMERGENCY)};
}

void DungeonLeadConeDodgeStrategy::InitMultipliers(std::vector<Multiplier*>& multipliers)
{
    multipliers.push_back(new DungeonLeadConeDodgeMultiplier(botAI));
}

DungeonLead::ConeCastReader& DungeonLeadConeDodgeAction::Reader()
{
    if (!m_reader)
        m_reader = &DungeonLead::ConeReaderFor(botAI->GetBot());
    return *m_reader;
}

bool DungeonLeadConeDodgeAction::isUseful()
{
    Player* bot = botAI->GetBot();
    DungeonLead::ConeCast const& cast = Reader().Get(botAI);
    if (!cast.applies)
    {
        CloseIfOpen(bot);
        return false;
    }
    DungeonLeadKernel::ConeFacts facts = FactsFor(bot, cast);
    Observe(bot, cast, facts);
    facts.givenUp = FactsFor(bot, cast).givenUp;
    bool const channelling = bot->GetCurrentSpell(CURRENT_CHANNELED_SPELL) != nullptr;
    if (DungeonLeadKernel::DecideConeAct(facts, channelling) == DungeonLeadKernel::ConeAct::None)
        return false;
    // a walk that was ordered a moment ago is on its way
    uint32 const now = getMSTime();
    std::lock_guard<std::mutex> lock(g_dodgeMtx);
    auto const it = g_dodges.find(bot->GetGUID().GetRawValue());
    if (it == g_dodges.end())
        return true;
    Dodge const& d = it->second;
    return !d.moves || getMSTimeDiff(d.lastMoveMs, now) >= DungeonLeadKernel::kConeMoveRepeatMs;
}

bool DungeonLeadConeDodgeAction::Execute(Event /*event*/)
{
    Player* bot = botAI->GetBot();
    DungeonLead::ConeCast const& cast = Reader().Get(botAI);
    if (!cast.applies)
        return false;
    DungeonLeadKernel::ConeFacts const facts = FactsFor(bot, cast);
    bool const channelling = bot->GetCurrentSpell(CURRENT_CHANNELED_SPELL) != nullptr;
    DungeonLeadKernel::ConeAct const act = DungeonLeadKernel::DecideConeAct(facts, channelling);
    if (act == DungeonLeadKernel::ConeAct::None)
        return false;
    float const px = bot->GetPositionX(), py = bot->GetPositionY();
    for (DungeonLeadKernel::ConePoint const& spot : DungeonLeadKernel::ConeDodgeCandidates(cast.zone, px, py))
    {
        float const z = GroundAt(bot, spot.x, spot.y);
        if (z <= INVALID_HEIGHT)
            continue;
        PathGenerator path(bot);
        path.CalculatePath(spot.x, spot.y, z);
        PathType const type = path.GetPathType();
        if (type & (PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH | PATHFIND_FARFROMPOLY | PATHFIND_INCOMPLETE))
            continue;
        float const straight = std::hypot(spot.x - px, spot.y - py);
        if (path.getPathLength() > straight * kPathSlackFactor + kPathSlackYd)
            continue;
        // a channel holds up a walk order that would still count as sent: the channel ends first
        if (act == DungeonLeadKernel::ConeAct::InterruptAndWalk)
            bot->InterruptSpell(CURRENT_CHANNELED_SPELL);
        if (bot->IsSitState())
            bot->SetStandState(UNIT_STAND_STATE_STAND);
        bot->GetMotionMaster()->MovePoint(kDodgePointId, spot.x, spot.y, z, FORCED_MOVEMENT_NONE, 0.0f, 0.0f, true, true);
        std::lock_guard<std::mutex> lock(g_dodgeMtx);
        auto const it = g_dodges.find(bot->GetGUID().GetRawValue());
        if (it != g_dodges.end())
        {
            it->second.tried = true;
            ++it->second.moves;
            it->second.lastMoveMs = getMSTime();
        }
        return true;
    }
    // no open way out: counted, and after kConeMaxSearches the member is the class AI's again
    std::lock_guard<std::mutex> lock(g_dodgeMtx);
    auto const it = g_dodges.find(bot->GetGUID().GetRawValue());
    if (it != g_dodges.end() && it->second.failedSearches < 255)
        ++it->second.failedSearches;
    return false;
}

float DungeonLeadConeDodgeMultiplier::GetValue(Action* action)
{
    if (!action)
        return 1.0f;
    if (!m_reader)
        m_reader = &DungeonLead::ConeReaderFor(botAI->GetBot());
    DungeonLead::ConeCast const& cast = m_reader->Get(botAI);
    if (!cast.applies)
        return 1.0f;
    Player* bot = botAI->GetBot();
    std::string const name = action->getName();
    DungeonLeadKernel::ConeActionKind kind;
    kind.upstreamDodge = DungeonLeadKernel::IsUpstreamConeDodge(name);
    kind.movement = dynamic_cast<MovementAction*>(action) != nullptr;
    kind.gapCloser = DungeonLeadKernel::IsGapCloserAction(name);
    kind.timedCast = TakesCastTime(botAI, action);
    return DungeonLeadKernel::ConeBlocksAction(FactsFor(bot, cast), kind, bot->isMoving()) ? 0.0f : 1.0f;
}

void DungeonLead::FlushConeDodgeEvents()
{
    std::vector<Pending> out;
    {
        std::lock_guard<std::mutex> lock(g_dodgeMtx);
        if (g_dodges.empty() && g_pending.empty())
            return;
        uint32 const now = getMSTime();
        for (auto it = g_dodges.begin(); it != g_dodges.end();)
        {
            if (getMSTimeDiff(it->second.lastMs, now) > kStaleMs)
            {
                // not seen since: it died or left the map
                Player* member = ObjectAccessor::FindPlayer(ObjectGuid(it->first));
                it->second.alive = member && member->IsAlive();
                ClosePending(it->second);
                it = g_dodges.erase(it);
            }
            else
                ++it;
        }
        g_open.store(uint32(g_dodges.size()), std::memory_order_relaxed);
        out.swap(g_pending);
    }
    for (Pending const& p : out)
    {
        Dodge const& d = p.d;
        Player* leader = ObjectAccessor::FindPlayer(ObjectGuid(d.leaderGuid));
        PlayerbotAI* leaderAI = leader ? GET_PLAYERBOT_AI(leader) : nullptr;
        if (!leaderAI)
            continue;
        DungeonLead::RecordEventV2(
            leaderAI, "cone_dodge",
            DungeonLeadKernel::JsonLine()
                .Num("fight_id", d.fightId)
                .Str("name", d.name)
                .Str("role", d.role)
                .Bool("leader", d.leader)
                .Str("boss", d.bossName)
                .Num("entry", d.bossEntry)
                .Num("spell_id", d.spellId)
                .Num("cast_ms", d.castMs)
                .Num("left_ms", d.leftAtFirst)
                .Bool("in_zone_start", d.inStart)
                .Bool("in_zone_end", d.inLast)
                .Bool("tried", d.tried)
                .Num("moves", uint32_t(d.moves))
                .Num("out_after_ms", d.outAfterMs)
                .Num("dist_start", d.startDist)
                .Num("angle_start", d.startAngle)
                .Num("dist_end", d.endDist)
                .Num("angle_end", d.endAngle)
                .Str("outcome", p.outcome)
                .Done());
    }
}

namespace
{
    // The moment the boss starts a named cast: a member of a session that is in the zone and in the middle
    // of a cast or a channel has it stopped. A bot that is preparing a cast does not reach its engine
    // (PlayerbotAI::UpdateAI waits for the cast), so nothing else could. The hook runs on the map thread
    // that updates the boss, the thread of every bot of that map; RequestSpellInterrupt only sets the
    // bot's flag, which its next tick acts on (mod-playerbots' own encounter scripts call it the same way).
    class DungeonLeadConeSpellScript : public AllSpellScript
    {
    public:
        DungeonLeadConeSpellScript() : AllSpellScript("DungeonLeadConeSpellScript", {ALLSPELLHOOK_ON_PREPARE}) {}

        void OnSpellPrepare(Spell* /*spell*/, Unit* caster, SpellInfo const* info) override
        {
            // the cheapest questions first: this hook is called for every spell of the server
            if (!info || !DungeonLeadKernel::IsNamedConeSpell(info->Id) || !caster)
                return;
            uint32 const mode = sDungeonLeadConfig.dungeonLeadConeDodge;
            Map* map = caster->GetMap();
            if (!map || !DungeonLeadKernel::ConeCastApplies(mode, map->GetId(), info->Id))
                return;
            ConeZone const zone = ZoneOf(caster, info);
            Spell* spell = caster->GetCurrentSpell(CURRENT_GENERIC_SPELL);
            uint32 const castMs = spell ? uint32(std::max<int32>(0, spell->GetCastTime())) : 0;
            Map::PlayerList const& players = map->GetPlayers();
            for (Map::PlayerList::const_iterator it = players.begin(); it != players.end(); ++it)
            {
                Player* player = it->GetSource();
                if (!player || !player->IsAlive() || !player->IsInCombat())
                    continue;
                bool const casting = (player->GetCurrentSpell(CURRENT_GENERIC_SPELL) &&
                                      player->GetCurrentSpell(CURRENT_GENERIC_SPELL)->getState() == SPELL_STATE_PREPARING) ||
                                     player->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
                if (!casting)
                    continue;
                PlayerbotAI* botAI = GET_PLAYERBOT_AI(player);
                if (!botAI || !botAI->HasStrategy("dungeon lead dodge", BOT_STATE_COMBAT) || !DungeonLead::IsBotActor(player) ||
                    !InSession(player))
                    continue;
                DungeonLeadKernel::ConeFacts f;
                f.applies = true;
                f.alive = true;
                f.canMove = CanWalk(player);
                f.inZone = DungeonLeadKernel::InConeZone(zone, player->GetPositionX(), player->GetPositionY());
                f.distToCaster = DungeonLeadKernel::ConeDistance(zone, player->GetPositionX(), player->GetPositionY());
                f.radius = zone.radius;
                f.leftMs = castMs;
                if (DungeonLeadKernel::ConeInterruptsAtPrepare(f, casting))
                    botAI->RequestSpellInterrupt();
            }
        }
    };
}

void DungeonLead::AddConeDodgeScripts()
{
    new DungeonLeadConeSpellScript();
}
