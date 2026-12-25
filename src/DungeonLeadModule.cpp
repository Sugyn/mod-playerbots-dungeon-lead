/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonLeadModule.cpp
 *
 * Registers the DungeonLead/ business logic into mod-playerbots via the patchless
 * registry-access technique in DungeonLeadAccess.h (see docs/architecture.md), so nothing in
 * mod-playerbots is edited.
 *
 * Also wires the two behavior-OVERRIDE points (DungeonLeadOverrides.h) via subclass +
 * registry-entry-overwrite: "formation" (Value), "unknown dungeon" (Trigger) and "attack anything"
 * (Action) already exist in mod-playerbots' own registries, and our registration runs after the
 * stock one, so the same `Add()` call that would add a new key simply replaces those instead.
 *
 * GM commands live under the module's own `.dungeonlead` root (DungeonLeadCommandScript.cpp).
 */

#include "ChatCommandTrigger.h"
#include "DKAiObjectContext.h"
#include "DruidAiObjectContext.h"
#include "DungeonLead/DungeonCcHold.h"
#include "DungeonLead/DungeonCcOpen.h"
#include "DungeonLead/DungeonConeDodge.h"
#include "DungeonLead/DungeonDrownGuard.h"
#include "DungeonLead/DungeonEnemyCasts.h"
#include "DungeonLead/DungeonHoldBreak.h"
#include "DungeonLead/DungeonInterrupts.h"
#include "DungeonLead/DungeonPetHold.h"
#include "DungeonLead/DungeonLeadActions.h"
#include "DungeonLead/DungeonLeadCanary.h"
#include "DungeonLead/DungeonLeadStrategy.h"
#include "DungeonLead/DungeonPartyChat.h"
#include "DungeonLead/DungeonQueueFillLive.h"
#include "DungeonLead/DungeonQueueStart.h"
#include "DungeonLead/DungeonScan.h"
#include "DungeonLead/DungeonSimPlayer.h"
#include "DungeonLead/DungeonValidationCampaign.h"
#include "DungeonLead/DungeonLeadTriggers.h"
#include "DungeonLead/DungeonTestBotPool.h"
#include "DungeonLead/DungeonThreatMgr.h"
#include "DungeonLeadAccess.h"
#include "DungeonLeadConfig.h"
#include "DungeonLeadOverrides.h"
#include "HunterAiObjectContext.h"
#include "MageAiObjectContext.h"
#include "Map.h"
#include "Timer.h"
#include "ObjectAccessor.h"
#include "PaladinAiObjectContext.h"
#include "PassThroughStrategy.h"
#include "Playerbots.h"
#include "PriestAiObjectContext.h"
#include "RogueAiObjectContext.h"
#include "ScriptMgr.h"
#include "ShamanAiObjectContext.h"
#include "WarlockAiObjectContext.h"
#include "WarriorAiObjectContext.h"

namespace
{
    // The startdungeon/stopdungeon chat shortcuts as the module's OWN always-on strategy, so
    // nothing in mod-playerbots' "chat" strategy needs editing. PassThroughStrategy (same base
    // "chat" uses) gives the default relevance=100.0f these chat-shortcut dispatches expect.
    class DungeonLeadCommandsStrategy : public PassThroughStrategy
    {
    public:
        DungeonLeadCommandsStrategy(PlayerbotAI* botAI) : PassThroughStrategy(botAI) {}

        std::string const getName() override { return "dungeon lead commands"; }

        void InitTriggers(std::vector<TriggerNode*>& triggers) override
        {
            triggers.push_back(new TriggerNode("startdungeon", {NextAction("startdungeon chat shortcut", relevance)}));
            triggers.push_back(new TriggerNode("stopdungeon", {NextAction("stopdungeon chat shortcut", relevance)}));
            triggers.push_back(new TriggerNode("canarytest", {NextAction("canarytest chat shortcut", relevance)}));
        }
    };

