/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

// The members' own ticks (map threads) ask and keep their state under a lock; the world thread's pass writes the records.

#include "DungeonThreatHold.h"

#include "Action.h"
#include "Creature.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadConfig.h"
#include "DungeonLeadKernels.h"
#include "DungeonRunBack.h"
#include "DungeonTelemetryV2.h"
#include "GenericSpellActions.h"
#include "Group.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "Playerbots.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "ThreatManager.h"
#include "Timer.h"

#include <algorithm>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

using namespace DungeonLeadKernel;

namespace
{
    struct Seen
    {
        float threat = 0.0f;
        uint32 ts = 0;
    };

    struct MemberHold
    {
        uint64 leader = 0;
        std::string name;
        uint32 cls = 0;
        float hit = 0.0f;                        // the threat a hit of this member makes (ThreatHitEstimate)
        std::unordered_map<uint64, Seen> seen;   // its threat on the units asked about
        // the hold that runs, or the last one until it is written
        uint32 since = 0;
        uint32 heldTs = 0;
        uint32 freeUntil = 0;
        uint32 blocked = 0;
        bool limit = false;
        std::string unit;
        uint32 entry = 0;
        float mine = 0.0f;
        float tank = 0.0f;
    };

    std::mutex g_mtx;
    std::unordered_map<uint64, MemberHold> g_members;

    // An attack that does its work by damage: a hostile spell that does not stop a cast, take control of the unit,
    // remove an effect from it or change its threat.
    bool IsAttackSpell(PlayerbotAI* botAI, std::string const& spell)
    {
        uint32 const id = botAI->GetAiObjectContext()->GetValue<uint32>("spell id", spell)->Get();
        SpellInfo const* info = id ? sSpellMgr->GetSpellInfo(id) : nullptr;
        if (!info || info->IsPositive())
            return false;
        for (SpellEffects effect : {SPELL_EFFECT_INTERRUPT_CAST, SPELL_EFFECT_DISPEL, SPELL_EFFECT_STEAL_BENEFICIAL_BUFF,
                                    SPELL_EFFECT_THREAT, SPELL_EFFECT_THREAT_ALL, SPELL_EFFECT_MODIFY_THREAT_PERCENT,
                                    SPELL_EFFECT_ATTACK_ME})
            if (info->HasEffect(effect))
                return false;
        for (AuraType aura : {SPELL_AURA_MOD_STUN, SPELL_AURA_MOD_CONFUSE, SPELL_AURA_MOD_FEAR, SPELL_AURA_MOD_ROOT,
                              SPELL_AURA_MOD_SILENCE, SPELL_AURA_TRANSFORM, SPELL_AURA_MOD_TAUNT})
            if (info->HasAura(aura))
                return false;
        return true;
    }
}

