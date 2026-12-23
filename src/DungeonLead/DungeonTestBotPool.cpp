/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#include "DungeonTestBotPool.h"
#include "DungeonQueueFillLive.h"
#include "AiFactory.h"
#include "DBCStores.h"
#include "DungeonSimPlayer.h"
#include "LFGMgr.h"
#include "DungeonLeadActions.h"
#include "DungeonLeadCanary.h"
#include "DungeonLeadConfig.h"
#include "DungeonScan.h"

#include "CharacterCache.h"
#include "DatabaseEnv.h"
#include "DisableMgr.h"
#include "DungeonGearBand.h"
#include "DungeonLeadKernels.h"
#include "Group.h"
#include "GroupMgr.h"
#include "InstanceSaveMgr.h"
#include "Log.h"
#include "MapMgr.h"
#include "ObjectAccessor.h"
#include "PlayerbotAIConfig.h"
#include "PlayerbotFactory.h"
#include "PlayerbotRepository.h"
// Since the playerbots database moved from the core fork into mod-playerbots, DatabaseEnv.h no
// longer brings in PlayerbotsDatabase; older trees still ship it there.
#if __has_include("PlayerbotsDatabase.h")
#include "PlayerbotsDatabase.h"
#endif
#include "Playerbots.h"
#include "RandomPlayerbotMgr.h"
#include "Timer.h"

// the kernel mirrors two dungeon finder types; keep them tied to the core enum
static_assert(DungeonLeadKernel::kLfgTypeDungeon == uint32(lfg::LFG_TYPE_DUNGEON) &&
                  DungeonLeadKernel::kLfgTypeHeroic == uint32(lfg::LFG_TYPE_HEROIC),
              "dungeon finder types differ from the core");

#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <vector>

namespace
{
    struct TestBotLease
    {
        ObjectGuid guid;
        std::string name;
        DungeonLead::TestBotRole role;
        uint8 classId;         // authoritative for Dps; redundant with role for Tank/Healer
        DungeonLead::TestBotLeaseState state;
        uint32 stateTs;        // getMSTime() of the last state transition - for the login timeout
        uint32 targetLevel;
        uint32 accountId = 0;  // an AddClass account owns ~10 characters (one per
                                // class), and AzerothCore's AccountInstancesPerHour throttle
                                // is counted per ACCOUNT - acquiring several characters that
                                // share an account concentrates instance-entry load onto that
                                // one account's budget. AcquireBot() prefers a candidate whose
                                // account isn't already represented among active leases.

        // A cross-map TeleportTo() is asynchronous and can fail to land, e.g. when AzerothCore's
        // AccountInstancesPerHour throttle (worldserver.conf, default 5) silently refuses entry
        // (MapMgr::PlayerCannotEnter -> Player::CheckInstanceCount) once an account has opened that
        // many *distinct* instances in the last hour - which many test runs against the same small
        // AddClass account pool easily do. Raise that limit for test campaigns. The bounded retry
        // here is defense-in-depth for a genuine transient teleport failure.
        uint32 entryMapId = 0;
        float entryX = 0.f, entryY = 0.f, entryZ = 0.f;
        uint8 teleportRetries = 0;

        // Who this bot has to follow into the dungeon, empty for the leader itself.
        //
        // Teleporting the whole party in one loop can put every member in its OWN instance of the
        // same map. TeleportTo() takes no instance id (only a newInstance bool), so the instance a
        // player lands in is decided by the group's instance binding - and that binding does not
        // exist until the first member has actually entered.
        //
        // So the leader goes in alone, and everyone else waits here until it has genuinely landed
        // (TestBotPoolTick below); by then the binding exists and they follow it into the same
        // instance. Arrival is checked by instance, not only by map id (see the straggler check).
        ObjectGuid entryFollowLeader;

        // Set while this bot still has to LEAVE the dungeon before it can enter the right copy of
        // it. TeleportTo() into the map a player is already standing on does not move them between
        // instances - AzerothCore treats it as movement within the map, which is why LFGMgr passes
        // newInstance=(mapid == player->GetMapId()). So anyone already inside is sent out via
        // TeleportToEntryPoint() first, and only enters once they are genuinely on another map.
        bool entryNeedsExit = false;
        TeamId team = TEAM_NEUTRAL;  // from the race; a test party is one faction (AcquireBot)
        // A seat of the party set (DungeonLeadKernel::PartySeats): the spec is the seat's own
        // (specNo, kKeepSpec = the randomizer's), not the rule of the single legacy party, and a
        // tank is only used with a ranged pull tool.
        bool partySeat = false;
        int specNo = DungeonLeadKernel::kKeepSpec;
        // The pool made this bot immune to creatures while it waits for a party (CalmIdleBot). Only
        // a flag the pool set is ever taken off again, and always before the bot goes anywhere.
        bool calmed = false;
        // Taken for the solo queue fill (DungeonQueueFillLive.h): no validation party and no canary party may take it.
        bool reserved = false;
        // Handed to the dungeon finder by the queue fill (TakeTestBotForQueue): it stays calm and alive in its place
        // until the finder has put it in a group, as an idle bot does.
        bool takenForQueue = false;
    };

    // Session-scoped, in-memory - resets on restart, same as every other Dungeon Lead session
    // state. Console-command handlers and TestBotPoolTick() both run on the world thread (as do
    // CanaryTick()/GuardActiveSessions()), so no locking beyond that shared assumption.
    std::vector<TestBotLease> g_leases;

    char const* RoleName(DungeonLead::TestBotRole role)
    {
        switch (role)
        {
            case DungeonLead::TestBotRole::Tank:   return "Tank";
            case DungeonLead::TestBotRole::Healer: return "Healer";
            case DungeonLead::TestBotRole::Dps:    return "Dps";
        }
        return "?";
    }

    char const* StateName(DungeonLead::TestBotLeaseState state)
    {
        switch (state)
        {
            case DungeonLead::TestBotLeaseState::LoggingIn: return "LoggingIn";
            case DungeonLead::TestBotLeaseState::Preparing: return "Preparing";
            case DungeonLead::TestBotLeaseState::Ready:     return "Ready";
            case DungeonLead::TestBotLeaseState::Leased:    return "Leased";
            case DungeonLead::TestBotLeaseState::Failed:    return "Failed";
        }
        return "?";
    }

    // Class + InitTalentsBySpecNo() specNo for Tank/Healer. Derived from LfgJoinAction::GetRoles()
    // (LfgActions.cpp), which documents the spec-tab-index <-> role mapping; InitTalentsBySpecNo()'s
    // specNo uses the same tab-index convention (both index by real TalentTab.dbc tab order).
    // Not blindly trusted: VerifyReady() re-checks with the same PlayerbotAI::IsTank/IsHeal logic
    // the rest of Dungeon Lead uses, so a wrong mapping surfaces as Failed, never as a
    // silently-wrong "Ready" bot.
    struct RoleClassSpec { uint8 cls; uint32 specNo; };
    RoleClassSpec ClassSpecFor(DungeonLead::TestBotRole role)
    {
        if (role == DungeonLead::TestBotRole::Tank)
            return {CLASS_WARRIOR, 2};  // Protection
        return {CLASS_PRIEST, 1};       // Holy
    }

    // Known low-rank CC spell to check for, per class, when that class is requested as a Dps test
    // bot: verify the actual capability rather than assuming a talent tree implies it. Only
    // Mage/Polymorph is verified so far: it's a baseline class spell learned via InitClassSpells()
    // regardless of spec/talents, unlike e.g. Warlock Banish or Druid Cyclone, which would need a
    // specific spec forced first.
    uint32 CcSpellFor(uint8 classId)
    {
        return classId == CLASS_MAGE ? 118 /*Polymorph (rank 1)*/ : 0;
    }

