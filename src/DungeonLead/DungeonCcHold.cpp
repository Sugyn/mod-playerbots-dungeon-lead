/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

// The held units of a group are looked up from the bot's own tick (the strategy's exclusions and the multiplier ask
// every tick) and kept for a quarter of a second per group; what is shared is under one lock.

#include "DungeonCcHold.h"

#include "DungeonCcOpen.h"
#include "DungeonFleeGuard.h"
#include "DungeonLeadConfig.h"
#include "DungeonLeadKernels.h"
#include "DungeonRouteMgr.h"
#include "Creature.h"
#include "GenericSpellActions.h"
#include "Group.h"
#include "Map.h"
#include "Player.h"
#include "Playerbots.h"
#include "SpellAuras.h"
#include "SpellInfo.h"
#include "Timer.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <unordered_map>

using namespace DungeonLeadKernel;

namespace
{
    struct GroupHold
    {
        uint32 othersSeenMs = 0;
        uint32 armUntilMs = 0;
        uint32 heldAtMs = 0;
        uint32 vetoCountedMs = 0;
        std::vector<uint64> held;
    };

    struct VetoStreak
    {
        uint32 startMs = 0;
        uint32 lastMs = 0;
        uint32 liftUntilMs = 0;
    };

    std::mutex g_mtx;
    std::unordered_map<uint64, GroupHold> g_groups;  // by group
    std::unordered_map<uint64, VetoStreak> g_streaks;  // by bot
    std::atomic<uint32> g_vetoes{0};
    std::atomic<uint32> g_lifts{0};

    // The hold applies in a session of the module, in a dungeon the setting covers. A follower has no session of its
    // own: the session is its group leader's.
    bool Covered(Player* bot, Group* group)
    {
        Map* map = bot->GetMap();
        // the units a plan for the units that joined a fight holds (CcExtras) are kept away from in any dungeon, while its orders live
        if (!map || !(CcHoldCovers(sDungeonLeadConfig.dungeonLeadCcHold, map->IsHeroic()) ||
                      (sDungeonLeadConfig.dungeonLeadCcExtras && DungeonLead::CcOpen::GroupActive(group->GetGUID().GetRawValue()))))
            return false;
        ObjectGuid const leader = group->GetLeaderGUID();
        return sDungeonRouteMgr.HasState(leader) && IsActive(sDungeonRouteMgr.State(leader).state);
    }

    constexpr uint64 kHoldMechanics = (1ULL << MECHANIC_SLEEP) | (1ULL << MECHANIC_POLYMORPH) | (1ULL << MECHANIC_BANISH) |
                                      (1ULL << MECHANIC_SHACKLE);

    bool HeldByParty(Unit const* target, Group* group)
    {
        for (auto const& entry : target->GetAppliedAuras())
        {
            Aura const* aura = entry.second ? entry.second->GetBase() : nullptr;
            if (aura && DungeonLead::CcHold::IsHoldAura(aura) && group->IsMember(aura->GetCasterGUID()))
                return true;
        }
        return false;
    }

    // A unit at the end of its health that runs for help (DungeonFleeGuard) is no held unit whoever's root is on it: the party kills it.
    bool GuardedFleeing(Unit* unit, Player* member)
    {
        Creature* c = unit->ToCreature();
        return c && DungeonLead::FleeGuard::Guarded(c, member);
    }

    // Area abilities that mod-playerbots does not type as area: a held unit in their area breaks the hold.
    bool NamedAreaAction(std::string const& n)
    {
        static char const* const names[] = {"thunder clap", "whirlwind", "cleave", "consecration", "blade flurry",
                                            "holy nova", "divine storm", "death and decay", "blizzard", "flamestrike",
                                            "arcane explosion", "rain of fire", "hellfire", "fan of knives",
                                            "cone of cold", "frost nova", "multi-shot", "volley", "hurricane",
                                            "starfall", "swipe", "shockwave", "chain lightning", "dragon's breath",
                                            "blast wave", "holy wrath", "explosive trap", "howling blast", "blood boil",
                                            "pestilence", "mind sear", "seed of corruption", "shadowfury",
                                            "swipe (bear)", "swipe (cat)", "hammer of the righteous", "bladestorm",
                                            "sweeping strikes"};
        for (char const* name : names)
            if (n == name)
                return true;
        return false;
    }

