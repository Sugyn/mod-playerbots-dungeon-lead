/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonPullController.h"

#include "CellImpl.h"
#include "Creature.h"
#include "DungeonCcOpen.h"
#include "DungeonInterrupts.h"
#include "DungeonFollowerSpacing.h"
#include "DungeonPetHold.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadBrain.h"
#include "DungeonLeadConfig.h"
#include "DungeonPack.h"
#include "DungeonPartyState.h"
#include "DungeonPrePullLive.h"
#include "DungeonRouteMgr.h"
#include "DungeonRunBack.h"
#include "DungeonTelemetryV2.h"
#include "DungeonThreatHold.h"
#include "Event.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "Group.h"
#include "Log.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "MotionMaster.h"
#include "Player.h"
#include "Playerbots.h"
#include "PullStrategy.h"
#include "RtiTargetValue.h"
#include "Timer.h"

#include <algorithm>
#include <cstring>
#include <list>
#include <mutex>
#include <unordered_map>

using DungeonLeadKernel::PullState;

namespace
{
    // Fights in which the pack itself engaged and still survived (evade/reset) before it is
    // skipped - bounds a boss that keeps resetting. Fights with its trash don't count: they are
    // progress, however many there are.
    constexpr uint8 kMaxPackResets = 3;

    // A patrol this close to the pull target joins the pull - let it walk past first.
    constexpr float kPatrolHoldRadius = 15.0f;