    // What PlayerbotFactory::Randomize() does after it has chosen a spec, once more for a spec set
    // afterwards, in the same order. The strategies come first: the factory scores gear, enchants
    // and gems for the role the bot's strategies name (IsTank/IsHeal without bySpec), and until the
    // reset those are the ones of the spec it was rolled with. Then the trainer ranks of the spec's
    // own spells, gear for the spec, the enchants and gems on it (new gear comes without them), and
    // the consumables and glyphs that depend on the spec.
    void FitOutForSpec(PlayerbotFactory& factory, Player* bot)
    {
        if (PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot))
        {
            PlayerbotRepository::instance().Reset(botAI);
            botAI->ResetStrategies(false);
        }
        factory.InitAvailableSpells();
        factory.InitSpecialSpells();
        factory.InitEquipment(false, false);
        factory.InitAmmo();
        // a shaman's totems are items unless a totem relic is worn (InitReagents), and the new gear
        // may have changed the relic
        if (bot->getClass() == CLASS_SHAMAN)
            factory.InitReagents();
        if (bot->GetLevel() >= sPlayerbotAIConfig.MinEnchantingBotLevel)
            factory.ApplyEnchantAndGemsNew();
        factory.InitConsumables();
        factory.InitGlyphs();
    }

    // Death Grip (49576) is in no trainer table and no quest reward of the server's data: a death knight
    // that the factory made would not know the pull of its own class. The one spell the test tool
    // gives a class (the factory teaches every other spell of the pull tools: Icy Touch, Hand of
    // Reckoning and Faerie Fire (Feral) from the trainers, the shoot spells with the weapon skills).
    constexpr uint32 kDeathGrip = 49576;
    constexpr uint32 kBearForm = 5487;
    constexpr uint32 kCatForm = 768;
    constexpr uint32 kThickHide = 16931;  // rank 3, the aura of Thick Hide 3/3

    // The ranged pull tool of a tank, mod-playerbots' "pull" of its class (Ai/Class/*/Strategy/
    // *PullStrategy.cpp): a warrior a ranged weapon with its ammunition (or Heroic Throw at 80), a
    // paladin Hand of Reckoning (Avenger's Shield from its talent row is the first choice where known),
    // a druid Faerie Fire (Feral) (Growl below level 18), a death knight Death Grip. Empty when the tank has
    // it, else what is missing.
    std::string PullToolMissing(Player* bot, PlayerbotAI* botAI)
    {
        switch (bot->getClass())
        {
            case CLASS_WARRIOR:
            {
                Item const* ranged = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_RANGED);
                if (!ranged)
                    return "a ranged weapon";
                ItemTemplate const* proto = ranged->GetTemplate();
                if (proto && proto->SubClass != ITEM_SUBCLASS_WEAPON_THROWN && !bot->GetUInt32Value(PLAYER_AMMO_ID))
                    return "ammunition";
                return std::string();
            }
            case CLASS_PALADIN:
                return botAI->HasSpell("hand of reckoning") ? std::string() : "Hand of Reckoning";
            case CLASS_DRUID:
                // Faerie Fire (Feral) from level 18; below it the bear has Growl (the controller sends it in with
                // the attack order, DungeonLeadKernel::BearPullsByAttack) - and both need a bear form
                if (!bot->HasSpell(kBearForm))
                    return "Bear Form";
                if (botAI->HasSpell("faerie fire (feral)"))
                    return std::string();
                return bot->GetLevel() < 18 && botAI->HasSpell("growl") ? std::string() : "Faerie Fire (Feral)";
            case CLASS_DEATH_KNIGHT:
                return botAI->HasSpell("death grip") ? std::string() : "Death Grip";
            default:
                return "a pull tool of its class";
        }
    }

    // What mod-playerbots' pull of a tank's class can cast, as the log line of a prepared tank: the spells
    // its PullStrategy asks CanCastSpell for, known or not (the strategy takes the first it can cast).
    std::string PullToolReport(Player* bot, PlayerbotAI* botAI)
    {
        std::vector<char const*> names;
        switch (bot->getClass())
        {
            case CLASS_WARRIOR:
                names = {"heroic throw", "shoot bow", "shoot gun", "shoot crossbow", "throw"};
                break;
            case CLASS_PALADIN:
                names = {"avenger's shield", "hand of reckoning", "judgement"};
                break;
            case CLASS_DRUID:
                names = {"faerie fire (feral)", "faerie fire", "growl", "bear form", "dire bear form"};
                break;
            case CLASS_DEATH_KNIGHT:
                names = {"death grip", "icy touch", "dark command"};
                break;
            default:
                break;
        }
        std::string out;
        for (char const* name : names)
            out += std::string(out.empty() ? "" : ", ") + name + "=" + (botAI->HasSpell(name) ? "known" : "no");
        if (bot->getClass() == CLASS_WARRIOR)
            if (Item const* ranged = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_RANGED))
                out += ", ranged weapon " + std::to_string(ranged->GetEntry()) + " (subclass " +
                       std::to_string(ranged->GetTemplate() ? ranged->GetTemplate()->SubClass : 0) + "), ammunition " +
                       std::to_string(bot->GetUInt32Value(PLAYER_AMMO_ID));
        return out;
    }

    // ValidationGearBands: the gear of a test bot is what a party of its tier level could really have (the band file,
    // tools/gen_gear_bands.py), not the randomizer's. The randomizer has done its work for the spells, the talents and
    // the skills; its equipment comes off and the outfit of the bot's class and role at the tier goes on: from the
    // tier's rows, each item where the core lets the bot equip it. No enchants and no gems: a character of these levels
    // has none. The ammunition of a ranged weapon is the factory's. A bot with no band for its tier keeps the gear it has
    // (the fit check says so at the run start).
    void ApplyGearBand(Player* bot, PlayerbotFactory& factory, TestBotLease const& lease)
    {
        DungeonLeadKernel::GearBands const& bands = sDungeonLeadConfig.dungeonLeadGearBands;
        uint32 const tier = lease.targetLevel;
        if (!bands.Tier(tier))
        {
            LOG_ERROR("playerbots.dungeonlead", "[DungeonLead][TestBotPool] {}: the gear band file has no band for level {} "
                      "- its gear stays the randomizer's", lease.name, tier);
            return;
        }
        bool const tanking = bot->getClass() == CLASS_DRUID
                                 ? DungeonLeadKernel::DruidBears(bot->HasSpell(kCatForm), bot->HasAura(kThickHide))
                                           && AiFactory::GetPlayerSpecTab(bot) == 1
                                 : PlayerbotAI::IsTank(bot, /*bySpec*/ true);
        DungeonLeadKernel::BandRole const role = DungeonLeadKernel::BandRoleFor(
            bot->getClass(), AiFactory::GetPlayerSpecTab(bot), tanking, PlayerbotAI::IsHeal(bot, /*bySpec*/ true));
        std::vector<DungeonLeadKernel::OutfitPiece> const outfit =
            DungeonLeadKernel::OutfitFor(bands, bot->getClass(), role, tier, bot->GetLevel());
        if (outfit.empty())
        {
            LOG_ERROR("playerbots.dungeonlead", "[DungeonLead][TestBotPool] {}: no outfit for class {} as {} at level {} - its "
                      "gear stays the randomizer's", lease.name, bot->getClass(), DungeonLeadKernel::BandRoleName(role), tier);
            return;
        }
        PlayerbotFactory::DestroyEquippedGear(bot);
        uint32 worn = 0;
        std::string refused;
        for (DungeonLeadKernel::OutfitPiece const& piece : outfit)
        {
            uint16 dest = 0;
            InventoryResult const res = bot->CanEquipNewItem(uint8(piece.slot), dest, piece.item, false);
            if (res != EQUIP_ERR_OK)
            {
                refused += " " + std::to_string(piece.item) + "(" + std::to_string(uint32(res)) + ")";
                continue;
            }
            if (bot->EquipNewItem(dest, piece.item, true))
                ++worn;
        }
        // an off hand the main hand rules out (two hands, or a class that cannot dual wield) comes off into the bags: it
        // is destroyed there, so that the bot's upgrade logic cannot put it back on
        Item const* const offhand = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_OFFHAND);
        uint32 const offhandEntry = offhand ? offhand->GetEntry() : 0;
        bot->AutoUnequipOffhandIfNeed();
        if (offhandEntry && !bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_OFFHAND))
        {
            bot->DestroyItemCount(offhandEntry, 1, true);
            refused += " " + std::to_string(offhandEntry) + "(off hand removed)";
            if (worn)
                --worn;
        }
        factory.InitAmmo();
        if (bot->getClass() == CLASS_SHAMAN)
            factory.InitReagents();
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead][TestBotPool] {} geared from the band: class {} as {} at level {}, "
                 "{} of {} items worn{}", lease.name, bot->getClass(), DungeonLeadKernel::BandRoleName(role), tier, worn,
                 outfit.size(), refused.empty() ? std::string() : ", refused:" + refused);
    }

    // Deterministic profile prep. Reuses PlayerbotFactory::Randomize() for the proven level/
    // skills/spells/quests/equipment pipeline (see PlayerbotFactory.cpp) rather than
    // re-implementing its dozens of sub-steps. A seat of the party set (DungeonLeadKernel::
    // PartySeats) names its spec: it is set unless the randomizer rolled it, and the bot is fitted
    // out for it (FitOutForSpec). Without a party set, for Tank/Healer it overrides just the one piece
    // that needs to be deterministic instead of random (the talent spec) and fits the bot out once more
    // (FitOutForSpec) so spells, gear, enchants and glyphs match the FINAL spec. For Dps, keeps
    // Randomize()'s spec when it is a damage spec; one that tanks or heals (a Protection warrior, a
    // Holy priest) is replaced by a damage spec of the class (DpsSpecNoFor) unless ValidationDpsSpec
    // is 0, which leaves the randomizer's choice as it was.
    void PrepareProfile(Player* bot, TestBotLease const& lease)
    {
        DungeonLead::TestBotRole const role = lease.role;
        PlayerbotFactory factory(bot, lease.targetLevel);
        // The randomizer takes every spell and aura off the bot, those of its talents too, but with
        // Playerbots.EquipAndSpecPersistence it leaves the talents themselves: a bot that had some from an earlier
        // lease kept them as spent points that did nothing.
        bot->resetTalents(true);
        factory.Randomize(false);

        if (lease.partySeat)
        {
            // a Feral druid is a bear by what AiFactory makes of it, not by IsTank (which needs the form or Thick Hide)
            bool const tanking = bot->getClass() == CLASS_DRUID
                                     ? DungeonLeadKernel::DruidBears(bot->HasSpell(kCatForm), bot->HasAura(kThickHide))
                                     : PlayerbotAI::IsTank(bot, /*bySpec*/ true);
            if (lease.specNo != DungeonLeadKernel::kKeepSpec &&
                !DungeonLeadKernel::SeatSpecMet(bot->getClass(), lease.specNo, AiFactory::GetPlayerSpecTab(bot), tanking))
            {
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead][TestBotPool] {} seat ({}): spec set to premade {}",
                         bot->GetName(), RoleName(role), lease.specNo);
                std::string const link = bot->getClass() == CLASS_DRUID && lease.specNo == 1
                                             ? DungeonLeadKernel::BearTalentLink(bot->GetLevel())
                                             : std::string();
                if (!link.empty())
                    // level 20 and 21: the premade build has no Thick Hide 3/3 yet, and without it the bear is a cat
                    PlayerbotFactory::InitTalentsByParsedSpecLink(
                        bot, PlayerbotAIConfig::ParseTempTalentsOrder(bot->getClass(), link), /*reset*/ true);
                else
                    PlayerbotFactory::InitTalentsBySpecNo(bot, lease.specNo, /*reset*/ true);
                FitOutForSpec(factory, bot);
            }
            if (bot->getClass() == CLASS_DEATH_KNIGHT && !bot->HasSpell(kDeathGrip))
                bot->learnSpell(kDeathGrip, false);
        }
        else if (role != DungeonLead::TestBotRole::Dps)
        {
            RoleClassSpec const rc = ClassSpecFor(role);
            PlayerbotFactory::InitTalentsBySpecNo(bot, rc.specNo, /*reset*/ true);
            FitOutForSpec(factory, bot);
        }
        else if (sDungeonLeadConfig.dungeonLeadValidationDpsSpec)
        {
            int const specNo = DungeonLeadKernel::DpsSpecNoFor(bot->getClass(), AiFactory::GetPlayerSpecTab(bot),
                                                               PlayerbotAI::IsTank(bot, /*bySpec*/ true));
            if (specNo != DungeonLeadKernel::kKeepSpec)
            {
                LOG_INFO("playerbots.dungeonlead", "[DungeonLead][TestBotPool] {} dps slot: spec set to premade {}",
                         bot->GetName(), specNo);
                PlayerbotFactory::InitTalentsBySpecNo(bot, specNo, /*reset*/ true);
                FitOutForSpec(factory, bot);
            }
        }

        if (sDungeonLeadConfig.dungeonLeadValidationGearBands)
            ApplyGearBand(bot, factory, lease);

        if (PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot))
        {
            PlayerbotRepository::instance().Reset(botAI);
            botAI->ResetStrategies(false);
        }

        if (bot->isDead())
            bot->ResurrectPlayer(1.0f, false);
        bot->SetFullHealth();
        if (bot->getPowerType() == POWER_MANA)
            bot->SetPower(POWER_MANA, bot->GetMaxPower(POWER_MANA));
    }

    // A seat of the party set (DungeonLeadKernel::PartySeats), judged by its own spec: a tank is a tank and a
    // healer a healer by its talents (as below), a damage dealer with a named spec has that spec's talent tab
    // and neither role, and every tank has its ranged pull tool. A seat that keeps the randomizer's spec
    // (hunter, mage, rogue, warlock) is judged as a damage dealer of the legacy party is.
    bool VerifySeatReady(Player* bot, PlayerbotAI* botAI, TestBotLease const& lease)
    {
        // a bear tanks by the strategy mod-playerbots gave it (its pull is that strategy's), which is final here
        // (PrepareProfile reset the strategies last); IsTank by spec wants the form or Thick Hide
        bool const tank = bot->getClass() == CLASS_DRUID
                              ? AiFactory::GetPlayerSpecTab(bot) == 1 && botAI->HasStrategy("bear", BOT_STATE_COMBAT) &&
                                    PlayerbotAI::IsTank(bot)
                              : PlayerbotAI::IsTank(bot, /*bySpec*/ true);
        bool const healer = PlayerbotAI::IsHeal(bot, /*bySpec*/ true);
        if (lease.role == DungeonLead::TestBotRole::Tank)
        {
            std::string const missing = PullToolMissing(bot, botAI);
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead][TestBotPool] {} (tank, class {}, level {}) pull tool: {}{}",
                     bot->GetName(), bot->getClass(), bot->GetLevel(), PullToolReport(bot, botAI),
                     missing.empty() ? "" : " - MISSING");
            if (!missing.empty())
                LOG_ERROR("playerbots.dungeonlead", "[DungeonLead][TestBotPool] {} (tank, class {}) has no ranged pull tool: "
                          "{} missing", bot->GetName(), bot->getClass(), missing);
            return tank && missing.empty();
        }
        if (lease.role == DungeonLead::TestBotRole::Healer)
            return healer;
        if (lease.specNo != DungeonLeadKernel::kKeepSpec && AiFactory::GetPlayerSpecTab(bot) != uint8(lease.specNo))
            return false;
        if (!DungeonLeadKernel::DpsSpecReady(tank, healer))
            return false;
        uint32 spent = 0;
        for (auto const& [tab, points] : AiFactory::GetPlayerSpecTabs(bot))
            spent += points;
        if (lease.specNo != DungeonLeadKernel::kKeepSpec && !DungeonLeadKernel::DpsTalentsApplied(bot->GetLevel(), spent))
        {
            LOG_ERROR("playerbots.dungeonlead", "[DungeonLead][TestBotPool] {} has no talent points after the spec "
                      "change - is the premade spec link of its class set?", bot->GetName());
            return false;
        }
        uint32 const ccSpell = CcSpellFor(bot->getClass());
        return ccSpell == 0 || bot->HasSpell(ccSpell);
    }

    // Ready/Failed determination for whatever role/class was requested. Tank/Healer: IsTank()/
    // IsHeal() called with bySpec=true - NOT the default: the default (bySpec=false) checks the
    // bot's current AI *strategy* (ContainsStrategy(STRATEGY_TYPE_HEAL)), which can lag behind the
    // talent change PrepareProfile() just applied. bySpec=true checks AiFactory::GetPlayerSpecTab()
    // against the real talent tab (WARRIOR_TAB_PROTECTION=2, PRIEST_TAB_HOLY=1, matching the specNo
    // values ClassSpecFor() uses) - the same state InitTalentsBySpecNo() just set. Dps: with
    // ValidationDpsSpec the spec must be neither a tank's nor a healer's (a spec the change could
    // not set fails the bot instead of seating a second tank) and the bot must have talent points
    // (DpsTalentsApplied: a missing premade link applies nothing); and if the requested class has a
    // known CC spell (see CcSpellFor), that spell must actually be known.
    bool VerifyReady(Player* bot, TestBotLease const& lease)
    {
        DungeonLead::TestBotRole const role = lease.role;
        PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot);
        if (!botAI)
            return false;
        if (lease.partySeat)
            return VerifySeatReady(bot, botAI, lease);

        if (role == DungeonLead::TestBotRole::Tank)
            return PlayerbotAI::IsTank(bot, /*bySpec*/ true);
        if (role == DungeonLead::TestBotRole::Healer)
            return PlayerbotAI::IsHeal(bot, /*bySpec*/ true);

        if (sDungeonLeadConfig.dungeonLeadValidationDpsSpec &&
            !DungeonLeadKernel::DpsSpecReady(PlayerbotAI::IsTank(bot, /*bySpec*/ true),
                                             PlayerbotAI::IsHeal(bot, /*bySpec*/ true)))
            return false;

        // a premade spec whose link is not configured applies nothing: no points spent is a failed bot,
        // not a damage dealer (AiFactory::GetPlayerSpecTabs: the points spent in each of the three tabs)
        if (sDungeonLeadConfig.dungeonLeadValidationDpsSpec)
        {
            uint32 spent = 0;
            for (auto const& [tab, points] : AiFactory::GetPlayerSpecTabs(bot))
                spent += points;
            if (!DungeonLeadKernel::DpsTalentsApplied(bot->GetLevel(), spent))
            {
                LOG_ERROR("playerbots.dungeonlead", "[DungeonLead][TestBotPool] {} has no talent points after the spec "
                          "change - is the premade spec link of its class set?", bot->GetName());
                return false;
            }
        }

        uint32 const ccSpell = CcSpellFor(bot->getClass());
        return ccSpell == 0 || bot->HasSpell(ccSpell);
    }

    constexpr uint32 LOGIN_TIMEOUT_MS = 30000;

    // See the TestBotLease struct comment: a cross-map TeleportTo() fired from RunTestParty() is
    // fire-and-forget and can silently not land for some party members. Give it a few seconds to
    // resolve on its own before checking (same-tick checks would always fail, since no world tick
    // has actually passed), then retry a bounded number of times rather than leaving a straggler
    // stuck outside the instance for the rest of the run.
    constexpr uint32 TELEPORT_CHECK_GRACE_MS = 8000;
    constexpr uint8 TELEPORT_MAX_RETRIES = 3;

    // Session start waits until the party has actually assembled (DungeonLeadKernel::
    // DecideAssembly): everyone alive, on the dungeon map, in the tank's instance, within this
    // range of the tank. A party that never gets there is given up on, not started half-present.
    constexpr float ASSEMBLY_GATHER_RANGE = 30.0f;
    constexpr uint32 ASSEMBLY_TIMEOUT_MS = 3 * MINUTE * IN_MILLISECONDS;

    struct PendingStart
    {
        ObjectGuid tank;
        std::vector<ObjectGuid> members;  // tank included
        ObjectGuid sim;                   // the simulated player of this party (ValidationSimPlayer), if any
        uint32 mapId = 0;
        uint32 lfgId = 0;
        int difficulty = DungeonLeadKernel::kNoExpectedDifficulty;  // the dungeon difficulty lfgId stands for
        uint32 since = 0;
        ObjectGuid group;                // the party's group (RestorePartyGroup keeps every member in it)
        std::set<ObjectGuid> blockedSaid;   // members whose restoring was refused and said so already
        std::set<ObjectGuid> restoredSaid;  // members that were put back into the group once, and said so
    };
    std::vector<PendingStart> g_pendingStarts;

    // ValidationQueue: parties sent through the dungeon finder; the session starts from the queue
    // start (QueueAutoStart) once the finder has formed the group and brought it in.
    struct QueuedParty
    {
        ObjectGuid tank;
        std::vector<ObjectGuid> members;  // every bot of the party: releasing any of them ends the wait
        uint32 since = 0;
    };
    std::vector<QueuedParty> g_queuedParties;
    constexpr uint32 kQueuedPartyTimeoutMs = 5 * MINUTE * IN_MILLISECONDS;

    struct Candidate { ObjectGuid guid; std::string name; uint32 accountId; TeamId team; };

    bool IsLeased(ObjectGuid guid)
    {
        return std::any_of(g_leases.begin(), g_leases.end(), [&](TestBotLease const& l) { return l.guid == guid; });
    }

    // A pool bot that is dead is stood up where it lies: alive with full health, and its corpse, if it
    // had released, turned to bones. The core refuses a cross-map teleport of a dead character that has
    // no corpse in the target dungeon without a word (MapMgr::PlayerCannotEnter), so a party member
    // that died while it waited never arrived, however often the teleport was tried. Takes the lease,
    // so that only characters of the pool are ever touched.
    void StandUpLeasedBot(Player* bot, TestBotLease const& lease, char const* when)
    {
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead][TestBotPool] {} was dead {} - stood up", lease.name, when);
        bot->ResurrectPlayer(1.0f, false);
        bot->SpawnCorpseBones();
    }

    // A bot that waits for a party is immune to creatures: it stands where its character was left, often
    // among creatures far above its level, and they killed it before the party came. A player's attack
    // is not stopped by this, and only leased bots that are Ready and in no group are ever calmed.
    void CalmIdleBot(Player* bot, TestBotLease& lease)
    {
        bot->SetImmuneToNPC(true);
        lease.calmed = true;
        LOG_INFO("playerbots.dungeonlead", "[DungeonLead][TestBotPool] {} waits calm (immune to creatures until a party takes it)",
                 lease.name);
    }

    void UncalmBot(Player* bot, TestBotLease& lease)
    {
        if (!lease.calmed)
            return;
        bot->SetImmuneToNPC(false);
        lease.calmed = false;
    }

    // Everything a bot needs before the pool teleports it into a dungeon, the first time and at every
    // retry: alive, and attackable again.
    void PrepareForEntry(Player* bot, TestBotLease& lease, char const* when)
    {
        DungeonLeadKernel::TeleportPrep const prep = DungeonLeadKernel::PrepareForTeleport(bot->IsAlive(), lease.calmed);
        if (prep.revive)
            StandUpLeasedBot(bot, lease, when);
        if (prep.uncalm)
            UncalmBot(bot, lease);
    }

    // A bot's group for the log: its id and kind, "none" outside any group.
    std::string GroupText(Player* bot)
    {
        Group* g = bot ? bot->GetGroup() : nullptr;
        return g ? std::to_string(g->GetGUID().GetCounter()) + (g->isLFGGroup() ? " lfg" : " manual") : std::string("none");
    }

    // A group that is not the party's own to change: a slot of a player (online or not), of another bot or
    // of another party, or a battleground group. Leaving it could break a saved group or disband one of two.
    bool GroupForeign(Group* group, std::vector<ObjectGuid> const& party)
    {
        uint32 ours = 0;
        for (Group::MemberSlot const& slot : group->GetMemberSlots())
            if (std::find(party.begin(), party.end(), slot.guid) != party.end())
                ++ours;
        return DungeonLeadKernel::PartyGroupForeign(group->isBGGroup() || group->isBFGroup(),
                                                    uint32(group->GetMemberSlots().size()), ours);
    }

    // Keeps the members of a party that is still gathering in the party's own group. The core lets a
    // member follow its leader into the leader's instance only from the same group (the entry check of
    // the instance map: the member inside has to be in the entering member's group), and sends a member
    // that stands in a dungeon outside any group out of it after a minute. A bot of the pool can be in a
    // group of its own when the party is formed (the core then keeps it in that one and the party's group
    // only holds its place) or leave the group afterwards, and a group of two is gone with the next
    // leaver. Only the pool's own bots of this party are touched, one that stands in a group that is not
    // the party's own is left alone, and nothing here waits or retries: the member that is back in the group is
    // sent in by the teleport that is due anyway.
    void RestorePartyGroup(PendingStart& p)
    {
        Player* const tank = ObjectAccessor::FindConnectedPlayer(p.tank);
        if (!tank || !tank->IsInWorld() || tank->IsBeingTeleported())
            return;

        std::vector<ObjectGuid> order{p.tank};  // the tank first: it makes the group again if it is gone
        for (ObjectGuid const& guid : p.members)
            if (guid != p.tank)
                order.push_back(guid);

        for (ObjectGuid const& guid : order)
        {
            Player* const m = ObjectAccessor::FindConnectedPlayer(guid);
            if (!m || !m->IsInWorld() || m->IsBeingTeleported() || !IsLeased(guid))
                continue;

            Group* party = p.group ? sGroupMgr->GetGroupByGUID(p.group.GetCounter()) : nullptr;
            Group* const current = m->GetGroup();
            DungeonLeadKernel::PartyGroupFacts facts;
            facts.groupExists = party != nullptr;
            facts.inGroup = party && current == party;
            facts.inOtherGroup = current && current != party;
            facts.otherForeign = facts.inOtherGroup && GroupForeign(current, p.members);
            facts.slotInGroup = party && party->IsMember(guid);
            facts.groupFull = party && party->IsFull();
            facts.isTank = guid == p.tank;
            DungeonLeadKernel::PartyGroupStep const step = DungeonLeadKernel::JudgePartyGroup(facts);
            if (!step.leaveOther && step.after == DungeonLeadKernel::PartyGroupAfter::Nothing)
                continue;

            if (step.after == DungeonLeadKernel::PartyGroupAfter::Blocked)
            {
                if (p.blockedSaid.insert(guid).second)
                    LOG_WARN("playerbots.dungeonlead",
                             "[DungeonLead][TestBotPool] {} is not in the group of its party and stays out of it (group {}, party group {}, {})",
                             m->GetName(), GroupText(m), p.group ? std::to_string(p.group.GetCounter()) : std::string("none"),
                             facts.otherForeign ? "the group it is in is not the party's own" : "the party's group is full");
                continue;
            }

            // a warning the first time for a bot, the later ones (a bot that keeps leaving) are information
            bool const first = p.restoredSaid.insert(guid).second;
            std::string const what = step.after == DungeonLeadKernel::PartyGroupAfter::Form ? "the group is made again" :
                                     step.leaveOther ? "out of its group, back into the party's" : "back into the party's group";
            std::string const partyGroup = p.group ? std::to_string(p.group.GetCounter()) : std::string("none");
            if (first)
                LOG_WARN("playerbots.dungeonlead",
                         "[DungeonLead][TestBotPool] {} is not in the group of its party (group {}, party group {}) - {}",
                         m->GetName(), GroupText(m), partyGroup, what);
            else
                LOG_INFO("playerbots.dungeonlead",
                         "[DungeonLead][TestBotPool] {} is not in the group of its party again (group {}, party group {}) - {}",
                         m->GetName(), GroupText(m), partyGroup, what);

            if (step.leaveOther)
                m->RemoveFromGroup();

            switch (step.after)
            {
                case DungeonLeadKernel::PartyGroupAfter::Relink:
                    // the party's group counts the bot as a member, the bot's own link to it is what is missing
                    // (what AddMember does besides: the character cache, and the core's homebind timer of a
                    // member inside a dungeon, which a member back in the group no longer runs)
                    m->SetOriginalGroup(nullptr);
                    m->SetGroup(party, party->GetMemberGroup(guid));
                    sCharacterCache->UpdateCharacterGroup(guid, party->GetGUID());
                    if (Map* map = m->FindMap(); map && map->IsDungeon())
                        if (InstancePlayerBind* bind = sInstanceSaveMgr->PlayerGetBoundInstance(
                                guid, map->GetId(), m->GetDifficulty(map->IsRaid())))
                            if (bind->save->GetInstanceId() == m->GetInstanceId())
                                m->m_InstanceValid = true;
                    break;
                case DungeonLeadKernel::PartyGroupAfter::Join:
                    party->AddMember(m);
                    break;
                case DungeonLeadKernel::PartyGroupAfter::Form:
                {
                    Group* const made = new Group();
                    made->Create(m);
                    sGroupMgr->AddGroup(made);
                    if (p.difficulty != DungeonLeadKernel::kNoExpectedDifficulty)
                        made->SetDungeonDifficulty(Difficulty(p.difficulty));
                    p.group = made->GetGUID();
                    break;
                }
                default:
                    break;
            }

            // the instance the others follow into is the leader's: the tank leads the group it is back in
            if (guid == p.tank)
                if (Group* const now = p.group ? sGroupMgr->GetGroupByGUID(p.group.GetCounter()) : nullptr)
                    if (now->IsMember(guid) && !now->IsLeader(guid))
                        now->ChangeLeader(guid);
        }
    }

    // The teleport into the dungeon of a lease with an entry pending.
    //
    // The core refuses a far teleport without a word (MapMgr::PlayerCannotEnter, a module's
    // before-teleport hook), and the bot then simply stays where it is. A refusal is logged with the
    // facts that decide it, so the next one names its cause.
    //
    // Player::TeleportTo has more places to say no than the entry check: invalid coordinates, a
    // disabled map, a battleground, the expansion level and the death knight check before it, a
    // module's before-teleport hook after it. The facts those pre-checks read are logged too, and
    // when the entry check passes the line says that one of them (or a hook) refused. The entry check
    // is asked only when the bot is not on that map already (it writes an error line of its own then).
    std::string TeleportFacts(Player* bot, uint32 wantedMap, float x, float y, float z)
    {
        std::ostringstream o;
        o << "alive=" << bot->IsAlive() << " corpse=" << bot->HasCorpse() << " level=" << uint32(bot->GetLevel())
          << " class=" << uint32(bot->getClass()) << " map=" << bot->GetMapId() << " instance=" << bot->GetInstanceId()
          << " combat=" << bot->IsInCombat() << " teleporting=" << bot->IsBeingTeleported()
          << " far=" << bot->IsBeingTeleportedFar() << " dungeonDifficulty=" << uint32(bot->GetDungeonDifficulty())
          << " group=" << GroupText(bot)
          << " calmed=" << bot->IsImmuneToNPC();

        // what the pre-checks of TeleportTo read (the destination's coordinates, the bot's own state)
        MapEntry const* entry = sMapStore.LookupEntry(wantedMap);
        o << " | pre-checks: coordsValid=" << MapMgr::IsValidMapCoord(wantedMap, x, y, z, 0.0f)
          << " mapKnown=" << (entry != nullptr)
          << " battleground=" << (entry && entry->IsBattlegroundOrArena())
          << " disabled=" << sDisableMgr->IsDisabledFor(DISABLE_TYPE_MAP, wantedMap, bot)
          << " expansion(session/map)=" << uint32(bot->GetSession()->Expansion()) << "/"
          << (entry ? uint32(entry->Expansion()) : 0u)
          << " inTransport=" << (bot->GetTransport() != nullptr);

        if (bot->GetMapId() == wantedMap)
        {
            o << " | entry check: not asked, the bot is on that map";
            return o.str();
        }
        uint32 const refusal = uint32(sMapMgr->PlayerCannotEnter(wantedMap, bot, false));
        o << " | entryCheck=" << refusal << " -> " << DungeonLeadKernel::TeleportRefusalCause(refusal);
        return o.str();
    }

    void TeleportToEntry(Player* bot, TestBotLease& lease, char const* when)
    {
        PrepareForEntry(bot, lease, when);
        if (!bot->TeleportTo(lease.entryMapId, lease.entryX, lease.entryY, lease.entryZ, 0.0f))
            LOG_WARN("playerbots.dungeonlead", "[DungeonLead][TestBotPool] {} was refused the teleport to map {} ({}): {}",
                     lease.name, lease.entryMapId, when,
                     TeleportFacts(bot, lease.entryMapId, lease.entryX, lease.entryY, lease.entryZ));
    }

    // The offline AddClass characters of `classId` (leased ones included: characters leased in this
    // tick are still offline in the database).
    bool LoadCandidatesFromDb(uint8 classId, std::vector<Candidate>& candidates, std::string& outMessage)
    {
        QueryResult accIds = PlayerbotsDatabase.Query("SELECT account_id FROM playerbots_account_type WHERE account_type = 2");
        if (!accIds)
        {
            outMessage = "No AddClass accounts found (playerbots_account_type has no account_type=2 rows)";
            return false;
        }
        std::ostringstream idList;
        bool first = true;
        do
        {
            if (!first)
                idList << ",";
            first = false;
            idList << (*accIds)[0].Get<uint32>();
        } while (accIds->NextRow());

        // Characters leased in the same tick are still offline in the database, so the result has
        // to cover the whole pool: with a small limit, parallel parties run out of candidates
        // although most of the pool is idle.
        QueryResult chars = CharacterDatabase.Query(
            "SELECT guid, name, account, race FROM characters WHERE class = {} AND online = 0 AND account IN ({}) LIMIT 1000",
            classId, idList.str());
        if (!chars)
        {
            outMessage = "No offline AddClass character of the needed class exists";
            return false;
        }

        do
        {
            Field* f = chars->Fetch();
            candidates.push_back({ObjectGuid::Create<HighGuid::Player>(f[0].Get<uint32>()),
                                   f[1].Get<std::string>(), f[2].Get<uint32>(),
                                   Player::TeamIdForRace(f[3].Get<uint8>())});
        } while (chars->NextRow());

        return true;
    }

    // A campaign start forms up to 50 parties in one tick; each asks for the candidates of 5 classes
    // twice (its faction, then each member), two synchronous queries each on the world thread. The
    // answer of one class is reused for kCandidateCacheMs: leases are checked live (IsLeased), and a
    // character leased in the same tick is still offline in the database anyway.
    constexpr uint32 kCandidateCacheMs = 1000;
    struct CandidateCache
    {
        uint32 ts = 0;
        bool ok = false;
        std::string message;
        std::vector<Candidate> list;
    };
    std::map<uint8, CandidateCache> g_candidateCache;

    bool LoadCandidates(uint8 classId, std::vector<Candidate>& candidates, std::string& outMessage)
    {
        CandidateCache& c = g_candidateCache[classId];
        uint32 const now = getMSTime();
        if (!c.ts || getMSTimeDiff(c.ts, now) >= kCandidateCacheMs)
        {
            c.list.clear();
            c.message.clear();
            c.ok = LoadCandidatesFromDb(classId, c.list, c.message);
            c.ts = now ? now : 1;
        }
        candidates = c.list;
        if (!c.ok)
            outMessage = c.message;
        return c.ok;
    }

    // Shared reservation logic for both public Acquire* entrypoints: find an offline, unleased
    // AddClass character of `classId`, trigger its masterless login, start tracking the lease.
    bool AcquireBot(DungeonLead::TestBotRole role, uint8 classId, uint32 targetLevel, std::string& outMessage,
                    std::string* outName, int partyTeamArg, bool partySeat = false,
                    int specNo = DungeonLeadKernel::kKeepSpec,
                    std::map<uint32, uint64> const* accountRank = nullptr)
    {
        std::vector<Candidate> candidates;
        if (!LoadCandidates(classId, candidates, outMessage))
            return false;

        std::set<uint32> leasedAccounts;
        for (TestBotLease const& l : g_leases)
            leasedAccounts.insert(l.accountId);

        // One faction per party: a mixed party isn't a real one, and the other faction's members
        // attack faction NPCs the run needs (e.g. a prisoner who opens a door). With a party faction
        // (`partyTeamArg`, see ChooseTestPartyTeam) only characters of that faction are taken;
        // TEAM_NEUTRAL takes any faction.
        bool const strictTeam = partyTeamArg != TEAM_NEUTRAL;
        TeamId const partyTeam = TeamId(partyTeamArg);

        // Passes: the party's faction and a fresh account first (fresh accounts spread
        // AccountInstancesPerHour load - see the struct comment on accountId), then the party's
        // faction on any account.
        for (int pass = 0; pass < 2; ++pass)
        {
            bool const requireFreshAccount = pass == 0;
            bool const requireTeam = strictTeam && pass < 2;
            // with a rank of the accounts (a caller that wants the entries spread over them) the best
            // ranked candidate is taken, the first one fitting otherwise
            Candidate const* chosen = nullptr;
            uint64 chosenRank = 0;
            for (Candidate const& cand : candidates)
            {
                if (requireTeam && cand.team != partyTeam)
                    continue;
                // leased, or online (a cached candidate that has logged in since)
                if (IsLeased(cand.guid) || ObjectAccessor::FindConnectedPlayer(cand.guid))
                    continue;
                if (requireFreshAccount && leasedAccounts.count(cand.accountId))
                    continue;
                uint64 rank = 0;
                if (accountRank)
                {
                    auto const it = accountRank->find(cand.accountId);
                    rank = it == accountRank->end() ? 0 : it->second;
                }
                if (!chosen || rank < chosenRank)
                {
                    chosen = &cand;
                    chosenRank = rank;
                }
                if (!accountRank)
                    break;
            }
            if (!chosen)
                continue;
            Candidate const& c = *chosen;
            sRandomPlayerbotMgr.AddPlayerBot(c.guid, 0);
            g_leases.push_back({c.guid, c.name, role, classId, DungeonLead::TestBotLeaseState::LoggingIn,
                                 getMSTime(), targetLevel, c.accountId});
            g_leases.back().team = c.team;
            g_leases.back().partySeat = partySeat;
            g_leases.back().specNo = specNo;
            LOG_INFO("playerbots.dungeonlead",
                     "[DungeonLead][TestBotPool] acquiring {} as {} (class {}, target level {}, account {}, {}{}{})",
                     c.name, RoleName(role), classId, targetLevel, c.accountId,
                     c.team == TEAM_ALLIANCE ? "alliance" : "horde",
                     requireFreshAccount ? "" : " - REUSED, no fresh account left in this batch",
                     partyTeam != TEAM_NEUTRAL && c.team != partyTeam ? " - OTHER FACTION, none of the party's left" : "");
            outMessage = "Acquiring " + c.name + " (" + RoleName(role) + ") - logging in, check status shortly";
            if (outName)
                *outName = c.name;
            return true;
        }

        outMessage = "All offline AddClass characters of that class are already leased";
        return false;
    }
}