bool DungeonLead::ThreatHold::Vetoed(PlayerbotAI* botAI, Action* action)
{
    auto* cast = dynamic_cast<CastSpellAction*>(action);
    if (!cast || action->getThreatType() == Action::ActionThreatType::None || dynamic_cast<CastHealingSpellAction*>(action))
        return false;
    Player* bot = botAI->GetBot();
    Map* map = bot->GetMap();
    Group* group = bot->GetGroup();
    if (!map || !group || !bot->IsInCombat() || !PullStandCovers(sDungeonLeadConfig.dungeonLeadThreatHold, map->IsHeroic()) ||
        PlayerbotAI::IsTank(bot) || PlayerbotAI::IsHeal(bot))
        return false;
    Player* leader = ObjectAccessor::GetPlayer(*bot, group->GetLeaderGUID());
    if (!leader || leader == bot || !leader->IsAlive() || !PlayerbotAI::IsTank(leader) ||
        !DungeonLead::RunBackGateFor(bot).inSession)
        return false;
    Unit* target = action->GetTarget();
    if (!target)
        return false;

    // the units the action would hit: its target, or those around its place for an area spell
    std::vector<Creature*> units;
    if (action->getThreatType() == Action::ActionThreatType::Aoe)
    {
        for (ObjectGuid const& guid : botAI->GetAiObjectContext()->GetValue<GuidVector>("attackers")->Get())
            if (Unit* u = botAI->GetUnit(guid); u && u->ToCreature() && target->GetExactDist(u) <= kThreatHoldAreaYd)
                units.push_back(u->ToCreature());
    }
    else if (Creature* c = target->ToCreature())
        units.push_back(c);
    if (units.empty())
        return false;

    uint32 const now = std::max<uint32>(getMSTime(), 1);
    Creature* over = nullptr;
    float mineOver = 0.0f, tankOver = 0.0f;
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        if (g_members.size() > 512)
            g_members.clear();
        MemberHold& h = g_members[bot->GetGUID().GetRawValue()];
        if (h.seen.size() > 24)
            h.seen.clear();
        for (Creature* c : units)
        {
            if (!c->IsAlive() || !c->GetThreatMgr().CanHaveThreatList())
                continue;
            ThreatHoldFacts f;
            f.onTank = c->GetVictim() == leader;
            f.mine = c->GetThreatMgr().GetThreat(bot);
            f.tank = c->GetThreatMgr().GetThreat(leader);
            f.melee = bot->IsWithinMeleeRange(c);
            f.unitHpPct = c->GetHealthPct();
            Seen& s = h.seen[c->GetGUID().GetRawValue()];
            if (s.ts && getMSTimeDiff(s.ts, now) <= kThreatHitGapMs)
                h.hit = ThreatHitEstimate(h.hit, f.mine - s.threat);
            s.threat = f.mine;
            s.ts = now;
            f.hit = h.hit;
            if (!over && DecideThreatHold(f) == ThreatHoldVerdict::Stay)
            {
                over = c;
                mineOver = f.mine;
                tankOver = f.tank;
            }
        }
        if (!over || (h.freeUntil && int32(h.freeUntil - now) > 0))
            return false;
    }
    // (asked last: only an attack that would be left out is looked up)
    if (!IsAttackSpell(botAI, cast->getSpell()))
        return false;

    std::lock_guard<std::mutex> lock(g_mtx);
    MemberHold& h = g_members[bot->GetGUID().GetRawValue()];
    if (!h.since || getMSTimeDiff(h.heldTs, now) > kThreatHoldGapMs)
    {
        h.since = now;
        h.blocked = 0;
        h.limit = false;
        h.leader = group->GetLeaderGUID().GetRawValue();
        h.name = bot->GetName();
        h.cls = bot->getClass();
        h.unit = over->GetName();
        h.entry = over->GetEntry();
        h.mine = mineOver;
        h.tank = tankOver;
    }
    h.heldTs = now;
    if (getMSTimeDiff(h.since, now) >= kThreatHoldMaxMs)
    {
        h.limit = true;
        h.freeUntil = std::max<uint32>(now + kThreatHoldLiftMs, 1);
        return false;
    }
    ++h.blocked;
    return true;
}

void DungeonLead::ThreatHold::Pass(PlayerbotAI* leaderAI)
{
    if (!sDungeonLeadConfig.dungeonLeadThreatHold)
        return;
    uint64 const leader = leaderAI->GetBot()->GetGUID().GetRawValue();
    uint32 const now = getMSTime();
    std::vector<std::string> lines;
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        for (auto& [guid, h] : g_members)
        {
            if (h.leader != leader || !h.since || int32(now - h.heldTs) <= int32(kThreatHoldGapMs))
                continue;
            lines.push_back(JsonLine()
                                .Str("member", h.name)
                                .Num("class", h.cls)
                                .Str("name", h.unit)
                                .Num("entry", h.entry)
                                .Str("why", h.limit ? "time_limit" : "free")
                                .Num("ms", getMSTimeDiff(h.since, h.heldTs))
                                .Num("blocked", h.blocked)
                                .Num("threat", h.mine)
                                .Num("tank_threat", h.tank)
                                .Num("hit", h.hit)
                                .Done());
            h.since = 0;
        }
    }
    for (std::string const& line : lines)
        DungeonLead::RecordEventV2(leaderAI, "threat_hold", line);
}