    void SetPullState(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPack const& pack, PullState next,
                      std::string const& detail = "")
    {
        if (st.pullState == next)
            return;
        std::string line = "#" + std::to_string(pack.id) + " " + pack.name + " " +
                           DungeonLeadKernel::ToString(st.pullState) + "->" + DungeonLeadKernel::ToString(next) +
                           " attempt=" + std::to_string(st.pullAttempts);
        if (!detail.empty())
            line += " " + detail;
        st.pullState = next;
        st.pullStateTs = getMSTime();
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} pull {}", botAI->GetBot()->GetName(), line);
        DungeonLead::RecordEvent(botAI, "pull_state", line);
    }

    // A bear tank's own form is what its pull casts from (DungeonLeadKernel::DecidePullForm): before the ranged
    // order it shifts into the best bear form it knows, instantly and by its own cast, not by an action of the
    // class AI (the pull's multiplier refuses those while a pull is pending, and its "dire bear form" is only
    // learned at 40). True when the order may go out now; `form` says what the controller saw, for the record
    // ("" for anything but a bear tank, whose pull is unchanged).
    constexpr uint32 kSpellBearForm = 5487;
    constexpr uint32 kSpellDireBearForm = 9634;

    bool InBearForm(Player const* bot)
    {
        return bot->GetShapeshiftForm() == FORM_BEAR || bot->GetShapeshiftForm() == FORM_DIREBEAR;
    }

    bool BearTank(Player* bot)
    {
        return bot->getClass() == CLASS_DRUID && PlayerbotAI::IsTank(bot);
    }

    static_assert(DungeonLeadKernel::kWeaponBow == ITEM_SUBCLASS_WEAPON_BOW && DungeonLeadKernel::kWeaponGun == ITEM_SUBCLASS_WEAPON_GUN &&
                      DungeonLeadKernel::kWeaponCrossbow == ITEM_SUBCLASS_WEAPON_CROSSBOW,
                  "the weapon kinds of ShotRangeDue are the core's");

    // Gives a warrior with a bow, a gun or a crossbow the range of its shot (DungeonLeadKernel::ShotRangeDue), right
    // before a ranged pull order. Stop() takes it back.
    void GiveShotRange(PlayerbotAI* botAI, DungeonLeadState& st)
    {
        Player* bot = botAI->GetBot();
        Item const* weapon = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_RANGED);
        if (!weapon || !weapon->GetTemplate() || weapon->GetTemplate()->Class != ITEM_CLASS_WEAPON)
            return;
        Value<float>* range = botAI->GetAiObjectContext()->GetValue<float>("range", "shoot");
        if (!DungeonLeadKernel::ShotRangeDue(bot->getClass() == CLASS_WARRIOR, weapon->GetTemplate()->SubClass, range->Get()))
            return;
        range->Set(DungeonLeadKernel::kShotPullYd);
        st.shotRangeGiven = true;
    }

    bool BearFormReady(PlayerbotAI* botAI, DungeonLeadState& st, uint32 waitMaxMs, std::string& form)
    {
        Player* bot = botAI->GetBot();
        form.clear();
        if (!BearTank(bot))
            return true;
        using DungeonLeadKernel::BearForm;
        BearForm const best = DungeonLeadKernel::BestBearForm(bot->HasSpell(kSpellDireBearForm), bot->HasSpell(kSpellBearForm));
        uint32 const waited = st.pullFormSince ? GetMSTimeDiffToNow(st.pullFormSince) : 0;
        if (DungeonLeadKernel::DecidePullForm(true, InBearForm(bot), best != BearForm::None, waited, waitMaxMs) ==
            DungeonLeadKernel::PullFormStep::Order)
        {
            form = InBearForm(bot) ? (st.pullFormSince ? "shifted" : "in") : best == BearForm::None ? "none" : "failed";
            return true;
        }
        if (!st.pullFormSince)
            st.pullFormSince = std::max<uint32>(getMSTime(), 1);
        uint32 const spell = best == BearForm::Dire ? kSpellDireBearForm : kSpellBearForm;
        if (botAI->CanCastSpell(spell, bot))
            botAI->CastSpell(spell, bot);
        if (!InBearForm(bot))
            return false;  // the next pass tries again, until the wait is over
        form = "shifted";
        return true;
    }

    bool IsPackMember(DungeonPack const& pack, Unit const* u)
    {
        Creature const* c = u ? u->ToCreature() : nullptr;
        return c && c->IsAlive() &&
               std::find(pack.expectedEntries.begin(), pack.expectedEntries.end(), c->GetEntry()) !=
                   pack.expectedEntries.end() &&
               c->GetExactDist(pack.x, pack.y, pack.z) <= pack.probeRadius;
    }

    // In evade mode now (and beating nobody of the party): no pull target.
    bool Evading(Player* bot, DungeonLeadState const& st, Unit const* unit)
    {
        return DungeonLead::EvadeVerdictFor(bot, st, unit) == DungeonLeadKernel::EvadeVerdict::Evading;
    }

    // The melee members kept back (MeleeStand), by member: read and written by the members' own AIs (map threads), the
    // records written by the leader's pass (world thread).
    struct MeleeHeld
    {
        uint32 since = 0;      // first kept back (0 = not)
        uint32 askedTs = 0;
        uint32 lookTs = 0;
        uint64 lookAt = 0;     // the target the idle enemies were looked for at
        bool idle = false;
        uint32 blocked = 0;
    };
    std::mutex g_meleeMtx;
    std::unordered_map<uint64, MeleeHeld> g_meleeHeld;
    std::vector<std::pair<uint64, std::string>> g_meleeEvents;  // leader, JSON

    void WriteMeleeStand(PlayerbotAI* leaderAI)
    {
        uint64 const leader = leaderAI->GetBot()->GetGUID().GetRawValue();
        std::vector<std::string> mine;
        {
            std::lock_guard<std::mutex> lock(g_meleeMtx);
            for (auto it = g_meleeEvents.begin(); it != g_meleeEvents.end();)
                if (it->first == leader)
                {
                    mine.push_back(std::move(it->second));
                    it = g_meleeEvents.erase(it);
                }
                else
                    ++it;
        }
        for (std::string const& line : mine)
            DungeonLead::RecordEventV2(leaderAI, "melee_stand", line);
    }

    // The hold of a boss row's party: published by the controller's pass (world thread) per member,
    // read by the member's own AI (map thread) in DungeonPullController::BossOpenHolds - a copy under
    // a lock, never the leader's session state. An entry not refreshed for kHoldStaleMs is no hold:
    // a session that stops, or a controller that stops passing, releases the party by itself.
    struct BossHoldEntry
    {
        std::vector<uint64> units;
        uint32 ts = 0;
        uint32 lifeMs = DungeonLeadKernel::kHoldStaleMs;  // the entry is no hold this long after ts
        bool arrival = false;   // the hold lasts until the pack has arrived at the leader (kArrivalHoldOff...)
        uint64 leader = 0;
    };
    std::mutex g_bossHoldMtx;
    std::unordered_map<uint64, BossHoldEntry> g_bossHolds;

    bool BossHoldLive(BossHoldEntry const& e, uint32 now)
    {
        return getMSTimeDiff(e.ts, now) <= e.lifeMs;
    }

    // What the arrival hold knows of a unit of a held pack: since when it has had the leader as its victim
    // and since when it has been at the leader (next to it, or standing still). Written by the members' own
    // ticks and the controller's pass, under g_bossHoldMtx.
    struct ArrivalRec
    {
        uint32 victimSince = 0;
        uint32 arrivedSince = 0;
        uint32 touched = 0;
    };
    std::unordered_map<uint64, ArrivalRec> g_arrival;

    // How the hold of a leader's party ended (the first member's tick or pass that saw it), for the record.
    struct ArrivalSummary
    {
        uint32 publishedAt = 0;
        uint32 releasedAt = 0;
        DungeonLeadKernel::ArrivalVerdict why = DungeonLeadKernel::ArrivalVerdict::Free;
        uint32 blocked = 0;  // attacks of members that the arrival hold set aside (the unit had a victim)
        uint32 victimAt = 0;  // the first unit that had the leader as victim
        bool written = false;
        bool own = false;
    };
    std::unordered_map<uint64, ArrivalSummary> g_arrivalSummary;  // by leader

    // Hold the party's members (not the leader) from attacking `units`; empty = release them.
    // `holdMs` is how long the hold lasts if it is not refreshed (at most kOwnPullArrivalHoldMs).
    void PublishBossHold(Player* leader, Group* group, std::vector<uint64> const& units,
                         uint32 holdMs = DungeonLeadKernel::kHoldStaleMs, bool arrival = false)
    {
        uint32 const now = getMSTime();
        std::lock_guard<std::mutex> lock(g_bossHoldMtx);
        if (group)
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->GetSource();
                if (!member || member == leader)
                    continue;
                if (units.empty())
                    g_bossHolds.erase(member->GetGUID().GetRawValue());
                else
                {
                    BossHoldEntry& e = g_bossHolds[member->GetGUID().GetRawValue()];
                    e.units = units;
                    e.ts = now;
                    e.lifeMs = std::min(holdMs, DungeonLeadKernel::kOwnPullArrivalHoldMs);
                    e.arrival = arrival;
                    e.leader = leader ? leader->GetGUID().GetRawValue() : 0;
                }
            }
        static uint32 lastPrune = 0;
        if (!lastPrune || getMSTimeDiff(lastPrune, now) > 60000)
        {
            lastPrune = now;
            for (auto it = g_bossHolds.begin(); it != g_bossHolds.end();)
                if (!BossHoldLive(it->second, now))
                    it = g_bossHolds.erase(it);
                else
                    ++it;
            for (auto it = g_arrival.begin(); it != g_arrival.end();)
                if (getMSTimeDiff(it->second.touched, now) > 30000)
                    it = g_arrival.erase(it);
                else
                    ++it;
        }
    }

    // A hold that asks for the arrival begins: its record is open until it is written at the end.
    void BeginArrivalRecord(Player* leader, bool own)
    {
        std::lock_guard<std::mutex> lock(g_bossHoldMtx);
        ArrivalSummary& sum = g_arrivalSummary[leader->GetGUID().GetRawValue()];
        sum = ArrivalSummary();
        sum.publishedAt = getMSTime();
        sum.own = own;
    }

    // The arrival verdict for one unit of a held pack: updates the unit's record and reads it. Caller holds
    // g_bossHoldMtx; `leader` is the leading tank, `held` the unit's entry (live, arrival).
    DungeonLeadKernel::ArrivalVerdict ArrivalVerdictFor(Player* viewer, Player* leader, Unit* unit,
                                                        BossHoldEntry const& e, uint32 now)
    {
        DungeonLeadKernel::ArrivalFacts f;
        f.held = true;
        f.arrival = e.arrival && leader != nullptr;
        Unit* victim = unit->GetVictim();
        f.hasVictim = victim != nullptr;
        auto const isMember = [&](Unit* v) -> Player*
        {
            Player* p = v ? v->GetCharmerOrOwnerPlayerOrPlayerItself() : nullptr;
            return p && p != leader && viewer->IsInSameGroupWith(p) ? p : nullptr;
        };
        if (f.arrival)
        {
            f.victimIsLeader = victim && victim->GetCharmerOrOwnerPlayerOrPlayerItself() == leader;
            f.victimIsMember = isMember(victim) != nullptr;
            ArrivalRec& r = g_arrival[unit->GetGUID().GetRawValue()];
            r.touched = now;
            if (f.victimIsLeader)
            {
                ArrivalSummary& sum = g_arrivalSummary[e.leader];
                if (sum.publishedAt && !sum.victimAt)
                    sum.victimAt = now;
            }
            if (!f.victimIsLeader)
                r.victimSince = r.arrivedSince = 0;
            else
            {
                if (!r.victimSince)
                    r.victimSince = now;
                if (DungeonLeadKernel::ArrivedAtLeader(unit->GetExactDist(leader), unit->isMoving()))
                {
                    if (!r.arrivedSince)
                        r.arrivedSince = now;
                }
                else
                    r.arrivedSince = 0;
                f.msSinceLeaderVictim = getMSTimeDiff(r.victimSince, now);
                f.msArrived = r.arrivedSince ? getMSTimeDiff(r.arrivedSince, now) : 0;
            }
            if (!f.victimIsMember && viewer->GetMap())
                for (uint64 g : e.units)
                    if (Creature* c = viewer->GetMap()->GetCreature(ObjectGuid(g)))
                        if (c->IsAlive() && isMember(c->GetVictim()))
                        {
                            f.packBeatsMember = true;
                            break;
                        }
        }
        return DungeonLeadKernel::DecideArrival(f);
    }

    // The row's live units: the pull target and the pack itself.
    std::vector<Creature*> RowUnits(PlayerbotAI* botAI, Creature* target, DungeonPackSighting const& sighting)
    {
        std::vector<Creature*> units;
        auto const add = [&units](Creature* c)
        {
            if (c && c->IsAlive() && std::find(units.begin(), units.end(), c) == units.end())
                units.push_back(c);
        };
        add(target);
        add(sighting.firstAlive);
        for (ObjectGuid const& guid : sighting.members)
            add(botAI->GetCreature(guid));
        return units;
    }

    std::vector<Creature*> HoldUnits(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPack const& pack, PullState pull,
                                     Creature* target, DungeonPackSighting const& sighting);

    // The leader waits for the controller's pull: published by the controller's pass (world thread) per
    // leader, read by the leader's own AI (map thread) in DungeonPullController::LeaderHolds. As for the
    // party's hold, an entry not refreshed for kHoldStaleMs is no hold.
    struct LeaderHoldEntry
    {
        std::vector<uint64> units;
        uint32 ts = 0;
        uint32 blocked = 0;  // attacks of the leader's own that were set aside
        bool stand = false;  // the hold is of a row with a stand spot
    };
    std::mutex g_leaderHoldMtx;
    std::unordered_map<uint64, LeaderHoldEntry> g_leaderHolds;

    void PublishLeaderHold(Player* leader, std::vector<Creature*> const& units, bool stand)
    {
        std::lock_guard<std::mutex> lock(g_leaderHoldMtx);
        LeaderHoldEntry& e = g_leaderHolds[leader->GetGUID().GetRawValue()];
        e.stand = stand;
        e.units.clear();
        for (Creature* c : units)
            e.units.push_back(c->GetGUID().GetRawValue());
        e.ts = getMSTime();
    }

    // The leaders whose row keeps its fight at the stand spot, with the time of the pass that said so
    std::mutex g_rowSpotMtx;
    std::unordered_map<uint64, uint32> g_rowSpot;

    void PublishRowSpot(Player* leader, bool keeps)
    {
        std::lock_guard<std::mutex> lock(g_rowSpotMtx);
        if (keeps)
            g_rowSpot[leader->GetGUID().GetRawValue()] = getMSTime();
        else
            g_rowSpot.erase(leader->GetGUID().GetRawValue());
    }

    // Takes the hold away; returns how many attacks of the leader's own it set aside.
    uint32 ReleaseLeaderHold(Player* leader)
    {
        std::lock_guard<std::mutex> lock(g_leaderHoldMtx);
        auto const it = g_leaderHolds.find(leader->GetGUID().GetRawValue());
        if (it == g_leaderHolds.end())
            return 0;
        uint32 const blocked = it->second.blocked;
        g_leaderHolds.erase(it);
        return blocked;
    }

    // The record of a hold at its end.
    void WriteLeaderHold(PlayerbotAI* botAI, DungeonLeadState& st, char const* why, PullState pull, uint32 readyMs,
                         uint32 blocked, uint32 units)
    {
        DungeonLead::RecordEventV2(botAI, "leader_hold",
                                   DungeonLeadKernel::JsonLine()
                                       .Str("name", st.leaderHoldName)
                                       .Str("row", st.leaderHoldBoss ? "boss" : "pack")
                                       .Bool("stand", st.leaderHoldStand)
                                       .Str("why", why)
                                       .Str("pull_state", DungeonLeadKernel::ToString(pull))
                                       .Num("held_ms", getMSTimeDiff(st.leaderHoldSince, getMSTime()))
                                       .Num("ready_ms", readyMs)
                                       .Num("blocked", blocked)
                                       .Num("units", units)
                                       .Str("how", st.openerTs ? st.openerHow.c_str() : "none")
                                       .Done());
    }

    // The leader waits for the controller's pull (DungeonLeadKernel::DecideLeaderHold): once per pass for the
    // current pull, the verdict, the published hold, and the record of a hold at its end. `pull` is the state
    // this pass settled on, after the order of an Initiating pass was given.
    void UpdateLeaderHold(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPack const& pack, PullState pull,
                          Creature* target, DungeonPackSighting const& sighting, DungeonLeadKernel::PullFacts const& f,
                          DungeonLeadKernel::PullPolicy const& policy)
    {
        Player* bot = botAI->GetBot();
        uint32 const now = getMSTime();
        std::vector<Creature*> const units = HoldUnits(botAI, st, pack, pull, target, sighting);

        // A hold of another row (the step changed since) ends with that row, under its own name, before
        // this row's is looked at: its time, its count of set-aside attacks and its record are not this one's.
        if (st.leaderHoldSince && st.leaderHoldPackId != pack.id)
        {
            uint32 const blocked = ReleaseLeaderHold(bot);
            WriteLeaderHold(botAI, st, "step_changed", pull, 0, blocked, 0);
            st.leaderHoldSince = 0;
            st.leaderHoldReadySince = 0;
        }

        DungeonLeadKernel::LeaderHoldFacts h;
        h.enabled = DungeonLeadKernel::LeaderHoldCovers(sDungeonLeadConfig.dungeonLeadTankWaitsForPull, pack.hasStand,
                                                        pack.bossPack, sDungeonLeadConfig.dungeonLeadRangedPull,
                                                        bot->GetMap() && bot->GetMap()->IsHeroic());
        h.row = !units.empty();
        h.leaderAlive = bot->IsAlive();
        h.pull = pull;
        h.standRow = pack.hasStand;
        h.released = st.leaderHoldReleased;
        h.orderRefused = st.pullOrderRefused;
        h.leaderInCombat = f.leaderInCombat;
        h.packEngaged = f.packEngaged;
        h.memberFights = f.memberFights;
        h.msWaitingParty = pull == PullState::WaitingParty && st.pullStateTs ? getMSTimeDiff(st.pullStateTs, now) : 0;
        bool const waiting = pull == PullState::Approaching || pull == PullState::WaitingParty ||
                             pull == PullState::WaitingPatrol || pull == PullState::Marking;
        bool const ready = waiting && DungeonLeadKernel::LeaderHoldReadyInRange(
                                          f.partyReady, f.inPullRange, f.packAlive, f.resting, f.targetHeld,
                                          f.patrolNear && f.msPatrolHeld < policy.patrolHoldMaxMs, f.leaderInCombat);
        if (!ready)
            st.leaderHoldReadySince = 0;
        else if (!st.leaderHoldReadySince)
            st.leaderHoldReadySince = now;
        h.msReadyInRange = st.leaderHoldReadySince ? getMSTimeDiff(st.leaderHoldReadySince, now) : 0;

        DungeonLeadKernel::LeaderHold const verdict = DungeonLeadKernel::DecideLeaderHold(h);
        if (verdict == DungeonLeadKernel::LeaderHold::Hold)
        {
            if (!st.leaderHoldSince)
            {
                ReleaseLeaderHold(bot);  // a count of set-aside attacks of an earlier hold is not this one's
                st.leaderHoldPackId = pack.id;
                st.leaderHoldSince = now;
                st.leaderHoldName = pack.name;
                st.leaderHoldStand = pack.hasStand;
                st.leaderHoldBoss = pack.bossPack;
            }
            PublishLeaderHold(bot, units, pack.hasStand);
            return;
        }
        uint32 const blocked = ReleaseLeaderHold(bot);
        // (only for the row the step is on: a pass that follows a step change belongs to the old row)
        bool const final = DungeonLeadKernel::LeaderHoldFinal(verdict, pack.hasStand) && pack.id == st.stepIndex + 1;
        if (!st.leaderHoldSince)
        {
            if (final)
                st.leaderHoldReleased = true;
            return;
        }
        WriteLeaderHold(botAI, st,
                        verdict == DungeonLeadKernel::LeaderHold::Off ? "pull_ended" : DungeonLeadKernel::ToString(verdict),
                        pull, h.msReadyInRange, blocked, uint32_t(units.size()));
        st.leaderHoldSince = 0;
        if (final)
            st.leaderHoldReleased = true;
    }

    // After the controller's pull order: does the leader stand at the pull position kPullStayLookMs later?
    // The pass runs every ~2 s, so the look is the first pass at or after that time (or the pull ending
    // before it); `left` is whether any pass in between saw the leader beyond kPullStayYd from the spot.
    void LookAtPullStay(PlayerbotAI* botAI, DungeonLeadState& st, bool pullOver, Unit const* target)
    {
        if (!st.openerTs)
            return;
        Player* bot = botAI->GetBot();
        uint32 const now = getMSTime();
        uint32 const ms = getMSTimeDiff(st.openerTs, now);
        float const dist = bot->GetExactDist(st.openerX, st.openerY, st.openerZ);
        st.openerMaxDist = std::max(st.openerMaxDist, dist);
        if (ms < DungeonLeadKernel::kPullStayLookMs && !pullOver)
            return;
        DungeonLead::RecordEventV2(botAI, "pull_stay",
                                   DungeonLeadKernel::JsonLine()
                                       .Str("name", st.openerName)
                                       .Str("how", st.openerHow)
                                       .Bool("accepted", st.openerAccepted)
                                       .Num("ms", ms)
                                       .Bool("left_spot", DungeonLeadKernel::LeaderLeftPullSpot(st.openerMaxDist))
                                       .Num("max_dist", st.openerMaxDist)
                                       .Num("dist", dist)
                                       .Bool("in_combat", bot->IsInCombat())
                                       .Num("target_dist", target ? bot->GetExactDist(target) : -1.0f)
                                       .Num("end_held", st.pullEndHeld)
                                       .Done());
        st.openerTs = 0;
    }

    // The pull is over (no row is worked any more): the hold and the look end with it.
    void ClearLeaderHold(PlayerbotAI* botAI, DungeonLeadState& st)
    {
        Player* bot = botAI->GetBot();
        if (st.leaderHoldSince)
        {
            uint32 const blocked = ReleaseLeaderHold(bot);
            WriteLeaderHold(botAI, st, "pull_ended", PullState::None, 0, blocked, 0);
            st.leaderHoldSince = 0;
        }
        st.leaderHoldReadySince = 0;
        st.leaderHoldReleased = false;
        LookAtPullStay(botAI, st, /*pullOver*/ true, nullptr);
    }

    // Whether a living member of the party is fighting something right now: in combat with a victim or an
    // attacker (a combat flag nothing keeps up is stale and counts for nothing). Read from the leader's own
    // AI (map thread), as are the members.
    bool AnyMemberFightsLive(Player* leader)
    {
        Group* group = leader->GetGroup();
        if (!group)
            return false;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (member && member != leader && member->IsAlive() && member->IsInWorld() &&
                member->GetMap() == leader->GetMap() &&
                DungeonLeadKernel::MemberFightsLive(member->IsInCombat(),
                                                    member->GetVictim() || !member->getAttackers().empty()))
                return true;
        }
        return false;
    }

    // The leader's own pull (the grind strategy's "attack anything") of trash that no row names: the record
    // of the pull in progress, which the 2 s pass writes once the look is taken (own_pull), and the memory of
    // the last ranged pull, which keeps the same unit from being pulled that way twice within a minute. One
    // entry per leader, written by the leader's AI (map thread) and the pass (world thread) under a lock.
    struct OwnPullEntry
    {
        uint64 target = 0;
        uint32 ts = 0;          // when the record began (0 = none yet)
        bool open = false;      // the record is not written yet
        std::string name, how, why;
        uint32 entry = 0;
        uint32 held = 0;        // units of the pack the party was held from
        bool accepted = false;
        float x = 0.f, y = 0.f, z = 0.f, maxDist = 0.f;
        uint32 failedTs = 0;    // the last ranged pull of this leader that led to no fight (0 = none)
        uint32 orderTs = 0;     // the last ranged order, while it is not yet judged (0 = judged)
        uint64 orderTarget = 0;  // the creature that order was for
    };
    std::mutex g_ownPullMtx;
    std::unordered_map<uint64, OwnPullEntry> g_ownPulls;

    uint32 OwnPullFailedMs(Player* leader)
    {
        std::lock_guard<std::mutex> lock(g_ownPullMtx);
        auto const it = g_ownPulls.find(leader->GetGUID().GetRawValue());
        if (it == g_ownPulls.end() || !it->second.failedTs)
            return UINT32_MAX;
        return getMSTimeDiff(it->second.failedTs, getMSTime());
    }

    // A ranged order of the leader's own: judged on the passes that follow (JudgeOwnPull); `ordered` false
    // is a refused order - a failed pull at once.
    void NoteOwnPullOrder(Player* leader, bool ordered, Unit const* target)
    {
        std::lock_guard<std::mutex> lock(g_ownPullMtx);
        OwnPullEntry& e = g_ownPulls[leader->GetGUID().GetRawValue()];
        if (ordered)
        {
            e.orderTs = getMSTime();
            e.orderTarget = target->GetGUID().GetRawValue();
        }
        else
            e.failedTs = getMSTime();
    }

    // Whether the strategy of mod-playerbots has a pull pending or under way.
    bool PullStrategyBusy(PlayerbotAI* botAI)
    {
        PullStrategy const* strategy = PullStrategy::Get(botAI);
        return strategy && (strategy->IsPullPendingToStart() || strategy->HasPullStarted() || strategy->HasTarget());
    }

    // The leader asks for its next attack while an order is still unjudged (the 2 s pass has not come): when the
    // pull is over and led to nothing (DungeonLeadKernel::OwnPullLapsed) the order is closed as a failed
    // pull now, so that a new ranged pull is not ordered over it and the order's bound does not start again.
    void CloseLapsedOwnPull(PlayerbotAI* botAI, bool fightOn)
    {
        Player* bot = botAI->GetBot();
        uint64 targetGuid;
        {
            std::lock_guard<std::mutex> lock(g_ownPullMtx);
            auto const it = g_ownPulls.find(bot->GetGUID().GetRawValue());
            if (it == g_ownPulls.end() || !it->second.orderTs)
                return;
            targetGuid = it->second.orderTarget;
        }
        Unit* pulled = botAI->GetUnit(ObjectGuid(targetGuid));
        if (!DungeonLeadKernel::OwnPullLapsed(PullStrategyBusy(botAI), fightOn,
                                              pulled && pulled->IsAlive() && !pulled->IsInCombat()))
            return;
        std::lock_guard<std::mutex> lock(g_ownPullMtx);
        auto const it = g_ownPulls.find(bot->GetGUID().GetRawValue());
        if (it != g_ownPulls.end() && it->second.orderTs && it->second.orderTarget == targetGuid)
        {
            it->second.orderTs = 0;
            it->second.failedTs = getMSTime();
        }
    }

    // The outcome of the leader's ranged order: a fight (the leader is in combat), or none once the pull is over.
    // A pull that led to no fight keeps the leader from pulling at range for kOwnPullFailedMs.
    void JudgeOwnPull(PlayerbotAI* botAI)
    {
        Player* bot = botAI->GetBot();
        uint32 orderTs;
        {
            std::lock_guard<std::mutex> lock(g_ownPullMtx);
            auto const it = g_ownPulls.find(bot->GetGUID().GetRawValue());
            if (it == g_ownPulls.end() || !it->second.orderTs)
                return;
            orderTs = it->second.orderTs;
        }
        uint32 const ms = getMSTimeDiff(orderTs, getMSTime());
        DungeonLeadKernel::OwnPullOutcome const outcome =
            DungeonLeadKernel::JudgeOwnPull(DungeonPartyState::LeaderFightsEnemy(bot), !PullStrategyBusy(botAI), ms);
        if (outcome == DungeonLeadKernel::OwnPullOutcome::Waiting)
            return;
        std::lock_guard<std::mutex> lock(g_ownPullMtx);
        auto const it = g_ownPulls.find(bot->GetGUID().GetRawValue());
        if (it == g_ownPulls.end() || it->second.orderTs != orderTs)
            return;
        it->second.orderTs = 0;
        if (outcome == DungeonLeadKernel::OwnPullOutcome::NoFight)
        {
            it->second.failedTs = getMSTime();
            // the pull led to nothing: the party does not wait for a pack that is not coming
            PublishBossHold(bot, bot->GetGroup(), {});
        }
    }

    // The module ends a ranged pull of mod-playerbots early (DungeonLeadKernel::DecidePullEnd): armed with
    // the order, watched by the 2 s pass. One entry per leader.
    struct PullEndEntry
    {
        uint32 armedTs = 0;
        uint32 combatSince = 0;
        bool own = false;
    };
    std::mutex g_pullEndMtx;
    std::unordered_map<uint64, PullEndEntry> g_pullEnds;

    void ArmPullEnd(Player* leader, bool own)
    {
        std::lock_guard<std::mutex> lock(g_pullEndMtx);
        PullEndEntry& e = g_pullEnds[leader->GetGUID().GetRawValue()];
        e.armedTs = getMSTime();
        e.combatSince = 0;
        e.own = own;
    }

    // A creature attacks a member of the party other than the leader.
    bool AnyMemberAttacked(Player* leader)
    {
        Group* group = leader->GetGroup();
        if (!group)
            return false;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (member && member != leader && member->IsAlive() && member->IsInWorld() &&
                member->GetMap() == leader->GetMap() && !member->getAttackers().empty())
                return true;
        }
        return false;
    }

    // Once per pass: ends the pull of an armed order when DecidePullEnd says so ("pull end" of mod-playerbots:
    // the strategy forgets its target and the pull's lock on the tank's other actions is gone), and
    // records why. An order whose pull is over by itself is let go.
    void WatchPullEnd(PlayerbotAI* botAI)
    {
        Player* bot = botAI->GetBot();
        PullEndEntry e;
        {
            std::lock_guard<std::mutex> lock(g_pullEndMtx);
            auto const it = g_pullEnds.find(bot->GetGUID().GetRawValue());
            if (it == g_pullEnds.end())
                return;
            e = it->second;
        }
        uint32 const now = getMSTime();
        uint32 const age = getMSTimeDiff(e.armedTs, now);
        auto const disarm = [bot]()
        {
            std::lock_guard<std::mutex> lock(g_pullEndMtx);
            g_pullEnds.erase(bot->GetGUID().GetRawValue());
        };
        if (!PullStrategyBusy(botAI) || age >= DungeonLeadKernel::kPullEndWatchMaxMs)
        {
            disarm();
            return;
        }
        bool const inCombat = DungeonPartyState::LeaderFightsEnemy(bot);
        uint32 combatSince = e.combatSince;
        if (!inCombat)
            combatSince = 0;
        else if (!combatSince)
            combatSince = now;
        PullStrategy const* strategy = PullStrategy::Get(botAI);
        Unit* target = strategy ? strategy->GetTarget() : nullptr;
        DungeonLeadKernel::PullEndFacts f;
        f.armed = true;
        f.memberAttacked = AnyMemberAttacked(bot);
        f.msLeaderCombat = combatSince ? getMSTimeDiff(combatSince, now) : 0;
        f.targetInMelee = target && bot->GetDistance(target) <= ATTACK_DISTANCE;
        DungeonLeadKernel::PullEnd const verdict = DungeonLeadKernel::DecidePullEnd(f);
        if (verdict == DungeonLeadKernel::PullEnd::None)
        {
            std::lock_guard<std::mutex> lock(g_pullEndMtx);
            auto const it = g_pullEnds.find(bot->GetGUID().GetRawValue());
            if (it != g_pullEnds.end())
                it->second.combatSince = combatSince;
            return;
        }
        bool const ended = botAI->DoSpecificAction("pull end", Event(), /*silent*/ true);
        DungeonLead::RecordEventV2(botAI, "pull_end_early",
                                   DungeonLeadKernel::JsonLine()
                                       .Str("reason", DungeonLeadKernel::ToString(verdict))
                                       .Bool("own", e.own)
                                       .Bool("ended", ended)
                                       .Num("ms", age)
                                       .Num("combat_ms", f.msLeaderCombat)
                                       .Str("target", target ? target->GetName() : "")
                                       .Num("target_dist", target ? bot->GetExactDist(target) : -1.0f)
                                       .Done());
        disarm();
    }

    void BeginOwnPullRecord(Player* leader, Unit* target, char const* how, char const* why, bool accepted, uint32 held)
    {
        std::lock_guard<std::mutex> lock(g_ownPullMtx);
        OwnPullEntry& e = g_ownPulls[leader->GetGUID().GetRawValue()];
        uint32 const now = getMSTime();
        if (!DungeonLeadKernel::OwnPullIsNewRecord(e.ts && e.target == target->GetGUID().GetRawValue(),
                                                   e.ts ? getMSTimeDiff(e.ts, now) : UINT32_MAX))
            return;
        e.target = target->GetGUID().GetRawValue();
        e.ts = now;
        e.open = true;
        e.name = target->GetName();
        e.entry = target->GetEntry();
        e.how = how;
        e.why = why;
        e.accepted = accepted;
        e.held = held;
        e.x = leader->GetPositionX();
        e.y = leader->GetPositionY();
        e.z = leader->GetPositionZ();
        e.maxDist = 0.f;
    }

    // The look at where the leader stands kPullStayLookMs after its own pull, or sooner when the unit is
    // gone: one own_pull record per pull. `left_spot` is a sample of the passes, as for pull_stay.
    void LookAtOwnPull(PlayerbotAI* botAI)
    {
        Player* bot = botAI->GetBot();
        OwnPullEntry e;
        {
            std::lock_guard<std::mutex> lock(g_ownPullMtx);
            auto const it = g_ownPulls.find(bot->GetGUID().GetRawValue());
            if (it == g_ownPulls.end() || !it->second.open)
                return;
            e = it->second;
        }
        Unit* target = botAI->GetUnit(ObjectGuid(e.target));
        uint32 const ms = getMSTimeDiff(e.ts, getMSTime());
        float const dist = bot->GetExactDist(e.x, e.y, e.z);
        e.maxDist = std::max(e.maxDist, dist);
        bool const over = !target || !target->IsAlive();
        if (ms < DungeonLeadKernel::kPullStayLookMs && !over)
        {
            std::lock_guard<std::mutex> lock(g_ownPullMtx);
            auto const it = g_ownPulls.find(bot->GetGUID().GetRawValue());
            if (it != g_ownPulls.end())
                it->second.maxDist = e.maxDist;
            return;
        }
        {
            std::lock_guard<std::mutex> lock(g_ownPullMtx);
            auto const it = g_ownPulls.find(bot->GetGUID().GetRawValue());
            if (it != g_ownPulls.end())
                it->second.open = false;
        }
        DungeonLead::RecordEventV2(botAI, "own_pull",
                                   DungeonLeadKernel::JsonLine()
                                       .Str("name", e.name)
                                       .Num("entry", e.entry)
                                       .Str("how", e.how)
                                       .Str("why", e.why)
                                       .Bool("accepted", e.accepted)
                                       .Num("held_units", e.held)
                                       .Num("ms", ms)
                                       .Bool("left_spot", DungeonLeadKernel::LeaderLeftPullSpot(e.maxDist))
                                       .Num("max_dist", e.maxDist)
                                       .Num("dist", dist)
                                       .Bool("in_combat", bot->IsInCombat())
                                       .Num("target_dist", target ? bot->GetExactDist(target) : -1.0f)
                                       .Done());
    }

    // Once per pass: the record of an arrival hold at its end (how long the party waited, what ended it, how
    // many attacks the hold set aside). A hold that no member's tick saw the end of is closed as `expired`.
    void WriteArrivalRecord(PlayerbotAI* botAI)
    {
        Player* bot = botAI->GetBot();
        ArrivalSummary sum;
        uint32 const now = getMSTime();
        {
            std::lock_guard<std::mutex> lock(g_bossHoldMtx);
            auto const it = g_arrivalSummary.find(bot->GetGUID().GetRawValue());
            if (it == g_arrivalSummary.end() || !it->second.publishedAt || it->second.written)
                return;
            ArrivalSummary& live = it->second;
            if (!live.releasedAt)
            {
                if (getMSTimeDiff(live.publishedAt, now) < DungeonLeadKernel::kOwnPullArrivalHoldMs + 4000)
                    return;
                live.releasedAt = now;
                live.why = DungeonLeadKernel::ArrivalVerdict::Free;  // never seen to end: "expired"
            }
            live.written = true;
            sum = live;
        }
        DungeonLead::RecordEventV2(botAI, "arrival_hold",
                                   DungeonLeadKernel::JsonLine()
                                       .Str("why", sum.why == DungeonLeadKernel::ArrivalVerdict::Free
                                                       ? "expired"
                                                       : DungeonLeadKernel::ToString(sum.why))
                                       .Bool("own_pull", sum.own)
                                       .Num("held_ms", getMSTimeDiff(sum.publishedAt, sum.releasedAt))
                                       .Num("wait_ms", sum.victimAt ? int64_t(getMSTimeDiff(sum.victimAt, sum.releasedAt)) : int64_t(-1))
                                       .Num("blocked", sum.blocked)
                                       .Done());
    }

    // Whether the unit is the pull controller's: it belongs to the row the step is on (its entry is the row's
    // and it spawned within the distance a row's creatures spawn from its position,
    // DungeonPacks::kMemberRadius), or it is the boss of any row of the route, a heroic-only one included
    // (the one that spawned at its row) - a boss is never pulled by the leader's own ranged pull, wherever it stands.
    bool InCurrentRow(DungeonRoute const& route, DungeonLeadState const& st, Creature const* c)
    {
        if (DungeonPacks::IsRouteBossUnit(route, c))
            return true;
        DungeonPack const p = st.stepIndex < route.steps.size() ? DungeonPacks::ForStep(route, st.stepIndex, st.spotIndex)
                                                               : DungeonPack();
        return p.Exists() &&
               std::find(p.expectedEntries.begin(), p.expectedEntries.end(), c->GetEntry()) != p.expectedEntries.end() &&
               c->GetHomePosition().GetExactDist(p.x, p.y, p.z) <= DungeonPacks::kMemberRadius;
    }

    // The creatures the pack of an own pull is made of: the target and the unengaged hostile creatures
    // around it (the radius a pack's members are taken to stand in).
    std::vector<uint64> OwnPullPack(Player* bot, Unit* target)
    {
        std::vector<uint64> guids{target->GetGUID().GetRawValue()};
        std::list<Unit*> units;
        Acore::AnyUnfriendlyUnitInObjectRangeCheck check(target, bot, DungeonPacks::kMemberRadius);
        Acore::UnitListSearcher<Acore::AnyUnfriendlyUnitInObjectRangeCheck> searcher(target, units, check);
        Cell::VisitObjects(target, searcher, DungeonPacks::kMemberRadius);
        for (Unit* u : units)
        {
            Creature* c = u->ToCreature();
            if (c && c != target && c->IsAlive() && !c->IsInCombat() && !c->IsPet() && !c->IsTotem() && !c->IsTrigger() &&
                guids.size() < 16)
                guids.push_back(c->GetGUID().GetRawValue());
        }
        return guids;
    }

    // The pack of a pack row for the crowd control plan: the units the row's sighting names and the unengaged hostile creatures
    // around the target (the leader's own pull's chain) that are linked to the target's pack, each once. The sighting alone
    // undercounts the pack. Linked: in the target's formation, or spawned within DungeonPacks::kMemberRadius of the target's
    // home and not walking a waypoint path (a patrol is no part of the pack). A still group that spawns next to the pack
    // cannot be told apart without spawn group data, which the creatures do not carry here. `wanted` is false while no crowd
    // control setting needs the pack: the row's units are all that is looked at then, as before.
    std::vector<Creature*> RowPackUnits(PlayerbotAI* botAI, Creature* target, DungeonPackSighting const& sighting, bool wanted)
    {
        std::vector<Creature*> units = RowUnits(botAI, target, sighting);
        if (!wanted || !target)
            return units;
        std::vector<uint64> row;
        for (Creature* c : units)
            row.push_back(c->GetGUID().GetRawValue());
        Position const& home = target->GetHomePosition();
        std::vector<uint64> const merged = DungeonLeadKernel::CcMergePack(row, OwnPullPack(botAI->GetBot(), target));
        for (uint64 guid : merged)
            if (std::find(row.begin(), row.end(), guid) == row.end())
                if (Creature* c = botAI->GetCreature(ObjectGuid(guid)); c && c->IsAlive())
                {
                    bool const sameFormation = target->GetFormation() && c->GetFormation() == target->GetFormation();
                    bool const spawnedHere = c->GetDefaultMovementType() != WAYPOINT_MOTION_TYPE &&
                                             c->GetHomePosition().GetExactDist(home.GetPositionX(), home.GetPositionY(), home.GetPositionZ()) <=
                                                 DungeonPacks::kMemberRadius;
                    if (sameFormation || spawnedHere)
                        units.push_back(c);
                }
        return units;
    }

    // The units the holds of a row cover (DungeonLeadKernel::HoldPackLooksUp): the row's and, for a pack row, its whole pack.
    std::vector<Creature*> HoldUnits(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPack const& pack, PullState pull,
                                     Creature* target, DungeonPackSighting const& sighting)
    {
        std::vector<Creature*> units = RowUnits(botAI, target, sighting);
        if (st.holdPackId != pack.id || pack.bossPack)
        {
            st.holdPack.clear();
            st.holdPackId = pack.id;
        }
        if (pack.bossPack || !target)
            return units;
        if (DungeonLeadKernel::HoldPackLooksUp(pull))
        {
            units = RowPackUnits(botAI, target, sighting, /*wanted*/ true);
            st.holdPack.clear();
            for (Creature* c : units)
                st.holdPack.push_back(c->GetGUID().GetRawValue());
        }
        else if (DungeonLeadKernel::HoldPackKept(pull))
            for (uint64 guid : st.holdPack)
                if (Creature* c = botAI->GetCreature(ObjectGuid(guid));
                    c && c->IsAlive() && std::find(units.begin(), units.end(), c) == units.end())
                    units.push_back(c);
        return units;
    }

    // Whether crowd control plans want the pack of a row counted with the chain (Plan: CcOpen; TryOpener: Sap, or the trap with CcOpen).
    bool CcWantsRowPack(Player* bot, bool opener)
    {
        bool const heroic = bot->FindMap() && bot->FindMap()->IsHeroic();
        bool const plan = DungeonLeadKernel::CcOpenCovers(sDungeonLeadConfig.dungeonLeadCcOpen, heroic);
        if (!opener)
            return plan;
        return DungeonLeadKernel::CcOpenCovers(sDungeonLeadConfig.dungeonLeadCcSapOpen, heroic) ||
               (plan && DungeonLeadKernel::CcOpenCovers(sDungeonLeadConfig.dungeonLeadCcTrap, heroic));
    }

    // Whether a unit of the row has the leader as its victim and has not settled yet (the arrival hold goes on).
    bool ArrivalPendingFor(Player* leader, std::vector<uint64> const& guids, std::vector<Creature*> const& units)
    {
        BossHoldEntry e;
        e.units = guids;
        e.arrival = true;
        e.leader = leader->GetGUID().GetRawValue();
        uint32 const now = getMSTime();
        std::lock_guard<std::mutex> lock(g_bossHoldMtx);
        bool pending = false;
        for (Creature* c : units)
            if (c->IsAlive() && DungeonLeadKernel::ArrivalPending(ArrivalVerdictFor(leader, leader, c, e, now)))
                pending = true;
        return pending;
    }

    // The tank opens a boss fight (DungeonLeadKernel::DecideBossOpen): once per pass for the current
    // pull, the verdict, the published hold and the record of a hold at its end. `pull` is the state
    // this pass settled on (after the order of an Initiating pass was given and timed).
    void UpdateBossOpen(PlayerbotAI* botAI, DungeonLeadState& st, DungeonPack const& pack, Group* group, PullState pull,
                        Creature* target, DungeonPackSighting const& sighting)
    {
        Player* bot = botAI->GetBot();
        uint32 const now = getMSTime();
        if (pull != PullState::Initiating && pull != PullState::Establishing)
            st.bossOpenOrderTs = 0;

        std::vector<Creature*> const units = HoldUnits(botAI, st, pack, pull, target, sighting);

        DungeonLeadKernel::BossOpenFacts f;
        // the followers wait wherever the leader does (TankWaitsForPull) and for the rows TankOpensBoss/Pack name
        f.enabled = DungeonLeadKernel::FollowerHoldCovers(
            pack.bossPack, sDungeonLeadConfig.dungeonLeadTankOpensBoss, sDungeonLeadConfig.dungeonLeadTankOpensPack,
            sDungeonLeadConfig.dungeonLeadTankWaitsForPull, pack.hasStand, sDungeonLeadConfig.dungeonLeadRangedPull,
            bot->GetMap() && bot->GetMap()->IsHeroic());
        f.row = !units.empty();
        f.leaderAlive = bot->IsAlive();
        f.pull = pull;
        f.orderGiven = st.bossOpenOrderTs != 0;
        f.msSinceOrder = st.bossOpenOrderTs ? getMSTimeDiff(st.bossOpenOrderTs, now) : 0;
        bool leaderOn = false;
        for (Creature* c : units)
        {
            if (Unit* victim = c->GetVictim())
            {
                if (victim == bot)
                    f.leaderIsVictim = true;
                else if (Player* victimPlayer = victim->GetCharmerOrOwnerPlayerOrPlayerItself())
                    f.memberIsVictim = f.memberIsVictim || (victimPlayer != bot && bot->IsInSameGroupWith(victimPlayer));
            }
            leaderOn = leaderOn || DungeonLeadKernel::LeaderFightsUnit(bot->IsInCombatWith(c), bot->GetVictim() == c, c->IsInCombat());
        }
        if (!leaderOn)
            st.bossOpenLeaderSince = 0;
        else if (!st.bossOpenLeaderSince)
            st.bossOpenLeaderSince = now;
        f.msLeaderEngaged = st.bossOpenLeaderSince ? getMSTimeDiff(st.bossOpenLeaderSince, now) : 0;

        // a pack row waits until its units have arrived at the leader (DungeonLeadKernel::DecideArrival)
        bool const arrival = !pack.bossPack && DungeonLeadKernel::ArrivalHoldCovers(sDungeonLeadConfig.dungeonLeadArrivalHold,
                                                                                    bot->GetMap() && bot->GetMap()->IsHeroic());
        if (arrival && f.enabled && f.row)
        {
            std::vector<uint64> guids;
            for (Creature* c : units)
                guids.push_back(c->GetGUID().GetRawValue());
            f.arrivalPending = ArrivalPendingFor(bot, guids, units);
        }

        DungeonLeadKernel::BossOpen const verdict = DungeonLeadKernel::DecideBossOpen(f);
        if (verdict == DungeonLeadKernel::BossOpen::Hold)
        {
            std::vector<uint64> guids;
            for (Creature* c : units)
                guids.push_back(c->GetGUID().GetRawValue());
            PublishBossHold(bot, group, guids, DungeonLeadKernel::kHoldStaleMs, arrival);
            if (!st.bossOpenHeldSince)
            {
                st.bossOpenHeldSince = now;
                if (arrival)
                    BeginArrivalRecord(bot, /*own*/ false);
            }
            return;
        }
        if (!st.bossOpenHeldSince)
            return;
        PublishBossHold(bot, group, {});
        DungeonLead::RecordEventV2(botAI, "boss_open",
                                   DungeonLeadKernel::JsonLine()
                                       .Str("name", pack.name)
                                       .Str("row", pack.bossPack ? "boss" : "pack")
                                       .Str("why", verdict == DungeonLeadKernel::BossOpen::Off
                                                       ? "pull_ended"
                                                       : DungeonLeadKernel::ToString(verdict))
                                       .Str("pull_state", DungeonLeadKernel::ToString(pull))
                                       .Num("held_ms", getMSTimeDiff(st.bossOpenHeldSince, now))
                                       .Num("since_order_ms", f.orderGiven ? int64_t(f.msSinceOrder) : int64_t(-1))
                                       .Bool("leader_victim", f.leaderIsVictim)
                                       .Bool("member_victim", f.memberIsVictim)
                                       .Bool("arrival", arrival)
                                       .Done());
        st.bossOpenHeldSince = 0;
    }

    // The nearest unengaged hostile on a waypoint path (a patrol) close to the pull target, not
    // the target itself nor of its pack.
    Creature* PatrolNear(Player* bot, Creature* target, DungeonPack const& pack)
    {
        std::list<Unit*> units;
        Acore::AnyUnfriendlyUnitInObjectRangeCheck check(target, bot, kPatrolHoldRadius);
        Acore::UnitListSearcher<Acore::AnyUnfriendlyUnitInObjectRangeCheck> searcher(target, units, check);
        Cell::VisitObjects(target, searcher, kPatrolHoldRadius);
        Creature* nearest = nullptr;
        for (Unit* u : units)
        {
            Creature* c = u->ToCreature();
            if (!c || c == target || c->IsInCombat() || IsPackMember(pack, c) ||
                c->GetMotionMaster()->GetCurrentMovementGeneratorType() != WAYPOINT_MOTION_TYPE)
                continue;
            if (!nearest || target->GetExactDist(c) < target->GetExactDist(nearest))
                nearest = c;
        }
        return nearest;
    }
}