void DungeonLead::TestBotPoolTick()
{
    static uint32 lastRun = 0;
    uint32 const now = getMSTime();
    if (lastRun && now - lastRun < 3000)
        return;
    lastRun = now;

    // The preparation of the bots that have logged in runs here, on the world thread, one after the other: a
    // campaign that sends in many parties at once makes one long pass. Said when it takes more than 100 ms.
    uint32 prepared = 0;
    for (TestBotLease& lease : g_leases)
    {
        if (lease.state != TestBotLeaseState::LoggingIn)
            continue;

        Player* bot = ObjectAccessor::FindPlayer(lease.guid);
        // In the world is not enough: mod-playerbots attaches the bot's AI a little later (a
        // character logging in right after its previous release can briefly have none).
        if (bot && bot->IsInWorld() && GET_PLAYERBOT_AI(bot))
        {
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead][TestBotPool] {} logged in, preparing profile ({})",
                     lease.name, RoleName(lease.role));
            lease.calmed = false;  // a new login is a new unit: nothing of the last one is left
            PrepareProfile(bot, lease);
            ++prepared;
            bool const ok = VerifyReady(bot, lease);
            lease.state = ok ? TestBotLeaseState::Ready : TestBotLeaseState::Failed;
            lease.stateTs = now;
            // why a profile failed, not just that it did (e.g. a level change the factory refuses)
            PlayerbotAI* const preparedAI = GET_PLAYERBOT_AI(bot);
            LOG_INFO("playerbots.dungeonlead",
                     "[DungeonLead][TestBotPool] {} profile prepared, verified={} -> {} (level {} wanted {}, ai={}, "
                     "tank={}, heal={})",
                     lease.name, ok, StateName(lease.state), bot->GetLevel(), lease.targetLevel, preparedAI != nullptr,
                     PlayerbotAI::IsTank(bot, true), PlayerbotAI::IsHeal(bot, true));
        }
        else if (GetMSTimeDiffToNow(lease.stateTs) > LOGIN_TIMEOUT_MS)
        {
            lease.state = TestBotLeaseState::Failed;
            lease.stateTs = now;
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead][TestBotPool] {} login timed out after {}ms",
                     lease.name, LOGIN_TIMEOUT_MS);
        }
    }

    if (prepared)
        if (uint32 const ms = GetMSTimeDiffToNow(now); ms > 100)
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead][TestBotPool] prepared {} bots in one pass: {} ms on the world thread",
                     prepared, ms);

    // Bots that wait for a party: stood up when dead, kept out of creatures' reach (see CalmIdleBot), and
    // taken out of that again as soon as a party has them. A bot a party took is not touched otherwise.
    for (TestBotLease& lease : g_leases)
    {
        // the scan keeps its own bot calm and still for the whole scan
        if (DungeonLead::IsScanBot(lease.guid))
            continue;
        Player* bot = ObjectAccessor::FindPlayer(lease.guid);
        DungeonLeadKernel::IdleBotFacts facts;
        facts.reachable = bot && bot->IsInWorld() && !bot->IsBeingTeleported();
        if (!facts.reachable)
            continue;
        facts.idle = DungeonLeadKernel::BotWaitsForParty(lease.state == TestBotLeaseState::Ready,
                                                         lease.state == TestBotLeaseState::Leased && lease.takenForQueue,
                                                         bot->GetGroup() != nullptr, lease.entryMapId != 0);
        facts.alive = bot->IsAlive();
        facts.calmed = lease.calmed && bot->IsImmuneToNPC();
        if (!facts.calmed)
            lease.calmed = false;  // the flag is gone (a bot that logged out and in by itself): not ours to take off
        switch (DungeonLeadKernel::JudgeIdleBot(facts))
        {
            case DungeonLeadKernel::IdleCare::Revive:
                StandUpLeasedBot(bot, lease, "while it waited");
                if (!lease.calmed)
                    CalmIdleBot(bot, lease);
                break;
            case DungeonLeadKernel::IdleCare::Calm:
                CalmIdleBot(bot, lease);
                break;
            case DungeonLeadKernel::IdleCare::Uncalm:
                UncalmBot(bot, lease);
                break;
            case DungeonLeadKernel::IdleCare::Nothing:
                break;
        }
    }

    // A party that is still gathering keeps all its members in its own group (RestorePartyGroup).
    for (PendingStart& pending : g_pendingStarts)
        RestorePartyGroup(pending);

    // Straggler check: a party member RunTestParty() teleported into the dungeon but who never
    // actually landed there (see the TestBotLease struct comment). entryMapId is cleared once a
    // bot is confirmed to have arrived, so this only ever does work for bots still pending.
    for (TestBotLease& lease : g_leases)
    {
        if (lease.state != TestBotLeaseState::Leased || lease.entryMapId == 0)
            continue;
        if (GetMSTimeDiffToNow(lease.stateTs) < TELEPORT_CHECK_GRACE_MS)
            continue;

        Player* bot = ObjectAccessor::FindPlayer(lease.guid);
        if (!bot || !bot->IsInWorld())
            continue;  // logged out mid-run or similar - nothing this tick can do about that

        // Still on the way out of the dungeon - wait until the bot is genuinely on another map,
        // because entering from inside does not move it between instances. See
        // TestBotLease::entryNeedsExit.
        if (lease.entryNeedsExit)
        {
            if (bot->GetMapId() == lease.entryMapId)
                continue;  // hasn't left yet

            lease.entryNeedsExit = false;
            lease.stateTs = now;
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead][TestBotPool] {} left the dungeon (now map {}) - ready to enter",
                     lease.name, bot->GetMapId());
            if (!lease.entryFollowLeader)  // the leader goes straight back in; followers wait for it
                TeleportToEntry(bot, lease, "before it went back in");
            continue;
        }

        // Followers hold here until the leader is genuinely inside, so that the group's instance
        // binding exists before they teleport - otherwise each of them lands in a fresh instance
        // of its own. See TestBotLease::entryFollowLeader.
        Player* entryLeader = lease.entryFollowLeader ? ObjectAccessor::FindPlayer(lease.entryFollowLeader) : nullptr;
        if (lease.entryFollowLeader)
        {
            // The leader's own lease still tracking an entry means it hasn't finished arriving
            // (it may be on the way out, or back in but unconfirmed). Following it while it is
            // still standing in its OLD instance would put everyone right back where we started,
            // so wait for its entry to be closed out before moving.
            bool leaderStillEntering = false;
            for (TestBotLease const& other : g_leases)
                if (other.guid == lease.entryFollowLeader && other.entryMapId != 0)
                {
                    leaderStillEntering = true;
                    break;
                }
            if (leaderStillEntering)
                continue;

            if (!entryLeader || entryLeader->GetMapId() != lease.entryMapId)
            {
                // Leader gone (logged out / released) - stop waiting on it and go in alone rather
                // than sit here forever; a lone bot in the wrong instance is at least visible to
                // the checks downstream, an eternally-pending lease is not.
                if (!entryLeader && GetMSTimeDiffToNow(lease.stateTs) > TELEPORT_CHECK_GRACE_MS * 4)
                    lease.entryFollowLeader.Clear();
                continue;
            }

            lease.entryFollowLeader.Clear();
            lease.stateTs = now;
            LOG_INFO("playerbots.dungeonlead",
                     "[DungeonLead][TestBotPool] {} following {} into map {} instance {} (group {}, the leader's {})",
                     lease.name, entryLeader->GetName(), lease.entryMapId, entryLeader->GetInstanceId(),
                     GroupText(bot), GroupText(entryLeader));
            TeleportToEntry(bot, lease, "before it followed its leader");
            continue;
        }

        // Arrival means the right map AND the leader's own instance - a bot sitting in a separate
        // copy of the dungeon has the right map id but has not arrived.
        if (bot->GetMapId() == lease.entryMapId)
        {
            if (entryLeader && entryLeader->GetInstanceId() != bot->GetInstanceId())
            {
                if (lease.teleportRetries < TELEPORT_MAX_RETRIES)
                {
                    ++lease.teleportRetries;
                    lease.stateTs = now;
                    LOG_INFO("playerbots.dungeonlead",
                             "[DungeonLead][TestBotPool] {} landed in instance {} but {} is in {} - retry {}/{}",
                             lease.name, bot->GetInstanceId(), entryLeader->GetName(),
                             entryLeader->GetInstanceId(), lease.teleportRetries, TELEPORT_MAX_RETRIES);
                    TeleportToEntry(bot, lease, "before the retry");
                    continue;
                }
                LOG_ERROR("playerbots.dungeonlead",
                          "[DungeonLead][TestBotPool] {} stuck in instance {} while {} is in {} after {} retries "
                          "- party is split across instances",
                          lease.name, bot->GetInstanceId(), entryLeader->GetName(),
                          entryLeader->GetInstanceId(), TELEPORT_MAX_RETRIES);
            }
            lease.entryMapId = 0;  // arrived - stop tracking
            continue;
        }

        if (lease.teleportRetries >= TELEPORT_MAX_RETRIES)
        {
            LOG_INFO("playerbots.dungeonlead",
                     "[DungeonLead][TestBotPool] {} still on map {} (wanted {}) after {} retries - giving up: {}",
                     lease.name, bot->GetMapId(), lease.entryMapId, TELEPORT_MAX_RETRIES,
                     TeleportFacts(bot, lease.entryMapId, lease.entryX, lease.entryY, lease.entryZ));
            lease.entryMapId = 0;  // stop retrying; the "left instance" auto-stop will catch this
            continue;
        }

        ++lease.teleportRetries;
        lease.stateTs = now;
        LOG_INFO("playerbots.dungeonlead",
                 "[DungeonLead][TestBotPool] {} never arrived on map {} (still on {}) - retry {}/{}",
                 lease.name, lease.entryMapId, bot->GetMapId(), lease.teleportRetries, TELEPORT_MAX_RETRIES);
        TeleportToEntry(bot, lease, "before the retry");
    }

    // Start each formed party's session once it has genuinely assembled (or give up on it).
    for (auto it = g_pendingStarts.begin(); it != g_pendingStarts.end();)
    {
        // FindConnectedPlayer: a player in the middle of a cross-map teleport is briefly out of the
        // world (FindPlayer returns nothing) - that is "not there yet", not "gone".
        Player* tank = ObjectAccessor::FindConnectedPlayer(it->tank);
        if (tank && !tank->IsInWorld())
            tank = nullptr;
        std::vector<DungeonLeadKernel::AssemblyMember> facts;
        std::string missing;
        for (ObjectGuid const& guid : it->members)
        {
            Player* m = ObjectAccessor::FindConnectedPlayer(guid);
            DungeonLeadKernel::AssemblyMember f;
            f.online = m && m->IsInWorld();
            f.alive = m && m->IsAlive();
            f.onMap = m && m->GetMapId() == it->mapId;
            f.sameInstance = m && tank && m->GetInstanceId() == tank->GetInstanceId();
            f.distanceToTank = (m && tank && m->GetMap() == tank->GetMap()) ? m->GetDistance(tank) : 1e9f;
            if (!DungeonLeadKernel::MemberAssembled(f, ASSEMBLY_GATHER_RANGE))
                missing += (missing.empty() ? "" : ",") + (m ? m->GetName() : std::to_string(guid.GetCounter()));
            facts.push_back(f);
        }

        // A tank in transit counts as a member not there yet (its own facts say so).
        DungeonLeadKernel::AssemblyStep const step = DungeonLeadKernel::DecideAssembly(
            facts, GetMSTimeDiffToNow(it->since), ASSEMBLY_GATHER_RANGE, ASSEMBLY_TIMEOUT_MS);
        if (step == DungeonLeadKernel::AssemblyStep::Wait)
        {
            ++it;
            continue;
        }
        if (step == DungeonLeadKernel::AssemblyStep::Start && tank)
        {
            PlayerbotAI* tankAI = GET_PLAYERBOT_AI(tank);
            Group* group = tank->GetGroup();
            // With a simulated player the session is the one a player starts: origin manual, the
            // player is the master the party waits for.
            Player* sim = it->sim.IsEmpty() ? nullptr : ObjectAccessor::FindPlayer(it->sim);
            if (sim && tankAI)
            {
                tankAI->SetMaster(sim);
                if (PlayerbotAI* simAI = GET_PLAYERBOT_AI(sim))
                    simAI->SetMaster(tank);
            }
            // a bot still immune to creatures here would make the run meaningless: counted, and taken off
            uint32 immune = 0;
            for (ObjectGuid const& guid : it->members)
                if (Player* m = ObjectAccessor::FindPlayer(guid))
                    if (m->IsImmuneToNPC())
                    {
                        ++immune;
                        m->SetImmuneToNPC(false);
                        for (TestBotLease& l : g_leases)
                            if (l.guid == guid)
                                l.calmed = false;
                    }
            // the session names the entry the party was formed for and checks the instance's difficulty
            bool const ok = tankAI && group &&
                            DungeonLead::StartSession(tankAI, group,
                                                      sim ? DungeonLeadSessionOrigin::Manual : DungeonLeadSessionOrigin::AutoCanary,
                                                      sim, /*testMode*/ true, it->lfgId, it->difficulty);
            LOG_INFO("playerbots.dungeonlead",
                     "[DungeonLead][TestBotPool] party of {} assembled in map {} instance {} after {} ms - StartSession={}, immune={}",
                     tank->GetName(), it->mapId, tank->GetInstanceId(), GetMSTimeDiffToNow(it->since), ok, immune);
        }
        else
        {
            LOG_ERROR("playerbots.dungeonlead",
                      "[DungeonLead][TestBotPool] party of {} never assembled within {} s (missing: {}) - not started",
                      tank ? tank->GetName() : std::to_string(it->tank.GetCounter()), ASSEMBLY_TIMEOUT_MS / 1000,
                      missing);
            // where each member that is missing stands. The core's entry check is asked only for a
            // member that is not on the dungeon's map: for one that is already there it writes an
            // error line of its own ("already in map").
            for (size_t i = 0; i < it->members.size(); ++i)
                if (!DungeonLeadKernel::MemberAssembled(facts[i], ASSEMBLY_GATHER_RANGE))
                    if (Player* m = ObjectAccessor::FindConnectedPlayer(it->members[i]))
                    {
                        // the destination the pool last sent this bot to
                        float x = 0.f, y = 0.f, z = 0.f;
                        for (TestBotLease const& l : g_leases)
                            if (l.guid == it->members[i])
                            {
                                x = l.entryX;
                                y = l.entryY;
                                z = l.entryZ;
                                break;
                            }
                        LOG_ERROR("playerbots.dungeonlead", "[DungeonLead][TestBotPool]   missing {}: {}", m->GetName(),
                                  TeleportFacts(m, it->mapId, x, y, z));
                    }
        }
        it = g_pendingStarts.erase(it);
    }
}

