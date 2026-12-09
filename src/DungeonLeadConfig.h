/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonLeadConfig.h
 *
 * Own config singleton, reading AiPlayerbot.DungeonLead.* directly via sConfigMgr - mirrors
 * PlayerbotAIConfig's own field names/defaults exactly (see mod-playerbots src/PlayerbotAIConfig.h)
 * but as a module-owned class, so nothing in mod-playerbots needs editing to add these fields.
 * Same lazy-Meyer's-singleton shape as PlayerbotAIConfig itself.
 */

#ifndef MOD_DUNGEONLEAD_CONFIG_H
#define MOD_DUNGEONLEAD_CONFIG_H

#include "Config.h"
#include "DungeonLeadKernels.h"
#include "Log.h"
#include <algorithm>
#include <cmath>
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
    bool dungeonLeadAvoidAoe;
    // At a boss row the party's damage dealers and healer do not attack the boss before the leader has.
    bool dungeonLeadTankOpensBoss;
    // The same for the pull of a trash pack row: 0 = never, 1 = in heroic dungeons, 2 = in every dungeon.
    uint32 dungeonLeadTankOpensPack;
    // In a heroic dungeon the pause after a fight lasts while a member is below this health %, for at
    // most this long (0 = no rest asked for).
    uint32 dungeonLeadHeroicRestHealthPct;
    uint32 dungeonLeadHeroicRestSeconds;
    // A boss's cast frontal cone: 0 = nobody moves for it, 1 = the named spells (DungeonLeadKernel::kNamedCones).
    uint32 dungeonLeadConeDodge;
    bool dungeonLeadEnemyCastTelemetry;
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

private:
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
        // Every key is range-checked; out-of-range values fall back as logged.
        dungeonLeadHealerManaPct = Bounded("AiPlayerbot.DungeonLead.HealerManaPct", 20, 0, 100);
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
        dungeonLeadAvoidAoe = Bounded("AiPlayerbot.DungeonLead.AvoidAoe", 1, 0, 1) != 0;
        dungeonLeadTankOpensBoss = Bounded("AiPlayerbot.DungeonLead.TankOpensBoss", 1, 0, 1) != 0;
        dungeonLeadTankOpensPack = Bounded("AiPlayerbot.DungeonLead.TankOpensPack", DungeonLeadKernel::kTankOpensPackHeroic,
                                           DungeonLeadKernel::kTankOpensPackOff, DungeonLeadKernel::kTankOpensPackAll);
        dungeonLeadHeroicRestHealthPct = Bounded("AiPlayerbot.DungeonLead.HeroicRestHealthPct", 85, 0, 100);
        dungeonLeadHeroicRestSeconds = Bounded("AiPlayerbot.DungeonLead.HeroicRestSeconds", 20, 0, 120);
        dungeonLeadConeDodge = Bounded("AiPlayerbot.DungeonLead.ConeDodge", DungeonLeadKernel::kConeDodgeNamed, 0,
                                       DungeonLeadKernel::kConeDodgeModeMax);
        dungeonLeadEnemyCastTelemetry = Bounded("AiPlayerbot.DungeonLead.EnemyCastTelemetry", 1, 0, 1) != 0;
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
        dungeonLeadStepWalkLimitSeconds = Bounded("AiPlayerbot.DungeonLead.StepWalkLimitSeconds", 600, 60, 3600);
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
