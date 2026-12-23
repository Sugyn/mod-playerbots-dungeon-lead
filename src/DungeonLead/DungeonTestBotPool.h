/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 */

#ifndef PLAYERBOTS_DUNGEONTESTBOTPOOL_H
#define PLAYERBOTS_DUNGEONTESTBOTPOOL_H

#include "Common.h"
#include "SharedDefines.h"
#include "ObjectGuid.h"

#include <map>
#include <string>
#include <vector>

class Player;

// A small pool of deterministically-specced test bots that don't depend on the general bot
// population's momentary class/spec distribution and don't need a live player session to stay
// logged in (see docs/architecture.md).
//
// Source of identities: the existing upstream AddClass bot pool (account_type=2 in
// playerbots_account_type, ~50 characters per class, usually idle/offline). Reused as-is - this
// does NOT create new accounts or characters. Login goes through the existing masterless path
// (PlayerbotHolder::AddPlayerBot(guid, 0), the same "isRndbot" branch a real random bot uses),
// never a manually-constructed WorldSession.
//
// Roles: Tank, Healer and Dps (arbitrary class, for a full 5-bot party and for CC-capable classes
// specifically - see AcquireDpsTestBot). Lease ownership is a simple in-memory list.
namespace DungeonLead
{
    enum class TestBotRole : uint8
    {
        Tank,
        Healer,
        Dps,
    };

    enum class TestBotLeaseState : uint8
    {
        LoggingIn,   // AddPlayerBot() called, waiting for the async login to land
        Preparing,   // logged in, PlayerbotFactory profile prep running (synchronous once reached)
        Ready,       // profile applied, role verified at runtime - safe to hand to a test scenario
        Leased,      // handed out (reserved for future use once a scenario runner exists)
        Failed,      // login timed out, or role verification failed after prep
    };

    // Called every world tick from PlayerbotsWorldScript::OnUpdate, next to GuardActiveSessions()/
    // CanaryTick() - throttles internally (~3s), advances any in-flight lease through
    // LoggingIn -> Preparing -> Ready/Failed, and times out a login that never lands (30s).
    void TestBotPoolTick();

    // Reserves one currently-offline AddClass character of the class matching `role` (Tank ->
    // Warrior/Protection, Healer -> Priest/Holy - see the .cpp), triggers its masterless login,
    // and starts tracking it as a lease. Returns immediately - login and profile preparation
    // happen asynchronously via TestBotPoolTick(); check TestBotPoolStatus() for progress. Returns
    // false (with a reason in outMessage) if no eligible offline character exists or all of them
    // are already leased.
    // `partyTeam`: the party's faction (TeamId, see ChooseTestPartyTeam) - only characters of that
    // faction are taken. TEAM_NEUTRAL: any faction.
    bool AcquireTestBot(TestBotRole role, uint32 targetLevel, std::string& outMessage, std::string* outName = nullptr,
                        int partyTeam = TEAM_NEUTRAL);

    // Dps variant: `classId` picks the class explicitly (CLASS_WARRIOR=1 .. CLASS_DRUID=11, same
    // ids the addclass command uses) since "Dps" alone doesn't determine one - useful for building
    // a real 5-bot party (2-3 varied dps) or for a CC-capable class specifically (Mage/Warlock/
    // Rogue/Hunter/Druid). Does not force a talent spec (pure-DPS classes don't need one optimized
    // spec the way Tank/Healer do) - Randomize()'s own spec choice is left as-is. For Mage,
    // additionally verifies Polymorph (spell 118) is known before reporting Ready; other classes'
    // CC is not independently verified.
    // `accountRank` (optional): a rank per account id, lower is taken first, accounts not in it rank 0; the
    // caller that wants its bots spread over the accounts (one account can open only a few instances an
    // hour) hands it in. Without it the first fitting character is taken.
    bool AcquireDpsTestBot(uint8 classId, uint32 targetLevel, std::string& outMessage, std::string* outName = nullptr,
                           int partyTeam = TEAM_NEUTRAL, std::map<uint32, uint64> const* accountRank = nullptr);
    // A seat of the validation party set (DungeonLeadKernel::PartySeats): any class in any role, with
    // the seat's own premade spec (`specNo`, DungeonLeadKernel::kKeepSpec = the randomizer's). The bot
    // is prepared for the seat - the spec set unless the randomizer rolled it, fitted out for it - and
    // verified by it; a tank also needs its ranged pull tool.
    bool AcquireTestSeat(TestBotRole role, uint8 classId, int specNo, uint32 targetLevel, std::string& outMessage,
                         std::string* outName = nullptr, int partyTeam = TEAM_NEUTRAL);
    // ChooseTestPartyTeam() for a party of any `classes` (one entry per seat).
    int ChooseTestPartyTeamFor(std::vector<uint8> const& classes);
    // The faction (TeamId) for a new validation party of a tank, a healer and `dpsClasses`: the one
    // whose free characters make more whole parties (the scarcest class decides), TEAM_NEUTRAL when
    // neither makes one.
    int ChooseTestPartyTeam(std::vector<uint8> const& dpsClasses);
    // The faction (TeamId) of a leased test bot, TEAM_NEUTRAL when it has no lease.
    int TestBotTeam(std::string const& name);
    // The character of a lease by its name (ObjectGuid::Empty when there is none), and whether the lease is
    // in the Ready state: logged in, prepared and verified.
    ObjectGuid TestBotGuid(std::string const& name);
    // The account of a lease by its name, 0 when there is none.
    uint32 TestBotAccount(std::string const& name);
    bool TestBotReady(std::string const& name);