uint32 DungeonLead::PendingTestPartyCount(bool withQueueFills)
{
    // a party still in the dungeon finder holds its slot too, until its session runs; one whose
    // tank is no longer leased or that waited too long holds nothing
    uint32 queued = 0;
    for (auto q = g_queuedParties.begin(); q != g_queuedParties.end();)
    {
        bool const leased = std::any_of(g_leases.begin(), g_leases.end(),
                                        [&](TestBotLease const& l) { return l.guid == q->tank; });
        if (DungeonLeadKernel::QueuedPartyStale(leased, GetMSTimeDiffToNow(q->since), kQueuedPartyTimeoutMs))
        {
            q = g_queuedParties.erase(q);
            continue;
        }
        Player* tank = ObjectAccessor::FindPlayer(q->tank);
        PlayerbotAI* ai = tank ? GET_PLAYERBOT_AI(tank) : nullptr;
        if (!ai || !DungeonLead::HasSession(ai))
            ++queued;
        ++q;
    }
    // a solo queue fill holds its bots (and a slot) until its run is over
    return DungeonLeadKernel::CanarySlotsHeld(0, uint32(g_pendingStarts.size()) + queued, DungeonLead::ActiveQueueFillCount(),
                                              withQueueFills);
}

bool DungeonLead::AcquireTestBot(TestBotRole role, uint32 targetLevel, std::string& outMessage, std::string* outName,
                                 int partyTeam)
{
    RoleClassSpec const rc = ClassSpecFor(role);
    return AcquireBot(role, rc.cls, targetLevel, outMessage, outName, partyTeam);
}