bool DungeonPullController::StopForPull(PlayerbotAI* botAI, DungeonLeadState& st)
{
    // the controller's own next pass covers this within kPullStopMaxMs
    constexpr uint32 kPullStopMaxMs = 5000;
    if (st.pullState != PullState::Approaching)
    {
        st.pullStopSince = 0;
        return false;
    }
    Player* bot = botAI->GetBot();
    // the leader is on its way to another spot to pull from (DungeonPrePull.h): the walk goes on, and the time
    // it takes is not time the controller has not picked the pull up (asked before the bound below, so that a long
    // walk does not end with the leader walking on to the pack)
    {
        float bx, by, bz;
        if (DungeonPrePull::Live::BackSpot(bot, bx, by, bz))
        {
            st.pullStopSince = 0;
            return false;
        }
    }
    if (st.pullStopSince && GetMSTimeDiffToNow(st.pullStopSince) >= kPullStopMaxMs)
        return false;  // not picked up: walk on (stays so until the pull state changes)

    DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
    DungeonPack const pack = route ? DungeonPacks::ForStep(*route, st.stepIndex, st.spotIndex) : DungeonPack();
    if (!pack.Pulled())
        return false;
    // a pull from a stand spot is made from the spot: the walk goes on to it, also within the pull range
    if (!DungeonLeadKernel::StandReached(pack.hasStand,
                                         bot->GetExactDist(pack.standX, pack.standY, pack.standZ),
                                         sDungeonLeadConfig.dungeonLeadArriveDistance))
        return false;

    // the same target and range test as Update()
    Creature* target = nullptr;
    if (Unit* primary = st.targetPrimary.IsEmpty() ? nullptr : botAI->GetUnit(st.targetPrimary))
        if (primary->IsAlive() && !Evading(bot, st, primary))
            target = primary->ToCreature();
    if (!target)
        for (uint32 entry : pack.expectedEntries)
        {
            Creature* c = bot->FindNearestCreature(entry, sDungeonLeadConfig.dungeonLeadPullRange, true);
            if (c && IsPackMember(pack, c) && !Evading(bot, st, c))
            {
                target = c;
                break;
            }
        }
    if (!target || bot->GetDistance(target) > sDungeonLeadConfig.dungeonLeadPullRange || !bot->IsWithinLOSInMap(target))
        return false;
    if (!st.pullStopSince)
        st.pullStopSince = getMSTime();
    return true;
}