    class DungeonLeadStrategyContext : public NamedObjectContext<Strategy>
    {
    public:
        DungeonLeadStrategyContext()
        {
            creators["dungeon lead"] = &dungeon_lead;
            creators["dungeon lead pull"] = &dungeon_lead_pull;
            creators["dungeon lead commands"] = &dungeon_lead_commands;
            creators["dungeon lead run back"] = &dungeon_lead_run_back;
            creators["dungeon lead dodge"] = &dungeon_lead_dodge;
            creators["dungeon lead fight"] = &dungeon_lead_fight;
            creators["dungeon lead cc"] = &dungeon_lead_cc;
            creators["dungeon lead cc hold"] = &dungeon_lead_cc_hold;
            creators["dungeon lead interrupt"] = &dungeon_lead_interrupt;
            creators["dungeon lead pet"] = &dungeon_lead_pet;
        }

    private:
        static Strategy* dungeon_lead(PlayerbotAI* botAI) { return new DungeonLeadStrategy(botAI); }
        static Strategy* dungeon_lead_pull(PlayerbotAI* botAI) { return new DungeonLeadPullStrategy(botAI); }
        static Strategy* dungeon_lead_commands(PlayerbotAI* botAI) { return new DungeonLeadCommandsStrategy(botAI); }
        static Strategy* dungeon_lead_run_back(PlayerbotAI* botAI) { return new DungeonLeadRunBackStrategy(botAI); }
        static Strategy* dungeon_lead_fight(PlayerbotAI* botAI) { return new DungeonLeadFightStrategy(botAI); }
        static Strategy* dungeon_lead_dodge(PlayerbotAI* botAI) { return new DungeonLeadConeDodgeStrategy(botAI); }
        static Strategy* dungeon_lead_cc(PlayerbotAI* botAI) { return new DungeonLeadCcStrategy(botAI); }
        static Strategy* dungeon_lead_cc_hold(PlayerbotAI* botAI) { return new DungeonLeadCcHoldStrategy(botAI); }
        static Strategy* dungeon_lead_interrupt(PlayerbotAI* botAI) { return new DungeonLeadInterruptStrategy(botAI); }
        static Strategy* dungeon_lead_pet(PlayerbotAI* botAI) { return new DungeonLeadPetStrategy(botAI); }
    };

    class DungeonLeadTriggerContext : public NamedObjectContext<Trigger>
    {
    public:
        DungeonLeadTriggerContext()
        {
            creators["dungeon lead idle"] = &idle;
            creators["dungeon lead boss near"] = &boss_near;
            creators["dungeon lead walks in fight"] = &walks_in_fight;
            creators["dungeon lead left instance"] = &left_instance;
            creators["startdungeon"] = &startdungeon;
            creators["stopdungeon"] = &stopdungeon;
            creators["canarytest"] = &canarytest;
            // Overwrites mod-playerbots' own "unknown dungeon" entry (registered first, during
            // its own BuildAllSharedContexts()) - see DungeonLeadOverrides.h for why.
            creators["unknown dungeon"] = &unknown_dungeon;
        }

    private:
        static Trigger* idle(PlayerbotAI* botAI) { return new DungeonLeadIdleTrigger(botAI); }
        static Trigger* walks_in_fight(PlayerbotAI* botAI) { return new DungeonLeadWalksInFightTrigger(botAI); }
        static Trigger* boss_near(PlayerbotAI* botAI) { return new DungeonLeadBossNearTrigger(botAI); }
        static Trigger* left_instance(PlayerbotAI* botAI) { return new DungeonLeadLeftInstanceTrigger(botAI); }
        static Trigger* startdungeon(PlayerbotAI* botAI) { return new ChatCommandTrigger(botAI, "startdungeon"); }
        static Trigger* stopdungeon(PlayerbotAI* botAI) { return new ChatCommandTrigger(botAI, "stopdungeon"); }
        static Trigger* canarytest(PlayerbotAI* botAI) { return new ChatCommandTrigger(botAI, "canarytest"); }
        static Trigger* unknown_dungeon(PlayerbotAI* botAI) { return new DungeonLeadAwareUnknownDungeonTrigger(botAI); }
    };

    class DungeonLeadValueContext : public NamedObjectContext<UntypedValue>
    {
    public:
        DungeonLeadValueContext()
        {
            // Overwrites mod-playerbots' own "formation" entry - see DungeonLeadOverrides.h.
            creators["formation"] = &formation;
        }