bool DungeonLead::AcquireDpsTestBot(uint8 classId, uint32 targetLevel, std::string& outMessage, std::string* outName,
                                    int partyTeam, std::map<uint32, uint64> const* accountRank)
{
    return AcquireBot(TestBotRole::Dps, classId, targetLevel, outMessage, outName, partyTeam, false,
                      DungeonLeadKernel::kKeepSpec, accountRank);
}

bool DungeonLead::AcquireTestSeat(TestBotRole role, uint8 classId, int specNo, uint32 targetLevel,
                                  std::string& outMessage, std::string* outName, int partyTeam)
{
    return AcquireBot(role, classId, targetLevel, outMessage, outName, partyTeam, /*partySeat*/ true, specNo);
}

// Reads the candidates of each class the party needs (LoadCandidates, cached for a second).
int DungeonLead::ChooseTestPartyTeam(std::vector<uint8> const& dpsClasses)
{
    std::vector<uint8> classes = {ClassSpecFor(TestBotRole::Tank).cls, ClassSpecFor(TestBotRole::Healer).cls};
    classes.insert(classes.end(), dpsClasses.begin(), dpsClasses.end());
    return ChooseTestPartyTeamFor(classes);
}

int DungeonLead::ChooseTestPartyTeamFor(std::vector<uint8> const& classes)
{
    // the classes the party needs and how many of each: its seats
    std::vector<std::pair<uint8, uint32>> need;
    auto add = [&](uint8 cls)
    {
        auto it = std::find_if(need.begin(), need.end(), [&](auto const& n) { return n.first == cls; });
        if (it == need.end())
            need.emplace_back(cls, 1);
        else
            ++it->second;
    };
    for (uint8 cls : classes)
        add(cls);

    std::vector<uint32> needs, freeAlliance, freeHorde;
    for (auto const& [cls, count] : need)
    {
        std::vector<Candidate> candidates;
        std::string ignored;
        LoadCandidates(cls, candidates, ignored);
        uint32 a = 0, h = 0;
        for (Candidate const& c : candidates)
            if (!IsLeased(c.guid) && !ObjectAccessor::FindConnectedPlayer(c.guid))
                (c.team == TEAM_ALLIANCE ? a : h)++;
        needs.push_back(count);
        freeAlliance.push_back(a);
        freeHorde.push_back(h);
    }
    return DungeonLeadKernel::ChoosePartyTeam(
        DungeonLeadKernel::PartiesLeft(freeAlliance.data(), needs.data(), needs.size()),
        DungeonLeadKernel::PartiesLeft(freeHorde.data(), needs.data(), needs.size()));
}

