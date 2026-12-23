/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonLeadConfig.h
 *
 * The module's own config singleton: reads the AiPlayerbot.DungeonLead.* keys through sConfigMgr when the
 * module loads and when the config is reloaded, so nothing in mod-playerbots needs editing to add a key.
 * Number keys are range-checked (Bounded); on/off keys are read as booleans.
 */

#ifndef MOD_DUNGEONLEAD_CONFIG_H
#define MOD_DUNGEONLEAD_CONFIG_H

#include "Config.h"
#include "DungeonCapability.h"
#include "DungeonGearBand.h"
#include "DungeonLeadKernels.h"
#include "DungeonPrePull.h"
#include "DungeonQueueFill.h"
#include "Log.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <string>

class DungeonLeadConfig
{
public:
    static DungeonLeadConfig& instance()
    {
        static DungeonLeadConfig instance;
        return instance;
    }

    uint32 dungeonLeadHealerManaPct;
    uint32 dungeonLeadPlayerHealerManaPct;
    uint32 dungeonLeadDpsManaPct;
    uint32 dungeonLeadStuckSeconds;
    uint32 dungeonLeadCcTimeoutSeconds;
    uint32 dungeonLeadCcAbsoluteTimeoutSeconds;
    uint32 dungeonLeadWipeRecoverySeconds;
    uint32 dungeonLeadMaxWipesPerRun;
    bool dungeonLeadDebugDefault;
    float dungeonLeadLeash;
    float dungeonLeadArriveDistance;
    bool dungeonLeadSkipOptional;
    bool dungeonLeadMarkCc;
    bool dungeonLeadRangedPull;
    bool dungeonLeadCanaryEnabled;
    uint32 dungeonLeadCanaryMaxConcurrent;
    uint32 dungeonLeadCanaryTimeoutMinutes;
    std::string dungeonLeadCanaryAllowedLfgIds;
    std::string dungeonLeadValidationAutostart;
    uint32 dungeonLeadStepWalkLimitSeconds;
    uint32 dungeonLeadMaxPartiesPerRun;
    // Leadership transfer at session start / stop - how long one request may stay unobserved
    // before it is retried, and how many requests are made before giving up.
    uint32 dungeonLeadLeadershipAcquireTimeoutSeconds;
    uint32 dungeonLeadLeadershipReturnTimeoutSeconds;
    uint32 dungeonLeadLeadershipMaxAttempts;
    // Pull controller: open a fight once the tank is this close to the pull target, and give a
    // pull this long to start / to settle before counting it as failed.
    float dungeonLeadPullRange;
    uint32 dungeonLeadPullInitiateTimeoutSeconds;
    uint32 dungeonLeadPullEstablishTimeoutSeconds;
    uint32 dungeonLeadPullMaxAttempts;
    // Combat leash: the tank does not chase a target farther than this from where the fight began.
    float dungeonLeadCombatLeashRadius;
    // ... except for a mob that is beating a party member: the tank picks it up within this
    // distance of where the fight began, and not farther.
    float dungeonLeadPickupRadius;
    // Party cohesion: a member beyond the soft range holds the next pull, beyond the hard range
    // the leader stops walking too.
    float dungeonLeadPartySoftRange;
    float dungeonLeadPartyHardRange;
    // Post-combat gate: minimum pause between two fights, and the party health the leader waits
    // for before walking or pulling on (0 = don't wait for health).
    uint32 dungeonLeadPostCombatMinSeconds;
    uint32 dungeonLeadPostCombatMinHealthPct;
    // Recovery controller: how long a recovery acts before escalating, and how long the
    // escalation gets before the run is stopped as failed.
    uint32 dungeonLeadRecoveryTimeoutSeconds;
    uint32 dungeonLeadRecoveryEscalationSeconds;
    // Boss fights are anchored at the boss's own spot with this leash (instead of CombatLeashRadius).
    float dungeonLeadBossLeashRadius;
    // Rounds of attempts a mandatory objective (a boss) gets before the run is stopped as partial;
    // optional content is skipped after its first failed round instead.
    uint32 dungeonLeadObjectiveRetryRounds;
    // How long the leader waits at a closed door/gate for its event, key or boss to open it.
    uint32 dungeonLeadDoorWaitSeconds;
    uint32 dungeonLeadEventWaitSeconds;
    uint32 dungeonLeadValidationParallel;
    uint32 dungeonLeadValidationRepeat;
    bool dungeonLeadRunBackOnFoot;
    bool dungeonLeadRezOrder;
    bool dungeonLeadPartyChat;
    // The solo dungeon finder fill (DungeonQueueFillLive.h): test pool bots take the other seats of a player of
    // the accounts in the list who queues alone for a dungeon that has a route. Off by default.
    bool dungeonLeadQueueFill;
    std::vector<uint32> dungeonLeadQueueFillAccounts;
    bool dungeonLeadAvoidAoe;
    // At a boss row the party's damage dealers and healer do not attack the boss before the leader has.
    bool dungeonLeadTankOpensBoss;
    // The same for the pull of a trash pack row: 0 = never, 1 = in heroic dungeons, 2 = in every dungeon.
    uint32 dungeonLeadTankOpensPack;
    // The leading tank waits for the controller's pull instead of attacking the marked unit itself
    // (DungeonLeadKernel::LeaderHoldCovers): 0 = never, 1 = heroic dungeons and rows with a stand spot, 2 = every dungeon.
    uint32 dungeonLeadTankWaitsForPull;
    uint32 dungeonLeadOwnRangedPull;
    // The decision before a pull order (DungeonPrePull.h): 0 = never, 1 = heroic dungeons, 2 = every dungeon.
    uint32 dungeonLeadPrePull;
    uint32 dungeonLeadPrePullMaxUnits;
    uint32 dungeonLeadPrePullAggroSlackYards;
    uint32 dungeonLeadPrePullBackMaxYards;
    uint32 dungeonLeadPrePullWaitMaxSeconds;
    uint32 dungeonLeadPrePullBudgetSeconds;
    uint32 dungeonLeadArrivalHold;
    uint32 dungeonLeadWayStop;
    uint32 dungeonLeadPullStand;
    uint32 dungeonLeadMeleeStand;
    uint32 dungeonLeadTankStand;
    uint32 dungeonLeadThreatHold;
    uint32 dungeonLeadMarksWithPull;
    uint32 dungeonLeadCcOpen;
    uint32 dungeonLeadCcHold;
    uint32 dungeonLeadInterrupts;
    // The must-kick list (DungeonLeadKernel::JudgeKick): an interrupt order is made only for a cast on the unit's list, a unit with
    // no list keeps the danger-3 rule for its heals and holds: 0 = never (every cast is judged as before), 1 = heroic, 2 = every dungeon.
    uint32 dungeonLeadKickList;
    // The crowd control need (DungeonLeadKernel::CcNeedHolds): a pull plan holds only the units a group needs: 0 = never (as many
    // as it can), 1 = heroic, 2 = every dungeon.
    uint32 dungeonLeadCcNeed;
    // Kill order skull, cross, square, unmarked (DungeonLeadKernel::PickKillOrder): 0 = never, 1 = heroic, 2 = every dungeon.
    uint32 dungeonLeadKillOrder;
    // A hunter's or warlock's pet does not open a fight or attack a held unit (DungeonLeadKernel::DecidePetHold): 0 = never, 1 = heroic, 2 = every dungeon.
    uint32 dungeonLeadPetHold;
    uint32 dungeonLeadHealerPeel;
    // Whether a rogue's Sap could open a planned pull is judged and recorded with the plan (DungeonLeadKernel::JudgeSap):
    // 0 = never, 1 = heroic, 2 = every dungeon. Nothing is cast by it.
    uint32 dungeonLeadCcSap;
    // The threat table (DungeonThreatMgr) decides which units are held, the kill order and how dangerous an enemy cast
    // is; a unit without a row, or the setting off, leaves the module's own rules: 0 = never, 1 = heroic, 2 = every dungeon.
    uint32 dungeonLeadThreatTable;
    // A hunter holds a unit of a planned pull with a Freezing Trap that it lays before the pull and Distracting Shot that
    // brings the unit to it (DungeonLeadKernel::DecideTrapPhase): 0 = never (default), 1 = heroic, 2 = every dungeon.
    uint32 dungeonLeadCcTrap;
    // A rogue opens a pack row with Sap: stealthed to the back of a unit, the pull waits for it up to 12 seconds
    // (DungeonLeadKernel::DecideSapOpen): 0 = never (default), 1 = heroic, 2 = every dungeon.
    uint32 dungeonLeadCcSapOpen;
    // A fight that no pull plan covers (the tank's own attack, a walk up to a stand spot) gets its crowd control planned when it is
    // seen with three or more units (DungeonLeadKernel::DecideCcInFight; needs CcOpen): 0 = never (default), 1 = heroic, 2 = every dungeon.
    uint32 dungeonLeadCcInFight;
    // A creature that runs for help at the end of its health is finished where it runs, not followed: a ranged attack or a
    // root or snare of a member deals with it and the tank keeps its place (DungeonLeadKernel::FleeGuardActive). Also puts the
    // crowd control strategy on the party's bots in any dungeon (it carries the cast), which enables the single moon's mark
    // in dungeons CcOpen does not cover.
    bool dungeonLeadFleeGuard;
    // The area root and snare spells (Frost Nova, Piercing Howl) join the hold list, cast only with the unit inside the radius and, for
    // a spell with damage, no held unit in it (DungeonLeadKernel::FleeAreaHoldOk).
    bool dungeonLeadFleeGuardArea;
    bool dungeonLeadNoFear;
    bool dungeonLeadTankFormOnWalk;
    // Bots of a session do not drown, and the party does not swim after a player who is in the water: a bot under the water for 15
    // seconds is put on the nearest dry ground, the leader holds (it does not walk into the water) for a real player who is in the
    // water out of reach, and bots hold on the ground for a while after a session ends with a real player in the water
    // (DungeonLeadKernel::StepDrownTrack, WaterHoldNext). Real players are never moved.
    bool dungeonLeadDrownGuard;
    // The units that join a fight that is on get one plan of crowd control, as a pull's pack does, in any dungeon (CcOpen and CcHold
    // need not cover it; DungeonLeadKernel::DecideCcExtras); a summoned unit and a unit the spell cannot touch are left alone.
    // Also puts the crowd control strategies on the party's bots in any dungeon, which enables the single moon's mark in dungeons CcOpen
    // does not cover.
    bool dungeonLeadCcExtras;
    // CcExtras: the caster of an order walks into reach and sight of its unit and the order waits longer for it; and a druid's
    // Entangling Roots holds a unit that is no caster.
    bool dungeonLeadCcExtrasApproach;
    bool dungeonLeadCcExtrasRoots;
    // At a ranged pull every member but the leading tank stands this many yards farther from the pack than the tank
    // (DungeonLeadKernel::ComputeSpacingSpot): 0 = never, 1 = heroic, 2 = every dungeon; the distance in yards.
    uint32 dungeonLeadFollowerSpacing;
    uint32 dungeonLeadFollowerSpacingYards;
    uint32 dungeonLeadCcPlayerBackupSeconds;
    DungeonLeadKernel::CcMarkerTable dungeonLeadCcMarkers;
    // In a heroic dungeon the pause after a fight lasts while a member is below this health %, for at
    // most this long (0 = no rest asked for).
    uint32 dungeonLeadHeroicRestHealthPct;
    uint32 dungeonLeadHeroicRestSeconds;
    uint32 dungeonLeadHeroicRestBleedSeconds;
    // The hold at the start of a run for the party's buffs (DungeonLeadKernel::BuffUpHold): at most this long, 0 = none.
    uint32 dungeonLeadStartBuffSeconds;
    // A boss's cast frontal cone: 0 = nobody moves for it, 1 = the named spells (DungeonLeadKernel::kNamedCones).
    uint32 dungeonLeadConeDodge;
    // A scripted boss pair that stops half way (Scarlet Monastery Cathedral: Mograine and Whitemane) gets the
    // script's own step sent again (DungeonLeadKernel::DecideScriptStall).
    bool dungeonLeadEncounterNudge;
    bool dungeonLeadEnemyCastTelemetry;
    // The data files of the module (DungeonLogFiles.h): per-event files on or off, and their limits.
    bool dungeonLeadEventLog;
    uint32 dungeonLeadLogMaxFileMB;
    uint32 dungeonLeadLogKeepFiles;
    uint32 dungeonLeadLogTotalMB;
    bool dungeonLeadBossStateFromInstance;
    uint32 dungeonLeadValidationSimPlayer;
    bool dungeonLeadQueueAutoStart;
    bool dungeonLeadValidationQueue;
    // A validation party's damage dealers get a damage spec (a warrior is never Protection, a priest never Holy).
    bool dungeonLeadValidationDpsSpec;
    // The parties a validation campaign rotates over (DungeonLeadKernel::ParsePartySet); empty = the one
    // party every campaign used before the set existed.
    std::vector<DungeonLeadKernel::PartySlot> dungeonLeadValidationPartySlots;
    uint32 dungeonLeadValidationSimPlayerSeed;
    uint32 dungeonLeadValidationSimAbsenceScale;
    // The dungeon scan (DungeonScan.h): off unless enabled.
    bool dungeonLeadScanEnabled;
    float dungeonLeadScanStepYards;
    uint32 dungeonLeadScanDwellSeconds;
    uint32 dungeonLeadScanSampleSeconds;
    float dungeonLeadScanSampleRadius;
    uint32 dungeonLeadScanTickBudgetMs;
    uint32 dungeonLeadScanTimeoutMinutes;
    std::string dungeonLeadScanProbeFile;
    std::string dungeonLeadScanAutostart;
    // Party fit of validation runs (all off by default): the level tiers the runs of a campaign are spread over,
    // the gear band file the test bots are equipped from, the share of runs with a generated composition, and the
    // check of level and gear at the run start.
    std::string dungeonLeadValidationLevelTiers;
    bool dungeonLeadValidationGearBands;
    std::string dungeonLeadValidationGearBandFile;
    DungeonLeadKernel::GearBands dungeonLeadGearBands;  // the file, read once when the configuration is read
    uint32 dungeonLeadValidationPartyMix;               // percent of the runs with a generated composition
    uint32 dungeonLeadValidationPartyMixSeed;
    bool dungeonLeadValidationFitCheck;
    uint32 dungeonLeadValidationFitTier;                // the tier of a run outside a campaign, 0 = none
    // Capability table (all off by default): the spellbook check of a validation run's start, and the plan check of the
    // route's needs against the party's tools. Both read the table file once when the configuration is read.
    std::string dungeonLeadCapabilityTableFile;
    std::string dungeonLeadCapabilityNeedsFile;
    DungeonLeadKernel::CapTable dungeonLeadCapabilityTable;
    std::vector<DungeonLeadKernel::CapNeed> dungeonLeadCapabilityNeeds;
    uint32 dungeonLeadValidationSpellbookCheck;  // 0 off, 1 a difference ends the run, 2 only recorded
    bool dungeonLeadCapabilityPlan;

private:
    // CapabilityTableFile, CapabilityNeedsFile, ValidationSpellbookCheck and CapabilityPlan. A key that needs a file
    // that cannot be read, or holds no row, is turned off with a log line, so a run never depends on a missing file.
    void ReadCapability()
    {
        dungeonLeadCapabilityTableFile = sConfigMgr->GetOption<std::string>("AiPlayerbot.DungeonLead.CapabilityTableFile", "");
        dungeonLeadCapabilityNeedsFile = sConfigMgr->GetOption<std::string>("AiPlayerbot.DungeonLead.CapabilityNeedsFile", "");
        dungeonLeadValidationSpellbookCheck = Bounded("AiPlayerbot.DungeonLead.ValidationSpellbookCheck", 0, 0, 2);
        dungeonLeadCapabilityPlan = Bounded("AiPlayerbot.DungeonLead.CapabilityPlan", 0, 0, 1) != 0;
        dungeonLeadCapabilityTable = DungeonLeadKernel::CapTable();
        dungeonLeadCapabilityNeeds.clear();
        if (dungeonLeadValidationSpellbookCheck == 0 && !dungeonLeadCapabilityPlan)
            return;
        auto slurp = [](std::string const& path, std::string& text) {
            std::ifstream in(path, std::ios::binary);
            std::stringstream buf;
            buf << in.rdbuf();
            text = buf.str();
            return !path.empty() && bool(in);
        };
        std::string text;
        uint32 bad = 0;
        if (!slurp(dungeonLeadCapabilityTableFile, text))
            LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] CapabilityTableFile \"{}\" cannot be read - the spellbook "
                      "check and the plan check are off", dungeonLeadCapabilityTableFile);
        else
        {
            dungeonLeadCapabilityTable = DungeonLeadKernel::ParseCapTable(text, &bad);
            if (dungeonLeadCapabilityTable.Empty())
                LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] CapabilityTableFile \"{}\" has no row - the spellbook "
                          "check and the plan check are off", dungeonLeadCapabilityTableFile);
            else
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead] capability table: {} row(s) read{}",
                         dungeonLeadCapabilityTable.rows.size(),
                         bad ? " (" + std::to_string(bad) + " line(s) left out)" : std::string());
        }
        if (dungeonLeadCapabilityPlan && !dungeonLeadCapabilityTable.Empty())
        {
            if (!slurp(dungeonLeadCapabilityNeedsFile, text))
                LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] CapabilityNeedsFile \"{}\" cannot be read - the plan "
                          "check is off", dungeonLeadCapabilityNeedsFile);
            else
            {
                dungeonLeadCapabilityNeeds = DungeonLeadKernel::ParseCapNeeds(text, &bad);
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead] route needs: {} row(s) read{}",
                         dungeonLeadCapabilityNeeds.size(),
                         bad ? " (" + std::to_string(bad) + " line(s) left out)" : std::string());
            }
        }
        if (dungeonLeadCapabilityTable.Empty())
        {
            dungeonLeadValidationSpellbookCheck = 0;
            dungeonLeadCapabilityPlan = false;
        }
        else if (dungeonLeadCapabilityNeeds.empty())
            dungeonLeadCapabilityPlan = false;
    }

    static uint32 Bounded(char const* key, uint32 def, uint32 lo, uint32 hi)
    {
        uint32 const v = sConfigMgr->GetOption<uint32>(key, def);
        uint32 const clamped = std::clamp(v, lo, hi);
        if (clamped != v)
            LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] {} = {} out of range [{}, {}], using {}", key, v, lo, hi,
                      clamped);
        return clamped;
    }

    // A float key out of range or not finite (nan/inf) falls back to the clamp / the default, logged.
    static float BoundedFloat(char const* key, float def, float lo, float hi)
    {
        float const v = sConfigMgr->GetOption<float>(key, def);
        if (!std::isfinite(v))
        {
            LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] {} = {} is not a number, using {}", key, v, def);
            return def;
        }
        float const clamped = std::clamp(v, lo, hi);
        if (clamped != v)
            LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] {} = {} out of range [{}, {}], using {}", key, v, lo, hi,
                      clamped);
        return clamped;
    }

    DungeonLeadConfig()
    {
        // Number keys are range-checked (Bounded): an out-of-range value falls back as logged. On/off keys are read as booleans.
        dungeonLeadHealerManaPct = Bounded("AiPlayerbot.DungeonLead.HealerManaPct", 85, 0, 100);
        dungeonLeadPlayerHealerManaPct = Bounded("AiPlayerbot.DungeonLead.PlayerHealerManaPct", 50, 0, 100);
        dungeonLeadDpsManaPct = Bounded("AiPlayerbot.DungeonLead.DpsManaPct", 50, 0, 100);
        dungeonLeadStuckSeconds = Bounded("AiPlayerbot.DungeonLead.StuckSeconds", 45, 5, 600);
        dungeonLeadCcTimeoutSeconds = Bounded("AiPlayerbot.DungeonLead.CcTimeoutSeconds", 10, 1, 120);
        dungeonLeadCcAbsoluteTimeoutSeconds = Bounded("AiPlayerbot.DungeonLead.CcAbsoluteTimeoutSeconds", 45, 1, 600);
        if (dungeonLeadCcAbsoluteTimeoutSeconds < dungeonLeadCcTimeoutSeconds)
        {
            LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] CcAbsoluteTimeoutSeconds ({}) below CcTimeoutSeconds ({}), "
                      "using CcTimeoutSeconds", dungeonLeadCcAbsoluteTimeoutSeconds, dungeonLeadCcTimeoutSeconds);
            dungeonLeadCcAbsoluteTimeoutSeconds = dungeonLeadCcTimeoutSeconds;
        }
        dungeonLeadWipeRecoverySeconds = Bounded("AiPlayerbot.DungeonLead.WipeRecoverySeconds", 300, 30, 3600);
        dungeonLeadMaxWipesPerRun = Bounded("AiPlayerbot.DungeonLead.MaxWipesPerRun", 3, 0, 20);
        dungeonLeadLeash = BoundedFloat("AiPlayerbot.DungeonLead.Leash", 60.0f, 10.0f, 300.0f);
        dungeonLeadArriveDistance = BoundedFloat("AiPlayerbot.DungeonLead.ArriveDistance", 8.0f, 1.0f, 30.0f);
        dungeonLeadSkipOptional = sConfigMgr->GetOption<bool>("AiPlayerbot.DungeonLead.SkipOptional", false);
        dungeonLeadMarkCc = sConfigMgr->GetOption<bool>("AiPlayerbot.DungeonLead.MarkCc", true);
        dungeonLeadRangedPull = sConfigMgr->GetOption<bool>("AiPlayerbot.DungeonLead.RangedPull", true);
        dungeonLeadDebugDefault = sConfigMgr->GetOption<bool>("AiPlayerbot.DungeonLead.DebugDefault", false);
        dungeonLeadCanaryEnabled = sConfigMgr->GetOption<bool>("AiPlayerbot.DungeonLead.CanaryEnabled", false);
        dungeonLeadCanaryMaxConcurrent = sConfigMgr->GetOption<uint32>("AiPlayerbot.DungeonLead.CanaryMaxConcurrent", 1);
        dungeonLeadCanaryTimeoutMinutes =
            sConfigMgr->GetOption<uint32>("AiPlayerbot.DungeonLead.CanaryTimeoutMinutes", 45);
        dungeonLeadCanaryAllowedLfgIds =
            sConfigMgr->GetOption<std::string>("AiPlayerbot.DungeonLead.CanaryAllowedLfgIds", "");
        dungeonLeadMaxPartiesPerRun = sConfigMgr->GetOption<uint32>("AiPlayerbot.DungeonLead.MaxPartiesPerRun", 5);
        dungeonLeadLeadershipAcquireTimeoutSeconds =
            Bounded("AiPlayerbot.DungeonLead.LeadershipAcquireTimeoutSeconds", 5, 1, 60);
        dungeonLeadLeadershipReturnTimeoutSeconds =
            Bounded("AiPlayerbot.DungeonLead.LeadershipReturnTimeoutSeconds", 5, 1, 60);
        dungeonLeadLeadershipMaxAttempts = Bounded("AiPlayerbot.DungeonLead.LeadershipMaxAttempts", 3, 1, 10);
        dungeonLeadPullRange = float(Bounded("AiPlayerbot.DungeonLead.PullRange", 30, 5, 60));
        dungeonLeadPullInitiateTimeoutSeconds = Bounded("AiPlayerbot.DungeonLead.PullInitiateTimeoutSeconds", 10, 1, 30);
        dungeonLeadPullEstablishTimeoutSeconds = Bounded("AiPlayerbot.DungeonLead.PullEstablishTimeoutSeconds", 8, 1, 60);
        dungeonLeadPullMaxAttempts = Bounded("AiPlayerbot.DungeonLead.PullMaxAttempts", 2, 1, 5);
        dungeonLeadCombatLeashRadius = float(Bounded("AiPlayerbot.DungeonLead.CombatLeashRadius", 30, 10, 80));
        dungeonLeadPickupRadius = float(Bounded("AiPlayerbot.DungeonLead.PickupRadius", 200, 10, 250));
        dungeonLeadPartySoftRange = float(Bounded("AiPlayerbot.DungeonLead.PartySoftRange", 40, 10, 150));
        dungeonLeadPartyHardRange = float(Bounded("AiPlayerbot.DungeonLead.PartyHardRange", 60, 20, 300));
        dungeonLeadPostCombatMinSeconds = Bounded("AiPlayerbot.DungeonLead.PostCombatMinSeconds", 3, 0, 30);
        dungeonLeadPostCombatMinHealthPct = Bounded("AiPlayerbot.DungeonLead.PostCombatMinHealthPct", 50, 0, 100);
        dungeonLeadRecoveryTimeoutSeconds = Bounded("AiPlayerbot.DungeonLead.RecoveryTimeoutSeconds", 60, 10, 600);
        dungeonLeadRecoveryEscalationSeconds = Bounded("AiPlayerbot.DungeonLead.RecoveryEscalationSeconds", 60, 10, 600);
        dungeonLeadBossLeashRadius = float(Bounded("AiPlayerbot.DungeonLead.BossLeashRadius", 25, 10, 80));
        dungeonLeadObjectiveRetryRounds = Bounded("AiPlayerbot.DungeonLead.ObjectiveRetryRounds", 2, 1, 5);
        dungeonLeadDoorWaitSeconds = Bounded("AiPlayerbot.DungeonLead.DoorWaitSeconds", 120, 10, 900);
        dungeonLeadEventWaitSeconds = Bounded("AiPlayerbot.DungeonLead.EventWaitSeconds", 600, 60, 1800);
        dungeonLeadValidationParallel = Bounded("AiPlayerbot.DungeonLead.ValidationParallel", 3, 1, 50);
        dungeonLeadValidationRepeat = Bounded("AiPlayerbot.DungeonLead.ValidationRepeat", 1, 0, 1000);
        dungeonLeadRunBackOnFoot = Bounded("AiPlayerbot.DungeonLead.RunBackOnFoot", 1, 0, 1) != 0;
        dungeonLeadRezOrder = Bounded("AiPlayerbot.DungeonLead.RezOrder", 1, 0, 1) != 0;
        dungeonLeadPartyChat = Bounded("AiPlayerbot.DungeonLead.PartyChat", 1, 0, 1) != 0;
        dungeonLeadQueueFill = Bounded("AiPlayerbot.DungeonLead.QueueFill", 0, 0, 1) != 0;
        {
            std::string const accounts = sConfigMgr->GetOption<std::string>("AiPlayerbot.DungeonLead.QueueFillAccounts", "");
            uint32 bad = 0;
            dungeonLeadQueueFillAccounts = DungeonLeadKernel::ParseAccountIdList(accounts, &bad);
            if (bad)
                LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] QueueFillAccounts \"{}\": {} entr{} ignored (an entry "
                          "is an account id)", accounts, bad, bad == 1 ? "y" : "ies");
        }
        dungeonLeadAvoidAoe = Bounded("AiPlayerbot.DungeonLead.AvoidAoe", 1, 0, 1) != 0;
        dungeonLeadTankOpensBoss = Bounded("AiPlayerbot.DungeonLead.TankOpensBoss", 1, 0, 1) != 0;
        dungeonLeadTankOpensPack = Bounded("AiPlayerbot.DungeonLead.TankOpensPack", DungeonLeadKernel::kTankOpensPackAll,
                                           DungeonLeadKernel::kTankOpensPackOff, DungeonLeadKernel::kTankOpensPackAll);
        dungeonLeadTankWaitsForPull = Bounded("AiPlayerbot.DungeonLead.TankWaitsForPull", DungeonLeadKernel::kTankWaitsHeroic,
                                              DungeonLeadKernel::kTankWaitsOff, DungeonLeadKernel::kTankWaitsAll);
        dungeonLeadOwnRangedPull = Bounded("AiPlayerbot.DungeonLead.OwnRangedPull", DungeonLeadKernel::kOwnRangedPullHeroic,
                                           DungeonLeadKernel::kOwnRangedPullOff, DungeonLeadKernel::kOwnRangedPullAll);
        dungeonLeadPrePull = Bounded("AiPlayerbot.DungeonLead.PrePull", DungeonPrePull::kAll, DungeonPrePull::kOff,
                                     DungeonPrePull::kAll);
        dungeonLeadPrePullMaxUnits = Bounded("AiPlayerbot.DungeonLead.PrePullMaxUnits", DungeonPrePull::kMaxUnitsDefault, 1,
                                             DungeonPrePull::kMaxUnitsMax);
        dungeonLeadPrePullAggroSlackYards = Bounded("AiPlayerbot.DungeonLead.PrePullAggroSlackYards", 3, 0,
                                                    uint32(DungeonPrePull::kAggroSlackMaxYd));
        dungeonLeadPrePullBackMaxYards = Bounded("AiPlayerbot.DungeonLead.PrePullBackMaxYards", 20, 5,
                                                 uint32(DungeonPrePull::kBackMaxMaxYd));
        // (the leader is held in place for a patrol for 20 s at the most, DungeonLeadKernel::kPullHoldStillMaxMs)
        dungeonLeadPrePullWaitMaxSeconds = Bounded("AiPlayerbot.DungeonLead.PrePullWaitMaxSeconds", 20, 1, 20);
        dungeonLeadPrePullBudgetSeconds = Bounded("AiPlayerbot.DungeonLead.PrePullBudgetSeconds", 30, 5,
                                                  DungeonPrePull::kBudgetMaxSeconds);
        dungeonLeadArrivalHold = Bounded("AiPlayerbot.DungeonLead.ArrivalHold", DungeonLeadKernel::kArrivalHoldAll,
                                         DungeonLeadKernel::kArrivalHoldOff, DungeonLeadKernel::kArrivalHoldAll);
        dungeonLeadWayStop = Bounded("AiPlayerbot.DungeonLead.WayStop", DungeonLeadKernel::kWayStopAll,
                                     DungeonLeadKernel::kWayStopOff, DungeonLeadKernel::kWayStopAll);
        dungeonLeadPullStand = Bounded("AiPlayerbot.DungeonLead.PullStand", DungeonLeadKernel::kPullStandAll,
                                       DungeonLeadKernel::kPullStandOff, DungeonLeadKernel::kPullStandAll);
        dungeonLeadMeleeStand = Bounded("AiPlayerbot.DungeonLead.MeleeStand", DungeonLeadKernel::kPullStandOff,
                                        DungeonLeadKernel::kPullStandOff, DungeonLeadKernel::kPullStandAll);
        dungeonLeadTankStand = Bounded("AiPlayerbot.DungeonLead.TankStand", DungeonLeadKernel::kPullStandOff,
                                       DungeonLeadKernel::kPullStandOff, DungeonLeadKernel::kPullStandAll);
        dungeonLeadThreatHold = Bounded("AiPlayerbot.DungeonLead.ThreatHold", DungeonLeadKernel::kPullStandOff,
                                        DungeonLeadKernel::kPullStandOff, DungeonLeadKernel::kPullStandAll);
        dungeonLeadMarksWithPull = Bounded("AiPlayerbot.DungeonLead.MarksWithPull", DungeonLeadKernel::kMarksNotInRest,
                                           DungeonLeadKernel::kMarksAlways, DungeonLeadKernel::kMarksWithPull);
        dungeonLeadCcOpen = Bounded("AiPlayerbot.DungeonLead.CcOpen", DungeonLeadKernel::kCcOpenAll,
                                    DungeonLeadKernel::kCcOpenOff, DungeonLeadKernel::kCcOpenAll);
        dungeonLeadCcHold = Bounded("AiPlayerbot.DungeonLead.CcHold", DungeonLeadKernel::kCcOpenAll,
                                    DungeonLeadKernel::kCcOpenOff, DungeonLeadKernel::kCcOpenAll);
        dungeonLeadInterrupts = Bounded("AiPlayerbot.DungeonLead.Interrupts", DungeonLeadKernel::kCcOpenAll,
                                        DungeonLeadKernel::kCcOpenOff, DungeonLeadKernel::kCcOpenAll);
        dungeonLeadKickList = Bounded("AiPlayerbot.DungeonLead.KickList", DungeonLeadKernel::kCcOpenAll,
                                      DungeonLeadKernel::kCcOpenOff, DungeonLeadKernel::kCcOpenAll);
        dungeonLeadCcNeed = Bounded("AiPlayerbot.DungeonLead.CcNeed", DungeonLeadKernel::kCcOpenAll,
                                    DungeonLeadKernel::kCcOpenOff, DungeonLeadKernel::kCcOpenAll);
        dungeonLeadKillOrder = Bounded("AiPlayerbot.DungeonLead.KillOrder", DungeonLeadKernel::kCcOpenAll,
                                       DungeonLeadKernel::kCcOpenOff, DungeonLeadKernel::kCcOpenAll);
        dungeonLeadPetHold = Bounded("AiPlayerbot.DungeonLead.PetHold", DungeonLeadKernel::kCcOpenAll,
                                     DungeonLeadKernel::kCcOpenOff, DungeonLeadKernel::kCcOpenAll);
        dungeonLeadHealerPeel = Bounded("AiPlayerbot.DungeonLead.HealerPeel", DungeonLeadKernel::kCcOpenAll,
                                        DungeonLeadKernel::kCcOpenOff, DungeonLeadKernel::kCcOpenAll);
        dungeonLeadCcSap = Bounded("AiPlayerbot.DungeonLead.CcSap", DungeonLeadKernel::kCcOpenAll,
                                   DungeonLeadKernel::kCcOpenOff, DungeonLeadKernel::kCcOpenAll);
        dungeonLeadThreatTable = Bounded("AiPlayerbot.DungeonLead.ThreatTable", DungeonLeadKernel::kCcOpenAll,
                                         DungeonLeadKernel::kCcOpenOff, DungeonLeadKernel::kCcOpenAll);
        dungeonLeadCcTrap = Bounded("AiPlayerbot.DungeonLead.CcTrap", DungeonLeadKernel::kCcOpenOff,
                                    DungeonLeadKernel::kCcOpenOff, DungeonLeadKernel::kCcOpenAll);
        dungeonLeadCcSapOpen = Bounded("AiPlayerbot.DungeonLead.CcSapOpen", DungeonLeadKernel::kCcOpenOff,
                                       DungeonLeadKernel::kCcOpenOff, DungeonLeadKernel::kCcOpenAll);
        dungeonLeadCcInFight = Bounded("AiPlayerbot.DungeonLead.CcInFight", DungeonLeadKernel::kCcOpenOff,
                                       DungeonLeadKernel::kCcOpenOff, DungeonLeadKernel::kCcOpenAll);
        dungeonLeadFleeGuard = sConfigMgr->GetOption<bool>("AiPlayerbot.DungeonLead.FleeGuard", true);
        dungeonLeadNoFear = sConfigMgr->GetOption<bool>("AiPlayerbot.DungeonLead.NoFear", true);
        dungeonLeadTankFormOnWalk = sConfigMgr->GetOption<bool>("AiPlayerbot.DungeonLead.TankFormOnWalk", true);
        dungeonLeadFleeGuardArea = sConfigMgr->GetOption<bool>("AiPlayerbot.DungeonLead.FleeGuardArea", true);
        dungeonLeadDrownGuard = sConfigMgr->GetOption<bool>("AiPlayerbot.DungeonLead.DrownGuard", true);
        dungeonLeadCcExtras = sConfigMgr->GetOption<bool>("AiPlayerbot.DungeonLead.CcExtras", true);
        dungeonLeadCcExtrasApproach = sConfigMgr->GetOption<bool>("AiPlayerbot.DungeonLead.CcExtrasApproach", true);
        dungeonLeadCcExtrasRoots = sConfigMgr->GetOption<bool>("AiPlayerbot.DungeonLead.CcExtrasRoots", true);
        dungeonLeadFollowerSpacing = Bounded("AiPlayerbot.DungeonLead.FollowerSpacing", DungeonLeadKernel::kCcOpenHeroic,
                                             DungeonLeadKernel::kCcOpenOff, DungeonLeadKernel::kCcOpenAll);
        dungeonLeadFollowerSpacingYards = Bounded("AiPlayerbot.DungeonLead.FollowerSpacingYards",
                                                  DungeonLeadKernel::kSpacingDefaultYards, DungeonLeadKernel::kSpacingMinYards,
                                                  DungeonLeadKernel::kSpacingMaxYards);
        dungeonLeadCcPlayerBackupSeconds = Bounded("AiPlayerbot.DungeonLead.CcPlayerBackupSeconds", 5, 0,
                                                   DungeonLeadKernel::kCcPlayerBackupMaxSeconds);
        dungeonLeadCcMarkers = DungeonLeadKernel::CcMarkerTable();
        {
            std::string const text = sConfigMgr->GetOption<std::string>("AiPlayerbot.DungeonLead.CcMarkers", "");
            uint32 const taken = DungeonLeadKernel::ParseCcMarkers(text, dungeonLeadCcMarkers);
            if (!text.empty() && !taken)
                LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] CcMarkers '{}' names no usable kind=marker pair, "
                          "using the defaults", text);
        }
        dungeonLeadHeroicRestHealthPct = Bounded("AiPlayerbot.DungeonLead.HeroicRestHealthPct", 85, 0, 100);
        dungeonLeadHeroicRestSeconds = Bounded("AiPlayerbot.DungeonLead.HeroicRestSeconds", 20, 0, 120);
        dungeonLeadHeroicRestBleedSeconds = Bounded("AiPlayerbot.DungeonLead.HeroicRestBleedSeconds", 60, 0, 180);
        dungeonLeadStartBuffSeconds = Bounded("AiPlayerbot.DungeonLead.StartBuffSeconds", 20, 0,
                                              DungeonLeadKernel::kBuffUpMaxSeconds);
        dungeonLeadConeDodge = Bounded("AiPlayerbot.DungeonLead.ConeDodge", DungeonLeadKernel::kConeDodgeNamed, 0,
                                       DungeonLeadKernel::kConeDodgeModeMax);
        dungeonLeadEncounterNudge = Bounded("AiPlayerbot.DungeonLead.EncounterNudge", 1, 0, 1) != 0;

        dungeonLeadEnemyCastTelemetry = Bounded("AiPlayerbot.DungeonLead.EnemyCastTelemetry", 1, 0, 1) != 0;
        dungeonLeadEventLog = Bounded("AiPlayerbot.DungeonLead.EventLog", 1, 0, 1) != 0;
        dungeonLeadLogMaxFileMB = Bounded("AiPlayerbot.DungeonLead.LogMaxFileMB", 64, 1, 4096);
        dungeonLeadLogKeepFiles = Bounded("AiPlayerbot.DungeonLead.LogKeepFiles", 5, 0, 99);
        dungeonLeadLogTotalMB = Bounded("AiPlayerbot.DungeonLead.LogTotalMB", 512, 5, 65536);
        dungeonLeadBossStateFromInstance = Bounded("AiPlayerbot.DungeonLead.BossStateFromInstance", 1, 0, 1) != 0;
        dungeonLeadValidationSimPlayer = Bounded("AiPlayerbot.DungeonLead.ValidationSimPlayer", 0, 0, 2);
        dungeonLeadQueueAutoStart = Bounded("AiPlayerbot.DungeonLead.QueueAutoStart", 0, 0, 1) != 0;
        dungeonLeadValidationQueue = Bounded("AiPlayerbot.DungeonLead.ValidationQueue", 0, 0, 1) != 0;
        dungeonLeadValidationDpsSpec = Bounded("AiPlayerbot.DungeonLead.ValidationDpsSpec", 1, 0, 1) != 0;
        {
            std::string const partySet =
                sConfigMgr->GetOption<std::string>("AiPlayerbot.DungeonLead.ValidationPartySet", "");
            uint32 bad = 0;
            dungeonLeadValidationPartySlots = DungeonLeadKernel::ParsePartySet(partySet, &bad);
            if (bad)
                LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] ValidationPartySet \"{}\": {} entr{} ignored (a slot is "
                          "a party 1-5, or a/b for party b where it can be formed, else a)",
                          partySet, bad, bad == 1 ? "y" : "ies");
            if (!partySet.empty() && dungeonLeadValidationPartySlots.empty())
                LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] ValidationPartySet \"{}\" has no slot, using the "
                          "single party", partySet);
        }
        dungeonLeadValidationSimPlayerSeed = Bounded("AiPlayerbot.DungeonLead.ValidationSimPlayerSeed", 0, 0, 0x7fffffff);
        dungeonLeadValidationSimAbsenceScale =
            Bounded("AiPlayerbot.DungeonLead.ValidationSimAbsenceScale", DungeonLeadKernel::kSimAbsenceScaleMin,
                    DungeonLeadKernel::kSimAbsenceScaleMin, DungeonLeadKernel::kSimAbsenceScaleMax);
        dungeonLeadValidationAutostart =
            sConfigMgr->GetOption<std::string>("AiPlayerbot.DungeonLead.ValidationAutostart", "");
        dungeonLeadValidationLevelTiers =
            sConfigMgr->GetOption<std::string>("AiPlayerbot.DungeonLead.ValidationLevelTiers", "");
        dungeonLeadValidationGearBands = Bounded("AiPlayerbot.DungeonLead.ValidationGearBands", 0, 0, 1) != 0;
        dungeonLeadValidationGearBandFile =
            sConfigMgr->GetOption<std::string>("AiPlayerbot.DungeonLead.ValidationGearBandFile", "");
        dungeonLeadValidationPartyMix = Bounded("AiPlayerbot.DungeonLead.ValidationPartyMix", 0, 0, 100);
        dungeonLeadValidationPartyMixSeed = Bounded("AiPlayerbot.DungeonLead.ValidationPartyMixSeed", 0, 0, 0x7fffffff);
        dungeonLeadValidationFitCheck = Bounded("AiPlayerbot.DungeonLead.ValidationFitCheck", 0, 0, 1) != 0;
        dungeonLeadValidationFitTier = Bounded("AiPlayerbot.DungeonLead.ValidationFitTier", 0, 0, 80);
        dungeonLeadGearBands = DungeonLeadKernel::GearBands();
        if (dungeonLeadValidationGearBands || dungeonLeadValidationFitCheck)
        {
            std::ifstream in(dungeonLeadValidationGearBandFile, std::ios::binary);
            std::stringstream text;
            text << in.rdbuf();
            uint32 bad = 0;
            if (dungeonLeadValidationGearBandFile.empty() || !in)
                LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] ValidationGearBandFile \"{}\" cannot be read - no gear "
                          "bands, the gear of the test bots stays the randomizer's and the fit check is off",
                          dungeonLeadValidationGearBandFile);
            else
            {
                dungeonLeadGearBands = DungeonLeadKernel::ParseGearBands(text.str(), &bad);
                if (dungeonLeadGearBands.Empty())
                    LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] ValidationGearBandFile \"{}\" has no tier or no row",
                              dungeonLeadValidationGearBandFile);
                else
                    LOG_INFO("playerbots.dungeonlead", "[DungeonLead] gear bands: {} tier(s), {} outfit(s) read{}",
                             dungeonLeadGearBands.tiers.size(), dungeonLeadGearBands.rows.size(),
                             bad ? " (" + std::to_string(bad) + " line(s) left out)" : std::string());
            }
        }
        if (dungeonLeadValidationFitCheck && dungeonLeadGearBands.Empty())
            dungeonLeadValidationFitCheck = false;
        ReadCapability();
        dungeonLeadStepWalkLimitSeconds = Bounded("AiPlayerbot.DungeonLead.StepWalkLimitSeconds", 600, 60, 3600);
        dungeonLeadScanEnabled = sConfigMgr->GetOption<bool>("AiPlayerbot.DungeonLead.ScanEnabled", false);
        dungeonLeadScanStepYards = BoundedFloat("AiPlayerbot.DungeonLead.ScanStepYards", 25.0f, 5.0f, 80.0f);
        dungeonLeadScanDwellSeconds = Bounded("AiPlayerbot.DungeonLead.ScanDwellSeconds", 10, 0, 120);
        dungeonLeadScanSampleSeconds = Bounded("AiPlayerbot.DungeonLead.ScanSampleSeconds", 2, 1, 10);
        dungeonLeadScanSampleRadius = BoundedFloat("AiPlayerbot.DungeonLead.ScanSampleRadius", 100.0f, 20.0f, 300.0f);
        dungeonLeadScanTickBudgetMs = Bounded("AiPlayerbot.DungeonLead.ScanTickBudgetMs", 3, 1, 20);
        dungeonLeadScanTimeoutMinutes = Bounded("AiPlayerbot.DungeonLead.ScanTimeoutMinutes", 30, 5, 240);
        dungeonLeadScanProbeFile = sConfigMgr->GetOption<std::string>("AiPlayerbot.DungeonLead.ScanProbeFile", "");
        dungeonLeadScanAutostart = sConfigMgr->GetOption<std::string>("AiPlayerbot.DungeonLead.ScanAutostart", "");
        if (dungeonLeadQueueFill && !dungeonLeadQueueAutoStart)
            LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] QueueFill = 1 needs QueueAutoStart = 1 - the groups it makes "
                      "are not led otherwise");
        if (dungeonLeadValidationQueue && (!dungeonLeadQueueAutoStart || !dungeonLeadValidationSimPlayer))
            LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] ValidationQueue = 1 needs QueueAutoStart = 1 and "
                      "ValidationSimPlayer 1 or 2 - validation parties are formed directly instead");
        if (dungeonLeadPartyHardRange <= dungeonLeadPartySoftRange)
        {
            LOG_ERROR("playerbots.dungeonlead", "[DungeonLead] PartyHardRange ({}) must be above PartySoftRange ({}), "
                      "using soft + 10", dungeonLeadPartyHardRange, dungeonLeadPartySoftRange);
            dungeonLeadPartyHardRange = dungeonLeadPartySoftRange + 10.0f;
        }
    }
};

#define sDungeonLeadConfig DungeonLeadConfig::instance()

#endif