    private:
        static UntypedValue* formation(PlayerbotAI* botAI) { return new DungeonLeadFormationValue(botAI); }
    };

    class DungeonLeadActionContext : public NamedObjectContext<Action>
    {
    public:
        DungeonLeadActionContext()
        {
            creators["dungeon lead next"] = &next;
            creators["dungeon lead mark"] = &mark;
            creators["dungeon lead cc watch"] = &cc_watch;
            creators["dungeon lead cut walk"] = &cut_walk;
            creators["dungeon lead stop"] = &stop;
            creators["dungeon lead cone dodge"] = &cone_dodge;
            creators["dungeon lead cc cast"] = &cc_cast;
            creators["dungeon lead interrupt cast"] = &interrupt_cast;
            creators["dungeon lead pet hold"] = &pet_hold;
            creators["startdungeon chat shortcut"] = &startdungeon;
            creators["stopdungeon chat shortcut"] = &stopdungeon;
            creators["canarytest chat shortcut"] = &canarytest;
            // Overwrites mod-playerbots' own "attack anything" entry - see DungeonLeadOverrides.h.
            creators["attack anything"] = &attack_anything;
        }

    private:
        static Action* next(PlayerbotAI* botAI) { return new DungeonLeadNextAction(botAI); }
        static Action* mark(PlayerbotAI* botAI) { return new DungeonLeadMarkAction(botAI); }
        static Action* cc_watch(PlayerbotAI* botAI) { return new DungeonLeadCcWatchAction(botAI); }
        static Action* cut_walk(PlayerbotAI* botAI) { return new DungeonLeadCutWalkAction(botAI); }
        static Action* stop(PlayerbotAI* botAI) { return new DungeonLeadStopAction(botAI); }
        static Action* cone_dodge(PlayerbotAI* botAI) { return new DungeonLeadConeDodgeAction(botAI); }
        static Action* cc_cast(PlayerbotAI* botAI) { return new DungeonLeadCcAction(botAI); }
        static Action* interrupt_cast(PlayerbotAI* botAI) { return new DungeonLeadInterruptAction(botAI); }
        static Action* pet_hold(PlayerbotAI* botAI) { return new DungeonLeadPetAction(botAI); }
        static Action* startdungeon(PlayerbotAI* botAI) { return new StartDungChatShortcutAction(botAI); }
        static Action* stopdungeon(PlayerbotAI* botAI) { return new StopDungChatShortcutAction(botAI); }
        static Action* canarytest(PlayerbotAI* botAI) { return new CanaryTestChatShortcutAction(botAI); }
        static Action* attack_anything(PlayerbotAI* botAI) { return new DungeonLeadAttackAnythingAction(botAI); }
    };