int DungeonLead::TestBotTeam(std::string const& name)
{
    for (TestBotLease const& l : g_leases)
        if (l.name == name)
            return int(l.team);
    return int(TEAM_NEUTRAL);
}

uint32 DungeonLead::TestBotAccount(std::string const& name)
{
    for (TestBotLease const& l : g_leases)
        if (l.name == name)
            return l.accountId;
    return 0;
}

ObjectGuid DungeonLead::TestBotGuid(std::string const& name)
{
    for (TestBotLease const& l : g_leases)
        if (l.name == name)
            return l.guid;
    return ObjectGuid::Empty;
}

bool DungeonLead::TestBotReady(std::string const& name)
{
    for (TestBotLease const& l : g_leases)
        if (l.name == name)
            return l.state == TestBotLeaseState::Ready;
    return false;
}

bool DungeonLead::TestBotsPending(std::vector<std::string> const& names)
{
    for (TestBotLease const& l : g_leases)
        if ((l.state == TestBotLeaseState::LoggingIn || l.state == TestBotLeaseState::Preparing) &&
            std::find(names.begin(), names.end(), l.name) != names.end())
            return true;
    return false;
}

DungeonLead::TestBotReadiness DungeonLead::TestBotLeaseReadiness(std::string const& name, ObjectGuid* guid)
{
    auto it = std::find_if(g_leases.begin(), g_leases.end(), [&](TestBotLease const& l) { return l.name == name; });
    if (it == g_leases.end())
        return TestBotReadiness::Unknown;
    if (guid)
        *guid = it->guid;
    switch (it->state)
    {
        case TestBotLeaseState::LoggingIn:
        case TestBotLeaseState::Preparing:
            return TestBotReadiness::Pending;
        case TestBotLeaseState::Failed:
            return TestBotReadiness::Failed;
        default:
            return TestBotReadiness::Ready;
    }
}

bool DungeonLead::ReserveTestBot(std::string const& name)
{
    auto it = std::find_if(g_leases.begin(), g_leases.end(), [&](TestBotLease const& l) { return l.name == name; });
    if (it == g_leases.end())
        return false;
    it->reserved = true;
    return true;
}

bool DungeonLead::IsTestBotReserved(ObjectGuid guid)
{
    return std::any_of(g_leases.begin(), g_leases.end(), [&](TestBotLease const& l) { return l.reserved && l.guid == guid; });
}

bool DungeonLead::TakeTestBotForQueue(std::string const& name)
{
    auto it = std::find_if(g_leases.begin(), g_leases.end(), [&](TestBotLease const& l) { return l.name == name; });
    if (it == g_leases.end() || it->state != TestBotLeaseState::Ready)
        return false;
    Player* bot = ObjectAccessor::FindPlayer(it->guid);
    if (!bot || !bot->IsInWorld())
        return false;
    // Not attackable again yet: the bot stands where its character was left, often among creatures far above its
    // level, and until the finder has put it in a group they would kill it or keep it in combat - a bot that is dead
    // or in combat declines the finder's proposal. The idle care below takes the calm off once the bot has a group.
    it->takenForQueue = true;
    it->state = TestBotLeaseState::Leased;
    it->stateTs = getMSTime();
    it->entryMapId = 0;  // the dungeon finder brings it in
    return true;
}