void DungeonPullController::Update(PlayerbotAI* botAI, DungeonPartySnapshot const& party)
{
    Player* bot = botAI->GetBot();
    DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
    Group* group = bot->GetGroup();
    LookAtOwnPull(botAI);
    JudgeOwnPull(botAI);
    WatchPullEnd(botAI);
    WriteArrivalRecord(botAI);
    DungeonLead::CcOpen::Pass(botAI);
    DungeonLead::Interrupts::Pass(botAI);
    DungeonLead::PetHold::Pass(botAI);
    WriteMeleeStand(botAI);
    DungeonLead::ThreatHold::Pass(botAI);
    DungeonLead::Spacing::Pass(botAI);
    uint32 const stepBefore = st.stepIndex;

    // Only while the session is actively working the route.
    using DungeonLeadKernel::LeadState;
    bool const working = DungeonLeadKernel::IsActive(st.state) && st.state != LeadState::WipeRecovery &&
                         st.state != LeadState::Completing && !st.paused && bot->IsAlive() && group &&
                         DungeonLead::InFiveMan(bot);
    DungeonRoute const* route = working && st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
    DungeonPack const pack = route ? DungeonPacks::ForStep(*route, st.stepIndex, st.spotIndex) : DungeonPack();
    PublishRowSpot(bot, route && st.stepIndex < route->steps.size() && route->steps[st.stepIndex].fightAtSpot);
    bool const pullType = pack.Pulled();
    if (!pullType)
    {
        st.bossPackCurrent = st.bossEngaged = false;
        st.standCurrent = st.standHold = false;
        st.pullMemberFights = false;
        st.scriptHold = DungeonLeadKernel::ScriptHold();
        DungeonPrePull::Live::ForgetRow(bot->GetGUID().GetRawValue());
        if (st.pullState != PullState::None)
            SetPullState(botAI, st, pack, PullState::None);
        if (st.bossOpenHeldSince)
        {
            // the hold ends with the pull it belonged to
            PublishBossHold(bot, group, {});
            st.bossOpenHeldSince = st.bossOpenOrderTs = st.bossOpenLeaderSince = 0;
        }
        ClearLeaderHold(botAI, st);
        return;
    }

    DungeonPackSighting const sighting = DungeonLead::TrackPack(botAI, st, pack);

    // Pull the target plan's primary (DungeonTargetManager runs first and marks it); fall back to
    // the pack's first live creature when there is no plan.
    // A unit in evade mode is not the pull target: the pack's next one is, and when every one evades
    // there is none and the pull waits for them to come out of it (the step's own limits end a pack
    // that never does).
    std::vector<Creature*> choices;
    if (Unit* primary = st.targetPrimary.IsEmpty() ? nullptr : botAI->GetUnit(st.targetPrimary))
        if (primary->IsAlive() && primary->ToCreature())
            choices.push_back(primary->ToCreature());
    if (sighting.firstAlive)
        choices.push_back(sighting.firstAlive);
    for (ObjectGuid const& guid : sighting.members)
        if (Creature* member = botAI->GetCreature(guid))
            if (member->IsAlive())
                choices.push_back(member);
    std::vector<DungeonLeadKernel::EvadeVerdict> verdicts;
    for (Creature* choice : choices)
        verdicts.push_back(DungeonLead::EvadeVerdictFor(bot, st, choice));
    int const chosen = DungeonLeadKernel::FirstNotEvading(verdicts);
    Creature* target = chosen >= 0 ? choices[size_t(chosen)] : nullptr;
    Unit* skull = botAI->GetUnit(group->GetTargetIcon(RtiTargetValue::skullIndex));

    DungeonLeadKernel::PullFacts f;
    f.current = st.pullState;
    f.msInState = st.pullStateTs ? GetMSTimeDiffToNow(st.pullStateTs) : 0;
    f.pullablePack = st.packState != DungeonLeadKernel::PackState::Cleared &&
                     st.packState != DungeonLeadKernel::PackState::Skipped;
    f.packAlive = sighting.observation.alive > 0;
    f.packEngaged = sighting.observation.engaged > 0;
    f.primaryEngaged = target && target != sighting.firstAlive && target->IsAlive() && target->IsInCombat();
    // In range = close enough AND in sight: a pack one floor down (a ramp below) can be within
    // 30 yd but can't be pulled or planned from here - keep approaching instead of failing the marking.
    f.inPullRange = target && bot->GetDistance(target) <= sDungeonLeadConfig.dungeonLeadPullRange &&
                    bot->IsWithinLOSInMap(target);
    f.inRangeNoSight = target && bot->GetDistance(target) <= sDungeonLeadConfig.dungeonLeadPullRange &&
                       !bot->IsWithinLOSInMap(target);
    // a pull from a stand spot is made from the spot, not from wherever the leader first comes within range
    bool const atSpot = DungeonLeadKernel::StandReached(pack.hasStand,
                                                        bot->GetExactDist(pack.standX, pack.standY, pack.standZ),
                                                        sDungeonLeadConfig.dungeonLeadArriveDistance);
    if (!atSpot)
        f.inPullRange = f.inRangeNoSight = false;
    // At the spot, with the plan's first target out of reach: another unit of the row opens the pull (StandOpensOther).
    Creature* standOpener = nullptr;
    if (pack.hasStand && atSpot && target && !f.inPullRange)
        for (size_t i = 0; i < choices.size() && !standOpener; ++i)
            if (verdicts[i] == DungeonLeadKernel::EvadeVerdict::Fine && choices[i] != target &&
                (choices[i] == sighting.firstAlive || IsPackMember(pack, choices[i])) &&
                bot->GetDistance(choices[i]) <= sDungeonLeadConfig.dungeonLeadPullRange && bot->IsWithinLOSInMap(choices[i]) &&
                bot->IsValidAttackTarget(choices[i]))
                standOpener = choices[i];
    if (DungeonLeadKernel::StandOpensOther(pack.hasStand, atSpot, DungeonPartyState::LeaderFightsEnemy(bot), f.inPullRange,
                                           standOpener != nullptr))
    {
        if (!st.standOtherSince)
            st.standOtherSince = std::max<uint32>(getMSTime(), 1);
        if (GetMSTimeDiffToNow(st.standOtherSince) >= DungeonLeadKernel::kStandOpenOtherMs)
        {
            target = standOpener;
            f.inPullRange = true;
            f.inRangeNoSight = false;
        }
        else
            standOpener = nullptr;
    }
    else
    {
        st.standOtherSince = 0;
        standOpener = nullptr;
    }
    // Standing still only counts while the brain lets the leader walk: held in PostCombat or a
    // fight next to the target is not "can't get there".
    if (f.inRangeNoSight && !bot->isMoving() && st.state == DungeonLeadKernel::LeadState::Travelling)
    {
        if (!st.pullNoSightSince)
            st.pullNoSightSince = getMSTime();
    }
    else
        st.pullNoSightSince = 0;
    f.msNoSightStill = st.pullNoSightSince ? GetMSTimeDiffToNow(st.pullNoSightSince) : 0;
    // The rogue that is on its way to sap a unit of the pack and the hunter that lays a trap for it stand far from the party
    // by design: they are left out of the party's spread while their orders are on their way
    // (AiPlayerbot.DungeonLead.CcSapOpen, CcTrap).
    DungeonPartySnapshot readyParty = party;
    {
        std::vector<uint64_t> openers;
        DungeonLead::CcOpen::OpenerCasters(group->GetGUID().GetRawValue(), openers);
        for (uint64_t const opener : openers)
            for (size_t i = 0; i < readyParty.members.size() && i < readyParty.facts.members.size(); ++i)
                if (readyParty.members[i] && readyParty.members[i]->GetGUID().GetRawValue() == opener)
                {
                    readyParty.facts.members.erase(readyParty.facts.members.begin() + i);
                    readyParty.members.erase(readyParty.members.begin() + i);
                    break;
                }
    }
    DungeonLeadKernel::Readiness const ready = DungeonPartyState::Readiness(readyParty, DungeonLeadKernel::ReadyPurpose::Pull);
    f.partyReady = ready.status == DungeonLeadKernel::ReadyStatus::Ready;
    // the brain's rest after a fight in a heroic dungeon holds the next pull too (never in a normal one)
    f.resting = DungeonLeadKernel::PartyRests(st.state == LeadState::PostCombat,
                                              st.stateSinceTs ? GetMSTimeDiffToNow(st.stateSinceTs) : 0,
                                              sDungeonLeadConfig.dungeonLeadPostCombatMinSeconds * IN_MILLISECONDS,
                                              DungeonLeadBrain::PostCombatPause(bot, st, party));
    f.targetMarked = skull && skull->IsAlive() && (skull->GetGUID() == st.targetPrimary || IsPackMember(pack, skull));
    f.openerWaiting = DungeonLead::CcOpen::OpenerLive(group->GetGUID().GetRawValue());
    f.leaderInCombat = DungeonPartyState::LeaderFightsEnemy(bot);
    // Where the leader waits for the pull: a member that fights something (a patrol that beats the healer)
    // is a fight to finish first - no pull order, and the tank is free to engage it (the stale combat flag
    // of DungeonPartyState does not count, a far rejoiner's fight is its own).
    bool const heroicMap = bot->GetMap() && bot->GetMap()->IsHeroic();
    bool const holdCovers = DungeonLeadKernel::LeaderHoldCovers(sDungeonLeadConfig.dungeonLeadTankWaitsForPull, pack.hasStand,
                                                                pack.bossPack, sDungeonLeadConfig.dungeonLeadRangedPull,
                                                                heroicMap);
    if (holdCovers)
        for (DungeonLeadKernel::PartyMemberFacts const& m : party.facts.members)
            if (!m.isSelf && m.alive && m.sameMap && m.inCombat && !m.rejoiningFar)
            {
                f.memberFights = true;
                break;
            }
    // The skull and the cross of ours come off meanwhile (DungeonTargetManager), as on the way to a stand spot:
    // the skull counts as an attacker, so the tank's assist would charge the row.
    st.pullMemberFights = DungeonLeadKernel::MemberFightHoldsMarks(holdCovers, f.memberFights, f.leaderInCombat);
    // the leader's own ranged pull of mod-playerbots is under way: no order of the controller's over it
    f.pullBusy = DungeonLeadKernel::OwnRangedPullCovers(sDungeonLeadConfig.dungeonLeadOwnRangedPull, heroicMap) &&
                 PullStrategyBusy(botAI);
    f.orderRefused = st.pullOrderRefused;
    // Patrols only matter once the pull is about to be made (in range, party ready).
    Creature* patrol = nullptr;
    if (target && f.inPullRange && f.partyReady && !f.resting && !f.leaderInCombat &&
        (st.pullState == PullState::Approaching || st.pullState == PullState::WaitingParty ||
         st.pullState == PullState::WaitingPatrol))
        patrol = PatrolNear(bot, target, pack);
    // The decision before the order (DungeonPrePull.h): what the pull would bring besides the pack. A patrol it waits
    // for is a patrol wait like the one above (the same state, the same bound); another spot to pull from is walked to
    // by the route walk (DungeonPullController::StopForPull and the walk's BackSpot), and the state stays Approaching.
    bool prePullWait = false;
    if (target && f.inPullRange && f.partyReady && !f.resting && !f.leaderInCombat &&
        (st.pullState == PullState::Approaching || st.pullState == PullState::WaitingParty ||
         st.pullState == PullState::WaitingPatrol) &&
        DungeonPrePull::Covers(sDungeonLeadConfig.dungeonLeadPrePull, heroicMap))
    {
        bool const rangedPull = sDungeonLeadConfig.dungeonLeadRangedPull && !(pack.bossPack && !pack.hasStand);
        // (the row's own units are the pack whatever their distance; a failed pull is a new round of the decision)
        std::vector<uint64_t> packUnits;
        if (sighting.firstAlive)
            packUnits.push_back(sighting.firstAlive->GetGUID().GetRawValue());
        for (ObjectGuid const& guid : sighting.members)
            packUnits.push_back(guid.GetRawValue());
        DungeonPrePull::Live::Outcome const out = DungeonPrePull::Live::Row(
            botAI, (uint64(st.stepIndex) << 32) | pack.id, st.pullAttempts, pack.name, st.stepIndex, target, packUnits,
            pack.hasStand, rangedPull);
        prePullWait = out.decision.verdict == DungeonPrePull::Verdict::Wait;
        f.prePullBack = out.backActive;
    }
    f.patrolNear = patrol != nullptr || prePullWait;
    f.msPatrolHeld = st.pullPatrolSince ? GetMSTimeDiffToNow(st.pullPatrolSince) : 0;
    f.attempts = st.pullAttempts;

    DungeonLeadKernel::PullPolicy policy;
    policy.initiateTimeoutMs = sDungeonLeadConfig.dungeonLeadPullInitiateTimeoutSeconds * IN_MILLISECONDS;
    policy.establishTimeoutMs = sDungeonLeadConfig.dungeonLeadPullEstablishTimeoutSeconds * IN_MILLISECONDS;
    policy.maxAttempts = uint8(sDungeonLeadConfig.dungeonLeadPullMaxAttempts);

    // (not while the stand row's unit cannot be attacked: the party fights its adds then, and a lull
    // between waves is no reset of the pack - DungeonLeadKernel::PackFightCounts)
    if (st.pullState == PullState::Established && DungeonLeadKernel::PackFightCounts(f.packEngaged, st.standHold))
        st.pullPackFought = true;

    // Boss facts for the brain (BossPrep / BossCombat) and its anchor.
    st.bossPackCurrent = pack.bossPack && f.pullablePack;
    st.bossEngaged = st.bossPackCurrent && f.packEngaged;
    if (st.bossPackCurrent && sighting.firstAlive)
    {
        DungeonBossStrategy const boss =
            DungeonPacks::BossStrategyFor(pack, sighting.firstAlive, sDungeonLeadConfig.dungeonLeadBossLeashRadius);
        st.bossTankX = boss.tankX;
        st.bossTankY = boss.tankY;
        st.bossTankZ = boss.tankZ;
        st.bossLeash = boss.leashRadius;
    }

    // Stand spot facts for the brain (the fight's anchor) and the walk: where the spot is, how far the
    // pack's unit stands from it, and whether the party waits for that unit because nobody can attack
    // it (UNIT_FLAG_NON_ATTACKABLE / UNIT_FLAG_NOT_SELECTABLE / UNIT_FLAG_IMMUNE_TO_PC: what
    // Unit::_IsValidAttackTarget refuses a player or a bot)
    st.standCurrent = pack.hasStand && f.pullablePack;
    st.standHold = false;
    if (st.standCurrent)
    {
        st.standX = pack.standX;
        st.standY = pack.standY;
        st.standZ = pack.standZ;
        Creature const* unit = sighting.firstAlive;
        st.standUnitYd = unit ? unit->GetHomePosition().GetExactDist(pack.standX, pack.standY, pack.standZ) : -1.f;
        st.standHold = unit && DungeonLeadKernel::StandHoldsParty(
                                   true, true,
                                   DungeonLeadKernel::BossAttackable(unit->HasUnitFlag(UNIT_FLAG_NON_ATTACKABLE),
                                                                     unit->HasUnitFlag(UNIT_FLAG_NOT_SELECTABLE),
                                                                     unit->HasUnitFlag(UNIT_FLAG_IMMUNE_TO_PC)));
    }
    // a scripted boss that feigns death (Mograine) is no pull either (DungeonLeadKernel::ScriptHoldPass)
    bool scriptCondition = false;
    if (pack.bossPack && f.pullablePack && !pack.hasStand)
        if (Creature const* unit = sighting.firstAlive)
            scriptCondition = DungeonLeadKernel::FindScriptStallCase(unit->GetMapId(), unit->GetEntry()) != nullptr &&
                              !DungeonLeadKernel::BossAttackable(unit->HasUnitFlag(UNIT_FLAG_NON_ATTACKABLE),
                                                                 unit->HasUnitFlag(UNIT_FLAG_NOT_SELECTABLE),
                                                                 unit->HasUnitFlag(UNIT_FLAG_IMMUNE_TO_PC));
    bool const scriptHold = DungeonLeadKernel::ScriptHoldPass(st.scriptHold, scriptCondition, getMSTime());
    f.targetHeld = st.standHold || scriptHold;

    PullState const previous = st.pullState;
    PullState const next = DungeonLeadKernel::DecidePull(f, policy);
    bool const changed = next != previous;
    // telemetry: the wait in Marking for an opener, from the first pass that saw it to the pass that ended it (pull_start
    // tells it; any other way out of Marking forgets it)
    if (next == PullState::Marking)
        st.openerWait.Note(f.openerWaiting, getMSTime());
    else if (previous == PullState::Marking && next == PullState::Initiating)
    {
        st.openerWaitMs = st.openerWait.WaitedMs(getMSTime());
        st.openerWaitRanOut = st.openerWait.seen && f.openerWaiting;  // only the bound ends a live wait
    }
    else if (next != PullState::Initiating)
    {
        st.openerWait.Clear();
        st.openerWaitMs = 0;
        st.openerWaitRanOut = false;
    }
    std::string waitReason;
    if (next == PullState::WaitingParty)
    {
        waitReason = std::string("reason=") + DungeonLeadKernel::ToString(ready.status);
        if (Player* who = readyParty.Member(ready.offender))
            waitReason += " (" + who->GetName() + ")";
    }
    else if (next == PullState::WaitingPatrol)
    {
        if (!st.pullPatrolSince)
            st.pullPatrolSince = getMSTime();
        if (patrol)
            waitReason = "patrol=" + patrol->GetName() + " spawn=" + std::to_string(patrol->GetSpawnId()) +
                         " dist=" + std::to_string(int(target->GetExactDist(patrol)));
    }
    SetPullState(botAI, st, pack, next, waitReason);

    switch (next)
    {
        case PullState::Initiating:
            if (changed)
            {
                ++st.pullAttempts;
                st.pullOrderGiven = false;
                st.pullOrderRefused = false;
                st.pullFormSince = 0;
            }
            // (a bear tank's order waits here for its form: the passes after the first come with `changed` false)
            if (!st.pullOrderGiven)
            {
                // Trash: a ranged pull from here - the tank stays at this spot ("pull back") and the
                // fight comes to it, away from the room's other packs, which a fight inside joins
                // through creature assistance (10 yd, every 3 s). The boss itself is fought at its
                // home, so it is attacked - unless its row names a stand spot to fight it from.
                // (a row with a stand spot is pulled from the spot like trash, boss or not)
                // A bear tank that has no Faerie Fire (Feral) yet has no ranged pull and runs in.
                bool const bossTarget = pack.bossPack && !pack.hasStand && target && IsPackMember(pack, target);
                bool const ranged = sDungeonLeadConfig.dungeonLeadRangedPull && !bossTarget &&
                                    !DungeonLeadKernel::BearPullsByAttack(BearTank(bot), botAI->HasSpell("faerie fire (feral)"),
                                                                          pack.hasStand);
                std::string form;
                if (ranged &&
                    !BearFormReady(botAI, st, std::min(DungeonLeadKernel::kPullFormWaitMs, policy.initiateTimeoutMs / 2), form))
                    break;  // the order follows once the tank is in its form, or the wait is over
                st.pullOrderGiven = true;
                st.bossOpenOrderTs = getMSTime();
                char const* how = "attack";
                bool ordered = false;
                st.pullEndHeld = 0;
                st.pullOrderRanged = ranged;
                if (ranged)
                {
                    // the order goes to the skull: it is put on the unit that opens for this one order, and the next
                    // target plan takes it back to its first target
                    if (standOpener && group->GetTargetIcon(RtiTargetValue::skullIndex) != standOpener->GetGUID())
                    {
                        group->SetTargetIcon(RtiTargetValue::skullIndex, bot->GetGUID(), standOpener->GetGUID());
                        st.skullGuid = standOpener->GetGUID();
                    }
                    GiveShotRange(botAI, st);
                    ordered = botAI->DoSpecificAction("pull rti target", Event(), /*silent*/ true);
                    how = "ranged";
                }
                // A row with a stand spot has no melee fallback: an attack order sends the tank and the
                // melee into the unit the spot keeps the party away from. A refused ranged pull (or
                // RangedPull off) is a failed try - DecidePull goes to Failed and the retry rounds.
                if (!ordered && !pack.hasStand)
                {
                    ordered = botAI->DoSpecificAction("attack rti target", Event(), /*silent*/ true);
                    how = "attack";
                }
                st.pullOrderRefused = !ordered;
                // the party's crowd control goes with the pull order (a pack row, not a boss)
                if (ordered && !pack.bossPack && target)
                    DungeonLead::CcOpen::Plan(botAI, st, RowPackUnits(botAI, target, sighting, CcWantsRowPack(bot, false)), target, "row", pack.name,
                                              /*worldThread*/ true);
                // a ranged order where the leader waits (not at a stand spot) is watched, and ended early when
                // the tank would stand idle or a member is attacked (DungeonLeadKernel::DecidePullEnd)
                if (ordered && !strcmp(how, "ranged") && holdCovers && !pack.hasStand)
                    ArmPullEnd(bot, /*own*/ false);
                // where the leader stands when the pull is ordered, to see whether it stays there (pull_stay)
                if (ordered && !strcmp(how, "ranged"))
                {
                    st.pullStandTs = std::max<uint32>(getMSTime(), 1);
                    st.pullStandBlocked = 0;
                }
                st.openerTs = getMSTime();
                st.openerX = bot->GetPositionX();
                st.openerY = bot->GetPositionY();
                st.openerZ = bot->GetPositionZ();
                st.openerMaxDist = 0.f;
                st.openerAccepted = ordered;
                st.openerHow = how;
                st.openerName = pack.name;
                // What the attack order saw - upstream's Attack() refuses silently (line of sight,
                // friendly, dead, ...), so record the facts it checks next to whether it took.
                std::string detail = pack.name + " attempt=" + std::to_string(st.pullAttempts) +
                                     " order=" + (ordered ? "accepted" : "refused") + " how=" + how;
                if (target)
                    detail += " dist=" + std::to_string(int(bot->GetDistance(target))) +
                              " los=" + std::to_string(bot->IsWithinLOSInMap(target)) +
                              " attackable=" + std::to_string(bot->IsValidAttackTarget(target)) +
                              " skull=" + std::to_string(f.targetMarked);
                if (standOpener)
                    detail += " stand_opener=" + standOpener->GetName();
                if (!form.empty())
                    detail += " form=" + form;
                if (int32 const predicted = DungeonPrePull::Live::PredictedJoiners(bot); predicted >= 0)
                    detail += " predicted_joiners=" + std::to_string(predicted);
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} pulling #{} {}", bot->GetName(), pack.id, detail);
                // pull_id pairs this pull with its decision (pre_pull) and the fight it leads to (fight_started); the
                // opener wait is told only where Marking waited for one
                DungeonLeadKernel::JsonLine startJson;
                startJson.Num("pull_id", DungeonPrePull::Live::PullIdForOrder(bot));
                if (st.openerWait.seen)
                    startJson.Num("opener_wait_ms", st.openerWaitMs).Bool("opener_wait_out", st.openerWaitRanOut);
                DungeonLead::RecordEvent(botAI, "pull_start", detail, startJson.Done());
            }
            break;
        case PullState::Marking:
            // a rogue's Sap may open a pack row (AiPlayerbot.DungeonLead.CcSapOpen): the pull waits for it in this state,
            // bounded by DecidePull
            if (changed && !pack.bossPack && target)
                DungeonLead::CcOpen::TryOpener(botAI, st, RowPackUnits(botAI, target, sighting, CcWantsRowPack(bot, true)), target, "row", pack.name,
                                               patrol != nullptr);
            break;
        case PullState::Established:
            if (changed)
            {
                st.pullAttempts = 0;  // a fight happened - failures are counted per failed try only
                st.pullPatrolSince = 0;
                st.pullPackFought = DungeonLeadKernel::PackFightCounts(f.packEngaged, st.standHold);
                DungeonLead::RecordEvent(botAI, "pull_established",
                                         pack.name + " target=" + (target ? target->GetName() : "?") +
                                             " pack_engaged=" + std::to_string(f.packEngaged));
            }
            break;
        case PullState::Approaching:
            if (changed && st.pullPackFought)
            {
                // the fight ended with the pack itself still standing: it reset
                st.pullPackFought = false;
                ++st.pullFights;
                DungeonLead::RecordEvent(botAI, "pack_reset", pack.name + " count=" + std::to_string(st.pullFights));
            }
            if (changed && st.pullFights >= kMaxPackResets)
            {
                DungeonRouteStep const& step = route->steps[st.stepIndex];
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} #{} {} reset {} times",
                         bot->GetName(), pack.id, pack.name, st.pullFights);
                if (DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::PullPlanning,
                                               pack.bossPack ? DungeonFailureReason::BossEvade
                                                             : DungeonFailureReason::ObjectiveTimeout,
                                               "reset_too_often"))
                    return;  // session stopped
            }
            break;
        case PullState::Failed:
        {
            if (!changed)
                break;
            // A pull that never got its mark placed is a failed try too (attempts otherwise count
            // only from Initiating) - without this a marking that keeps timing out loops forever.
            if (previous == PullState::Marking || previous == PullState::Approaching ||
                previous == PullState::WaitingParty)
                ++st.pullAttempts;
            st.pullNoSightSince = 0;  // the next try gets its own time (it failed at once)
            DungeonLead::RecordEvent(botAI, "pull_failed", pack.name + " attempt=" + std::to_string(st.pullAttempts) +
                                                               " from=" + DungeonLeadKernel::ToString(previous));
            if (st.pullAttempts < policy.maxAttempts)
                break;  // DecidePull goes back to Approaching for another attempt

            // Out of attempts: the objective failure policy decides - skip optional content, retry
            // or stop on a boss. Never a silent route advance.
            DungeonRouteStep const& step = route->steps[st.stepIndex];
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} #{} {}: {} failed pull(s)",
                     bot->GetName(), pack.id, pack.name, st.pullAttempts);
            if (DungeonLead::FailObjective(botAI, st, step, DungeonFailureDomain::PullPlanning,
                                           pack.bossPack ? DungeonFailureReason::BossEvade
                                                         : DungeonFailureReason::ObjectiveTimeout,
                                           "pull_failed"))
                return;  // session stopped
            break;
        }
        default:
            break;
    }
    // The failure of the last try moved the route on (FailObjective skips the step): what follows belongs to
    // the row that was left. The next pass is of the new step; the published holds of the old row run out.
    if (st.stepIndex != stepBefore)
    {
        st.bossOpenHeldSince = 0;  // its record is not written under the next row's name
        PublishBossHold(bot, group, {});
        ReleaseLeaderHold(bot);
        return;
    }
    UpdateBossOpen(botAI, st, pack, group, next, target, sighting);
    UpdateLeaderHold(botAI, st, pack, next, target, sighting, f, policy);
    LookAtPullStay(botAI, st, next == PullState::None || next == PullState::Failed, target);
}