    // Every real bot is built from its class's own AiObjectContext, never the base one (see
    // DungeonLeadAccess.h's comment) - register into all 11. Each `.Add()` needs its own fresh
    // instance: SharedNamedObjectContextList's destructor deletes everything it holds.
    void RegisterEverywhere()
    {
        dl_access::BaseTriggerContexts().Add(new DungeonLeadTriggerContext());
        dl_access::BaseActionContexts().Add(new DungeonLeadActionContext());
        dl_access::BaseStrategyContexts().Add(new DungeonLeadStrategyContext());
        dl_access::BaseValueContexts().Add(new DungeonLeadValueContext());

        WarriorAiObjectContext::sharedTriggerContexts.Add(new DungeonLeadTriggerContext());
        WarriorAiObjectContext::sharedActionContexts.Add(new DungeonLeadActionContext());
        WarriorAiObjectContext::sharedStrategyContexts.Add(new DungeonLeadStrategyContext());
        WarriorAiObjectContext::sharedValueContexts.Add(new DungeonLeadValueContext());

        DruidAiObjectContext::sharedTriggerContexts.Add(new DungeonLeadTriggerContext());
        DruidAiObjectContext::sharedActionContexts.Add(new DungeonLeadActionContext());
        DruidAiObjectContext::sharedStrategyContexts.Add(new DungeonLeadStrategyContext());
        DruidAiObjectContext::sharedValueContexts.Add(new DungeonLeadValueContext());

        PriestAiObjectContext::sharedTriggerContexts.Add(new DungeonLeadTriggerContext());
        PriestAiObjectContext::sharedActionContexts.Add(new DungeonLeadActionContext());
        PriestAiObjectContext::sharedStrategyContexts.Add(new DungeonLeadStrategyContext());
        PriestAiObjectContext::sharedValueContexts.Add(new DungeonLeadValueContext());

        HunterAiObjectContext::sharedTriggerContexts.Add(new DungeonLeadTriggerContext());
        HunterAiObjectContext::sharedActionContexts.Add(new DungeonLeadActionContext());
        HunterAiObjectContext::sharedStrategyContexts.Add(new DungeonLeadStrategyContext());
        HunterAiObjectContext::sharedValueContexts.Add(new DungeonLeadValueContext());

        RogueAiObjectContext::sharedTriggerContexts.Add(new DungeonLeadTriggerContext());
        RogueAiObjectContext::sharedActionContexts.Add(new DungeonLeadActionContext());
        RogueAiObjectContext::sharedStrategyContexts.Add(new DungeonLeadStrategyContext());
        RogueAiObjectContext::sharedValueContexts.Add(new DungeonLeadValueContext());

        MageAiObjectContext::sharedTriggerContexts.Add(new DungeonLeadTriggerContext());
        MageAiObjectContext::sharedActionContexts.Add(new DungeonLeadActionContext());
        MageAiObjectContext::sharedStrategyContexts.Add(new DungeonLeadStrategyContext());
        MageAiObjectContext::sharedValueContexts.Add(new DungeonLeadValueContext());

        WarlockAiObjectContext::sharedTriggerContexts.Add(new DungeonLeadTriggerContext());
        WarlockAiObjectContext::sharedActionContexts.Add(new DungeonLeadActionContext());
        WarlockAiObjectContext::sharedStrategyContexts.Add(new DungeonLeadStrategyContext());
        WarlockAiObjectContext::sharedValueContexts.Add(new DungeonLeadValueContext());

        DKAiObjectContext::sharedTriggerContexts.Add(new DungeonLeadTriggerContext());
        DKAiObjectContext::sharedActionContexts.Add(new DungeonLeadActionContext());
        DKAiObjectContext::sharedStrategyContexts.Add(new DungeonLeadStrategyContext());
        DKAiObjectContext::sharedValueContexts.Add(new DungeonLeadValueContext());

        PaladinAiObjectContext::sharedTriggerContexts.Add(new DungeonLeadTriggerContext());
        PaladinAiObjectContext::sharedActionContexts.Add(new DungeonLeadActionContext());
        PaladinAiObjectContext::sharedStrategyContexts.Add(new DungeonLeadStrategyContext());
        PaladinAiObjectContext::sharedValueContexts.Add(new DungeonLeadValueContext());

        ShamanAiObjectContext::sharedTriggerContexts.Add(new DungeonLeadTriggerContext());
        ShamanAiObjectContext::sharedActionContexts.Add(new DungeonLeadActionContext());
        ShamanAiObjectContext::sharedStrategyContexts.Add(new DungeonLeadStrategyContext());
        ShamanAiObjectContext::sharedValueContexts.Add(new DungeonLeadValueContext());
    }

    // "dungeon lead commands" must be on every bot from the start so it can even hear
    // "startdungeon" being whispered - mirrors how mod-playerbots' own stock "chat" strategy
    // reaches every bot: appended into the default non-combat strategy strings mod-playerbots
    // itself reads (sPlayerbotAIConfig.NonCombatStrategies / RandomBotNonCombatStrategies, both
    // plain public std::string fields - no patch needed to touch them). Runs before any bot can
    // plausibly have logged in (first world tick), so every bot's default set picks it up.
    void InjectIntoDefaultStrategies()
    {
        auto append = [](std::string& strategies)
        {
            if (!strategies.empty())
                strategies += ",";
            strategies += "+dungeon lead commands";
        };
        append(sPlayerbotAIConfig.NonCombatStrategies);
        append(sPlayerbotAIConfig.RandomBotNonCombatStrategies);
    }