    // Forms complete 5-bot parties directly out of every currently idle (`Ready` or `Leased`, not
    // already in a group) lease and sends them straight into `lfgId`'s dungeon. Deliberately
    // bypasses the LFG queue/matchmaking pipeline, which is not reliable enough for unattended
    // tests (queued bots may never match). Instead builds the Group object itself
    // (Group::Create()+GroupMgr::AddGroup(), one tank + one healer + up to three dps per party,
    // never a tank-less/healer-less one), teleports every member to the dungeon's entrance
    // (DungeonRouteMgr::GetEntrance), and starts the session once the party has genuinely
    // assembled inside - checked every TestBotPoolTick(): everyone alive, on the map, in the tank's
    // instance, near the tank (DungeonLeadKernel::DecideAssembly; given up after 3 minutes).
    // Independent of CanaryEnabled/CanaryAllowedLfgIds (those gate the passive/LFG-triggered
    // paths only) but respects the shared AiPlayerbot.DungeonLead.CanaryMaxConcurrent budget (via
    // DungeonLead::ActiveCanaryCount(), the same accounting TriggerTargetedTest() uses) - forms as
    // many parties as fit under that cap, never more. Transitions every bot used into a party to
    // `Leased`. Returns a summary of how many parties were formed and started, or why there weren't
    // enough idle tank+healer leases to form even one.
    std::string RunTestParty(uint32 lfgId, std::vector<std::string> const* only = nullptr);

    // For running several test parties at once (DungeonValidationCampaign slots): whether any of
    // `names` is still logging in / being prepared, and whether the party led by `tankName` is
    // assembling or has a running session.
    bool TestBotsPending(std::vector<std::string> const& names);
    bool TestPartyActive(std::string const& tankName, bool& assembling);

    // Parties formed by RunTestParty() still assembling (session not started yet). Counted in the
    // shared canary concurrency budget like a running session. A solo queue fill of a real player holds
    // bots and so counts too, unless `withQueueFills` is false.
    uint32 PendingTestPartyCount(bool withQueueFills = true);

    // Where a lease is on its way to being usable (the solo queue fill takes bots one by one and waits for them).
    enum class TestBotReadiness : uint8
    {
        Pending,   // logging in or being prepared
        Ready,     // prepared and idle, or already taken for a queue
        Failed,    // the login timed out or the preparation failed
        Unknown,   // no lease of that name
    };
    TestBotReadiness TestBotLeaseReadiness(std::string const& name, ObjectGuid* guid = nullptr);
    // Marks a lease as taken for the solo queue fill: RunTestParty (validation parties) leaves it alone and the canary does
    // not take its character (IsTestBotReserved). The mark goes with the lease.
    bool ReserveTestBot(std::string const& name);
    bool IsTestBotReserved(ObjectGuid guid);
    // A Ready bot goes to the dungeon finder on its own and is counted as leased (no entry to a dungeon by the pool).
    // It stays calm (immune to creatures) and alive in its place while it waits in the finder: a bot that is dead or
    // in combat declines the finder's proposal. The idle care takes the calm off as soon as the bot has a group.
    // False if it is not Ready.
    bool TakeTestBotForQueue(std::string const& name);
    // What a bot waiting in the finder needs before it can answer a proposal: stood up when dead, taken out of
    // combat when in it. Returns what was done ("" when nothing was needed).
    std::string SettleTestBotForQueue(std::string const& name);
    // One line about the bot for the log: map, alive, combat, calm, group (why a bot left the finder).
    std::string TestBotQueueState(std::string const& name);

    // Whether `guid` is a character this pool holds a lease on.
    bool IsTestBotLeased(ObjectGuid guid);

    // Human-readable dump of every currently-tracked lease and its state.
    std::string TestBotPoolStatus();

    // Ends a lease: stops any active dungeon-lead session on the bot (never leaves one dangling),
    // logs it out via the normal LogoutPlayerBot() path, and stops tracking it. `botName` matches
    // on the character name given at Acquire time (case-sensitive, as returned by TestBotPoolStatus).
    std::string ReleaseTestBot(std::string const& botName);

    // ReleaseTestBot() for every tracked lease.
    std::string ReleaseAllTestBots();
}

#endif
