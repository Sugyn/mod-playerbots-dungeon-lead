/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonValidationCampaign.h"
#include "DungeonScan.h"

#include "DBCStores.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadBuildInfo.h"
#include "DungeonLeadCanary.h"
#include "DungeonTelemetryV2.h"
#include "DungeonLeadConfig.h"
#include "DungeonTestBotPool.h"
#include "Log.h"
#include "SharedDefines.h"
#include "Timer.h"

#include <algorithm>
#include <ctime>
#include <deque>
#include <sstream>

namespace
{
    // One party at a time per slot; CanaryMaxConcurrent slots run side by side, each in its own
    // dungeon with its own five bots.
    enum class Phase
    {
        Idle,
        Acquire,
        Assemble,
        Running,
        Release
    };

    struct Slot
    {
        Phase phase = Phase::Idle;
        uint32 lfg = 0;
        uint32 pass = 0;  // which pass over the dungeon list this run belongs to (1 = first)
        std::string startedAt;  // UTC time the party was sent in, joins run_result to its run
        uint32 phaseTs = 0;
        bool started = false;
        uint32 requeues = 0;            // how many times this run went back to the queue (it never started)
        int party = DungeonLeadKernel::kPartyLegacy;  // the party of the set this run sends in (0 = the single party)
        uint32 level = 0;               // the level the party is made at: the run's tier, else the dungeon's target level
        uint32 tier = 0;                // the level tier of the run (ValidationLevelTiers), 0 = none
        std::string mixId;              // "MX..." when the run has a generated composition (ValidationPartyMix)
        uint32 inactiveTs = 0;          // first tick the started session looked gone, 0 = active
        std::vector<std::string> bots;  // tank first
    };

    constexpr uint32 kTickMs = 10000;
    constexpr uint32 kAutostartDelayMs = 2 * MINUTE * IN_MILLISECONDS;  // ValidationAutostart: bots logged in
    constexpr uint32 kAssembleCapMs = 5 * MINUTE * IN_MILLISECONDS;  // pool login + profile preparation
    constexpr uint32 kStartCapMs = 5 * MINUTE * IN_MILLISECONDS;     // party formed, session not started
    // Sessions end themselves at CanaryTimeoutMinutes; this only catches one that doesn't.
    constexpr uint32 kRunGraceMs = 5 * MINUTE * IN_MILLISECONDS;
    // A started session must look gone this long before the run counts as ended: the tank is not
    // found while a wipe recovery teleports it, and releasing the bots then kills a live run.
    constexpr uint32 kEndedConfirmMs = 30000;
    // A run that never started is queued again this many times (so it is tried up to three times in all)
    // before it counts as lost: a bot that died while it waited, or one that did not arrive, is no reason
    // to lose the run of a party of the set.
    constexpr uint32 kMaxRequeues = 2;

    struct Queued
    {
        uint32 lfg = 0;
        uint32 pass = 0;
        uint32 requeues = 0;  // how many times it went back to the queue
    };

    bool g_running = false;
    std::deque<Queued> g_queue;
    std::vector<uint32> g_list;  // the campaign's dungeon list, queued again on refill
    uint32 g_passes = 0;         // passes queued so far
    uint32 g_repeat = 1;         // ValidationRepeat at campaign start (0 = until stopped)
    std::vector<Slot> g_slots;
    uint32 g_total = 0;
    uint32 g_lastTick = 0;
    std::vector<std::string> g_results;
    std::string g_campaignId;  // verify-<UTC yyyymmdd-hhmm>-<commit>, telemetry lineage

    // The test party of a campaign run (DungeonTestBotPool), for the manifest and scenario_id: one
    // faction, LFG target level; without a party set warrior tank, priest healer, warrior + mage +
    // rogue (DungeonLeadKernel::PartyProfile(0)), with one the party of the set the run was given.
    // The manifest of a campaign with a party set names the set instead of one party.
    constexpr char const* kPartySetProfile = "bot5-party-set-lfg-target-level";
    // the profile of a run with a generated composition (ValidationPartyMix)
    constexpr char const* kMixProfile = "mix-bot5-lfg-target-level";