    // Registry probe: once, a few minutes after start (bots logged in), for one online bot of each
    // class, its own AI context must create the module's strategy and action, and resolve
    // "unknown dungeon" and "formation" to the module's overrides. Logged per class; a class with
    // no bot online is reported as not probed.
    void ProbeRegistration()
    {
        static char const* const names[] = {"", "warrior", "paladin", "hunter", "rogue", "priest", "death knight",
                                            "shaman", "mage", "warlock", "", "druid"};
        bool probed[12] = {};
        uint32 ok = 0, failed = 0;
        for (auto const& kv : ObjectAccessor::GetPlayers())
        {
            Player* p = kv.second;
            uint8 const cls = p ? p->getClass() : 0;
            if (!p || cls >= 12 || !names[cls][0] || probed[cls])
                continue;
            PlayerbotAI* ai = GET_PLAYERBOT_AI(p);
            AiObjectContext* ctx = ai ? ai->GetAiObjectContext() : nullptr;
            if (!ctx)
                continue;
            probed[cls] = true;
            // the leader's own pull (DungeonLeadOverrides.h): its own line, as it is no reason to fail the others
            if (!dynamic_cast<DungeonLeadAttackAnythingAction*>(ctx->GetAction("attack anything")))
                LOG_ERROR("playerbots", "[DungeonLead] registration probe {} ({}): attack_anything_override=0",
                          names[cls], p->GetName());
            bool const strategy = ctx->GetStrategy("dungeon lead") != nullptr;
            bool const action = ctx->GetAction("dungeon lead next") != nullptr;
            bool const trigger = dynamic_cast<DungeonLeadAwareUnknownDungeonTrigger*>(ctx->GetTrigger("unknown dungeon"));
            bool const formation = dynamic_cast<DungeonLeadFormationValue*>(ctx->GetUntypedValue("formation"));
            // the strategy the session keeps on in combat (DungeonLeadKernel::SessionKeepsAvoidAoe)
            bool const avoidAoe = !DungeonLeadKernel::SessionKeepsAvoidAoe(sDungeonLeadConfig.dungeonLeadAvoidAoe,
                                                                          sPlayerbotAIConfig.AutoAvoidAoe) ||
                                  ctx->GetStrategy("avoid aoe") != nullptr;
            // the cone dodge strategy and its action, when the switch is on
            bool const dodge = !sDungeonLeadConfig.dungeonLeadConeDodge ||
                               (ctx->GetStrategy("dungeon lead dodge") != nullptr &&
                                ctx->GetAction("dungeon lead cone dodge") != nullptr);
            // the crowd control, hold and interrupt strategies and the action each of them runs, when their switches are on
            bool const ccStrategies =
                (!sDungeonLeadConfig.dungeonLeadCcOpen ||
                 (ctx->GetStrategy("dungeon lead cc") != nullptr && ctx->GetAction("dungeon lead cc cast") != nullptr)) &&
                (!sDungeonLeadConfig.dungeonLeadCcHold || ctx->GetStrategy("dungeon lead cc hold") != nullptr) &&
                (!sDungeonLeadConfig.dungeonLeadInterrupts ||
                 (ctx->GetStrategy("dungeon lead interrupt") != nullptr && ctx->GetAction("dungeon lead interrupt cast") != nullptr)) &&
                (!sDungeonLeadConfig.dungeonLeadPetHold ||
                 (ctx->GetStrategy("dungeon lead pet") != nullptr && ctx->GetAction("dungeon lead pet hold") != nullptr));
            // the holds of the damage dealers (a name that is not there would be left out of the session's set without a word)
            bool const fight = (!sDungeonLeadConfig.dungeonLeadThreatHold && !sDungeonLeadConfig.dungeonLeadMeleeStand) ||
                               ctx->GetStrategy("dungeon lead fight") != nullptr;
            bool const all = strategy && action && trigger && formation && avoidAoe && dodge && ccStrategies && fight;
            (all ? ok : failed)++;
            if (all)
                LOG_INFO("playerbots", "[DungeonLead] registration probe {} ({}): ok", names[cls], p->GetName());
            else
                LOG_ERROR("playerbots", "[DungeonLead] registration probe {} ({}): strategy={} action={} "
                          "unknown_dungeon_override={} formation_override={} avoid_aoe={} cone_dodge={} cc_strategies={} fight_holds={}",
                          names[cls], p->GetName(), strategy, action, trigger, formation, avoidAoe, dodge, ccStrategies, fight);
        }
        std::string missing;
        for (uint8 c = 1; c < 12; ++c)
            if (names[c][0] && !probed[c])
                missing += (missing.empty() ? "" : ", ") + std::string(names[c]);
        LOG_INFO("playerbots", "[DungeonLead] registration probe: {} class(es) ok, {} failed, not probed (no bot "
                 "online): {}", ok, failed, missing.empty() ? "none" : missing);
    }