    // Abilities that hit the target and the enemies next to it (not around the caster): the held unit's distance to the
    // spell's target counts. Avenger's Shield is the paladin tank's pull spell and jumps to two more units.
    bool NamedTargetAreaAction(std::string const& n)
    {
        return n == "avenger's shield" || n == "heart strike";
    }

    // The group's held units: the attackers a member of the party holds, and the units a hold is ordered for.
    std::vector<uint64> HeldUnits(PlayerbotAI* botAI, Group* group, uint64 key, uint32 now)
    {
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            GroupHold const& g = g_groups[key];
            if (g.heldAtMs && getMSTimeDiff(g.heldAtMs, now) < 250)
                return g.held;
        }
        std::vector<uint64> out;
        // The units with a hold of the party's on them. "attackers" leaves out a unit under crowd control (a stock
        // sheep that nobody ordered), so the units in sight are looked at: any hostile the bot sees.
        GuidVector const seen = botAI->GetAiObjectContext()->GetValue<GuidVector>("possible targets no los")->Get();
        for (ObjectGuid const& guid : seen)
        {
            Unit* u = botAI->GetUnit(guid);
            if (u && u->IsAlive() && HeldByParty(u, group) && !GuardedFleeing(u, botAI->GetBot()))
                out.push_back(guid.GetRawValue());
        }
        // The units a hold is being cast at now - for the cast only, and not one that is attacking a member (a free
        // unit that is ordered to be held is a free unit: the tank may take it).
        std::vector<uint64> casting;
        DungeonLead::CcOpen::CastingTargets(key, casting);
        for (uint64 guid : casting)
        {
            Unit* u = botAI->GetUnit(ObjectGuid(guid));
            Unit* victim = u ? u->GetVictim() : nullptr;
            Player* victimPlayer = victim ? victim->ToPlayer() : nullptr;
            bool const victimIsMember = victimPlayer && group->IsMember(victimPlayer->GetGUID());
            bool const frees = CcVictimFreesUnit(victimIsMember, victimIsMember && PlayerbotAI::IsTank(victimPlayer));
            if (u && u->IsAlive() && CcUnitKeptAwayFrom(false, true, frees))
                out.push_back(guid);
        }
        // The units a hold of an order has landed on: a banished unit is immune to every attack and not among the targets
        // seen, and the party must know that it is held (the last enemy left is not banished again).
        std::vector<uint64> landed;
        DungeonLead::CcOpen::LandedTargets(key, landed);
        for (uint64 guid : landed)
        {
            // the order's flag is the caster's own look (a casting bot runs no engine): the aura itself says whether the
            // hold is still on, and it is read directly, so a banish counts although the unit is not in sight as a target
            Unit* u = botAI->GetUnit(ObjectGuid(guid));
            if (u && u->IsAlive() && HeldByParty(u, group) && !GuardedFleeing(u, botAI->GetBot()))
                out.push_back(guid);
        }
        // The units a trap order's shot has called to the hunter: kept away from although they attack a member, until they
        // are frozen, at the hunter, or the taunt is out (the unit that reaches the hunter unfrozen is free at once).
        std::vector<uint64> running;
        DungeonLead::CcOpen::RunningTargets(key, running);
        for (uint64 guid : running)
            if (Unit* u = botAI->GetUnit(ObjectGuid(guid)); u && u->IsAlive())
                out.push_back(guid);
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        std::lock_guard<std::mutex> lock(g_mtx);
        GroupHold& g = g_groups[key];
        g.held = out;
        g.heldAtMs = now;
        if (g_groups.size() > 64)
            for (auto it = g_groups.begin(); it != g_groups.end();)
                it = (it->first != key && getMSTimeDiff(it->second.heldAtMs, now) > 600000) ? g_groups.erase(it) : std::next(it);
        return out;
    }

    // Whether the party still has an enemy other than the held ones (they are killed once nothing else is left).
    bool OthersLeft(PlayerbotAI* botAI, std::vector<uint64> const& held, uint64 key, uint32 now)
    {
        bool others = false;
        GuidVector const attackers = botAI->GetAiObjectContext()->GetValue<GuidVector>("attackers")->Get();
        for (ObjectGuid const& guid : attackers)
            if (std::find(held.begin(), held.end(), guid.GetRawValue()) == held.end())
            {
                Unit* u = botAI->GetUnit(guid);
                if (u && u->IsAlive())
                {
                    others = true;
                    break;
                }
            }
        std::lock_guard<std::mutex> lock(g_mtx);
        GroupHold& g = g_groups[key];
        if (others)
            g.othersSeenMs = now;
        if (g.armUntilMs && int32(g.armUntilMs - now) > 0)
            return true;
        return CcExcludesHeld(getMSTimeDiff(g.othersSeenMs, now));
    }
}