    // The set as configured, for the manifest ("" = the single party).
    std::string PartySetText()
    {
        std::string out;
        for (DungeonLeadKernel::PartySlot const& slot : sDungeonLeadConfig.dungeonLeadValidationPartySlots)
            out += (out.empty() ? "" : " ") + std::to_string(slot.party) +
                   (slot.replacement ? "/" + std::to_string(slot.replacement) : std::string());
        return out;
    }

    // party_id of a run's records (DungeonLeadKernel::PartyId): "legacy" when the set had no party for the level
    std::string PartyIdOf(Slot const& slot)
    {
        if (!slot.mixId.empty())
            return slot.mixId;
        return DungeonLeadKernel::PartyId(slot.party, !sDungeonLeadConfig.dungeonLeadValidationPartySlots.empty());
    }

    std::string CampaignProfile()
    {
        return sDungeonLeadConfig.dungeonLeadValidationPartySlots.empty() &&
                       !sDungeonLeadConfig.dungeonLeadValidationPartyMix
                   ? DungeonLeadKernel::PartyProfile(0)
                   : std::string(kPartySetProfile);
    }

    std::string UtcStamp(char const* fmt)
    {
        time_t const now = time(nullptr);
        struct tm tmBuf {};
        gmtime_r(&now, &tmBuf);
        char buf[32];
        strftime(buf, sizeof(buf), fmt, &tmBuf);
        return buf;
    }