    // Registers on the first world tick - guaranteed to run after mod-playerbots' own
    // AiObjectContext::BuildAllSharedContexts() (and PlayerbotAIConfig::Initialize(), which is
    // what InjectIntoDefaultStrategies() depends on) have already run, with no module-load-order
    // race to get right.
    class DungeonLeadWorldScript : public WorldScript
    {
    public:
        DungeonLeadWorldScript()
            : WorldScript("DungeonLeadWorldScript", {WORLDHOOK_ON_UPDATE, WORLDHOOK_ON_SHUTDOWN})
        {
        }

        void OnShutdown() override { DungeonLead::FlushTelemetry(/*force*/ true); }

        void OnUpdate(uint32 /*diff*/) override
        {
            static bool registered = false;
            if (!registered)
            {
                registered = true;
                LOG_INFO("playerbots", "[DungeonLead] module loaded, world tick reached - registering...");
                DungeonLead::StartTelemetry();
                RegisterEverywhere();
                InjectIntoDefaultStrategies();
                // Route/config/mmap digests once, here on the world thread, not on the first event
                // an AI tick records.
                DungeonLead::Context();
                // The threat table is read here, once, not on the first fight that asks for it.
                DungeonThreatMgr::instance().Rows();
                LOG_INFO("playerbots",
                         "[DungeonLead] registered into base + 10 per-class contexts, "
                         "'dungeon lead commands' added to default non-combat strategies");
            }

            static uint32 const firstTick = getMSTime();
            static bool probeDone = false;
            if (!probeDone && GetMSTimeDiffToNow(firstTick) >= 3 * MINUTE * IN_MILLISECONDS)
            {
                probeDone = true;
                ProbeRegistration();
            }

            // Requests heard in bots' AI ticks and logouts of leaders first: a session changes in
            // this thread only.
            DungeonLead::RunDeferredRequests();
            // Words the session's player said in party chat since the last tick.
            DungeonLead::RunPartyChat();
            // Per-tick session reconciliation from the module's own world hook.
            DungeonLead::GuardActiveSessions();
            // Bots that are under the water too long are put on dry ground (a flag check while off).
            DungeonLead::DrownGuardTick();
            DungeonLead::SweepOrphanStrategies();
            DungeonLead::CanaryTick();
            DungeonLead::QueueStartTick();
            DungeonLead::QueueFillTick();
            DungeonLead::SimPlayersTick();
            DungeonLead::TestBotPoolTick();
            DungeonLead::ScanTick();
            DungeonLead::ValidationTick();
            DungeonLead::FlushConeDodgeEvents();
            DungeonLead::FlushTelemetry();
        }
    };

    // DungeonRouteMgr::killedByInstance is per-instance "already killed" memory. AllMapScript's
    // OnDestroyMap fires for every map/instance the core tears down, which is exactly when that
    // instance's kill memory can never be read again.
    // A living bot of an active session must not be moved out of the dungeon mid-run by another
    // system - see DungeonLead::AllowTeleport.
    class DungeonLeadPlayerScript : public PlayerScript
    {
    public:
        DungeonLeadPlayerScript()
            : PlayerScript("DungeonLeadPlayerScript", {PLAYERHOOK_ON_BEFORE_TELEPORT, PLAYERHOOK_ON_LOGOUT,
                                                       PLAYERHOOK_CAN_PLAYER_USE_GROUP_CHAT})
        {
        }

        using PlayerScript::OnPlayerCanUseChat;  // keep the base overloads visible