void DungeonPullController::WalkInBearForm(PlayerbotAI* botAI, DungeonLeadState& st)
{
    Player* bot = botAI->GetBot();
    if (!sDungeonLeadConfig.dungeonLeadTankFormOnWalk || !BearTank(bot) || InBearForm(bot))
        return;
    using DungeonLeadKernel::BearForm;
    BearForm const best = DungeonLeadKernel::BestBearForm(bot->HasSpell(kSpellDireBearForm), bot->HasSpell(kSpellBearForm));
    DungeonLeadKernel::WalkFormFacts f;
    f.bearTank = true;
    f.inBearForm = false;
    f.knowsAForm = best != BearForm::None;
    f.inCombat = bot->IsInCombat();
    f.busy = bot->IsNonMeleeSpellCast(false, false, true) || DungeonPartyState::IsEatingOrDrinking(bot);
    f.apart = bot->IsInWater() || bot->IsMounted();
    f.shifted = st.walkFormTs != 0;
    f.msSinceShift = st.walkFormTs ? GetMSTimeDiffToNow(st.walkFormTs) : 0;
    if (!DungeonLeadKernel::WalkFormDue(f))
        return;
    uint32 const spell = best == BearForm::Dire ? kSpellDireBearForm : kSpellBearForm;
    if (!botAI->CanCastSpell(spell, bot) || !botAI->CastSpell(spell, bot))
        return;  // no mana, the global cooldown: the next pass of the walk tries again
    st.walkFormTs = std::max<uint32>(getMSTime(), 1);
    ++st.walkFormShifts;
}