    void VLog(std::string const& line)
    {
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead][Validation] {}", line);
    }

    uint32 TargetLevel(uint32 lfgId)
    {
        LFGDungeonEntry const* d = sLFGDungeonStore.LookupEntry(lfgId);
        if (!d)
            return 0;
        return d->TargetLevel ? d->TargetLevel : (d->MinLevel + d->MaxLevel) / 2;
    }

    // Whether any party fit setting is on: only then do the campaign's records carry its fields, so that a campaign
    // without them writes what it always wrote.
    bool PartyFitOn()
    {
        return DungeonLeadKernel::PartyFitOn(sDungeonLeadConfig.dungeonLeadValidationLevelTiers,
                                             sDungeonLeadConfig.dungeonLeadValidationPartyMix,
                                             sDungeonLeadConfig.dungeonLeadValidationGearBands,
                                             sDungeonLeadConfig.dungeonLeadValidationFitCheck);
    }

    // The level tiers of a dungeon (ValidationLevelTiers: levels, or min, mid and max of the finder's range for the
    // dungeon); empty when none are configured or none lies in the dungeon's range.
    std::vector<uint32> TiersOf(uint32 lfgId)
    {
        std::string const& text = sDungeonLeadConfig.dungeonLeadValidationLevelTiers;
        LFGDungeonEntry const* d = text.empty() ? nullptr : sLFGDungeonStore.LookupEntry(lfgId);
        if (!d)
            return {};
        uint32 bad = 0;
        std::vector<uint32> const tiers = DungeonLeadKernel::ParseLevelTiers(text, d->MinLevel, d->MaxLevel, &bad);
        if (bad || tiers.empty())
            VLog("level tiers \"" + text + "\" of dungeon " + std::to_string(lfgId) + " (finder " +
                 std::to_string(d->MinLevel) + "-" + std::to_string(d->MaxLevel) + "): " + std::to_string(bad) +
                 " entr" + (bad == 1 ? "y" : "ies") + " outside the range or no tier" +
                 (tiers.empty() ? ", the target level is used" : ""));
        return tiers;
    }

    void Enter(Slot& slot, Phase p)
    {
        slot.phase = p;
        slot.phaseTs = getMSTime();
    }

    std::string SlotName(size_t i, Slot const& slot)
    {
        return "slot " + std::to_string(i + 1) + " lfg=" + std::to_string(slot.lfg) +
               (slot.party ? " " + DungeonLeadKernel::PartyName(slot.party) : std::string()) +
               (slot.mixId.empty() ? std::string() : " " + slot.mixId) +
               (slot.tier ? " tier=" + std::to_string(slot.tier) : std::string());
    }

    // The place of a dungeon in the campaign's list: the rotation of the party set starts at a different
    // party for each, so the dungeons of a pass are not all sent the same one.
    uint32 DungeonIndex(uint32 lfg)
    {
        auto const it = std::find(g_list.begin(), g_list.end(), lfg);
        return it == g_list.end() ? 0 : uint32(it - g_list.begin());
    }

    DungeonLead::TestBotRole RoleOfSeat(DungeonLeadKernel::SeatRole role)
    {
        return role == DungeonLeadKernel::SeatRole::Tank     ? DungeonLead::TestBotRole::Tank
               : role == DungeonLeadKernel::SeatRole::Healer ? DungeonLead::TestBotRole::Healer
                                                              : DungeonLead::TestBotRole::Dps;
    }

    void ReleaseSlot(Slot& slot)
    {
        std::string released;
        for (std::string const& n : slot.bots)
            released += (released.empty() ? "" : ", ") + DungeonLead::ReleaseTestBot(n);
        slot.bots.clear();
        VLog("release " + released);
    }

    void QueuePass()
    {
        ++g_passes;
        for (uint32 id : g_list)
            g_queue.push_back({id, g_passes});
    }

    // ValidationRepeat: the list goes back into the queue as soon as the queue runs empty, so a
    // slot that finishes a run starts the next one instead of idling until the campaign's last
    // and longest runs end.
    void RefillQueue()
    {
        if (!g_queue.empty() || !DungeonLeadKernel::ValidationRefills(g_passes, g_repeat))
            return;
        QueuePass();
        VLog("refill: pass " + std::to_string(g_passes) + " queued (" + std::to_string(g_list.size()) + " dungeons)");
        DungeonLead::RecordCampaign(DungeonLeadKernel::JsonLine()
                                        .Num("schema_version", int32_t(DungeonLeadKernel::kTelemetrySchemaVersion))
                                        .Str("record", "campaign_refill")
                                        .Str("campaign_id", g_campaignId)
                                        .Num("pass", uint32_t(g_passes))
                                        .Num("runs_done", uint32_t(g_results.size()))
                                        .Done());
    }

    void TickSlot(size_t i, Slot& slot)
    {
        uint32 const inPhase = GetMSTimeDiffToNow(slot.phaseTs);
        std::string msg;
        switch (slot.phase)
        {
            case Phase::Idle:
                if (g_queue.empty())
                    return;
                slot.lfg = g_queue.front().lfg;
                slot.pass = g_queue.front().pass;
                slot.requeues = g_queue.front().requeues;
                g_queue.pop_front();
                Enter(slot, Phase::Acquire);
                return;
            case Phase::Acquire:
            {
                uint32 const acquireTs = getMSTime();
                uint32 level = TargetLevel(slot.lfg);
                // the tier of this run: a function of the run alone, like its party (ValidationLevelTiers)
                slot.tier = 0;
                slot.mixId.clear();
                if (std::vector<uint32> const tiers = TiersOf(slot.lfg); !tiers.empty())
                {
                    uint32 const slots = std::max<uint32>(1, uint32(sDungeonLeadConfig.dungeonLeadValidationPartySlots.size()));
                    slot.tier = DungeonLeadKernel::TierForRun(tiers, slots, slot.pass, DungeonIndex(slot.lfg));
                    level = slot.tier;
                }
                slot.level = level;
                VLog("dungeon " + std::to_string(slot.lfg) + " level " + std::to_string(level) + (slot.tier ? " (tier)" : "") + " (" +
                     SlotName(i, slot) + ")");
                slot.bots.clear();
                std::string name;
                // the composition of this run: a generated one (ValidationPartyMix) or the party of the set (a function
                // of the run alone; 0 = the single party)
                std::vector<DungeonLeadKernel::PartySeat> seats;
                slot.party = DungeonLeadKernel::kPartyLegacy;
                if (sDungeonLeadConfig.dungeonLeadValidationPartyMix)
                {
                    uint64 const seed = DungeonLeadKernel::MixSeed(sDungeonLeadConfig.dungeonLeadValidationPartyMixSeed,
                                                                    DungeonIndex(slot.lfg), slot.pass);
                    if (DungeonLeadKernel::MixRun(sDungeonLeadConfig.dungeonLeadValidationPartyMix, seed))
                    {
                        std::vector<DungeonLeadKernel::MixedSeat> const mix = DungeonLeadKernel::MixComposition(seed, level);
                        for (DungeonLeadKernel::MixedSeat const& m : mix)
                            seats.push_back({m.role == 0   ? DungeonLeadKernel::SeatRole::Tank
                                             : m.role == 1 ? DungeonLeadKernel::SeatRole::Healer
                                                           : DungeonLeadKernel::SeatRole::Dps,
                                             m.classId, m.specNo == DungeonLeadKernel::kMixKeepSpec ? DungeonLeadKernel::kKeepSpec : m.specNo});
                        if (!mix.empty())
                        {
                            slot.mixId = DungeonLeadKernel::MixPartyId(mix);
                            VLog("generated composition " + slot.mixId + " for " + SlotName(i, slot));
                        }
                        else
                            VLog("no composition can be made at level " + std::to_string(level) + " for " + SlotName(i, slot));
                    }
                }
                if (seats.empty() && !sDungeonLeadConfig.dungeonLeadValidationPartySlots.empty())
                {
                    slot.party = DungeonLeadKernel::PartyForRun(sDungeonLeadConfig.dungeonLeadValidationPartySlots, level,
                                                                 slot.pass, DungeonIndex(slot.lfg));
                    VLog(slot.party ? "party " + DungeonLeadKernel::PartyName(slot.party) + " for " + SlotName(i, slot)
                                    : "no party of the set can be formed at level " + std::to_string(level) +
                                          ", the single party for " + SlotName(i, slot));
                    if (slot.party)
                        seats = DungeonLeadKernel::PartySeats(slot.party);
                }
                if (!seats.empty())
                {
                    // the seats of the party, the tank first; one faction per party (see below)
                    std::vector<uint8> classes;
                    for (DungeonLeadKernel::PartySeat const& seat : seats)
                        classes.push_back(seat.classId);
                    int team = DungeonLead::ChooseTestPartyTeamFor(classes);
                    for (DungeonLeadKernel::PartySeat const& seat : seats)
                        if (DungeonLead::AcquireTestSeat(RoleOfSeat(seat.role), seat.classId, seat.specNo, level, msg, &name, team))
                        {
                            slot.bots.push_back(name);
                            if (seat.role == DungeonLeadKernel::SeatRole::Tank)
                                team = DungeonLead::TestBotTeam(name);
                        }
                    if (uint32 const ms = GetMSTimeDiffToNow(acquireTs); ms >= 200)
                        VLog("acquire of " + SlotName(i, slot) + " took " + std::to_string(ms) + " ms");
                    Enter(slot, Phase::Assemble);
                    return;
                }
                // one faction per party: the one whose free characters make more whole parties; when
                // neither makes one, the tank takes any faction and everyone else the tank's
                std::vector<uint8> const dps = {uint8(CLASS_WARRIOR), uint8(CLASS_MAGE), uint8(CLASS_ROGUE)};
                int team = DungeonLead::ChooseTestPartyTeam(dps);
                if (DungeonLead::AcquireTestBot(DungeonLead::TestBotRole::Tank, level, msg, &name, team))
                {
                    slot.bots.push_back(name);
                    team = DungeonLead::TestBotTeam(name);
                }
                if (DungeonLead::AcquireTestBot(DungeonLead::TestBotRole::Healer, level, msg, &name, team))
                    slot.bots.push_back(name);
                for (uint8 cls : dps)
                    if (DungeonLead::AcquireDpsTestBot(cls, level, msg, &name, team))
                        slot.bots.push_back(name);
                if (uint32 const ms = GetMSTimeDiffToNow(acquireTs); ms >= 200)
                    VLog("acquire of " + SlotName(i, slot) + " took " + std::to_string(ms) + " ms");
                Enter(slot, Phase::Assemble);
                return;
            }
            case Phase::Assemble:
            {
                if (DungeonLead::TestBotsPending(slot.bots) && inPhase < kAssembleCapMs)
                    return;
                VLog("run " + SlotName(i, slot) + ": " + DungeonLead::RunTestParty(slot.lfg, &slot.bots));
                slot.started = false;
                slot.inactiveTs = 0;
                slot.startedAt = UtcStamp("%Y-%m-%dT%H:%M:%SZ");
                Enter(slot, Phase::Running);
                return;
            }
            case Phase::Running:
            {
                bool assembling = false;
                bool const active = !slot.bots.empty() && DungeonLead::TestPartyActive(slot.bots.front(), assembling);
                if (active && !assembling)
                    slot.started = true;  // the party assembled and its session is running
                if (active)
                    slot.inactiveTs = 0;
                else if (!slot.inactiveTs)
                    slot.inactiveTs = getMSTime();
                bool const gone = !active && GetMSTimeDiffToNow(slot.inactiveTs) >= kEndedConfirmMs;
                uint32 const runCap =
                    sDungeonLeadConfig.dungeonLeadCanaryTimeoutMinutes * MINUTE * IN_MILLISECONDS + kRunGraceMs;
                bool const over = (slot.started && gone) || inPhase >= runCap ||
                                  (!slot.started && !active && inPhase > 20000) ||
                                  (!slot.started && inPhase >= kStartCapMs);
                if (!over)
                    return;
                std::string const result = "RESULT lfg=" + std::to_string(slot.lfg) + " pass=" + std::to_string(slot.pass) + " started=" +
                                           std::to_string(slot.started) + " ended=" +
                                           std::to_string(slot.started && gone) +
                                           " minutes=" + std::to_string(inPhase / 60000);
                if (DungeonLeadKernel::RunRequeued(slot.started, slot.requeues, kMaxRequeues))
                {
                    // the party never got going (a bot short, a member that did not arrive, a start race): another
                    // try later, with fresh bots, in the same party of the set; a bounded number of tries
                    VLog("requeue " + SlotName(i, slot) + " - the party never started");
                    DungeonLead::RecordCampaign(DungeonLeadKernel::JsonLine()
                                                    .Num("schema_version", int32_t(DungeonLeadKernel::kTelemetrySchemaVersion))
                                                    .Str("record", "run_requeued")
                                                    .Str("campaign_id", g_campaignId)
                                                    .Num("lfg_id", uint32_t(slot.lfg))
                                                    .Num("pass", uint32_t(slot.pass))
                                                    .Str("party_id", PartyIdOf(slot))
                                                    .Str("reason", "party_never_started")
                                                    .Num("requeue", uint32_t(slot.requeues + 1))
                                                    .Done());
                    g_queue.push_back({slot.lfg, slot.pass, slot.requeues + 1});
                    Enter(slot, Phase::Release);
                    return;
                }
                VLog(result);
                g_results.push_back(result);
                DungeonLeadKernel::JsonLine resultLine;
                resultLine.Num("schema_version", int32_t(DungeonLeadKernel::kTelemetrySchemaVersion))
                    .Str("record", "run_result")
                    .Str("campaign_id", g_campaignId)
                    .Num("lfg_id", uint32_t(slot.lfg))
                    .Num("pass", uint32_t(slot.pass))
                    .Str("party_id", PartyIdOf(slot));
                DungeonLeadKernel::AddResultFit(resultLine, PartyFitOn(), uint32_t(slot.level), uint32_t(slot.tier));
                resultLine.Str("run_started_at", slot.startedAt)
                    .Str("tank", slot.bots.empty() ? "" : slot.bots.front())
                    .Bool("started", slot.started)
                    .Bool("ended", slot.started && gone)
                    .Num("minutes", uint32_t(inPhase / 60000));
                DungeonLead::RecordCampaign(resultLine.Done());
                Enter(slot, Phase::Release);
                return;
            }
            case Phase::Release:
                ReleaseSlot(slot);
                Enter(slot, Phase::Idle);
                return;
        }
    }
}