        // Party chat of a real player, or of a bot character that sends it as a chat packet: a word
        // of the module is queued for the world thread. The message is never vetoed.
        bool OnPlayerCanUseChat(Player* player, uint32 type, uint32 lang, std::string& msg, Group* group) override
        {
            DungeonLead::NotePartyChat(player, type, lang, msg, group);
            return true;
        }

        // A leader that logs out ends its session (any thread: the close-out runs in the world update).
        void OnPlayerLogout(Player* player) override { DungeonLead::OnPlayerLogout(player); }

        bool OnPlayerBeforeTeleport(Player* player, uint32 mapid, float x, float y, float z, float /*orientation*/,
                                    uint32 options, Unit* /*target*/) override
        {
            return DungeonLead::AllowTeleport(player, mapid, x, y, z, options);
        }
    };

    // The core's evade and engagement hooks: a hostile creature of a dungeon went into evade mode, or was
    // engaged by a player (or a player's pet). Only noted here (any map's update thread); the session
    // reads them in the guard pass (DungeonLead::ObserveEvades, ObserveFirstHits). The engagement hook
    // (Creature::AtEngage) runs once per creature engagement, not per hit, so it is cheap.
    class DungeonLeadUnitScript : public UnitScript
    {
    public:
        DungeonLeadUnitScript()
            : UnitScript("DungeonLeadUnitScript", true,
                         {UNITHOOK_ON_UNIT_ENTER_EVADE_MODE, UNITHOOK_ON_UNIT_ENTER_COMBAT, UNITHOOK_ON_DAMAGE,
                          UNITHOOK_MODIFY_SPELL_DAMAGE_TAKEN, UNITHOOK_MODIFY_PERIODIC_DAMAGE_AURAS_TICK,
                          UNITHOOK_MODIFY_MELEE_DAMAGE, UNITHOOK_ON_AURA_REMOVE})
        {
        }

        // Who broke a hold of the crowd control orders (DungeonHoldBreak): each returns at once for a unit that is not watched.
        void OnDamage(Unit* attacker, Unit* victim, uint32& /*damage*/) override
        {
            DungeonLead::HoldBreak::OnDamage(attacker, victim);
        }

        void ModifySpellDamageTaken(Unit* target, Unit* attacker, int32& /*damage*/, SpellInfo const* spellInfo) override
        {
            DungeonLead::HoldBreak::OnSpellDamage(target, attacker, spellInfo ? spellInfo->Id : 0);
        }

        void ModifyPeriodicDamageAurasTick(Unit* target, Unit* attacker, uint32& /*damage*/, SpellInfo const* spellInfo) override
        {
            DungeonLead::HoldBreak::OnSpellDamage(target, attacker, spellInfo ? spellInfo->Id : 0);
        }

        void ModifyMeleeDamage(Unit* target, Unit* attacker, uint32& /*damage*/) override
        {
            DungeonLead::HoldBreak::OnSpellDamage(target, attacker, 0);
        }

        void OnAuraRemove(Unit* /*unit*/, AuraApplication* aurApp, AuraRemoveMode mode) override
        {
            DungeonLead::HoldBreak::OnAuraRemove(aurApp, mode);
        }

        void OnUnitEnterCombat(Unit* unit, Unit* victim) override
        {
            if (unit)
                DungeonLead::NoteCreatureEngaged(unit->ToCreature(), victim);
        }

        void OnUnitEnterEvadeMode(Unit* unit, uint8 evadeReason) override
        {
            if (unit)
                DungeonLead::NoteCreatureEvade(unit->ToCreature(), evadeReason);
        }
    };

    class DungeonLeadMapScript : public AllMapScript
    {
    public:
        DungeonLeadMapScript() : AllMapScript("DungeonLeadMapScript", {ALLMAPHOOK_ON_DESTROY_MAP}) {}

        void OnDestroyMap(Map* map) override
        {
            if (map)
                sDungeonRouteMgr.ClearInstance(map->GetInstanceId());
        }
    };

}  // namespace

void AddDungeonLeadScripts()
{
    new DungeonLeadWorldScript();
    new DungeonLeadMapScript();
    new DungeonLeadPlayerScript();
    new DungeonLeadUnitScript();
    DungeonLead::AddConeDodgeScripts();
    DungeonLead::AddEnemyCastScripts();
}