std::string DungeonLead::SettleTestBotForQueue(std::string const& name)
{
    auto it = std::find_if(g_leases.begin(), g_leases.end(), [&](TestBotLease const& l) { return l.name == name; });
    Player* bot = it == g_leases.end() ? nullptr : ObjectAccessor::FindPlayer(it->guid);
    if (!bot || !bot->IsInWorld() || bot->IsBeingTeleported())
        return "";
    switch (DungeonLeadKernel::JudgeQueueBot(bot->IsAlive(), bot->IsInCombat()))
    {
        case DungeonLeadKernel::QueueBotCare::StandUp:
            StandUpLeasedBot(bot, *it, "in the finder's queue");
            if (!it->calmed)
                CalmIdleBot(bot, *it);
            return "stood up";
        case DungeonLeadKernel::QueueBotCare::ClearCombat:
            bot->CombatStop(true);
            if (!it->calmed || !bot->IsImmuneToNPC())  // (no creature may start the fight again)
                CalmIdleBot(bot, *it);
            return "taken out of combat";
        case DungeonLeadKernel::QueueBotCare::Nothing:
            break;
    }
    return "";
}

std::string DungeonLead::TestBotQueueState(std::string const& name)
{
    auto it = std::find_if(g_leases.begin(), g_leases.end(), [&](TestBotLease const& l) { return l.name == name; });
    Player* bot = it == g_leases.end() ? nullptr : ObjectAccessor::FindConnectedPlayer(it->guid);
    if (!bot)
        return "not in the world";
    std::ostringstream out;
    out << "map " << bot->GetMapId() << " alive=" << bot->IsAlive() << " combat=" << bot->IsInCombat()
        << " calm=" << (it->calmed && bot->IsImmuneToNPC()) << " group=" << (bot->GetGroup() ? 1 : 0)
        << " teleporting=" << bot->IsBeingTeleported();
    return out.str();
}

bool DungeonLead::TestPartyActive(std::string const& tankName, bool& assembling)
{
    assembling = false;
    auto it = std::find_if(g_leases.begin(), g_leases.end(), [&](TestBotLease const& l) { return l.name == tankName; });
    if (it == g_leases.end())
        return false;
    for (PendingStart const& p : g_pendingStarts)
        if (p.tank == it->guid)
        {
            assembling = true;
            return true;
        }
    Player* tank = ObjectAccessor::FindPlayer(it->guid);
    PlayerbotAI* botAI = tank ? GET_PLAYERBOT_AI(tank) : nullptr;
    bool const session = botAI && DungeonLead::HasSession(botAI);
    for (auto q = g_queuedParties.begin(); q != g_queuedParties.end(); ++q)
        if (q->tank == it->guid)
        {
            if (session || GetMSTimeDiffToNow(q->since) >= kQueuedPartyTimeoutMs)
            {
                g_queuedParties.erase(q);
                break;
            }
            assembling = true;
            return true;
        }
    return session;
}

// Forms the parties directly instead of going through LFG: matchmaking can stall indefinitely and
// LFG's own accept/teleport step can be blocked by things as ordinary as a bot in combat, which
// makes it unreliable for unattended tests.
//
// It already knows exactly which bots it wants together (the leases themselves), so it forms the
// Group object directly (Group::Create() + GroupMgr::AddGroup(), the exact sequence
// GroupHandler.cpp uses for a real party invite) and teleports every member straight to the
// dungeon's entrance (DungeonRouteMgr::GetEntrance - the map's entrance teleport target, falling
// back to the first walkable route step); the session is started from TestBotPoolTick() once the
// party has assembled. Same role-scarcity discipline as TriggerTargetedTest(): never forms a
// tank-less or healer-less party.
std::string DungeonLead::RunTestParty(uint32 lfgId, std::vector<std::string> const* only)
{
    DungeonRoute const* route = sDungeonRouteMgr.GetByLfgId(lfgId);
    if (!route)
        return "No route data for lfgId " + std::to_string(lfgId) + " - can't determine entrance coordinates.";

    // The real instance entrance (where players arrive), not the first route step - that is
    // usually the first boss, and arriving on top of it can leave the tank without line of sight.
    DungeonRouteMgr::Entrance entrancePos;
    if (!sDungeonRouteMgr.GetEntrance(*route, entrancePos))
        return "Route for lfgId " + std::to_string(lfgId) + " has no entrance teleport and no walkable step.";
    DungeonRouteMgr::Entrance const* entrance = &entrancePos;
    // the dungeon finder's entry of the id: its type and difficulty give the dungeon difficulty the party runs on
    LFGDungeonEntry const* const lfgEntry = sLFGDungeonStore.LookupEntry(lfgId);

    struct Candidate { size_t leaseIdx; Player* bot; PlayerbotAI* botAI; };
    std::vector<Candidate> tanks, heals, dps;
    for (size_t i = 0; i < g_leases.size(); ++i)
    {
        TestBotLease const& lease = g_leases[i];
        // Ready: never touched yet. Leased: an earlier lease that is idle again. Either way, the
        // group check below is the real source of truth, not our own bookkeeping: a bot already
        // sitting in a group (real player, some other test party) is left alone.
        if (lease.state != TestBotLeaseState::Ready && lease.state != TestBotLeaseState::Leased)
            continue;
        if (lease.reserved)
            continue;  // waiting in the dungeon finder for a player's party (the solo queue fill)
        if (only && std::find(only->begin(), only->end(), lease.name) == only->end())
            continue;  // another validation slot's bots
        if (DungeonLead::IsScanBot(lease.guid))
            continue;  // the dungeon scan's bot walks alone

        Player* bot = ObjectAccessor::FindPlayer(lease.guid);
        PlayerbotAI* botAI = bot ? GET_PLAYERBOT_AI(bot) : nullptr;
        // A validation slot's own bots may still sit in their group from an earlier run (groups are
        // saved): those are ours to take out of it. Anyone else in a group is left alone.
        if (only && bot && bot->GetGroup())
        {
            LOG_INFO("playerbots.dungeonlead", "[DungeonLead][TestBotPool] {} left its old group {} before its party was formed",
                     lease.name, GroupText(bot));
            bot->RemoveFromGroup();
        }
        // A dead candidate is stood up, not skipped: a teleport silently drops a dead character
        // rather than erroring (MapMgr::PlayerCannotEnter), and a party one member short of the
        // five it needs was never formed, which cost whole runs. The bot takes this step for a party
        // member before it goes anywhere, so it is attackable again too.
        DungeonLeadKernel::PoolCandidate const use = DungeonLeadKernel::JudgePoolCandidate(
            bot != nullptr, botAI != nullptr, bot && bot->GetGroup(), bot && bot->IsAlive());
        if (use == DungeonLeadKernel::PoolCandidate::Skip)
            continue;
        if (use == DungeonLeadKernel::PoolCandidate::UseAfterRevive)
            StandUpLeasedBot(bot, g_leases[i], "when its party was formed");

        Candidate c{i, bot, botAI};
        if (lease.role == TestBotRole::Tank)
            tanks.push_back(c);
        else if (lease.role == TestBotRole::Healer)
            heals.push_back(c);
        else
            dps.push_back(c);
    }

    // Every party this function forms has 1 tank + 1 healer + 3 dps, never fewer: the per-party
    // loop hands out up to 3 dps per party from one shared cursor, so without the dps/3 floor later
    // parties would form with 2-4 members - not the scenario the caller asked for.
    size_t parties = std::min({tanks.size(), heals.size(), dps.size() / 3});
    if (!parties)
    {
        return "Not enough idle tank+healer+dps(x3) leases to form even one full 5-bot party "
               "(tanks=" + std::to_string(tanks.size()) + ", healers=" + std::to_string(heals.size()) +
               ", dps=" + std::to_string(dps.size()) + "). Acquire more first.";
    }

    // Same shared budget CanaryTick()/TriggerTargetedTest() respect (AiPlayerbot.DungeonLead.
    // CanaryMaxConcurrent) - StartSession() itself doesn't enforce it (by design: it assumes the
    // caller already decided "yes, start here" - see its own doc comment), so every path that can
    // start an AutoCanary session has to check it. Forms as many parties as fit, never more.
    uint32 const activeNow = DungeonLead::ActiveCanaryCount();
    uint32 const cap = sDungeonLeadConfig.dungeonLeadCanaryMaxConcurrent;
    if (activeNow >= cap)
    {
        return "AiPlayerbot.DungeonLead.CanaryMaxConcurrent (" + std::to_string(cap) +
               ") already reached (" + std::to_string(activeNow) + " running) - nothing started";
    }
    parties = std::min<size_t>(parties, cap - activeNow);

    // Hard per-call ceiling on parties formed and teleported in one synchronous burst on this
    // world tick: ramping past MaxPartiesPerRun (default 5) requires separate, spaced-out "run"
    // calls rather than one big same-tick spike.
    uint32 const maxPerRun = sDungeonLeadConfig.dungeonLeadMaxPartiesPerRun;
    bool const pacedDown = maxPerRun && parties > maxPerRun;
    if (pacedDown)
        parties = maxPerRun;

    size_t dpsCursor = 0;
    uint32 started = 0;
    std::ostringstream out;
    for (size_t p = 0; p < parties; ++p)
    {
        if (p)
            out << " | ";

        Candidate& tank = tanks[p];
        Candidate& heal = heals[p];

        std::vector<Candidate*> members{&tank, &heal};
        for (uint32 d = 0; d < 3 && dpsCursor < dps.size(); ++d, ++dpsCursor)
            members.push_back(&dps[dpsCursor]);
        // taken for a party: attackable again before anyone is sent anywhere (see CalmIdleBot)
        for (Candidate* c : members)
            UncalmBot(c->bot, g_leases[c->leaseIdx]);

        if (sDungeonLeadConfig.dungeonLeadValidationQueue && sDungeonLeadConfig.dungeonLeadQueueAutoStart &&
            sDungeonLeadConfig.dungeonLeadValidationSimPlayer)
        {
            // Through the dungeon finder, as a player's run starts: the party queues for this one
            // dungeon, the finder brings it in, and the queue start hands the run to the bot tank.
            Candidate* sim = sDungeonLeadConfig.dungeonLeadValidationSimPlayer == 2 ? &heal
                             : members.size() > 2 ? members[2] : nullptr;
            if (sim)
            {
                uint32 const base = sDungeonLeadConfig.dungeonLeadValidationSimPlayerSeed
                                        ? sDungeonLeadConfig.dungeonLeadValidationSimPlayerSeed
                                        : uint32(time(nullptr));
                DungeonLead::MarkSimulatedPlayer(sim->bot, base ^ (uint32(sim->bot->GetGUID().GetCounter()) * 2654435761u));
            }
            // The party queues as one group, its simulated player the leader (a player who queues
            // with friends): the finder cannot mix two validation parties or take a bot-only part of
            // one. The members' role check is answered here, with the roles of the party.
            auto roleOf = [&](Candidate const* c) -> uint8
            {
                return c == &tank ? lfg::PLAYER_ROLE_TANK : c == &heal ? lfg::PLAYER_ROLE_HEALER : lfg::PLAYER_ROLE_DAMAGE;
            };
            Player* const leader = sim ? sim->bot : tank.bot;
            Group* group = new Group();
            group->Create(leader);
            sGroupMgr->AddGroup(group);
            for (Candidate* c : members)
                if (c->bot != leader)
                    group->AddMember(c->bot);
            for (Candidate* c : members)
                for (uint8 diff = 0; diff < MAX_DIFFICULTY; ++diff)
                    sInstanceSaveMgr->PlayerUnbindInstance(c->bot->GetGUID(), route->mapId, Difficulty(diff),
                                                           /*deleteFromDB*/ true, c->bot);
            lfg::LfgDungeonSet dungeons;
            dungeons.insert(lfgId);
            Candidate const* leaderCandidate = sim ? sim : &tank;
            sLFGMgr->JoinLfg(leader, uint8(roleOf(leaderCandidate) | lfg::PLAYER_ROLE_LEADER), dungeons, "");
            for (Candidate* c : members)
                if (c->bot != leader)
                    sLFGMgr->UpdateRoleCheck(group->GetGUID(), c->bot->GetGUID(), roleOf(c));
            if (sLFGMgr->GetState(group->GetGUID()) != lfg::LFG_STATE_QUEUED)
                LOG_ERROR("playerbots.dungeonlead",
                          "[DungeonLead][TestBotPool] party of {} not in the dungeon finder queue for lfg {} (state {}) - "
                          "the join or its role check was refused",
                          leader->GetName(), lfgId, uint32(sLFGMgr->GetState(group->GetGUID())));
            for (Candidate* c : members)
            {
                TestBotLease& lease = g_leases[c->leaseIdx];
                lease.state = TestBotLeaseState::Leased;
                lease.stateTs = getMSTime();
                lease.entryMapId = 0;  // the dungeon finder brings it in
            }
            QueuedParty q;
            q.tank = tank.bot->GetGUID();
            for (Candidate* c : members)
                q.members.push_back(c->bot->GetGUID());
            q.since = getMSTime();
            g_queuedParties.push_back(q);
            ++started;
            out << "Party " << (p + 1) << " (tank " << tank.bot->GetName() << "): queued for lfg " << lfgId
                << (sim ? " with simulated player " + sim->bot->GetName() : std::string());
            continue;
        }

        Group* group = new Group();
        group->Create(tank.bot);
        sGroupMgr->AddGroup(group);
        for (size_t m = 1; m < members.size(); ++m)
            group->AddMember(members[m]->bot);

        // A group formed here is not the dungeon finder's, which would set its dungeon difficulty
        // from the dungeon's entry: without this it keeps the tank's own, normally normal (and a
        // tank that last ran a heroic would carry that into a normal dungeon). Set the difficulty
        // of the requested entry on the group, which hands it to every member (the instance a
        // member enters is made from the member's own setting), before anyone is teleported.
        // The binds below are dropped for every difficulty, so no member is sent back to an old
        // instance of either one; a heroic save is a bind of its own difficulty.
        int const wantedDifficulty =
            lfgEntry ? DungeonLeadKernel::ExpectedDungeonDifficulty(lfgEntry->TypeID, lfgEntry->Difficulty)
                     : DungeonLeadKernel::kNoExpectedDifficulty;
        if (wantedDifficulty != DungeonLeadKernel::kNoExpectedDifficulty)
        {
            group->SetDungeonDifficulty(Difficulty(wantedDifficulty));
            LOG_INFO("playerbots.dungeonlead",
                     "[DungeonLead][TestBotPool] party of {} for lfg {}: dungeon difficulty set to {}",
                     tank.bot->GetName(), lfgId, DungeonLeadKernel::DungeonDifficultyName(uint32(wantedDifficulty)));
        }

        // The tank goes in first and alone. Everyone else is left pending and follows from
        // TestBotPoolTick() once the tank has actually landed - the group's instance binding
        // (which is what makes them land together) does not exist until someone is already
        // inside. See TestBotLease::entryFollowLeader.
        for (Candidate* c : members)
        {
            bool const isTank = c == &tank;

            // Drop any personal save this bot still holds for this dungeon before it goes in.
            // AzerothCore honours the player's OWN bind first, so a bot that ran this dungeon on a
            // previous test would land back in ITS old instance no matter where the rest of the
            // party is. These are throwaway test characters doing a fresh run every time, so there
            // is never anything worth keeping in an old save; this is what ".instance unbind" does
            // by hand.
            for (uint8 diff = 0; diff < MAX_DIFFICULTY; ++diff)
                sInstanceSaveMgr->PlayerUnbindInstance(c->bot->GetGUID(), route->mapId, Difficulty(diff),
                                                       /*deleteFromDB*/ true, c->bot);

            // Anyone left inside this dungeon from an earlier run has to come out before it can go
            // back into the right copy - see TestBotLease::entryNeedsExit.
            bool const needsExit = c->bot->GetMapId() == route->mapId;
            if (needsExit)
                c->bot->TeleportToEntryPoint();
            else if (isTank)
                c->bot->TeleportTo(route->mapId, entrance->x, entrance->y, entrance->z, entrance->o);

            TestBotLease& lease = g_leases[c->leaseIdx];
            lease.entryNeedsExit = needsExit;
            lease.state = TestBotLeaseState::Leased;
            lease.stateTs = getMSTime();
            // See the struct comment: this TeleportTo() is fire-and-forget and can silently not
            // land for some members of the party. Remember where this bot is supposed to end up so
            // TestBotPoolTick() can notice and retry if it doesn't.
            lease.entryMapId = route->mapId;
            lease.entryX = entrance->x;
            lease.entryY = entrance->y;
            lease.entryZ = entrance->z;
            lease.teleportRetries = 0;
            lease.entryFollowLeader = isTank ? ObjectGuid::Empty : tank.bot->GetGUID();
        }

        // The session starts from TestBotPoolTick() once the party has really assembled inside -
        // a requested teleport is not an arrival (see PendingStart).
        PendingStart pending;
        pending.tank = tank.bot->GetGUID();
        pending.group = group->GetGUID();
        // ValidationSimPlayer (test tool): the healer (2) or the first dps (1) plays a player.
        uint32 const simRole = sDungeonLeadConfig.dungeonLeadValidationSimPlayer;
        if (simRole && members.size() > 2)
        {
            Candidate* sim = simRole == 2 ? &heal : members[2];
            uint32 const base = sDungeonLeadConfig.dungeonLeadValidationSimPlayerSeed
                                    ? sDungeonLeadConfig.dungeonLeadValidationSimPlayerSeed
                                    : uint32(time(nullptr));
            uint32 const seed = base ^ (uint32(sim->bot->GetGUID().GetCounter()) * 2654435761u);
            DungeonLead::MarkSimulatedPlayer(sim->bot, seed);
            pending.sim = sim->bot->GetGUID();
            out << " [simulated player " << sim->bot->GetName() << " seed " << seed << "]";
        }
        for (Candidate* c : members)
            pending.members.push_back(c->bot->GetGUID());
        pending.mapId = route->mapId;
        pending.lfgId = lfgId;
        pending.difficulty = wantedDifficulty;
        pending.since = getMSTime();
        g_pendingStarts.push_back(pending);
        ++started;

        out << "Party " << (p + 1) << " (tank " << tank.bot->GetName() << ", " << members.size()
            << " members): assembling, the session starts once everyone is inside";

        LOG_INFO("playerbots.dungeonlead",
                 "[DungeonLead][TestBotPool] direct-formed party {} for lfg {} at map {} ({}, {}, {}), tank={} - assembling",
                 p + 1, lfgId, route->mapId, entrance->x, entrance->y, entrance->z, tank.bot->GetName());
    }

    return "Formed " + std::to_string(parties) + " part" + (parties == 1 ? "y" : "ies") +
           ", " + std::to_string(started) + " assembling: " + out.str() +
           (pacedDown ? " (MaxPartiesPerRun=" + std::to_string(maxPerRun) +
                        " reached - more idle leases were available; run again to admit more)"
                      : "");
}