bool DungeonPullController::BossOpenLive(Player* bot)
{
    if (!bot)
        return false;
    std::lock_guard<std::mutex> lock(g_bossHoldMtx);
    auto const it = g_bossHolds.find(bot->GetGUID().GetRawValue());
    return it != g_bossHolds.end() && BossHoldLive(it->second, getMSTime());
}

bool DungeonPullController::ArrivalHoldUnits(Player* bot, std::vector<uint64_t>& units)
{
    if (!bot)
        return false;
    std::lock_guard<std::mutex> lock(g_bossHoldMtx);
    auto const it = g_bossHolds.find(bot->GetGUID().GetRawValue());
    if (it == g_bossHolds.end() || !BossHoldLive(it->second, getMSTime()) || !it->second.arrival)
        return false;
    units = it->second.units;
    return !units.empty();
}

bool DungeonPullController::LeaderHoldLive(Player* leader)
{
    if (!leader)
        return false;
    std::lock_guard<std::mutex> lock(g_leaderHoldMtx);
    auto const it = g_leaderHolds.find(leader->GetGUID().GetRawValue());
    return it != g_leaderHolds.end() && DungeonLeadKernel::HoldIsLive(getMSTimeDiff(it->second.ts, getMSTime()));
}

bool DungeonPullController::BossOpenHolds(Player* bot, Unit const* target)
{
    if (!bot || !target)
        return false;
    uint32 const now = getMSTime();
    std::lock_guard<std::mutex> lock(g_bossHoldMtx);
    auto const it = g_bossHolds.find(bot->GetGUID().GetRawValue());
    if (it == g_bossHolds.end() || !BossHoldLive(it->second, now))
        return false;
    BossHoldEntry const& e = it->second;
    if (std::find(e.units.begin(), e.units.end(), target->GetGUID().GetRawValue()) == e.units.end())
        return false;
    if (!e.arrival)
        return DungeonLeadKernel::BossOpenBlocksAttack(true, target->GetVictim() != nullptr);
    Player* leader = ObjectAccessor::GetPlayer(*bot, ObjectGuid(e.leader));
    DungeonLeadKernel::ArrivalVerdict const v = ArrivalVerdictFor(bot, leader, const_cast<Unit*>(target), e, now);
    ArrivalSummary& sum = g_arrivalSummary[e.leader];
    if (DungeonLeadKernel::ArrivalBlocksAttack(v))
    {
        ++sum.blocked;
        return true;
    }
    if (sum.publishedAt && !sum.releasedAt)
    {
        sum.releasedAt = now;
        sum.why = v;
    }
    return false;
}

bool DungeonPullController::BossOpenHoldsRow(Player* bot)
{
    if (!bot || !bot->IsInWorld())
        return false;
    std::vector<uint64> units;
    {
        std::lock_guard<std::mutex> lock(g_bossHoldMtx);
        auto const it = g_bossHolds.find(bot->GetGUID().GetRawValue());
        if (it == g_bossHolds.end() || !BossHoldLive(it->second, getMSTime()))
            return false;
        units = it->second.units;
    }
    bool any = false;
    for (uint64 guid : units)
    {
        Creature* c = bot->GetMap()->GetCreature(ObjectGuid(guid));
        if (!c || !c->IsAlive())
            continue;
        if (!BossOpenHolds(bot, c))
            return false;
        any = true;
    }
    return any;
}

bool DungeonPullController::LeaderHolds(Player* leader, Unit const* target)
{
    if (!leader || !target)
        return false;
    bool held = false, standRow = false;
    {
        std::lock_guard<std::mutex> lock(g_leaderHoldMtx);
        auto const it = g_leaderHolds.find(leader->GetGUID().GetRawValue());
        if (it != g_leaderHolds.end() && DungeonLeadKernel::HoldIsLive(getMSTimeDiff(it->second.ts, getMSTime())))
        {
            held = std::find(it->second.units.begin(), it->second.units.end(), target->GetGUID().GetRawValue()) !=
                   it->second.units.end();
            standRow = it->second.stand;
        }
    }
    if (!held)
        return false;
    // a creature that already attacks the party is engaged wherever it stands
    bool attacksParty = false;
    if (Unit* victim = target->GetVictim())
        if (Player* victimPlayer = victim->GetCharmerOrOwnerPlayerOrPlayerItself())
            attacksParty = victimPlayer == leader || leader->IsInSameGroupWith(victimPlayer);
    // a member that fights something right now (a patrol on the healer) needs the tank elsewhere - not at a
    // stand row, whose den the tank must not charge for a fight elsewhere
    bool const memberFights = !standRow && AnyMemberFightsLive(leader);
    if (!DungeonLeadKernel::LeaderHoldBlocksAttack(held, leader->IsInCombat(), attacksParty, memberFights, standRow))
        return false;
    std::lock_guard<std::mutex> lock(g_leaderHoldMtx);
    auto const it = g_leaderHolds.find(leader->GetGUID().GetRawValue());
    if (it != g_leaderHolds.end())
        ++it->second.blocked;
    return true;
}