std::string DungeonLead::StartValidation(std::vector<uint32> const& lfgIds)
{
    if (g_running)
        return "A validation campaign is already running - " + ValidationStatus();
    if (DungeonLead::ScanActive())
        return "A dungeon scan is running - wait for it or stop it first";
    if (lfgIds.empty())
        return "No dungeons given";
    for (uint32 id : lfgIds)
        if (!TargetLevel(id))
            return "Unknown LFG dungeon id " + std::to_string(id);
    // (a solo queue fill of a real player is no test session: it does not stop a campaign)
    if (DungeonLead::ActiveCanaryCount(/*withQueueFills*/ false) > 0)
        return "A test/canary session is still running - wait for it or release it first";

    // a dungeon whose tier (or, without tiers, target level) the band file has no band for is not fit-checked
    if (sDungeonLeadConfig.dungeonLeadValidationFitCheck)
        for (uint32 id : lfgIds)
        {
            std::vector<uint32> levels = TiersOf(id);
            if (levels.empty())
                levels.push_back(TargetLevel(id));
            for (uint32 level : levels)
                if (!sDungeonLeadConfig.dungeonLeadGearBands.Tier(level))
                    LOG_ERROR("playerbots.dungeonlead", "[DungeonLead][Validation] the gear band file has no band for level {} "
                              "of dungeon {}: the party fit check is off for runs at that level (name the level in "
                              "ValidationLevelTiers, or make the file with tools/gen_gear_bands.py --levels)", level, id);
        }

    g_list = lfgIds;
    g_repeat = sDungeonLeadConfig.dungeonLeadValidationRepeat;
    g_passes = 0;
    g_queue.clear();
    QueuePass();
    // runs planned in total; 0 = until stopped
    g_total = g_repeat ? uint32(lfgIds.size()) * g_repeat : 0;
    uint32 const planned = g_repeat ? g_total : sDungeonLeadConfig.dungeonLeadValidationParallel;
    uint32 const parallel = std::max<uint32>(
        1, std::min({sDungeonLeadConfig.dungeonLeadValidationParallel, sDungeonLeadConfig.dungeonLeadCanaryMaxConcurrent, planned}));
    g_slots.assign(parallel, Slot());
    g_results.clear();
    g_lastTick = 0;
    g_running = true;
    std::string ids, idsJson;
    for (uint32 id : lfgIds)
    {
        ids += (ids.empty() ? "" : " ") + std::to_string(id);
        idsJson += (idsJson.empty() ? "" : ",") + std::to_string(id);
    }
    g_campaignId = "verify-" + UtcStamp("%Y%m%d-%H%M") + "-" + DUNGEONLEAD_COMMIT_SHA;
    DungeonLeadKernel::JsonLine startedLine;
    startedLine.Num("schema_version", int32_t(DungeonLeadKernel::kTelemetrySchemaVersion))
        .Str("record", "campaign_started")
        .Str("campaign_id", g_campaignId)
        .Str("started_at", UtcStamp("%Y-%m-%dT%H:%M:%SZ"))
        .Str("commit_sha", DUNGEONLEAD_COMMIT_SHA)
        .Str("module_version", DUNGEONLEAD_MODULE_VERSION)
        .Str("validation_profile", CampaignProfile())
        .Str("party_set", PartySetText());
    DungeonLeadKernel::AddCampaignFit(startedLine, PartyFitOn(), sDungeonLeadConfig.dungeonLeadValidationLevelTiers,
                                      sDungeonLeadConfig.dungeonLeadValidationPartyMix,
                                      sDungeonLeadConfig.dungeonLeadValidationPartyMixSeed,
                                      sDungeonLeadConfig.dungeonLeadValidationGearBands,
                                      sDungeonLeadConfig.dungeonLeadValidationFitCheck);
    if (sDungeonLeadConfig.dungeonLeadValidationSpellbookCheck)
        startedLine.Num("spellbook_check", sDungeonLeadConfig.dungeonLeadValidationSpellbookCheck);
    startedLine.Num("parallelism", uint32_t(parallel))
        .Num("timeout_minutes", uint32_t(sDungeonLeadConfig.dungeonLeadCanaryTimeoutMinutes))
        .Num("repeat", uint32_t(g_repeat))
        .Raw("dungeons", "[" + idsJson + "]")
        .Raw("context", DungeonLead::ContextJson());
    DungeonLead::RecordCampaign(startedLine.Done());
    std::string const passes = g_repeat ? std::to_string(g_repeat) + " pass(es)" : "repeated until stopped";
    VLog("campaign start " + g_campaignId + ": " + ids + " (" + std::to_string(parallel) + " at a time, " + passes + ")");
    return "Validation campaign started: " + std::to_string(lfgIds.size()) + " dungeon(s), " + passes + ", " +
           std::to_string(parallel) + " at a time, " + std::to_string(sDungeonLeadConfig.dungeonLeadCanaryTimeoutMinutes) +
           " min per run at most";
}