bool DungeonLead::CcHold::IsHoldAura(Aura const* aura)
{
    SpellInfo const* info = aura->GetSpellInfo();
    if (info->GetAllEffectsMechanicMask() & kHoldMechanics)
        return true;
    return (info->AuraInterruptFlags & AURA_INTERRUPT_FLAG_TAKE_DAMAGE) &&
           (info->HasAura(SPELL_AURA_MOD_CONFUSE) || info->HasAura(SPELL_AURA_MOD_FEAR) || info->HasAura(SPELL_AURA_MOD_STUN) ||
            info->HasAura(SPELL_AURA_MOD_ROOT) || info->HasAura(SPELL_AURA_TRANSFORM));
}

void DungeonLead::CcHold::AppendHeld(PlayerbotAI* botAI, std::vector<uint64_t>& out)
{
    Player* bot = botAI->GetBot();
    Group* group = bot->GetGroup();
    if (!group || !bot->IsInCombat() || !Covered(bot, group))
        return;
    uint64 const key = group->GetGUID().GetRawValue();
    uint32 const now = getMSTime();
    std::vector<uint64> const held = HeldUnits(botAI, group, key, now);
    if (held.empty() || !OthersLeft(botAI, held, key, now))
        return;
    out.insert(out.end(), held.begin(), held.end());
}

bool DungeonLead::CcHold::AoeVetoed(PlayerbotAI* botAI, Action* action)
{
    if (!action)
        return false;
    bool const typed = action->getThreatType() == Action::ActionThreatType::Aoe && !dynamic_cast<CastHealingSpellAction*>(action);
    bool const targetArea = NamedTargetAreaAction(action->getName());
    if (!typed && !targetArea && !NamedAreaAction(action->getName()))
        return false;
    Player* bot = botAI->GetBot();
    Group* group = bot->GetGroup();
    if (!group || !bot->IsInCombat() || !Covered(bot, group))
        return false;
    uint64 const key = group->GetGUID().GetRawValue();
    uint32 const now = getMSTime();
    std::vector<uint64> const held = HeldUnits(botAI, group, key, now);
    if (held.empty())
        return false;
    Unit* target = action->GetTarget();
    float nearestToCaster = 1000.0f, nearestToTarget = 1000.0f;
    uint64 nearest = 0;
    for (uint64 guid : held)
    {
        Unit* u = botAI->GetUnit(ObjectGuid(guid));
        if (!u || !u->IsAlive())
            continue;
        float const dc = bot->GetExactDist(u);
        if (dc < nearestToCaster)
        {
            nearestToCaster = dc;
            nearest = guid;
        }
        if (target && target != u)
        {
            float const dt = target->GetExactDist(u);
            if (dt < nearestToTarget)
            {
                nearestToTarget = dt;
                if (typed || targetArea)
                    nearest = guid;
            }
        }
    }
    // an ability around the caster counts with the caster's own position, a spell (or a target ability) with its target's
    bool const aroundCaster = !typed && !targetArea ? true : (!target || target == bot);
    if (!CcAoeVetoed(aroundCaster ? nearestToCaster : 1000.0f, nearestToTarget))
        return false;

    // The veto is bounded for the tank: its area threat is how it keeps a loose pack. When an enemy that is not held is
    // beating another member and the tank has been vetoed for kCcTankVetoMaxMs, the veto is lifted for
    // kCcTankVetoLiftMs.
    bool const tank = PlayerbotAI::IsTank(bot);
    bool freeEnemyOnMember = false;
    uint32 streak = 0;
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        VetoStreak& v = g_streaks[bot->GetGUID().GetRawValue()];
        if (v.liftUntilMs && int32(v.liftUntilMs - now) > 0)
            return false;  // lifted: not vetoed
        if (!v.lastMs || getMSTimeDiff(v.lastMs, now) > kCcVetoStreakGapMs)
            v.startMs = now;
        v.lastMs = now;
        streak = getMSTimeDiff(v.startMs, now);
    }
    if (tank && streak >= kCcTankVetoMaxMs)
    {
        GuidVector const attackers = botAI->GetAiObjectContext()->GetValue<GuidVector>("attackers")->Get();
        for (ObjectGuid const& guid : attackers)
        {
            if (std::find(held.begin(), held.end(), guid.GetRawValue()) != held.end())
                continue;
            Unit* u = botAI->GetUnit(guid);
            Unit* victim = u && u->IsAlive() ? u->GetVictim() : nullptr;
            if (victim && victim->IsPlayer() && victim != bot && group->IsMember(victim->GetGUID()))
            {
                freeEnemyOnMember = true;
                break;
            }
        }
    }
    if (CcVetoLifted(tank, freeEnemyOnMember, streak))
    {
        {
            std::lock_guard<std::mutex> lock(g_mtx);
            VetoStreak& v = g_streaks[bot->GetGUID().GetRawValue()];
            v.liftUntilMs = now + kCcTankVetoLiftMs;
            v.startMs = v.lastMs = 0;
        }
        ++g_lifts;
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        GroupHold& g = g_groups[key];
        if (g.vetoCountedMs && getMSTimeDiff(g.vetoCountedMs, now) < 500)
            return true;
        g.vetoCountedMs = now;
    }
    ++g_vetoes;
    DungeonLead::CcOpen::NoteAoeVeto(key, nearest);
    return true;
}