bool DungeonPullController::LeaderHoldsRow(Player* leader)
{
    if (!leader || !leader->IsInWorld())
        return false;
    std::vector<uint64> units;
    {
        std::lock_guard<std::mutex> lock(g_leaderHoldMtx);
        auto const it = g_leaderHolds.find(leader->GetGUID().GetRawValue());
        if (it == g_leaderHolds.end() || !DungeonLeadKernel::HoldIsLive(getMSTimeDiff(it->second.ts, getMSTime())))
            return false;
        units = it->second.units;
    }
    bool any = false;
    for (uint64 guid : units)
    {
        Creature* c = leader->GetMap()->GetCreature(ObjectGuid(guid));
        if (!c || !c->IsAlive())
            continue;
        if (!LeaderHolds(leader, c))
            return false;
        any = true;
    }
    return any;
}

bool DungeonPullController::RestHolds(Player* leader, Unit const* target)
{
    if (!leader || !target || !sDungeonRouteMgr.HasState(leader->GetGUID()))
        return false;
    DungeonLeadKernel::LeadState const state = sDungeonRouteMgr.State(leader->GetGUID()).state;
    bool const covers = DungeonLeadKernel::RestHoldCovers(sDungeonLeadConfig.dungeonLeadTankWaitsForPull);
    if (!covers || !DungeonLeadKernel::StateRestsParty(state))
        return false;
    bool attacksParty = false;
    if (Unit* victim = target->GetVictim())
        if (Player* victimPlayer = victim->GetCharmerOrOwnerPlayerOrPlayerItself())
            attacksParty = victimPlayer == leader || leader->IsInSameGroupWith(victimPlayer);
    return DungeonLeadKernel::RestHoldBlocksAttack(covers, state, leader->IsInCombat(), attacksParty,
                                                   AnyMemberFightsLive(leader));
}

bool DungeonPullController::TryOwnRangedPull(PlayerbotAI* botAI, Unit* target, char const*& why)
{
    why = "";
    Player* bot = botAI->GetBot();
    if (!target || !DungeonLead::HasSession(botAI))
        return false;
    bool const heroic = bot->GetMap() && bot->GetMap()->IsHeroic();
    if (!DungeonLeadKernel::OwnRangedPullCovers(sDungeonLeadConfig.dungeonLeadOwnRangedPull, heroic))
        return false;

    DungeonLeadState const& st = sDungeonRouteMgr.State(bot->GetGUID());
    DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
    Creature const* creature = target->ToCreature();
    PullStrategy* strategy = PullStrategy::Get(botAI);

    DungeonLeadKernel::OwnPullHowFacts f;
    f.mode = sDungeonLeadConfig.dungeonLeadOwnRangedPull;
    f.heroicMap = heroic;
    f.rowUnit = creature && route && InCurrentRow(*route, st, creature);
    // a unit that beats the party already or fights someone else (mod-playerbots refuses a ranged pull on a unit in
    // combat), a fight that is on, a member fighting something: the stock attack
    // (the tank engages it, wherever it stands)
    bool attacksParty = false;
    if (Unit* victim = target->GetVictim())
        if (Player* victimPlayer = victim->GetCharmerOrOwnerPlayerOrPlayerItself())
            attacksParty = victimPlayer == bot || bot->IsInSameGroupWith(victimPlayer);
    f.engaged = attacksParty || target->IsInCombat() || bot->IsInCombat() || AnyMemberFightsLive(bot);
    f.busy = strategy && (strategy->IsPullPendingToStart() || strategy->HasPullStarted());
    f.isTank = PlayerbotAI::IsTank(bot);
    f.canPull = creature && strategy && strategy->CanDoPullAction(target);
    f.inSight = bot->IsWithinLOSInMap(target);
    if (!f.busy && !f.engaged)
        CloseLapsedOwnPull(botAI, /*fightOn*/ false);
    f.msSinceFailed = OwnPullFailedMs(bot);

    DungeonLeadKernel::OwnPullHow const verdict = DungeonLeadKernel::DecideOwnPullHow(f);
    if (!DungeonLeadKernel::OwnPullRecorded(verdict))
        return false;  // the stock attack in a case the setting does not concern: nothing to say
    why = DungeonLeadKernel::ToString(verdict);
    if (verdict != DungeonLeadKernel::OwnPullHow::Ranged)
        return false;  // the stock attack follows at once, and NoteOwnAttack records it

    std::vector<uint64> const pack = OwnPullPack(bot, target);

    GiveShotRange(botAI, sDungeonRouteMgr.State(bot->GetGUID()));
    // "pull my target" takes the unit from an event whose source is "attack anything"
    bool const ordered = botAI->DoSpecificAction("pull my target", Event("attack anything", target->GetGUID()), /*silent*/ true);
    NoteOwnPullOrder(bot, ordered, target);
    if (!ordered)
    {
        why = "refused";
        return false;
    }
    ArmPullEnd(bot, /*own*/ true);
    {
        DungeonLeadState& own = sDungeonRouteMgr.State(bot->GetGUID());
        own.pullStandTs = std::max<uint32>(getMSTime(), 1);
        own.pullStandBlocked = 0;
    }
    {
        // the party's crowd control goes with the pull order
        std::vector<Creature*> units;
        for (uint64 guid : pack)
            if (Creature* c = bot->GetMap()->GetCreature(ObjectGuid(guid)))
                units.push_back(c);
        DungeonLead::CcOpen::Plan(botAI, sDungeonRouteMgr.State(bot->GetGUID()), units, creature ? const_cast<Creature*>(creature) : nullptr,
                                  "own", target->GetName(), /*worldThread*/ false);
    }
    // the damage dealers and the healer stay back until the pack has the tank as its victim, for a few seconds
    bool const arrival = DungeonLeadKernel::ArrivalHoldCovers(sDungeonLeadConfig.dungeonLeadArrivalHold, heroic);
    PublishBossHold(bot, bot->GetGroup(), pack,
                    arrival ? DungeonLeadKernel::kOwnPullArrivalHoldMs : DungeonLeadKernel::kOwnPullHoldMs, arrival);
    if (arrival)
        BeginArrivalRecord(bot, /*own*/ true);
    BeginOwnPullRecord(bot, target, "ranged", "ranged", true, uint32(pack.size()));
    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] {} pulls {} at range ({} yd, {} unit(s) held from the party)",
             bot->GetName(), target->GetName(), int(bot->GetDistance(target)), pack.size());
    return true;
}

void DungeonPullController::NoteOwnAttack(PlayerbotAI* botAI, Unit* target, char const* why, bool accepted)
{
    if (!target || !why || !*why)
        return;
    BeginOwnPullRecord(botAI->GetBot(), target, "attack", why, accepted, 0);
}

void DungeonPullController::ForgetLeader(ObjectGuid leader)
{
    uint64 const key = leader.GetRawValue();
    DungeonPrePull::Live::Forget(key);
    DungeonLead::CcOpen::Forget(key);
    DungeonLead::Interrupts::Forget(key);
    {
        std::lock_guard<std::mutex> lock(g_ownPullMtx);
        g_ownPulls.erase(key);
    }
    {
        std::lock_guard<std::mutex> lock(g_pullEndMtx);
        g_pullEnds.erase(key);
    }
    std::lock_guard<std::mutex> lock(g_leaderHoldMtx);
    g_leaderHolds.erase(key);
}

bool DungeonPullController::PrePullHoldsOwnAttack(PlayerbotAI* botAI, Unit* target)
{
    Player* bot = botAI->GetBot();
    Creature* creature = target ? target->ToCreature() : nullptr;
    if (!creature || !DungeonLead::HasSession(botAI))
        return false;
    DungeonLeadState const& st = sDungeonRouteMgr.State(bot->GetGUID());
    DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
    // a unit of the row the step is on is the controller's, with its own pass of the decision
    if (route && InCurrentRow(*route, st, creature))
        return false;
    bool const heroic = bot->GetMap() && bot->GetMap()->IsHeroic();
    return DungeonPrePull::Live::OwnAttackHeld(botAI, creature,
                                               DungeonLeadKernel::OwnRangedPullCovers(sDungeonLeadConfig.dungeonLeadOwnRangedPull, heroic));
}

namespace
{
    // An idle enemy that notices the leader by itself, and from how far.
    bool NoticesLeader(Player* bot, Creature* c, DungeonLeadKernel::WayUnit& out)
    {
        if (!c || !c->IsAlive() || c->IsInCombat() || c->IsPet() || c->IsTotem() || c->IsCritter() || c->IsTrigger() ||
            c->IsCivilian() || c->IsNeutralToAll() || !c->IsHostileTo(bot) || !c->HasReactState(REACT_AGGRESSIVE) ||
            c->HasUnitState(UNIT_STATE_SIGHTLESS) || c->HasUnitFlag(UNIT_FLAG_NON_ATTACKABLE | UNIT_FLAG_NOT_SELECTABLE) ||
            c->HasUnitFlag(UNIT_FLAG_IMMUNE_TO_PC) || !bot->IsValidAttackTarget(c))
            return false;
        out.at = {c->GetPositionX(), c->GetPositionY(), c->GetPositionZ()};
        out.aggroYd = c->GetAggroRange(bot);
        out.zReachYd = c->CanFly() ? 1e9f : float(CREATURE_Z_ATTACK_RANGE) + c->GetObjectSize() + bot->GetObjectSize();
        return out.aggroYd > 0.0f;
    }

    // Whether an idle enemy would notice `bot` at the place of `target`, `targetYd` from it.
    bool IdleEnemyNotices(Player* bot, Unit* target, float targetYd)
    {
        using namespace DungeonLeadKernel;
        std::vector<WayPlace> const there = {{target->GetPositionX(), target->GetPositionY(), target->GetPositionZ()}};
        std::list<Unit*> units;
        float const scanYd = targetYd + kWayLookYd;
        Acore::AnyUnfriendlyUnitInObjectRangeCheck check(bot, bot, scanYd);
        Acore::UnitListSearcher<Acore::AnyUnfriendlyUnitInObjectRangeCheck> searcher(bot, units, check);
        Cell::VisitObjects(bot, searcher, scanYd);
        for (Unit* u : units)
        {
            WayUnit k;
            if (NoticesLeader(bot, u->ToCreature(), k) && WayEnters(there, k) == 0)
                return true;
        }
        return false;
    }
}

bool DungeonPullController::IdleEnemyBeside(Player* bot, Unit* target)
{
    return IdleEnemyNotices(bot, target, bot->GetDistance(target));
}

namespace
{
    // What the stand decision looks at on the side of the target. The search for an idle enemy is made here only for a unit
    // that shoots at a member from afar.
    DungeonLeadKernel::PullStandFacts StandFactsOf(Player* bot, Unit* target)
    {
        DungeonLeadKernel::PullStandFacts f;
        if (Unit* victim = target->GetVictim())
            if (Player* victimPlayer = victim->GetCharmerOrOwnerPlayerOrPlayerItself())
                f.targetOnMember = victimPlayer != bot && bot->IsInSameGroupWith(victimPlayer);
        f.targetYd = bot->GetDistance(target);
        f.targetFights = target->IsInCombat();
        f.targetMoves = target->isMoving();
        if (f.targetOnMember && f.targetFights && !f.targetMoves && f.targetYd > DungeonLeadKernel::kPullStandAwayYd)
            f.idleNearTarget = IdleEnemyNotices(bot, target, f.targetYd);
        return f;
    }
}

bool DungeonPullController::PullStandLeavesAway(PlayerbotAI* botAI, Unit* unit)
{
    using namespace DungeonLeadKernel;
    Player* bot = botAI->GetBot();
    Map* map = bot->GetMap();
    if (!unit || !map || !PullStandCovers(sDungeonLeadConfig.dungeonLeadPullStand, map->IsHeroic()) ||
        !DungeonLead::HasSession(botAI) || !sDungeonRouteMgr.HasState(bot->GetGUID()))
        return false;
    DungeonLeadState const& st = sDungeonRouteMgr.State(bot->GetGUID());
    return st.pullStandTs && GetMSTimeDiffToNow(st.pullStandTs) < kPullStandIdleMaxMs &&
           StandsAwayOnMember(StandFactsOf(bot, unit));
}

bool DungeonPullController::PullStandHolds(PlayerbotAI* botAI, Unit* target)
{
    using namespace DungeonLeadKernel;
    Player* bot = botAI->GetBot();
    Map* map = bot->GetMap();
    if (!target || !map || !DungeonLead::HasSession(botAI) || !sDungeonRouteMgr.HasState(bot->GetGUID()))
        return false;
    DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
    if (!PullStandCovers(sDungeonLeadConfig.dungeonLeadPullStand, map->IsHeroic()))
        return false;

    PullStandFacts f = StandFactsOf(bot, target);
    bool const onMember = f.targetOnMember && !StandsAwayOnMember(f);
    if (!st.pullStandTs)
    {
        // no ranged pull of ours is on its way: on the stand spot of the row the leader stays all the same
        DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
        if (!route || st.stepIndex >= route->steps.size() || !route->steps[st.stepIndex].hasStand)
            return false;
        DungeonRouteStep const& step = route->steps[st.stepIndex];
        bool const atSpot = bot->GetExactDist(step.standX, step.standY, step.standZ) <= kStandMoveSpotYd;
        StandMove const move =
            DecideStandMove(atSpot, bot->IsInCombat(), onMember, f.targetYd, st.pullStandEndTs != 0,
                            st.pullStandEndTs ? GetMSTimeDiffToNow(st.pullStandEndTs) : 0);
        if (move == StandMove::Free)
            return false;
        if (move == StandMove::Hold)
            return true;
        st.pullStandTs = std::max<uint32>(getMSTime(), 1);
        st.pullStandBlocked = 0;
    }
    f.msSinceOrder = GetMSTimeDiffToNow(st.pullStandTs);
    // (the search is made only where it decides something)
    if (!f.targetOnMember && f.targetFights && f.targetYd > kPullStandReachYd && f.msSinceOrder >= kPullStandOffMs &&
        f.msSinceOrder < kPullStandIdleMaxMs)
    {
        f.idleNearTarget = IdleEnemyNotices(bot, target, f.targetYd);
    }
    PullStand const verdict = DecidePullStand(f);
    if (verdict == PullStand::Stay)
    {
        ++st.pullStandBlocked;
        return true;
    }
    // a unit that is close or beats a member is met; the others of the pull are still waited for
    if (st.pullStandBlocked)
        DungeonLead::RecordEventV2(botAI, "pull_stand",
                                   JsonLine()
                                       .Str("name", target->GetName())
                                       .Num("entry", target->GetEntry())
                                       .Str("why", ToString(verdict))
                                       .Num("ms", f.msSinceOrder)
                                       .Num("blocked", st.pullStandBlocked)
                                       .Num("target_dist", f.targetYd)
                                       .Bool("idle_near", f.idleNearTarget)
                                       .Done());
    if (PullStandEnds(verdict))
    {
        st.pullStandTs = 0;
        st.pullStandEndTs = std::max<uint32>(getMSTime(), 1);
    }
    st.pullStandBlocked = 0;
    return false;
}