std::string DungeonLead::StopValidation()
{
    if (!g_running)
        return "No validation campaign running";
    VLog("campaign stopped by command, " + std::to_string(g_results.size()) + " run(s) done in " +
         std::to_string(g_passes) + " pass(es)");
    DungeonLead::RecordCampaign(DungeonLeadKernel::JsonLine()
                                    .Num("schema_version", int32_t(DungeonLeadKernel::kTelemetrySchemaVersion))
                                    .Str("record", "campaign_finished")
                                    .Str("campaign_id", g_campaignId)
                                    .Str("finished_at", UtcStamp("%Y-%m-%dT%H:%M:%SZ"))
                                    .Num("runs", uint32_t(g_results.size()))
                                    .Bool("stopped", true)
                                    .Done());
    for (Slot& slot : g_slots)
        if (!slot.bots.empty())
            ReleaseSlot(slot);
    g_slots.clear();
    g_queue.clear();
    g_running = false;
    return "Validation campaign stopped";
}

bool DungeonLead::ValidationRunning() { return g_running; }

std::string DungeonLead::ValidationStatus()
{
    if (!g_running)
        return g_results.empty() ? "No validation campaign running"
                                 : "Last campaign: " + std::to_string(g_results.size()) + " result(s)";
    static char const* const names[] = {"idle", "acquire", "assemble", "running", "release"};
    std::string out = "Validation " + std::to_string(g_results.size()) +
                      (g_total ? "/" + std::to_string(g_total) + " done" : std::string(" done (repeating until stopped)")) +
                      ", " + std::to_string(g_passes) + " pass(es) queued, " + std::to_string(g_queue.size()) + " in the queue";
    for (size_t i = 0; i < g_slots.size(); ++i)
        if (g_slots[i].phase != Phase::Idle)
            out += " | " + SlotName(i, g_slots[i]) + " " + names[int(g_slots[i].phase)] + " " +
                   std::to_string(GetMSTimeDiffToNow(g_slots[i].phaseTs) / 1000) + "s";
    return out;
}