bool DungeonLead::IsTestBotLeased(ObjectGuid guid)
{
    return std::any_of(g_leases.begin(), g_leases.end(), [&](TestBotLease const& l) { return l.guid == guid; });
}

std::string DungeonLead::TestBotPoolStatus()
{
    if (g_leases.empty())
        return "No test bot leases tracked.";
    std::ostringstream out;
    for (size_t i = 0; i < g_leases.size(); ++i)
    {
        if (i)
            out << " | ";
        out << g_leases[i].name << " (" << RoleName(g_leases[i].role) << "): " << StateName(g_leases[i].state);
    }
    return out.str();
}

std::string DungeonLead::ReleaseTestBot(std::string const& botName)
{
    auto it = std::find_if(g_leases.begin(), g_leases.end(),
        [&](TestBotLease const& l) { return l.name == botName; });
    if (it == g_leases.end())
        return "No lease tracked for '" + botName + "'";

    // no calmed bot is left behind in the world; FindConnectedPlayer also finds one between two maps
    if (Player* connected = ObjectAccessor::FindConnectedPlayer(it->guid))
        UncalmBot(connected, *it);
    if (Player* bot = ObjectAccessor::FindPlayer(it->guid))
    {
        PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot);
        if (botAI && DungeonLead::HasSession(botAI))
        {
            // Releasing a leased tank mid-run (the normal way an operator reclaims a test bot)
            // writes its DungeonLeadRuns.csv row like every other exit path, so the run is seen
            // to end.
            DungeonLead::RecordRunSummary(botAI, "test_pool_released");
            DungeonLead::Stop(botAI, /*giveLeaderBack*/ false);  // no master to give it back to
        }
        sRandomPlayerbotMgr.LogoutPlayerBot(it->guid);
    }

    // A simulated player goes back to being a test bot.
    if (Player* bot = ObjectAccessor::FindPlayer(it->guid))
        if (PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot))
            if (DungeonLead::IsSimulatedPlayer(bot))
            {
                botAI->ChangeStrategy("-dungeon lead run back", BOT_STATE_DEAD);
                botAI->ChangeStrategy("-stay", BOT_STATE_NON_COMBAT);
                bot->RemovePlayerFlag(PLAYER_FLAGS_AFK);
            }
    DungeonLead::UnmarkSimulatedPlayer(it->guid.GetRawValue());

    // A party this bot was assembling for can no longer start.
    ObjectGuid const released = it->guid;
    g_pendingStarts.erase(std::remove_if(g_pendingStarts.begin(), g_pendingStarts.end(),
                                         [&](PendingStart const& p)
                                         {
                                             return std::find(p.members.begin(), p.members.end(), released) !=
                                                    p.members.end();
                                         }),
                          g_pendingStarts.end());
    // ... and a party that waited in the dungeon finder no longer holds a slot
    g_queuedParties.erase(std::remove_if(g_queuedParties.begin(), g_queuedParties.end(),
                                         [&](QueuedParty const& q)
                                         {
                                             return std::find(q.members.begin(), q.members.end(), released) !=
                                                    q.members.end();
                                         }),
                          g_queuedParties.end());

    std::string const result = "Released " + it->name;
    g_leases.erase(it);
    return result;
}

std::string DungeonLead::ReleaseAllTestBots()
{
    std::vector<std::string> names;
    for (TestBotLease const& l : g_leases)
        names.push_back(l.name);
    std::string out;
    for (std::string const& n : names)
        out += (out.empty() ? "" : ", ") + ReleaseTestBot(n);
    return out.empty() ? "No leases tracked" : out;
}