void DungeonLead::CcHold::Arm(uint64_t groupKey)
{
    std::lock_guard<std::mutex> lock(g_mtx);
    GroupHold& g = g_groups[groupKey];
    g.othersSeenMs = getMSTime();
    g.armUntilMs = g.othersSeenMs + kCcArmGraceMs;
    g.heldAtMs = 0;
}

bool DungeonLead::CcHold::OnlyHeldLeft(PlayerbotAI* botAI)
{
    Player* bot = botAI->GetBot();
    Group* group = bot->GetGroup();
    if (!group)
        return false;
    uint64 const key = group->GetGUID().GetRawValue();
    uint32 const now = getMSTime();
    std::vector<uint64> const held = HeldUnits(botAI, group, key, now);
    return !held.empty() && !OthersLeft(botAI, held, key, now);
}

bool DungeonLead::CcHold::EnemyBesides(PlayerbotAI* botAI, uint64_t unit)
{
    Player* bot = botAI->GetBot();
    Group* group = bot->GetGroup();
    if (!group)
        return false;
    GuidVector const attackers = botAI->GetAiObjectContext()->GetValue<GuidVector>("attackers")->Get();
    for (ObjectGuid const& guid : attackers)
        if (guid.GetRawValue() != unit)
            if (Unit* u = botAI->GetUnit(guid); u && u->IsAlive())
                return true;
    for (uint64 guid : HeldUnits(botAI, group, group->GetGUID().GetRawValue(), getMSTime()))
        if (guid != unit)
            if (Unit* u = botAI->GetUnit(ObjectGuid(guid)); u && u->IsAlive())
                return true;
    return false;
}

uint32_t DungeonLead::CcHold::Vetoes()
{
    return g_vetoes.load();
}

void DungeonLeadCcHoldStrategy::InitMultipliers(std::vector<Multiplier*>& multipliers)
{
    multipliers.push_back(new DungeonLeadCcHoldMultiplier(botAI));
}

void DungeonLeadCcHoldStrategy::AppendTargetExclusions(GuidSet& exclusions, TargetValueExclusionType /*type*/)
{
    // all kinds: a damage over time on a held unit breaks the hold as an attack does
    std::vector<uint64_t> held;
    DungeonLead::CcHold::AppendHeld(botAI, held);
    for (uint64_t guid : held)
        exclusions.insert(ObjectGuid(guid));
}

float DungeonLeadCcHoldMultiplier::GetValue(Action* action)
{
    // no fear of the class AIs in a session (AiPlayerbot.DungeonLead.NoFear): the unit that runs in fear pulls the next pack
    if (action && sDungeonLeadConfig.dungeonLeadNoFear && DungeonLeadKernel::IsFearAction(action->getName()))
        return 0.0f;
    return DungeonLead::CcHold::AoeVetoed(botAI, action) ? 0.0f : 1.0f;
}