namespace
{
    // What stands in the way of the autostart right now, empty when nothing does: a refusal of StartValidation that a wait
    // can end (a campaign, a scan, a test or canary session; the solo queue fills of real players are none).
    std::string AutostartObstacle()
    {
        if (g_running)
            return "a validation campaign is running";
        if (DungeonLead::ScanActive())
            return "a dungeon scan is running";
        if (uint32 const n = DungeonLead::ActiveCanaryCount(/*withQueueFills*/ false))
            return std::to_string(n) + " test/canary session(s) still running";
        return "";
    }
}

void DungeonLead::ValidationTick()
{
    // AiPlayerbot.DungeonLead.ValidationAutostart: one campaign per process, 120 s after the first
    // world tick (bots logged in), the listed LFG ids in order - an unattended campaign without a
    // console or SOAP. Empty (default) = off.
    static uint32 const firstTick = getMSTime();
    static bool autostartDone = false;
    static bool tried = false;
    static uint32 firstTry = 0, lastTry = 0, tries = 0;
    if (!autostartDone && GetMSTimeDiffToNow(firstTick) >= kAutostartDelayMs)
    {
        // a try at the start, then every 30 s while something stands in the way, for 15 minutes at most
        uint32 const now = getMSTime();
        switch (DungeonLeadKernel::JudgeAutostart(tried, tried ? getMSTimeDiff(firstTry, now) : 0,
                                                  tried ? getMSTimeDiff(lastTry, now) : 0))
        {
            case DungeonLeadKernel::AutostartStep::Wait:
                break;
            case DungeonLeadKernel::AutostartStep::GiveUp:
                autostartDone = true;
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead][Validation] autostart: given up after {} tries, {}", tries,
                         AutostartObstacle());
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
                std::stringstream ss(sDungeonLeadConfig.dungeonLeadValidationAutostart);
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
                if (std::string const why = AutostartObstacle(); !why.empty())
                {
                    LOG_INFO("playerbots.dungeonlead",
                             "[DungeonLead][Validation] autostart: waiting (try {}): {} - next try in {} s, given up after {} min",
                             tries, why, DungeonLeadKernel::kAutostartRetryMs / 1000, DungeonLeadKernel::kAutostartGiveUpMs / 60000);
                    break;
                }
                autostartDone = true;
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead][Validation] autostart: {}", DungeonLead::StartValidation(ids));
                break;
            }
        }
    }

    if (!g_running)
        return;
    if (g_lastTick && GetMSTimeDiffToNow(g_lastTick) < kTickMs)
        return;
    g_lastTick = getMSTime();

    RefillQueue();
    for (size_t i = 0; i < g_slots.size(); ++i)
        TickSlot(i, g_slots[i]);

    bool const allIdle = std::all_of(g_slots.begin(), g_slots.end(), [](Slot const& s) { return s.phase == Phase::Idle; });
    if (allIdle && g_queue.empty())
    {
        VLog("RESULT campaign finished (" + std::to_string(g_results.size()) + " dungeons)");
        DungeonLead::RecordCampaign(DungeonLeadKernel::JsonLine()
                                        .Num("schema_version", int32_t(DungeonLeadKernel::kTelemetrySchemaVersion))
                                        .Str("record", "campaign_finished")
                                        .Str("campaign_id", g_campaignId)
                                        .Str("finished_at", UtcStamp("%Y-%m-%dT%H:%M:%SZ"))
                                        .Num("runs", uint32_t(g_results.size()))
                                        .Bool("stopped", false)
                                        .Done());
        g_running = false;
    }
}

void DungeonLead::ValidationLineage(std::string const& tankName, std::string& campaignId, std::string& scenarioId,
                                    std::string& partyId, uint32& level, uint32& tier)
{
    campaignId.clear();
    scenarioId.clear();
    partyId.clear();
    level = 0;
    tier = 0;
    if (!g_running)
        return;
    for (Slot const& slot : g_slots)
        if (!slot.bots.empty() && slot.bots.front() == tankName)
        {
            campaignId = g_campaignId;
            level = slot.level ? slot.level : TargetLevel(slot.lfg);
            tier = slot.tier;
            scenarioId = "lfg" + std::to_string(slot.lfg) + "-lvl" + std::to_string(level) + "-" +
                         (slot.mixId.empty() ? DungeonLeadKernel::PartyProfile(slot.party) : std::string(kMixProfile));
            partyId = PartyIdOf(slot);
            return;
        }
}