bool DungeonPullController::PullEndHolds(PlayerbotAI* botAI)
{
    Player* bot = botAI->GetBot();
    if (!DungeonLead::HasSession(botAI) || !sDungeonRouteMgr.HasState(bot->GetGUID()))
        return false;
    DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
    if (!st.bossOpenOrderTs)
        return false;
    ObjectGuid const guid = botAI->GetAiObjectContext()->GetValue<ObjectGuid>("pull strategy target")->Get();
    Unit* target = guid.IsEmpty() ? nullptr : botAI->GetUnit(guid);
    if (!target || !DungeonLeadKernel::PullEndHeld(st.pullOrderRanged, GetMSTimeDiffToNow(st.bossOpenOrderTs),
                                                   target->IsAlive(), target->IsInCombat(),
                                                   target->IsNonMeleeSpellCast(false, false, true)))
        return false;
    ++st.pullEndHeld;
    return true;
}

bool DungeonPullController::RowKeepsSpot(Player* leader)
{
    if (!leader)
        return false;
    std::lock_guard<std::mutex> lock(g_rowSpotMtx);
    auto const it = g_rowSpot.find(leader->GetGUID().GetRawValue());
    return it != g_rowSpot.end() && DungeonLeadKernel::HoldIsLive(getMSTimeDiff(it->second, getMSTime()));
}

bool DungeonPullController::RangedCanHit(Player* leader, Unit* target)
{
    Group* group = leader ? leader->GetGroup() : nullptr;
    if (!group || !target)
        return false;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* m = ref->GetSource();
        if (m && m != leader && m->IsInWorld() && m->IsAlive() && m->GetMap() == leader->GetMap() && PlayerbotAI::IsRanged(m) &&
            !PlayerbotAI::IsHeal(m, /*bySpec*/ true) && m->GetDistance(target) <= DungeonLeadKernel::kFarFightHealNearYd &&
            m->IsWithinLOSInMap(target))
            return true;
    }
    return false;
}

bool DungeonPullController::MeleeStandHolds(PlayerbotAI* botAI, Unit* target)
{
    using namespace DungeonLeadKernel;
    Player* bot = botAI->GetBot();
    Map* map = bot->GetMap();
    Group* group = bot->GetGroup();
    if (!target || !map || !group || !PlayerbotAI::IsMelee(bot) || PlayerbotAI::IsTank(bot) || PlayerbotAI::IsHeal(bot) ||
        !DungeonLead::RunBackGateFor(bot).inSession)
        return false;
    Player* leader = ObjectAccessor::GetPlayer(*bot, group->GetLeaderGUID());
    bool const rowKeepsSpot = RowKeepsSpot(leader);
    if (!StandRuleCovers(sDungeonLeadConfig.dungeonLeadMeleeStand, map->IsHeroic(), rowKeepsSpot))
        return false;
    if (leader == bot)
        return false;
    uint32 const now = std::max<uint32>(getMSTime(), 1);
    uint64 const key = bot->GetGUID().GetRawValue();
    uint64 const targetKey = target->GetGUID().GetRawValue();
    MeleeHeld h;
    {
        std::lock_guard<std::mutex> lock(g_meleeMtx);
        auto const it = g_meleeHeld.find(key);
        if (it != g_meleeHeld.end())
            h = it->second;
    }
    if (h.askedTs && getMSTimeDiff(h.askedTs, now) >= kMeleeStandQuietMs)
        h = MeleeHeld();  // another fight
    h.askedTs = now;

    MeleeStandFacts f;
    f.tankUp = leader && leader->IsAlive() && PlayerbotAI::IsTank(leader);
    f.targetYd = bot->GetDistance(target);
    f.targetTankYd = f.tankUp ? leader->GetDistance(target) : 0.0f;
    f.msHeld = h.since ? getMSTimeDiff(h.since, now) : 0;
    // (the search is made only where it decides something, and not at every question)
    f.rowKeepsSpot = rowKeepsSpot;
    f.rangedUp = rowKeepsSpot && RangedCanHit(leader, target);
    if (f.tankUp && f.targetYd > kMeleeStandReachYd && f.targetTankYd > kMeleeStandTankYd &&
        f.msHeld < MeleeStandMaxMs(f.rowKeepsSpot, f.rangedUp))
    {
        if (!h.lookTs || h.lookAt != targetKey || getMSTimeDiff(h.lookTs, now) >= kMeleeStandLookMs)
        {
            h.idle = IdleEnemyNotices(bot, target, f.targetYd);
            h.lookTs = now;
            h.lookAt = targetKey;
        }
        f.idleNearTarget = h.idle;
    }
    MeleeStand const verdict = DecideMeleeStand(f);
    bool const stay = verdict == MeleeStand::Stay;
    std::string line;
    if (stay)
    {
        if (!h.since)
            h.since = now;
        ++h.blocked;
    }
    else if (h.blocked)
    {
        line = JsonLine()
                   .Str("member", bot->GetName())
                   .Num("class", uint32(bot->getClass()))
                   .Str("name", target->GetName())
                   .Num("entry", target->GetEntry())
                   .Str("why", ToString(verdict))
                   .Num("ms", f.msHeld)
                   .Num("blocked", h.blocked)
                   .Num("target_dist", f.targetYd)
                   .Num("target_tank_dist", f.targetTankYd)
                   .Done();
        h.blocked = 0;  // the time goes on: one bound for the fight, not one for each target
    }
    std::lock_guard<std::mutex> lock(g_meleeMtx);
    if (g_meleeHeld.size() > 512)
        g_meleeHeld.clear();
    g_meleeHeld[key] = h;
    if (!line.empty())
    {
        if (g_meleeEvents.size() >= 64)
            g_meleeEvents.erase(g_meleeEvents.begin());
        g_meleeEvents.emplace_back(group->GetLeaderGUID().GetRawValue(), std::move(line));
    }
    return stay;
}

Unit* DungeonPullController::WayStopTarget(PlayerbotAI* botAI)
{
    Player* bot = botAI->GetBot();
    if (!sDungeonLeadConfig.dungeonLeadWayStop || !sDungeonRouteMgr.HasState(bot->GetGUID()) || bot->IsInCombat())
        return nullptr;
    DungeonLeadState const& st = sDungeonRouteMgr.State(bot->GetGUID());
    // (only while the leader stands at the stop: the stock choice holds on the way there)
    if (!st.wayUnit || !st.wayHoldTs || GetMSTimeDiffToNow(st.waySeenTs) > 2 * DungeonLeadKernel::kWayLookGapMs)
        return nullptr;
    Unit* unit = botAI->GetUnit(ObjectGuid(st.wayUnit));
    return unit && unit->IsAlive() && unit->IsInWorld() && !unit->IsInCombat() ? unit : nullptr;
}

bool DungeonPullController::WayStopHolds(PlayerbotAI* botAI, std::vector<G3D::Vector3>& points, float& length)
{
    using namespace DungeonLeadKernel;
    Player* bot = botAI->GetBot();
    Map* map = bot->GetMap();
    if (!map || points.size() < 2 || !DungeonLead::HasSession(botAI) ||
        !WayStopCovers(sDungeonLeadConfig.dungeonLeadWayStop, map->IsHeroic()))
        return false;
    DungeonLeadState& st = sDungeonRouteMgr.State(bot->GetGUID());
    DungeonRoute const* route = st.lfgId ? sDungeonRouteMgr.GetByLfgId(st.lfgId) : nullptr;
    auto const clear = [&st]
    {
        st.wayUnit = 0;
        st.wayHoldTs = 0;
        st.wayOrderTs = 0;
    };
    // a fight that is on, a pull under way, water: no business of the walk's
    if (!route || bot->IsInCombat() || bot->IsInWater() || AnyMemberFightsLive(bot))
    {
        clear();
        return false;
    }
    if (st.stepIndex < route->steps.size())
    {
        DungeonRouteStep const& step = route->steps[st.stepIndex];
        // as the gate of the leader's own pull (DecideOwnPull)
        if (step.hasStand || (step.kind == DungeonRouteKind::Talk && step.entry &&
                              bot->FindNearestCreature(step.entry, kTalkNpcHoldYd, /*alive*/ true)))
        {
            clear();
            return false;
        }
    }
    uint32 const now = getMSTime();
    if (st.wayUnit && st.wayHoldTs && getMSTimeDiff(st.waySeenTs, now) < kWayLookGapMs && WayStopTarget(botAI))
        return true;

    std::vector<WayPlace> path;
    path.reserve(points.size());
    for (G3D::Vector3 const& p : points)
        path.push_back({p.x, p.y, p.z});
    std::vector<WayPlace> const samples = WaySamples(path);

    std::list<Unit*> units;
    float const scanYd = kWayLookYd + sDungeonLeadConfig.dungeonLeadPullRange;
    Acore::AnyUnfriendlyUnitInObjectRangeCheck check(bot, bot, scanYd);
    Acore::UnitListSearcher<Acore::AnyUnfriendlyUnitInObjectRangeCheck> searcher(bot, units, check);
    Cell::VisitObjects(bot, searcher, scanYd);
    Creature* first = nullptr;
    WayUnit unit;
    int enters = -1;
    for (Unit* u : units)
    {
        Creature* c = u->ToCreature();
        WayUnit k;
        if (!NoticesLeader(bot, c, k))
            continue;
        if (st.waySpent == c->GetGUID().GetRawValue() && getMSTimeDiff(st.waySpentTs, now) < kWaySpentMs)
            continue;
        // the controller's own units, every boss and a unit that evades are not pulled by the leader itself
        if (InCurrentRow(*route, st, c) || c->IsDungeonBoss() || c->isWorldBoss() ||
            DungeonLead::EvadeVerdictFor(bot, st, c) != EvadeVerdict::Fine)
            continue;
        int const at = WayEnters(samples, k);
        if (at < 0 || (enters >= 0 && at >= enters))
            continue;
        first = c;
        unit = k;
        enters = at;
    }
    int stop = -1;
    if (first)
        stop = WayStopAt(samples, unit, enters, sDungeonLeadConfig.dungeonLeadPullRange - kWayReachMarginYd,
                         [&](int i)
                         {
                             if (i == 0)
                                 return bot->IsWithinLOSInMap(first);
                             WayPlace const& s = samples[size_t(i)];
                             return first->IsWithinLOS(s.x, s.y, s.z + bot->GetCollisionHeight());
                         });
    uint64 const guid = first ? first->GetGUID().GetRawValue() : 0;
    bool const same = guid && st.wayUnit == guid;
    uint32 const heldMs = same && st.wayHoldTs ? getMSTimeDiff(st.wayHoldTs, now) : 0;
    WayStop const verdict = DecideWayStop(enters, stop, heldMs);
    if (verdict == WayStop::Walk)
    {
        clear();
        return false;
    }

    bool const ready = !st.paused && !st.playerHold &&
                       DungeonPartyState::Readiness(DungeonPartyState::Evaluate(botAI), ReadyPurpose::Pull).status ==
                           ReadyStatus::Ready;
    auto const record = [&]
    {
        DungeonLead::RecordEventV2(botAI, "way_stop",
                                   JsonLine()
                                       .Str("why", ToString(verdict))
                                       .Str("unit", first->GetName())
                                       .Num("entry", uint32_t(first->GetEntry()))
                                       .Num("unit_dist", bot->GetExactDist(first))
                                       .Num("aggro_yd", unit.aggroYd)
                                       .Num("enter_yd", float(enters) * kWayStepYd)
                                       .Num("stop_yd", float(stop) * kWayStepYd)
                                       .Num("held_ms", uint32_t(heldMs))
                                       .Bool("ready", ready)
                                       .Done());
    };

    if (!same)
    {
        clear();
        st.wayUnit = guid;
    }
    st.waySeenTs = now ? now : 1;
    if (verdict == WayStop::Spent)
    {
        record();
        st.waySpent = guid;
        st.waySpentTs = now;
        st.stuckTs = 0;  // the stand was no failure to walk
        clear();
        return false;
    }
    if (verdict == WayStop::Cut)
    {
        if (!same)
            record();
        // the path up to the stop: its own corners, then the stop itself
        float const stopYd = float(stop) * kWayStepYd;
        std::vector<G3D::Vector3> cut{points.front()};
        float done = 0.0f;
        for (size_t i = 1; i < points.size(); ++i)
        {
            float const leg = (points[i] - points[i - 1]).length();
            if (done + leg >= stopYd)
                break;
            done += leg;
            cut.push_back(points[i]);
        }
        WayPlace const& s = samples[size_t(stop)];
        cut.emplace_back(s.x, s.y, s.z);
        points = std::move(cut);
        length = stopYd;
        return false;
    }

    if (!st.wayHoldTs)
    {
        record();
        st.wayHoldTs = now ? now : 1;
        if (bot->isMoving())
            bot->StopMoving();
    }
    if (WayStopOrders(ready, PullStrategyBusy(botAI), st.wayOrderTs != 0, st.wayOrderTs ? getMSTimeDiff(st.wayOrderTs, now) : 0))
    {
        st.wayOrderTs = now ? now : 1;
        // the leader's own pull, with the decision before it and the hold of the party (WayStopTarget names the unit)
        botAI->DoSpecificAction("attack anything", Event(), /*silent*/ true);
    }
    return true;
}
