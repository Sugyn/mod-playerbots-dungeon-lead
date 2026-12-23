// Unit tests for src/DungeonLead/DungeonLeadKernels.h - no worldserver needed.
// Run: tools/run_tests.sh

#include "DungeonCapability.h"
#include "DungeonDryGround.h"
#include "DungeonExtraPack.h"
#include "DungeonGearBand.h"
#include "DungeonGearSummary.h"
#include "DungeonQueueFill.h"
#include "DungeonPrePull.h"
#include "DungeonLeadKernels.h"
#include "DungeonRouteTypes.h"
#include "DungeonThreat.h"
#include "DungeonTelemetryBuffer.h"
#include "DungeonLogFiles.h"
#include "DungeonTelemetryV2.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <set>
#include <string>

using namespace DungeonLeadKernel;

void RunScanTests(int& checks, int& failures);  // tests/test_scan.cpp

namespace
{
    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, char const* what)
    {
        ++g_checks;
        if (!ok)
        {
            ++g_failures;
            std::printf("FAIL: %s\n", what);
        }
    }

    LeadershipPolicy const kPolicy{5000, 3};

    LeadershipObservation Obs(bool targetIsLeader, uint32_t ms, uint8_t attempts)
    {
        LeadershipObservation o;
        o.targetIsLeader = targetIsLeader;
        o.msSinceRequest = ms;
        o.attempts = attempts;
        return o;
    }

    void TestLeadership()
    {
        // tank already leader / transfer landed
        Check(DecideLeadership(Obs(true, 0, 1), kPolicy) == LeadershipStep::Confirmed, "transfer observed -> Confirmed");
        Check(DecideLeadership(Obs(true, 99999, 3), kPolicy) == LeadershipStep::Confirmed,
              "observed even after timeout -> Confirmed (late success still counts)");

        // queued, not yet observed
        Check(DecideLeadership(Obs(false, 0, 1), kPolicy) == LeadershipStep::Wait, "just requested -> Wait");
        Check(DecideLeadership(Obs(false, 4999, 1), kPolicy) == LeadershipStep::Wait, "inside timeout -> Wait");

        // queued transfer never confirms (or the enqueue itself failed)
        Check(DecideLeadership(Obs(false, 5000, 1), kPolicy) == LeadershipStep::Retry, "timeout, 1/3 -> Retry");
        Check(DecideLeadership(Obs(false, 5000, 2), kPolicy) == LeadershipStep::Retry, "timeout, 2/3 -> Retry");
        Check(DecideLeadership(Obs(false, 5000, 3), kPolicy) == LeadershipStep::GiveUp, "timeout, 3/3 -> GiveUp");

        // retry succeeds
        Check(DecideLeadership(Obs(true, 100, 2), kPolicy) == LeadershipStep::Confirmed, "second attempt lands -> Confirmed");

        // can no longer succeed
        LeadershipObservation gone = Obs(false, 0, 1);
        gone.targetEligible = false;
        Check(DecideLeadership(gone, kPolicy) == LeadershipStep::Abandon, "target left the group -> Abandon");
        LeadershipObservation contested = Obs(false, 0, 1);
        contested.thirdPartyIsLeader = true;
        Check(DecideLeadership(contested, kPolicy) == LeadershipStep::Abandon, "third party took the lead -> Abandon");

        // handback (same decision, target = original leader). A failed enqueue is counted as an
        // attempt and looks exactly like a request that was never observed: wait, then retry.
        Check(DecideLeadership(Obs(false, 100, 1), kPolicy) == LeadershipStep::Wait,
              "handback enqueue failed -> Wait, not an immediate GiveUp");
        Check(DecideLeadership(Obs(false, 5000, 1), kPolicy) == LeadershipStep::Retry,
              "handback enqueue failed, timeout -> Retry");
        Check(DecideLeadership(Obs(true, 300, 2), kPolicy) == LeadershipStep::Confirmed,
              "handback retry succeeds -> Confirmed");
        LeadershipObservation masterLeft = Obs(false, 0, 1);
        masterLeft.targetEligible = false;
        Check(DecideLeadership(masterLeft, kPolicy) == LeadershipStep::Abandon,
              "handback target left/disconnected -> Abandon");

        // bounded: a single attempt policy gives up after its first timeout
        Check(DecideLeadership(Obs(false, 5000, 1), LeadershipPolicy{5000, 1}) == LeadershipStep::GiveUp,
              "maxAttempts=1 -> GiveUp after first timeout");
    }

    MemberFacts M(bool isHealer, bool alive, bool sameMap)
    {
        MemberFacts m;
        m.isHealer = isHealer;
        m.alive = alive;
        m.sameMap = sameMap;
        return m;
    }

    void TestHealer()
    {
        MemberFacts const tank = M(false, true, true);
        MemberFacts const dps = M(false, true, true);

        Check(EvaluateHealer({tank, M(true, true, true), dps}) == HealerAvailability::Available,
              "healer alive and nearby -> Available");
        Check(EvaluateHealer({tank, M(true, false, true), dps}) == HealerAvailability::Unavailable,
              "healer dead -> Unavailable");
        // a ghost is DeathState::Dead in AzerothCore, i.e. alive=false - and usually on the
        // graveyard's map too
        Check(EvaluateHealer({tank, M(true, false, false), dps}) == HealerAvailability::Unavailable,
              "healer ghost -> Unavailable");
        Check(EvaluateHealer({tank, M(true, true, false), dps}) == HealerAvailability::Unavailable,
              "healer on another map -> Unavailable");
        // low mana is HealerManaLow()'s job, not an availability failure
        Check(EvaluateHealer({tank, M(true, true, true), dps}) == HealerAvailability::Available,
              "healer low mana -> still Available");
        Check(EvaluateHealer({tank, dps, dps}) == HealerAvailability::NoHealerRole, "no healer role -> NoHealerRole");
        Check(EvaluateHealer({}) == HealerAvailability::NoHealerRole, "empty roster -> NoHealerRole");
        Check(EvaluateHealer({tank, M(true, false, true), M(true, true, true)}) == HealerAvailability::Available,
              "two healers, one dead -> Available");
        Check(EvaluateHealer({M(true, false, true), M(true, true, false)}) == HealerAvailability::Unavailable,
              "two healers, both unusable -> Unavailable");
    }
}

namespace
{
    // leader (tank) + master (player, dps) + healer + 2 dps, all alive, together, rested
    PartyFacts Party()
    {
        PartyFacts f;
        f.hasGroup = true;
        f.master.assigned = true;
        f.master.online = true;
        f.master.alive = true;
        f.master.inGroup = true;
        f.master.sameMap = true;
        f.master.distance = 10.0f;
        for (int i = 0; i < 5; ++i)
        {
            PartyMemberFacts m;
            m.isSelf = i == 0;
            m.isMaster = i == 1;
            m.isHealerBySpec = m.isHealerRole = i == 2;
            m.alive = true;
            m.sameMap = true;
            m.distance = i == 0 ? 0.0f : 10.0f;
            f.members.push_back(m);
        }
        return f;
    }

    ReadinessPolicy const kReady{20.0f, 60.0f, 40.0f, 90.0f};

    ReadyStatus Walk(PartyFacts const& f) { return EvaluateReadiness(f, kReady, ReadyPurpose::Walk).status; }
    ReadyStatus Pull(PartyFacts const& f) { return EvaluateReadiness(f, kReady, ReadyPurpose::Pull).status; }

    // A new pull needs a healer in sight of the tank and within reach; walking does not.
    void TestHealerReach()
    {
        PartyFacts f = Party();
        Check(Pull(f) == ReadyStatus::Ready, "healer in sight at 10 yd -> ready");
        f.members[2].lineOfSight = false;
        Check(Pull(f) == ReadyStatus::HealerOutOfReach, "healer behind a wall -> hold the pull");
        Check(EvaluateReadiness(f, kReady, ReadyPurpose::Pull).offender == 2, "the healer is named");
        Check(Walk(f) == ReadyStatus::Ready, "walking is not held by it");
        f.members[2].lineOfSight = true;
        f.members[2].distance = 41.0f;
        Check(Pull(f) != ReadyStatus::Ready, "healer beyond 40 yd -> not ready to pull");
        f.members[2].distance = 39.0f;
        Check(Pull(f) == ReadyStatus::Ready, "healer back in reach -> ready");
        // a second healer in reach is enough
        PartyFacts two = Party();
        two.members[3].isHealerBySpec = true;
        two.members[2].lineOfSight = false;
        Check(Pull(two) == ReadyStatus::Ready, "one of two healers in reach -> ready");
        // no healer in the party: not held here
        PartyFacts none = Party();
        none.members[2].isHealerBySpec = none.members[2].isHealerRole = false;
        none.members[2].lineOfSight = false;
        Check(Pull(none) == ReadyStatus::Ready, "healer-less party -> unchanged");
        Check(std::string(ToString(ReadyStatus::HealerOutOfReach)).find("healer") != std::string::npos, "named");
    }

    // Near an enemy the walk holds for a member that is beyond the soft range AND cut off from the
    // leader (another level, or a way much longer than the straight line); a member that merely
    // lags in sight on the leader's level does not hold it.
    void TestApproachHold()
    {
        Check(!EnemyNear(Party(), kReady), "no enemy looked for -> none near");
        Check(ApproachRange(30.0f) == 40.0f, "approach range: the pull range plus the margin");

        PartyFacts near = Party();
        near.enemyNearYd = 30.0f;
        Check(EnemyNear(near, kReady), "enemy at 30 yd -> near");
        Check(Walk(near) == ReadyStatus::Ready, "party together near an enemy -> walk on");

        // a dps 55 yd away on the leader's level: lagging, not cut off
        PartyFacts lag = Party();
        lag.enemyNearYd = 30.0f;
        lag.members[3].distance = 55.0f;
        lag.members[3].levelDiff = 4.0f;
        lag.members[3].lineOfSight = false;
        Check(Walk(lag) == ReadyStatus::Ready, "55 yd behind on the same level, out of sight, enemy near -> walk on (it catches up)");
        lag.members[3].levelDiff = kSplitLevelYd - 0.5f;
        Check(Walk(lag) == ReadyStatus::Ready, "19.5 yd lower is still the leader's level");

        // the same dps 55 yd away and 33 yd lower: cut off
        PartyFacts split = Party();
        split.members[3].distance = 55.0f;
        split.members[3].levelDiff = 33.0f;
        Check(Walk(split) == ReadyStatus::Ready, "33 yd lower but no enemy near -> walking is not held");
        split.enemyNearYd = 30.0f;
        Readiness const held = EvaluateReadiness(split, kReady, ReadyPurpose::Walk);
        Check(held.status == ReadyStatus::PartyApart && held.offender == 3, "cut off by a level, enemy near -> held, names who");
        split.members[3].levelDiff = kSplitLevelYd;
        Check(Walk(split) == ReadyStatus::PartyApart, "exactly the split height -> cut off");
        split.members[3].distance = 40.0f;
        Check(Walk(split) == ReadyStatus::Ready, "a level lower but inside the soft range -> together");
        split.members[3].distance = 41.0f;
        Check(Walk(split) == ReadyStatus::PartyApart, "beyond the soft range -> held");
        split.enemyNearYd = 40.5f;
        Check(Walk(split) == ReadyStatus::Ready, "enemy just outside the approach range -> not held");
        split.enemyNearYd = 40.0f;
        Check(Walk(split) == ReadyStatus::PartyApart, "enemy exactly at the approach range -> held");
        split.members[4].distance = 52.0f;
        split.members[4].levelDiff = 30.0f;
        Check(EvaluateReadiness(split, kReady, ReadyPurpose::Walk).offender == 4, "the farthest cut-off member is named");

        // beyond the hard range is the hard stop, as before
        PartyFacts fragmented = Party();
        fragmented.members[3].distance = 95.0f;
        fragmented.enemyNearYd = 30.0f;
        Check(Walk(fragmented) == ReadyStatus::Fragmented, "beyond the hard range -> Fragmented, as without an enemy");

        // the healer's own pull rules are not the walk's
        PartyFacts healer = Party();
        healer.enemyNearYd = 30.0f;
        healer.members[2].lineOfSight = false;
        Check(Walk(healer) == ReadyStatus::Ready, "healer out of sight within the soft range -> the walk goes on");
        healer.members[2].distance = 55.0f;
        Check(Walk(healer) == ReadyStatus::Ready, "healer 55 yd behind in the same level -> the walk goes on");
        healer.members[2].levelDiff = 40.0f;
        Check(Walk(healer) == ReadyStatus::PartyApart, "healer 55 yd away and 40 yd lower -> held");

        // a way along the navmesh much longer than the straight line
        PartyFacts way = Party();
        way.enemyNearYd = 30.0f;
        way.members[3].distance = 15.0f;
        way.members[3].lineOfSight = false;
        Check(Walk(way) == ReadyStatus::Ready, "15 yd away out of sight, way not measured -> counted by the straight line");
        way.members[3].pathDistance = 70.0f;
        Check(Walk(way) == ReadyStatus::Ready, "15 yd away but 70 yd by the way: a pillar between them, at the leader's side");
        way.members[3].pathDistance = kUnreachableYd;
        Check(Walk(way) == ReadyStatus::Ready, "15 yd away with no way found: nearer than half the soft range is not cut off");
        way.members[3].distance = 0.35f;
        Check(Walk(way) == ReadyStatus::Ready, "standing on the leader, no sight and no way: together");
        way.members[3].distance = 24.0f;
        way.members[3].pathDistance = 70.0f;
        Readiness const below = EvaluateReadiness(way, kReady, ReadyPurpose::Walk);
        Check(below.status == ReadyStatus::PartyApart && below.offender == 3, "24 yd away but 70 yd by the way -> held");
        way.members[3].pathDistance = kUnreachableYd;
        Check(Walk(way) == ReadyStatus::PartyApart, "24 yd away with no way there -> held");
        way.members[3].distance = 20.0f;
        Check(Walk(way) == ReadyStatus::Ready, "exactly half the soft range with no way: still together");
        way.members[3].distance = 20.5f;
        Check(Walk(way) == ReadyStatus::PartyApart, "a little beyond half the soft range with no way: held");
        way.members[3].distance = 24.0f;
        way.members[3].pathDistance = 38.0f;
        Check(Walk(way) == ReadyStatus::Ready, "24 yd away, 38 yd by the way -> together (inside the soft range)");
        way.members[3].pathDistance = 47.0f;
        Check(Walk(way) == ReadyStatus::Ready, "24 yd away, 47 yd by the way: beyond the soft range but under 2x the straight line");
        way.members[3].pathDistance = 48.0f;
        Check(Walk(way) == ReadyStatus::PartyApart, "24 yd away, 48 yd by the way: beyond the soft range and 2x the straight line");
        way.members[3].distance = 30.0f;
        way.members[3].pathDistance = 59.0f;
        Check(Walk(way) == ReadyStatus::Ready, "30 yd away, 59 yd by the way: beyond the soft range but under 2x the straight line");
        way.members[3].distance = 15.0f;
        way.members[3].pathDistance = 8.0f;
        Check(ApproachReach(way.members[3]) == 15.0f, "a way shorter than the straight line does not shrink the reach");
        way.enemyNearYd = kNoEnemyNear;
        way.members[3].pathDistance = 70.0f;
        Check(Walk(way) == ReadyStatus::Ready, "the way is not asked of a walk with no enemy near");

        // who is not counted
        PartyFacts others = Party();
        others.enemyNearYd = 30.0f;
        others.members[1].distance = 55.0f;
        others.members[1].levelDiff = 40.0f;
        Check(Walk(others) == ReadyStatus::Ready, "the real player 55 yd away and 40 yd lower (inside the leash) -> not held by this");
        Check(!CountsForApproach(others.members[0]), "the leader itself is not counted");
        Check(!CountsForApproach(others.members[1]), "the real player is not counted");
        PartyMemberFacts dead = Party().members[3];
        dead.alive = false;
        Check(!CountsForApproach(dead), "a dead member is not counted (MemberDead says so)");
        PartyMemberFacts gone = Party().members[3];
        gone.sameMap = false;
        Check(!CountsForApproach(gone), "a member on another map is not counted (MemberLost says so)");
        PartyMemberFacts gm = Party().members[3];
        gm.gameMaster = true;
        Check(!CountsForApproach(gm), "a GM is not counted");
        Check(CountsForApproach(Party().members[3]), "a dps is counted");

        Check(!NeedsPathProbe(Party().members[3], kReady), "in sight -> the way is not measured");
        PartyMemberFacts blindDps = Party().members[3];
        blindDps.lineOfSight = false;
        blindDps.distance = 24.0f;
        Check(NeedsPathProbe(blindDps, kReady), "no sight, inside the soft range -> measure the way");
        blindDps.distance = 20.0f;
        Check(!NeedsPathProbe(blindDps, kReady), "at half the soft range or nearer it is at the leader's side: not measured");
        blindDps.distance = 41.0f;
        Check(!NeedsPathProbe(blindDps, kReady), "beyond the soft range the straight line says it");
        PartyMemberFacts blindMaster = Party().members[1];
        blindMaster.lineOfSight = false;
        Check(!NeedsPathProbe(blindMaster, kReady), "the real player's way is not measured");

        // a pull asks the same of a cut-off member, with the pull's own status
        PartyFacts pull = Party();
        pull.members[3].distance = 55.0f;
        pull.members[3].levelDiff = 33.0f;
        Check(Pull(pull) == ReadyStatus::PartySpread, "pull with a member 55 yd away and a level lower: held (soft range, as before)");
        pull.members[3].distance = 15.0f;
        pull.members[3].levelDiff = 0.0f;
        pull.members[3].lineOfSight = false;
        Check(Pull(pull) == ReadyStatus::Ready, "pull, no sight at 15 yd, way not measured -> ready");
        pull.members[3].pathDistance = 70.0f;
        Check(Pull(pull) == ReadyStatus::Ready, "pull, 15 yd away but 70 yd by the way: at the leader's side");
        pull.members[3].distance = 24.0f;
        Readiness const pullBelow = EvaluateReadiness(pull, kReady, ReadyPurpose::Pull);
        Check(pullBelow.status == ReadyStatus::PartySpread && pullBelow.offender == 3, "pull, 24 yd away but 70 yd by the way -> holds the pull");
        Check(EvaluateReadiness(pull, kReady, ReadyPurpose::Walk).status == ReadyStatus::Ready, "the same party may still walk");

        // no hold clock in a fight
        Check(ApproachHoldCounts(LeadState::Travelling) && ApproachHoldCounts(LeadState::PostCombat) &&
                  ApproachHoldCounts(LeadState::WaitingReady) && ApproachHoldCounts(LeadState::PrePull) &&
                  ApproachHoldCounts(LeadState::Recovery),
              "the walk, the wait after a fight and the pull's preparation are held for a cut-off member");
        Check(!ApproachHoldCounts(LeadState::Combat) && !ApproachHoldCounts(LeadState::BossCombat),
              "a fight is not held: nothing walks in it");
        {
            // a member cut off during a fight does not hand the party over the moment the fight ends:
            // the clock starts with the wait after it
            ApproachHoldClock clock;
            for (uint32_t t = 1000; t <= 31000; t += 1000)
                StepApproachHold(clock, ApproachHoldCounts(LeadState::Combat), false, t);
            Check(!clock.since, "30 s of a fight start no hold");
            ApproachHoldStep after = StepApproachHold(clock, ApproachHoldCounts(LeadState::PostCombat), false, 32000);
            Check(after.started && after.heldMs == 0, "the hold starts with the wait after it");
        }

        // what comes first keeps its own status
        PartyFacts drink = Party();
        drink.enemyNearYd = 30.0f;
        drink.members[3].distance = 55.0f;
        drink.members[3].levelDiff = 33.0f;
        drink.members[4].sitting = true;
        Check(Walk(drink) == ReadyStatus::Drinking, "someone drinking comes before the party being cut off");
        PartyFacts lost = Party();
        lost.enemyNearYd = 30.0f;
        lost.members[3].sameMap = false;
        Check(Walk(lost) == ReadyStatus::MemberLost, "a member on another map is MemberLost, not cut off");
        PartyFacts alone = Party();
        alone.hasGroup = false;
        alone.enemyNearYd = 30.0f;
        Check(Walk(alone) == ReadyStatus::Ready, "no group -> nothing to be together with");

        // hand-over to the regroup recovery: the bound, or at once for a member that is not coming
        PartyFacts bound = Party();
        bound.enemyNearYd = 30.0f;
        bound.members[3].distance = 55.0f;
        bound.members[3].levelDiff = 33.0f;
        bound.members[3].closing = true;
        bound.heldMs = kApproachHoldMaxMs - 1;
        Check(Walk(bound) == ReadyStatus::PartyApart, "held just under the bound, member coming -> still a wait");
        bound.heldMs = kApproachHoldMaxMs;
        Readiness const handed = EvaluateReadiness(bound, kReady, ReadyPurpose::Walk);
        Check(handed.status == ReadyStatus::Fragmented && handed.offender == 3, "held for the bound -> handed over as too spread, names who");
        Check(RecoveryFor(ReadyStatus::Fragmented, false) == RecoveryReason::PartyFragmented, "... which is a regroup recovery");
        Check(RecoveryFor(ReadyStatus::PartyApart, false) == RecoveryReason::None, "a brief hold is no recovery");
        Check(kApproachHoldMaxMs == kPullHoldStillMaxMs, "the hold is bounded like a pull's wait for the party");
        bound.members[3].closing = false;
        bound.heldMs = kSplitHandoffMs - 1;
        Check(Walk(bound) == ReadyStatus::PartyApart, "not coming, held just under the short bound -> still a wait");
        bound.heldMs = kSplitHandoffMs;
        Check(Walk(bound) == ReadyStatus::Fragmented, "not coming (standing or moving away) -> the recovery's walk order at once");
        Check(kSplitHandoffMs < kApproachHoldMaxMs, "the short bound is shorter");
        PartyFacts mixed = bound;
        mixed.members[3].closing = true;
        mixed.members[4].distance = 60.0f;
        mixed.members[4].levelDiff = 30.0f;
        mixed.members[4].closing = false;
        mixed.heldMs = kSplitHandoffMs;
        Check(Walk(mixed) == ReadyStatus::Fragmented, "one of two cut-off members not coming is enough");
        PartyFacts lagging = Party();
        lagging.enemyNearYd = 30.0f;
        lagging.members[3].distance = 55.0f;
        lagging.members[3].closing = false;
        lagging.heldMs = kApproachHoldMaxMs * 2;
        Check(Walk(lagging) == ReadyStatus::Ready, "a member that is merely behind, in sight on the level, never holds");
        bound.heldMs = kApproachHoldMaxMs * 3;
        bound.members[3].distance = 12.0f;
        Check(Walk(bound) == ReadyStatus::Ready, "the party together again -> walk on, however long it was held");
        Check(CutOff(Party().members[3], kReady) == false, "a member beside the leader is not cut off");
        PartyMemberFacts pit = Party().members[3];
        pit.distance = 45.0f;
        pit.levelDiff = 25.0f;
        Check(CutOff(pit, kReady), "45 yd away, 25 yd lower: cut off");
        pit.closing = false;
        Check(CutOff(pit, kReady), "(closing is the hand-over's, not the cut-off's)");

        Check(std::string(ToString(ReadyStatus::PartyApart)).find("cut off") != std::string::npos, "named");

        // a second real player is no more held by this than the master (the leash and their own
        // judgement are theirs), and never ordered
        PartyFacts human = Party();
        human.enemyNearYd = 30.0f;
        human.members[3].distance = 55.0f;
        human.members[3].levelDiff = 40.0f;
        human.members[3].isBot = false;
        Check(!CountsForApproach(human.members[3]), "a real player who is not the master is not counted");
        Check(Walk(human) == ReadyStatus::Ready && CutOffOrderTargets(human, kReady).empty(), "... holds nothing, is never ordered");

        // the hold's own clock, from a PostCombat start: the walk is not ready there, nothing moves
        // on its own, and the clock must still run to the hand-over
        ApproachHoldClock clock;
        ApproachHoldStep st = StepApproachHold(clock, true, false, 1000);
        Check(st.started && st.heldMs == 0 && !st.suppressed, "the first offender starts the hold");
        PartyFacts post = Party();
        post.enemyNearYd = 30.0f;
        post.members[3].distance = 55.0f;
        post.members[3].levelDiff = 33.0f;
        post.members[3].closing = false;
        st = StepApproachHold(clock, true, false, 3000);
        post.heldMs = st.heldMs;
        Check(st.heldMs == 2000 && !st.started && Walk(post) == ReadyStatus::PartyApart, "2 s in: still a wait");
        st = StepApproachHold(clock, true, false, 4000);
        post.heldMs = st.heldMs;
        Check(st.heldMs == 3000 && Walk(post) == ReadyStatus::Fragmented, "3 s in, member not coming: handed to the recovery (no state needed)");
        st = StepApproachHold(clock, false, false, 4500);
        Check(st.heldMs == 3500, "the offender gone for half a second: the clock goes on");
        st = StepApproachHold(clock, true, false, 4800);
        Check(st.heldMs == 3800 && !st.started, "... and it is the same hold when it comes back");
        st = StepApproachHold(clock, false, false, 5800);
        Check(st.heldMs == 0 && !st.suppressed, "a second without an offender ends the hold");
        st = StepApproachHold(clock, true, false, 6000);
        Check(st.suppressed && !st.started && st.heldMs == 0, "no new hold within 2 s of the end (the walk goes on)");
        PartyFacts quiet = post;
        quiet.approachSuppressed = true;
        Check(ApproachOffender(quiet, kReady, ReadyPurpose::Walk) == -1, "... the readiness agrees");
        Check(ApproachOffender(quiet, kReady, ReadyPurpose::Pull) == 3, "... but a pull is not subject to the re-hold gap");
        st = StepApproachHold(clock, true, false, 7900);
        Check(!st.suppressed && st.started, "after the gap a new hold starts");
        st = StepApproachHold(clock, true, true, 8000);
        Check(st.heldMs == 0 && !st.started, "a paused session holds for nothing");
        st = StepApproachHold(clock, true, false, 8100);
        Check(st.started, "and starts afresh when it goes on");
        Check(kHoldClearMs < kReholdGapMs, "the clear time is shorter than the gap");

        // which members are ordered, and when their walk is over
        PartyFacts order = Party();
        order.enemyNearYd = 30.0f;
        order.members[2].distance = 50.0f;
        order.members[2].levelDiff = 35.0f;
        order.members[3].distance = 55.0f;
        order.members[3].levelDiff = 33.0f;
        order.members[4].distance = 55.0f;  // lagging on the level: not cut off
        std::vector<size_t> const targets = CutOffOrderTargets(order, kReady);
        Check(targets.size() == 2 && targets[0] == 2 && targets[1] == 3, "every cut-off bot is ordered, the one that only lags is not");
        Check(!CutOffWalkDone(40.0f, 27.0f, -1.0f, true, kReady), "a bot 40 yd away and 27 yd below is not there: the soft range does not end its walk");
        Check(Rejoined(40.0f, kReady.softRange), "(the ordinary rejoin would have)");
        Check(!CutOffWalkDone(15.0f, 12.0f, -1.0f, true, kReady), "near but a level below: still on its way");
        Check(!CutOffWalkDone(25.0f, 2.0f, -1.0f, true, kReady), "on the level but not within half the soft range");
        Check(CutOffWalkDone(18.0f, 4.0f, -1.0f, true, kReady), "back near the leader on its level: done");
        // the way counts only for a member without sight, and only when measured
        Check(CutOffWalkDone(3.0f, 0.0f, kUnreachableYd, true, kReady), "beside the leader on the slope it climbed, in sight, no way found: done");
        Check(!CutOffWalkDone(15.0f, 0.0f, kUnreachableYd, false, kReady), "out of sight with no way found: still cut off, the walk goes on to its own fallback");
        Check(CutOffWalkDone(15.0f, 0.0f, kUnreachableYd, true, kReady), "the same bot in sight: done");
        Check(CutOffWalkDone(15.0f, 0.0f, 70.0f, true, kReady), "in sight the way says nothing: done");
        Check(!CutOffWalkDone(15.0f, 0.0f, 70.0f, false, kReady), "out of sight, 15 yd away but 70 by the way: not done (ordered inside the soft range)");
        Check(CutOffWalkDone(15.0f, 0.0f, 22.0f, false, kReady), "out of sight, 15 yd away, 22 by the way: done");
        Check(CutOffWalkDone(15.0f, 0.0f, -1.0f, false, kReady), "out of sight, way not measured: done");
        // consistency: a finished cut-off walk leaves a member that is neither cut off nor outside
        // the ordinary rejoin range, at every distance, level, way and sight tried
        bool consistent = true;
        for (float d = 0.0f; d <= 80.0f; d += 2.5f)
            for (float l = 0.0f; l <= 60.0f; l += 2.5f)
                for (float w : {-1.0f, 5.0f, 30.0f, 90.0f, kUnreachableYd})
                    for (bool sight : {true, false})
                        if (CutOffWalkDone(d, l, w, sight, kReady))
                        {
                            PartyMemberFacts m = Party().members[3];
                            m.distance = d;
                            m.levelDiff = l;
                            m.lineOfSight = sight;
                            m.pathDistance = sight ? -1.0f : w;  // the way is only measured without sight
                            consistent = consistent && !CutOff(m, kReady) && Rejoined(d, kReady.softRange);
                        }
        Check(consistent, "a finished cut-off walk is never a member that is still cut off or beyond the rejoin range");

        // enemies on another floor are not near
        Check(EnemyOnLeaderFloor(0.0f) && EnemyOnLeaderFloor(-25.0f) && EnemyOnLeaderFloor(25.0f), "an enemy within 25 yd of the leader's height is near");
        Check(!EnemyOnLeaderFloor(25.5f) && !EnemyOnLeaderFloor(-40.0f), "one a floor above or below is not");
    }

    void TestReadiness()
    {
        Check(CombatCounts(true, true, 999999), "fighting an enemy: in combat");
        Check(CombatCounts(true, false, 5000), "combat flag, no enemy for a moment: still counts");
        Check(!CombatCounts(true, false, kStaleCombatMs), "combat flag with no enemy for 20 s: stale, the walk resumes");
        Check(!CombatCounts(false, false, 0), "not in combat");
        Check(EnemyCounts(true, 35.0f), "attacker at range: an enemy");
        Check(EnemyCounts(true, kStaleCombatFarYd), "attacker at the far bound: still an enemy");
        Check(!EnemyCounts(true, 285.0f), "boss holding a revived member from across the instance: no enemy");
        Check(!EnemyCounts(false, 0.0f), "unit on another map: no enemy");
        Check(!CombatCounts(true, EnemyCounts(true, 285.0f), kStaleCombatMs), "held from 285 yd for 20 s: stale, the party walks on");
        Check(CombatCounts(true, EnemyCounts(true, 285.0f), 5000), "held from 285 yd for a moment: still counts");
        Check(CombatCounts(true, EnemyCounts(true, 40.0f), kStaleCombatMs), "attacker back within 40 yd: a fight again");

        Check(Walk(Party()) == ReadyStatus::Ready, "healthy party -> Ready");

        PartyFacts f = Party();
        f.master.alive = false;
        Check(Walk(f) == ReadyStatus::MasterUnavailable, "master dead -> MasterUnavailable");
        f = Party();
        f.master.online = false;
        Check(Pull(f) == ReadyStatus::MasterUnavailable, "master offline blocks pulls too");
        f = Party();
        f.master.inGroup = false;
        Check(Walk(f) == ReadyStatus::MasterUnavailable, "master left group -> MasterUnavailable");

        f = Party();
        f.members[2].alive = false;
        Check(Walk(f) == ReadyStatus::HealerUnavailable, "healer dead -> HealerUnavailable");
        f = Party();
        f.members[2].sameMap = false;
        Check(Pull(f) == ReadyStatus::HealerUnavailable, "healer on another map blocks pulls");
        f = Party();
        f.members[2].manaPct = 10.0f;
        Check(Walk(f) == ReadyStatus::LowHealerMana, "healer low mana -> LowHealerMana");
        f.members[2].gameMaster = true;
        Check(Walk(f) == ReadyStatus::Ready, "GM healer's mana ignored (as upstream)");

        // waiting for a real player who is too far: no release until he is within the soft range
        {
            ReadinessPolicy const p = kReady;  // leash 60, soft range 40
            Check(!MasterWaitNext(false, true, 59.0f, p) && MasterWaitNext(false, true, 61.0f, p), "not waiting: the leash starts it");
            Check(MasterWaitNext(true, true, 55.0f, p) && MasterWaitNext(true, true, 41.0f, p),
                  "waiting: back inside the leash is no release");
            Check(!MasterWaitNext(true, true, 40.0f, p) && !MasterWaitNext(true, true, 10.0f, p), "waiting: within the soft range releases");
            Check(MasterWaitNext(false, false, 0.0f, p) && MasterWaitNext(true, false, 5.0f, p), "another map: waiting");
            Check(MasterWaitNext(true, true, 50.0f, p) && !MasterWaitNext(false, true, 50.0f, p),
                  "the same distance, two answers: the state is what makes it a hysteresis");
            ReadinessPolicy tight = p;
            tight.softRange = 80.0f;  // a soft range above the leash: the leash is the line
            Check(MasterWaitRelease(tight) == 60.0f && !MasterWaitNext(true, true, 60.0f, tight), "never a release above the leash");
            // inside the leash and standing still: the wait ends
            Check(MasterWaitNext(true, true, 50.0f, p, kMasterStillMs - 1), "standing still for a moment less: still waiting");
            Check(!MasterWaitNext(true, true, 50.0f, p, kMasterStillMs), "standing still inside the leash: released");
            Check(MasterWaitNext(true, true, 61.0f, p, kMasterStillMs), "standing still beyond the leash: waiting");
            Check(!MasterWaitNext(false, true, 50.0f, p, kMasterStillMs), "(not waiting: the leash is the line)");
            Check(MasterWaitNext(true, false, 0.0f, p, kMasterStillMs), "another map: waiting");
            StillClock sc;
            Check(StepStill(sc, true, 10.0f, 10.0f, 0.0f, 1000) == 0, "the clock starts where he stands");
            Check(StepStill(sc, true, 11.0f, 11.0f, 0.0f, 6000) == 5000, "a yard or two is still standing");
            Check(StepStill(sc, true, 10.5f, 10.0f, 0.0f, 11000) == 10000, "and the time adds up");
            Check(StepStill(sc, true, 14.0f, 10.0f, 0.0f, 12000) == 0, "a move of 4 yards starts it again");
            Check(StepStill(sc, false, 14.0f, 10.0f, 0.0f, 20000) == 0 && sc.since == 0, "not watched: no clock");
            // the sequence the player produced: far, then 50 yd (the tank walked toward him), then 45, then close
            PartyFacts far = Party();
            far.master.distance = 70.0f;
            Check(Walk(far) == ReadyStatus::MasterTooFar, "70 yd: too far");
            bool waiting = MasterWaitNext(false, true, 70.0f, p);
            far.masterWaiting = waiting;
            for (float d : {55.0f, 50.0f, 45.0f, 41.0f})
            {
                far.master.distance = d;
                waiting = MasterWaitNext(waiting, true, d, p);
                far.masterWaiting = waiting;
                Check(Walk(far) == ReadyStatus::MasterTooFar && Pull(far) == ReadyStatus::MasterTooFar, "inside the leash, outside the soft range: still waiting");
            }
            far.master.distance = 39.0f;
            far.masterWaiting = waiting = MasterWaitNext(waiting, true, 39.0f, p);
            Check(Walk(far) == ReadyStatus::Ready && !waiting, "within the soft range: on");
            far.master.distance = 50.0f;
            far.masterWaiting = waiting = MasterWaitNext(waiting, true, 50.0f, p);
            Check(Walk(far) == ReadyStatus::Ready && !waiting, "released: 50 yd is no wait again (inside the leash)");
            // the flag alone does not make a master too far who is near, and a dead or absent one has his own status
            PartyFacts near = Party();
            near.masterWaiting = true;
            Check(Walk(near) == ReadyStatus::Ready, "a flag with the player beside the party: ready");
            near.master.distance = 45.0f;
            Check(MasterTooFar(near, p), "45 yd with the flag: too far");
            near.master.alive = false;
            Check(Walk(near) == ReadyStatus::MasterUnavailable, "dead: his own status");
        }

        // a healer who is a real player: his own, higher line, and no recovery window for a wait of his
        f = Party();
        f.members[2].manaPct = 25.0f;
        Check(Walk(f) == ReadyStatus::Ready, "a healer bot at 25 % mana: the party goes on");
        f.members[2].isBot = false;
        Readiness const lowPlayer = EvaluateReadiness(f, kReady, ReadyPurpose::Walk);
        Check(lowPlayer.status == ReadyStatus::LowHealerMana && lowPlayer.byPlayer, "a healer player at 25 % mana: the party waits, for the player");
        f.members[2].manaPct = 50.0f;
        Check(Walk(f) == ReadyStatus::Ready, "a healer player at the line: the party goes on");
        f.members[2].manaPct = 49.0f;
        Check(Walk(f) == ReadyStatus::LowHealerMana && Pull(f) == ReadyStatus::LowHealerMana, "just under the line: the walk and the pull wait");
        f.members[2].gameMaster = true;
        Check(Walk(f) == ReadyStatus::Ready, "a game master healer is not waited for");
        f.members[2].gameMaster = false;
        ReadinessPolicy playerOff = kReady;
        playerOff.playerHealerManaPct = 0.0f;
        Check(EvaluateReadiness(f, playerOff, ReadyPurpose::Walk).status == ReadyStatus::Ready, "line 0: no wait for a player's mana");
        f.members[2].manaPct = 10.0f;
        f.members[3].manaPct = 10.0f;
        f.members[3].isHealerRole = true;  // a second healer, a bot, also under its own line
        Readiness const both = EvaluateReadiness(f, kReady, ReadyPurpose::Walk);
        Check(both.status == ReadyStatus::LowHealerMana && !both.byPlayer, "a bot healer under its line as well: not only the player's wait");
        f.members[3].isHealerRole = false;
        // a drink: the party waits while he sits, whatever his mana, and the wait is his
        f = Party();
        f.members[2].isBot = false;
        f.members[2].sitting = true;
        f.members[2].manaPct = 80.0f;
        Readiness const drinks = EvaluateReadiness(f, kReady, ReadyPurpose::Walk);
        Check(drinks.status == ReadyStatus::Drinking && drinks.byPlayer, "a healer player who sits with a drink: waited for, his wait");
        f.members[3].sitting = true;
        Check(!EvaluateReadiness(f, kReady, ReadyPurpose::Walk).byPlayer, "with a bot drinking as well: not only the player's wait");
        f = Party();
        f.members[3].sitting = true;
        Check(!EvaluateReadiness(f, kReady, ReadyPurpose::Walk).byPlayer, "a bot that drinks: no player's wait");
        f.members[2].isBot = false;
        f.members[2].manaPct = 30.0f;
        f.members[3].sitting = false;
        f.members[2].sitting = false;
        // a hurt player: his wait too
        f = Party();
        f.members[1].isBot = false;
        f.members[1].healthPct = 30.0f;
        Readiness const hurt = EvaluateReadiness(f, kReady, ReadyPurpose::Walk);
        Check(hurt.status == ReadyStatus::LowHealth && hurt.byPlayer && hurt.offender == 1, "a player below the health line: his wait");
        f.members[3].healthPct = 30.0f;
        Check(!EvaluateReadiness(f, kReady, ReadyPurpose::Walk).byPlayer, "a bot hurt as well: not only the player's wait");
        f = Party();
        f.members[3].healthPct = 30.0f;
        Check(!EvaluateReadiness(f, kReady, ReadyPurpose::Walk).byPlayer, "a bot below the line: no player's wait");
        // the stall watch leaves a player's resource wait alone, up to the bound of every wait for a player
        {
            PartyFacts g = Party();
            Check(!LivenessWaitsForPlayer(true, g, kReady), "nothing waited for: watched");
            Check(LivenessWaitsForPlayer(true, g, kReady, 0, 0, true, 6 * 60 * 1000), "a player's drink for six minutes: not a stall");
            Check(!LivenessWaitsForPlayer(true, g, kReady, 0, 0, true, kPlayerWaitMaxMs), "and watched again at the bound");
            Check(!LivenessWaitsForPlayer(false, g, kReady, 0, 0, true, 1000), "a session nobody asked for has no player to wait for");
            uint32_t since = 0;
            Check(PlayerResourceWaitMs(since, true, 1000) == 0 && PlayerResourceWaitMs(since, true, 7000) == 6000, "the wait's clock runs");
            Check(PlayerResourceWaitMs(since, false, 9000) == 0 && since == 0, "and starts again after a pass without the wait");
        }
        // the recovery of such a wait is bounded as a wait for the player, never by the windows
        Check(PlayerResourceWait(RecoveryReason::PersistentWait, true, true), "a player's drink or mana is a wait for the player");
        Check(!PlayerResourceWait(RecoveryReason::PersistentWait, false, true), "a bot's is not");
        Check(!PlayerResourceWait(RecoveryReason::PersistentWait, true, false), "nor in a session nobody asked for");
        Check(!PlayerResourceWait(RecoveryReason::PartyFragmented, true, true), "nor another reason");
        RecoveryPolicy const windows;
        Check(DecideRecovery(RecoveryReason::PersistentWait, windows.actMs + windows.escalateMs, 0, windows) == RecoveryStep::Abort,
              "(a bot's wait ends the run at the end of the windows)");
        Check(DecidePlayerWait(windows.actMs + windows.escalateMs + 60000) == RecoveryStep::Act,
              "a player's wait goes on past the windows");
        Check(DecidePlayerWait(kPlayerWaitMaxMs) == RecoveryStep::Abort, "and ends only at the bound of every wait for a player");

        f = Party();
        f.members[3].alive = false;
        Readiness r = EvaluateReadiness(f, kReady, ReadyPurpose::Walk);
        Check(r.status == ReadyStatus::MemberDead && r.offender == 3, "dps dead -> MemberDead, names who");

        f = Party();
        f.members[4].inCombat = true;
        Check(Walk(f) == ReadyStatus::PartyInCombat, "member in combat stops the walk");
        Check(Pull(f) == ReadyStatus::Ready, "member in combat does not block pulls");
        f.members[4].sameMap = false;
        Check(!AnyInCombat(f), "off-map member's combat is not ours");

        f = Party();
        f.members[3].sitting = true;
        Check(Walk(f) == ReadyStatus::Drinking, "member drinking -> Drinking");
        f = Party();
        f.members[0].sitting = true;
        Check(Walk(f) == ReadyStatus::Ready, "leader's own sitting is not a wait");

        // post-combat health gate
        f = Party();
        f.members[3].healthPct = 30.0f;
        r = EvaluateReadiness(f, kReady, ReadyPurpose::Walk);
        Check(r.status == ReadyStatus::LowHealth && r.offender == 3, "member below min health -> LowHealth, names who");
        Check(Pull(f) == ReadyStatus::LowHealth, "low health holds pulls too");
        f.members[3].inCombat = true;
        Check(Pull(f) == ReadyStatus::Ready, "health doesn't gate while that member is still fighting");
        f = Party();
        f.members[0].healthPct = 20.0f;
        Check(Walk(f) == ReadyStatus::LowHealth, "the leader's own health counts");
        f = Party();
        f.members[3].healthPct = 30.0f;
        Check(EvaluateReadiness(f, ReadinessPolicy{20.0f, 60.0f, 40.0f, 90.0f, 0.0f}, ReadyPurpose::Walk).status ==
                  ReadyStatus::Ready, "minHealthPct 0 turns the check off");

        f = Party();
        f.master.distance = 61.0f;
        Check(Walk(f) == ReadyStatus::MasterTooFar, "master beyond leash -> MasterTooFar");
        f = Party();
        f.master.sameMap = false;
        Check(Pull(f) == ReadyStatus::MasterTooFar, "master off-map blocks pulls");

        f = Party();
        f.members[4].distance = 95.0f;
        r = EvaluateReadiness(f, kReady, ReadyPurpose::Walk);
        Check(r.status == ReadyStatus::Fragmented && r.offender == 4, "member beyond hard range -> Fragmented, names who");
        f.members[4].distance = 89.0f;
        Check(Walk(f) == ReadyStatus::Ready, "member between soft and hard range -> walking continues");
        r = EvaluateReadiness(f, kReady, ReadyPurpose::Pull);
        Check(r.status == ReadyStatus::PartySpread && r.offender == 4, "member beyond soft range -> no new pull, names who");
        f.members[4].distance = 39.0f;
        Check(Pull(f) == ReadyStatus::Ready, "everyone inside soft range -> pull allowed");

        // cohesion levels
        f = Party();
        Check(EvaluateCohesion(f, kReady).level == Cohesion::Ok, "together -> Ok");
        f.members[3].distance = 50.0f;
        f.members[4].distance = 70.0f;
        CohesionResult c = EvaluateCohesion(f, kReady);
        Check(c.level == Cohesion::SoftWarning && c.offender == 4, "soft warning names the farthest member");
        f.members[3].distance = 100.0f;
        c = EvaluateCohesion(f, kReady);
        Check(c.level == Cohesion::HardStop && c.offender == 3, "hard stop beats soft warning");
        f.members[4].sameMap = false;
        c = EvaluateCohesion(f, kReady);
        Check(c.level == Cohesion::LostMember && c.offender == 4, "living member on another map -> LostMember");
        r = EvaluateReadiness(f, kReady, ReadyPurpose::Walk);
        Check(r.status == ReadyStatus::MemberLost && r.offender == 4, "lost member stops the walk");
        f = Party();
        f.members[3].online = false;
        Check(Walk(f) == ReadyStatus::MemberLost, "offline member -> MemberLost");
        f = Party();
        f.members[4].alive = false;
        f.members[4].sameMap = false;
        Check(Walk(f) == ReadyStatus::MemberDead, "dead member elsewhere is MemberDead, not lost");
        f = Party();
        f.master.sameMap = false;
        f.members[1].sameMap = false;
        Check(Walk(f) == ReadyStatus::MasterTooFar, "master off-map is MasterTooFar, not a lost member");

        // priority: the most fundamental problem is reported first
        f = Party();
        f.master.alive = false;
        f.members[2].alive = false;
        Check(Walk(f) == ReadyStatus::MasterUnavailable, "master problem reported before healer");

        // bot-only (canary) party: no master assigned
        f = Party();
        f.master = MasterFacts();
        f.members[1].isMaster = false;
        Check(Walk(f) == ReadyStatus::Ready, "no master assigned -> Ready");

        // no group at all
        PartyFacts solo;
        solo.selfInCombat = true;
        Check(Walk(solo) == ReadyStatus::PartyInCombat, "solo in combat -> walk waits");
        Check(Pull(solo) == ReadyStatus::Ready, "solo -> pulls allowed");
    }
}

namespace
{
    ActiveFacts Active(LeadState current)
    {
        ActiveFacts f;
        f.current = current;
        f.walkReady = true;
        return f;
    }

    void TestBrain()
    {
        Check(DecideActive(Active(LeadState::WaitingReady)).next == LeadState::Travelling, "ready -> Travelling");
        ActiveFacts f = Active(LeadState::Travelling);
        f.walkReady = false;
        Transition t = DecideActive(f);
        Check(t.next == LeadState::WaitingReady && t.reason == TransitionReason::PartyNotReady,
              "not ready -> WaitingReady (party_not_ready)");
        f = Active(LeadState::Travelling);
        f.anyInCombat = true;
        Check(DecideActive(f).next == LeadState::Combat, "fight starts -> Combat");
        f = Active(LeadState::Combat);
        f.walkReady = false;
        Check(DecideActive(f).next == LeadState::PostCombat, "fight over -> PostCombat");
        f.current = LeadState::PostCombat;
        Check(DecideActive(f).next == LeadState::PostCombat, "PostCombat holds while not ready");
        f.walkReady = true;
        f.msInState = 5000;
        Check(DecideActive(f).next == LeadState::Travelling, "PostCombat -> Travelling once ready (after the pause)");
        f = Active(LeadState::Combat);
        Check(DecideActive(f).next == LeadState::PostCombat, "Combat always passes through PostCombat");
        f = Active(LeadState::PostCombat);
        f.msInState = 1000;
        Check(DecideActive(f).next == LeadState::PostCombat, "PostCombat holds for its minimum pause even when ready");
        f.msInState = 3000;
        Check(DecideActive(f).next == LeadState::Travelling, "after the pause, ready -> Travelling");
        f.msInState = 1000;
        f.anyInCombat = true;
        Check(DecideActive(f).next == LeadState::Combat, "unexpected combat during the pause -> Combat");

        f = Active(LeadState::Combat);
        f.leaderAlive = false;
        t = DecideActive(f);
        Check(t.next == LeadState::WipeRecovery && t.reason == TransitionReason::LeaderDied, "leader dies -> WipeRecovery");
        f.current = LeadState::WipeRecovery;
        Check(DecideActive(f).next == LeadState::WipeRecovery, "still dead -> stays WipeRecovery");
        f.leaderAlive = true;
        f.anyInCombat = true;
        t = DecideActive(f);
        Check(t.next == LeadState::WaitingReady && t.reason == TransitionReason::LeaderRecovered,
              "resurrected -> WaitingReady first, even if combat is around");

        f = Active(LeadState::Travelling);
        f.routeComplete = true;
        Check(DecideActive(f).next == LeadState::Completing, "route done -> Completing");
        f.current = LeadState::Completing;
        f.routeComplete = false;
        Check(DecideActive(f).next == LeadState::Travelling, "route reset -> back to walking");

        f = Active(LeadState::Travelling);
        f.paused = true;
        t = DecideActive(f);
        Check(t.next == LeadState::WaitingReady && t.reason == TransitionReason::Paused, "paused -> WaitingReady");
        f.anyInCombat = true;
        Check(DecideActive(f).next == LeadState::Combat, "combat still tracked while paused");

        Check(!IsActive(LeadState::Starting) && !IsActive(LeadState::Stopping) && IsActive(LeadState::Combat),
              "Starting/Stopping are not active states");
        Check(StateAllowsNewPull(LeadState::Travelling) && StateAllowsNewPull(LeadState::BossPrep) &&
                  StateAllowsNewPull(LeadState::Combat),
              "working the route or fighting -> a fight may be opened");
        Check(!StateAllowsNewPull(LeadState::WaitingReady) && !StateAllowsNewPull(LeadState::PostCombat) &&
                  !StateAllowsNewPull(LeadState::Recovery) && !StateAllowsNewPull(LeadState::WipeRecovery) &&
                  !StateAllowsNewPull(LeadState::Completing) && !StateAllowsNewPull(LeadState::Starting) &&
                  !StateAllowsNewPull(LeadState::Stopping),
              "waiting, recovering, wiped, done or not active -> no new fight");

        // boss flow: MovingToPull -> BossPrep -> BossCombat -> PostCombat
        f = Active(LeadState::Travelling);
        f.preparingPull = true;
        f.bossPack = true;
        Check(DecideActive(f).next == LeadState::BossPrep, "marking a boss -> BossPrep");
        f.pulling = true;
        Check(DecideActive(f).next == LeadState::BossPrep, "boss pull ordered -> still BossPrep");
        f.anyInCombat = true;
        Check(DecideActive(f).next == LeadState::Combat, "in combat, boss not engaged yet (its trash) -> Combat");
        f.bossEngaged = true;
        t = DecideActive(f);
        Check(t.next == LeadState::BossCombat && t.reason == TransitionReason::BossEngaged, "boss engaged -> BossCombat");
        f.current = LeadState::BossCombat;
        f.bossEngaged = false;
        Check(DecideActive(f).next == LeadState::BossCombat, "boss fight holds while combat lasts");
        f.anyInCombat = false;
        Check(DecideActive(f).next == LeadState::PostCombat, "boss fight over -> PostCombat");
    }

    // The route's end while a member is on its way back.
    void TestRouteEnd()
    {
        RouteEndFacts f;
        f.mandatoryLeft = false;
        Check(DecideRouteEnd(f) == RouteEndWhy::Clear, "last mandatory step done, nothing else to do, nobody back: ends");
        f.mandatoryLeft = true;
        Check(DecideRouteEnd(f) == RouteEndWhy::None, "a mandatory step left: no");
        f.mandatoryLeft = false;
        f.leaderAlive = false;
        Check(DecideRouteEnd(f) == RouteEndWhy::None, "not while the leader is dead (the wipe recovery's)");
        f.leaderAlive = true;
        f.leaderLeading = false;
        Check(DecideRouteEnd(f) == RouteEndWhy::None, "not while paused or in a wipe recovery");
        f.leaderLeading = true;
        f.anyInCombat = true;
        Check(DecideRouteEnd(f) == RouteEndWhy::None, "not in a fight");
        f.anyInCombat = false;
        f.membersBack = true;
        f.msSinceMandatoryDone = kRouteEndMemberWaitMs - 1;
        Check(DecideRouteEnd(f) == RouteEndWhy::None, "a bot on its way back is waited for");
        f.msSinceMandatoryDone = kRouteEndMemberWaitMs;
        Check(DecideRouteEnd(f) == RouteEndWhy::MemberBound, "... for a bounded time, then the route ends");
        f.membersBack = false;
        f.msSinceMandatoryDone = 0;
        Check(DecideRouteEnd(f) == RouteEndWhy::Clear, "the bot back: ends at once");
        f.optionalLeft = true;
        Check(DecideRouteEnd(f) == RouteEndWhy::None, "an optional step left to walk is walked");
        f.msSinceMandatoryDone = 10 * kRouteEndHeldMaxMs;
        f.msHeld = kRouteEndHeldMaxMs - 1;
        Check(DecideRouteEnd(f) == RouteEndWhy::None, "the time since the last boss alone does not end a tail that is walked");
        f.msHeld = kRouteEndHeldMaxMs;
        Check(DecideRouteEnd(f) == RouteEndWhy::HeldBound, "a party held from walking it that long ends the route");
        f.membersBack = true;
        Check(DecideRouteEnd(f) == RouteEndWhy::HeldBound, "also with a bot on its way back");
        Check(std::string(ToString(RouteEndWhy::MemberBound)) == "member_bound" &&
                  std::string(ToString(RouteEndWhy::HeldBound)) == "held_bound" &&
                  std::string(ToString(RouteEndWhy::Clear)) == "clear",
              "the reasons have names");
        Check(RouteEndHeldState(LeadState::WaitingReady) && RouteEndHeldState(LeadState::PostCombat) &&
                  RouteEndHeldState(LeadState::Recovery),
              "waiting, between fights and in a recovery hold the party");
        Check(!RouteEndHeldState(LeadState::Travelling) && !RouteEndHeldState(LeadState::Combat) &&
                  !RouteEndHeldState(LeadState::BossCombat) && !RouteEndHeldState(LeadState::Pulling) &&
                  !RouteEndHeldState(LeadState::WipeRecovery),
              "walking, fighting and the leader's own death do not");
        Check(kRouteEndMemberWaitMs < kRouteEndHeldMaxMs, "the wait for a member is shorter than the tail's bound");

        // what is left of the route
        {
            std::vector<RouteStepFacts> steps(6);
            steps[0].passed = true;
            steps[0].mandatory = true;
            steps[1].mandatory = true;       // a mandatory step not done
            steps[2].pathAnchor = true;      // anchor: navigation only
            steps[3].passed = true;          // an optional step that is passed
            RouteTail t = ClassifyRouteTail(steps, 0);
            Check(t.mandatoryLeft, "a mandatory step that is not passed is left");
            Check(t.optional.size() == 2 && t.optional[0] == 4 && t.optional[1] == 5,
                  "the optional steps with content that are not passed are listed, anchors and passed ones are not");
            t = ClassifyRouteTail(steps, 2);
            Check(!t.mandatoryLeft && t.optional.size() == 2, "steps before the current one do not count");
            steps[4].passed = steps[5].passed = true;
            t = ClassifyRouteTail(steps, 2);
            Check(!t.mandatoryLeft && t.optional.empty(), "only an anchor left: nothing to walk, nothing to skip");
            Check(ClassifyRouteTail(steps, 6).optional.empty() && !ClassifyRouteTail(steps, 6).mandatoryLeft, "no step left");
        }
        // the clocks
        {
            RouteEndClock c;
            ObserveRouteEnd(c, true, true, 1000);
            Check(c.since == 0 && c.heldMs == 0, "a mandatory step left: the clocks do not run");
            ObserveRouteEnd(c, false, false, 2000);
            Check(c.since == 2000 && c.heldMs == 0, "the last mandatory step done: the clock starts");
            ObserveRouteEnd(c, false, true, 4000);
            Check(c.heldMs == 2000, "a pass in a held state adds its time");
            ObserveRouteEnd(c, false, false, 6000);
            Check(c.heldMs == 2000 && c.passTs == 6000, "a pass in another state adds nothing");
            ObserveRouteEnd(c, false, true, 6000 + 10 * kRouteEndHeldPassMaxMs);
            Check(c.heldMs == 2000 + kRouteEndHeldPassMaxMs, "a long gap between two passes adds the cap, not the gap");
            Check(c.since == 2000, "the clock keeps its start");
            ObserveRouteEnd(c, true, true, 70000);
            Check(c.since == 0 && c.heldMs == 0 && c.passTs == 0, "a wipe's checkpoint that puts a mandatory step back starts them over");
            ObserveRouteEnd(c, false, true, 80000);
            Check(c.since == 80000 && c.heldMs == 0, "and the next end starts from nothing");
            RouteEndClock w;
            ObserveRouteEnd(w, false, true, 0xFFFFFFF0u);
            ObserveRouteEnd(w, false, true, 0xFFFFFFF0u + 3000u);  // wraps past zero
            Check(w.heldMs == 3000, "the time between passes survives the wrap of the clock");
        }
        // who the end waits for
        Check(!RouteEndMembersBack(false, false, false), "nobody back, nobody dead, the player here: nothing to wait for");
        Check(RouteEndMembersBack(true, false, false), "a bot on its way back");
        Check(RouteEndMembersBack(false, true, false), "a bot that is dead, also with the run back off or given up on");
        Check(RouteEndMembersBack(false, false, true), "a real player who is missing");
        {
            PartyFacts p;
            p.members.resize(3);
            p.members[0].isSelf = true;
            p.members[0].alive = true;
            p.members[1].alive = true;
            p.members[2].alive = true;
            Check(!AnyMemberDead(p), "all alive");
            p.members[2].alive = false;
            Check(AnyMemberDead(p), "a dead member, a ghost too");
            p.members[2].alive = true;
            p.members[0].alive = false;
            Check(!AnyMemberDead(p), "the leader itself is not a member to wait for");
        }
    }
}

namespace
{
    void TestRouteTypes()
    {
        Check(ParseRouteKind("boss") == DungeonRouteKind::Boss && ParseRouteKind("door") == DungeonRouteKind::Door,
              "existing kinds still parse");
        Check(ParseRouteKind("Boss") == DungeonRouteKind::Unknown, "typo/case -> Unknown");
        Check(ClassifyRouteStep(DungeonRouteKind::Boss, 3653) == DungeonRouteNodeType::Boss, "boss row -> Boss");
        Check(ClassifyRouteStep(DungeonRouteKind::HeroicOnly, 1) == DungeonRouteNodeType::Travel,
              "anchor entry wins over kind");
        Check(ClassifyRouteStep(DungeonRouteKind::HeroicOnly, 500) == DungeonRouteNodeType::Boss, "heroic-only boss -> Boss");
        Check(ClassifyRouteStep(DungeonRouteKind::Optional, 1) == DungeonRouteNodeType::Travel,
              "optional path anchor -> Travel (not skippable)");
        Check(ClassifyRouteStep(DungeonRouteKind::Optional, 3654) == DungeonRouteNodeType::Pull, "optional mob -> Pull");
        Check(ClassifyRouteStep(DungeonRouteKind::Event, 42) == DungeonRouteNodeType::Interaction, "event -> Interaction");
        Check(ClassifyRouteStep(DungeonRouteKind::Door, 42) == DungeonRouteNodeType::Door, "door -> Door");
        Check(std::string(ToString(DungeonRouteNodeType::TankPosition)) == "tank_position", "node type names");
    }

    // SkipOptional=1 skips optional trash only. ZF's Sergeant Bly (kind=required, a Pull
    // node like optional trash) must still be fought, and nothing mandatory or navigational may
    // fall under the option.
    void TestSkipOptionalEligibility()
    {
        Check(SkipOptionalEligible(DungeonRouteKind::Optional, 3654), "optional trash -> skippable");
        Check(!SkipOptionalEligible(DungeonRouteKind::Required, 7604), "required trash (Sergeant Bly) -> not skippable");
        Check(!SkipOptionalEligible(DungeonRouteKind::Boss, 3653), "boss -> not skippable");
        Check(!SkipOptionalEligible(DungeonRouteKind::HeroicOnly, 500), "heroic-only boss -> not skippable");
        Check(!SkipOptionalEligible(DungeonRouteKind::Door, 42), "door -> not skippable");
        Check(!SkipOptionalEligible(DungeonRouteKind::Use, 42) && !SkipOptionalEligible(DungeonRouteKind::Talk, 42) &&
                  !SkipOptionalEligible(DungeonRouteKind::Event, 42),
              "use/talk/event -> not skippable");
        Check(!SkipOptionalEligible(DungeonRouteKind::Optional, kPathAnchorEntry) &&
                  !SkipOptionalEligible(DungeonRouteKind::Required, kPathAnchorEntry),
              "path anchors (entry=1) -> not skippable");

        // Optional trash, then required Bly, then a boss: the option leaves exactly the mandatory
        // rows standing, so a route cannot reach Complete through this skip.
        struct Row { DungeonRouteKind kind; uint32_t entry; };
        Row const seq[] = {{DungeonRouteKind::Optional, 7789}, {DungeonRouteKind::Required, 7604},
                           {DungeonRouteKind::Optional, kPathAnchorEntry}, {DungeonRouteKind::Boss, 7267}};
        int kept = 0, keptMandatory = 0;
        for (Row const& r : seq)
            if (!SkipOptionalEligible(r.kind, r.entry))
            {
                ++kept;
                if (ClassifyRequirement(r.kind, r.entry) != DungeonObjectiveRequirement::Optional)
                    ++keptMandatory;
            }
        Check(kept == 3 && keptMandatory == 2, "mixed sequence keeps Bly, the anchor and the boss");
    }

    // An instance kill cache keyed only by creature entry must stay boss-only. A route commonly
    // routes several spatially distinct trash packs through the same entry (e.g. Deadmines' six
    // Craftsman stops, entry 1731) - if those fed the same cache as bosses, clearing the first pack
    // would silently mark every later same-entry pack "already dead" (DungeonLeadActions::Execute's
    // skip loop and DungeonPacks::Observe both read this cache; the "already_dead" branch and
    // ObserveCombatEvidence's off-step boss-death handling both write it).
    void TestRepeatedEntryObjectives()
    {
        Check(EntryKillMemoryEligible(DungeonRouteKind::Boss, 3653), "boss steps use instance-wide kill memory");
        Check(!EntryKillMemoryEligible(DungeonRouteKind::Optional, 1731),
              "trash/pull steps (repeated entries like Deadmines' Craftsman 1731) must not");
        Check(!EntryKillMemoryEligible(DungeonRouteKind::Boss, kPathAnchorEntry),
              "path anchors (entry=1) never enter kill memory, whatever kind they declare");
        Check(!EntryKillMemoryEligible(DungeonRouteKind::Door, 500), "doors are not creature kills");
        Check(!EntryKillMemoryEligible(DungeonRouteKind::Use, 500), "use/talk objectives are not creature kills");
        Check(!EntryKillMemoryEligible(DungeonRouteKind::Talk, 500), "talk objectives are not creature kills");
        Check(!EntryKillMemoryEligible(DungeonRouteKind::Required, 1731),
              "required trash (route-gating, still not a boss) stays out of entry-wide memory");

        // A heroic_only row is a boss node, but its entry can spawn elsewhere in the instance (Utgarde Keep's
        // Dragonflayer Strategist 23956 has seven spawns): it is not remembered by entry, only by position.
        Check(ClassifyRouteStep(DungeonRouteKind::HeroicOnly, 23956) == DungeonRouteNodeType::Boss,
              "a heroic_only row is still a boss node (leash, boss pull)");
        Check(!EntryKillMemoryEligible(DungeonRouteKind::HeroicOnly, 23956),
              "a same-entry unit dying far from a heroic_only row must not pass the row by entry");
        Check(PositionKillMemory(DungeonRouteKind::HeroicOnly, 23956),
              "a heroic_only row is remembered by the spawn position of the unit that died");
        Check(!PositionKillMemory(DungeonRouteKind::Boss, 3653), "a boss row is remembered by entry, not by position");
        Check(!PositionKillMemory(DungeonRouteKind::Optional, 1731), "trash rows are not position-remembered here");
        Check(!PositionKillMemory(DungeonRouteKind::HeroicOnly, kPathAnchorEntry), "an anchor is no kill");

        // The kill by position: the row's own unit dying passes it, the same entry dying elsewhere does not.
        {
            std::vector<RememberedKillPoint> kills;
            Check(!KilledNearPoint(kills, 23956, 221.2f, 200.6f, 40.9f, 12.f), "nothing died yet: the row is not passed");
            kills.push_back({23956, 323.3f, 253.6f, 30.8f});  // a Strategist of another group, far from the row
            kills.push_back({23956, 331.7f, 250.9f, 30.8f});
            Check(!KilledNearPoint(kills, 23956, 221.2f, 200.6f, 40.9f, 12.f),
                  "same-entry units dying far from the row do not pass it");
            kills.push_back({23960, 221.2f, 200.6f, 40.9f});  // another entry at the row's spot
            Check(!KilledNearPoint(kills, 23956, 221.2f, 200.6f, 40.9f, 12.f), "another entry does not pass the row");
            kills.push_back({23956, 221.2f, 200.6f, 40.9f});
            Check(KilledNearPoint(kills, 23956, 221.2f, 200.6f, 40.9f, 12.f), "the row's own unit dying passes it");
        }
        {
            // a heroic_only row whose entry is unique (the Nexus commander): its death still passes it
            std::vector<RememberedKillPoint> kills{{26796, 424.5f, 186.0f, -34.9f}};
            Check(KilledNearPoint(kills, 26796, 424.5f, 186.0f, -34.9f, 12.f),
                  "a unique-entry heroic_only unit dying at its row passes the row");
        }

        // Route boss treatment: every unit of a boss row's entry, but of a heroic_only row's only the one that
        // spawned at the row.
        Check(IsRouteBossUnit(DungeonRouteKind::Boss, 3653, 3653, 400.f, 12.f), "a boss row names every unit of its entry");
        Check(!IsRouteBossUnit(DungeonRouteKind::Boss, 3653, 3654, 0.f, 12.f), "another entry is not the boss");
        Check(IsRouteBossUnit(DungeonRouteKind::HeroicOnly, 23956, 23956, 0.f, 12.f),
              "the heroic_only row's own unit is its boss");
        Check(!IsRouteBossUnit(DungeonRouteKind::HeroicOnly, 23956, 23956, 104.f, 12.f),
              "a same-entry unit spawned far from a heroic_only row is not a route boss");
        Check(!IsRouteBossUnit(DungeonRouteKind::Optional, 1731, 1731, 0.f, 12.f), "trash is never a route boss");
        Check(!IsRouteBossUnit(DungeonRouteKind::Boss, kPathAnchorEntry, kPathAnchorEntry, 0.f, 12.f),
              "an anchor is never a route boss");
    }
}

namespace
{
    PackObservation Seen(uint32_t found, uint32_t alive, uint32_t engaged)
    {
        PackObservation o;
        o.found = found;
        o.alive = alive;
        o.engaged = engaged;
        return o;
    }

    void TestPack()
    {
        Check(DecidePackState(PackState::Unknown, Seen(0, 0, 0)) == PackState::Unknown, "nothing seen -> Unknown");
        Check(DecidePackState(PackState::Unknown, Seen(3, 3, 0)) == PackState::Available, "alive, idle -> Available");
        Check(DecidePackState(PackState::Available, Seen(3, 3, 1)) == PackState::Engaged, "one in combat -> Engaged");
        Check(DecidePackState(PackState::Engaged, Seen(3, 1, 1)) == PackState::Engaged, "partly dead, fighting -> Engaged");
        Check(DecidePackState(PackState::Engaged, Seen(3, 0, 0)) == PackState::Cleared, "only corpses -> Cleared");
        Check(DecidePackState(PackState::Engaged, Seen(0, 0, 0)) == PackState::Engaged,
              "engaged pack pulled out of probe range stays Engaged");
        Check(DecidePackState(PackState::Available, Seen(0, 0, 0)) == PackState::Unknown, "available pack gone -> Unknown");
        Check(RememberedKillClears(true, false, 0, 40.0f), "killed away from its spot, nothing alive there, near -> done");
        Check(!RememberedKillClears(true, false, 1, 40.0f), "a remembered kill never clears a pack with a living member");
        Check(!RememberedKillClears(true, true, 0, 40.0f), "a pack being fought is not settled by memory");
        Check(!RememberedKillClears(true, false, 0, 140.0f), "too far for the probe to have seen the living members");
        Check(!RememberedKillClears(false, false, 0, 10.0f), "no remembered kill at the spot");
        PackObservation remembered = Seen(0, 0, 0);
        remembered.rememberedKilled = true;
        Check(DecidePackState(PackState::Unknown, remembered) == PackState::Cleared, "instance kill memory -> Cleared");
        Check(DecidePackState(PackState::Cleared, Seen(3, 3, 3)) == PackState::Cleared, "Cleared is terminal (respawn ignored)");
        Check(DecidePackState(PackState::Skipped, Seen(0, 0, 0)) == PackState::Skipped, "Skipped is terminal");
        Check(DecidePackState(PackState::Available, Seen(1, 1, 0)) == PackState::Available,
              "reaching the spot alone does not clear a live pack");
    }
}

namespace
{
    PullFacts Pull(PullState current)
    {
        PullFacts f;
        f.current = current;
        f.pullablePack = true;
        f.packAlive = true;
        f.inPullRange = true;
        f.partyReady = true;
        return f;
    }

    PullPolicy const kPull{5000, 8000, 2};

    void TestPull()
    {
        {
            PullPolicy pol;
            PullFacts f;
            f.current = PullState::Approaching;
            f.pullablePack = true;
            f.packAlive = true;
            f.inRangeNoSight = true;
            f.msInState = 60000;
            f.msNoSightStill = 5000;
            Check(DecidePull(f, pol) == PullState::Approaching, "target behind a wall: keep trying for a while");
            f.msNoSightStill = 0;
            Check(DecidePull(f, pol) == PullState::Approaching, "long in Approaching but walking (a spiral stair): no timeout");
            f.msNoSightStill = pol.approachNoSightTimeoutMs;
            Check(DecidePull(f, pol) == PullState::Failed, "standing behind a wall for 15 s: a failed try, not forever");
            f.inRangeNoSight = false;
            Check(DecidePull(f, pol) == PullState::Approaching, "still walking toward a far target: no timeout");
        }

        PullFacts f = Pull(PullState::None);
        f.inPullRange = false;
        Check(DecidePull(f, kPull) == PullState::Approaching, "pack out of range -> Approaching");
        f = Pull(PullState::Approaching);
        f.partyReady = false;
        Check(DecidePull(f, kPull) == PullState::WaitingParty, "in range, party not ready -> WaitingParty");
        f.partyReady = true;
        Check(DecidePull(f, kPull) == PullState::Marking, "in range, ready -> Marking");
        f.patrolNear = true;
        Check(DecidePull(f, kPull) == PullState::WaitingPatrol, "ready, a patrol by the target -> let it pass");
        f.current = PullState::WaitingPatrol;
        f.msPatrolHeld = kPull.patrolHoldMaxMs;
        Check(DecidePull(f, kPull) == PullState::Marking, "patrol never passes: pull anyway after the bound");
        f.msPatrolHeld = 0;
        f.patrolNear = false;
        Check(DecidePull(f, kPull) == PullState::Marking, "patrol gone -> Marking");
        f.current = PullState::Approaching;
        f.prePullBack = true;
        Check(DecidePull(f, kPull) == PullState::Approaching, "on the way to another spot to pull from: no order yet");
        f.patrolNear = true;
        Check(DecidePull(f, kPull) == PullState::WaitingPatrol, "a patrol wait comes first");
        f.patrolNear = false;
        f.leaderInCombat = true;
        f.packEngaged = true;
        Check(DecidePull(f, kPull) == PullState::Established, "a fight that started on the way is the fight");
        f.leaderInCombat = f.packEngaged = false;
        f.prePullBack = false;
        Check(DecidePull(f, kPull) == PullState::Marking, "the walk over: the order is given");
        Check(PullHoldsLeader(PullState::WaitingParty, 0), "waiting for the party holds the leader in place");
        Check(PullHoldsLeader(PullState::WaitingPatrol, 0), "waiting for a patrol holds the leader in place");
        // A party wait never releases the leader toward the unready pack; past the
        // still-wait it is a regroup recovery, and the pull try fails at partyWaitMaxMs.
        Check(PullHoldsLeader(PullState::WaitingParty, kPullHoldStillMaxMs), "an unresolved party wait still holds");
        Check(!PullHoldsLeader(PullState::WaitingPatrol, kPullHoldStillMaxMs), "a patrol wait ends (the pull goes ahead)");
        Check(!PullHoldExpired(PullState::WaitingParty, kPullHoldStillMaxMs - 1) &&
                  PullHoldExpired(PullState::WaitingParty, kPullHoldStillMaxMs),
              "19999 ms: still waiting; 20000 ms: handed to the regroup recovery");
        Check(!PullHoldExpired(PullState::WaitingPatrol, 60000) && !PullHoldExpired(PullState::Marking, 60000),
              "only a party wait is a regroup");
        {
            PullFacts w = Pull(PullState::WaitingParty);
            w.partyReady = false;
            w.msInState = kPull.partyWaitMaxMs - 1;
            Check(DecidePull(w, kPull) == PullState::WaitingParty, "party wait inside the backstop -> keeps waiting");
            w.msInState = kPull.partyWaitMaxMs;
            Check(DecidePull(w, kPull) == PullState::Failed, "party wait at the backstop -> the try fails (bounded)");
            w.partyReady = true;
            Check(DecidePull(w, kPull) == PullState::Marking, "member back in soft range -> Marking");
            w = Pull(PullState::WaitingParty);
            w.partyReady = false;
            w.leaderInCombat = true;
            Check(DecidePull(w, kPull) == PullState::Approaching, "attacked while waiting -> the fight first");
            // brain: the regroup wins over holding at the pack; it is never Travelling meanwhile
            ActiveFacts a;
            a.current = LeadState::PrePull;
            a.leaderAlive = true;
            a.walkReady = true;  // soft spread: fine to walk, not to pull
            a.preparingPull = PullHoldsLeader(PullState::WaitingParty, 50000);
            Check(DecideActive(a).next == LeadState::PrePull, "soft spread at the pack past 20 s -> held, not walking");
            a.recovering = true;
            Check(DecideActive(a).next == LeadState::Recovery, "regroup recovery open -> Recovery");
        }
        Check(PullHoldsLeader(PullState::Marking, kPullHoldStillMaxMs), "marking always holds");
        Check(!PullHoldsLeader(PullState::Approaching, 0), "approaching walks");
        f = Pull(PullState::Marking);
        Check(DecidePull(f, kPull) == PullState::Marking, "not marked yet -> stays Marking");
        f.targetMarked = true;
        Check(DecidePull(f, kPull) == PullState::Initiating, "marked -> Initiating");
        f = Pull(PullState::Marking);
        f.msInState = 5000;
        Check(DecidePull(f, kPull) == PullState::Failed, "skull held elsewhere past timeout -> Failed");

        f = Pull(PullState::Initiating);
        f.msInState = 2000;
        Check(DecidePull(f, kPull) == PullState::Initiating, "attack ordered, waiting -> Initiating");
        f.leaderInCombat = true;
        Check(DecidePull(f, kPull) == PullState::Establishing, "tank in combat -> Establishing");
        f.packEngaged = true;
        Check(DecidePull(f, kPull) == PullState::Established, "pack engaged on fighting tank -> Established");
        f = Pull(PullState::Initiating);
        f.msInState = 5000;
        Check(DecidePull(f, kPull) == PullState::Failed, "no combat within initiate timeout -> Failed");
        f = Pull(PullState::Initiating);
        f.orderRefused = true;
        Check(DecidePull(f, kPull) == PullState::Failed, "attack order refused (e.g. no line of sight) -> Failed at once");
        f.packEngaged = true;
        Check(DecidePull(f, kPull) == PullState::Establishing, "refused, but the pack engaged anyway -> Establishing");
        f = Pull(PullState::Establishing);
        f.leaderInCombat = true;
        f.msInState = 8000;
        Check(DecidePull(f, kPull) == PullState::Failed, "pack never engaged within establish timeout -> Failed");

        f = Pull(PullState::Established);
        Check(DecidePull(f, kPull) == PullState::Approaching, "fight over, pack still standing -> pull it next, not a failure");
        f.packAlive = false;
        Check(DecidePull(f, kPull) == PullState::None, "pack dead after established -> None");

        f = Pull(PullState::Failed);
        f.attempts = 1;
        Check(DecidePull(f, kPull) == PullState::Approaching, "failed, attempts left -> retry");
        f.attempts = 2;
        Check(DecidePull(f, kPull) == PullState::Failed, "failed, out of attempts -> stays Failed (pack gets skipped)");

        f = Pull(PullState::Approaching);
        f.inPullRange = false;
        f.packEngaged = true;
        f.leaderInCombat = true;
        Check(DecidePull(f, kPull) == PullState::Established, "class AI opened the fight itself -> Established");

        f = Pull(PullState::Establishing);
        f.leaderInCombat = true;
        f.primaryEngaged = true;
        Check(DecidePull(f, kPull) == PullState::Established, "fighting the planned primary (trash next to the boss) -> Established");
        f.primaryEngaged = false;
        f.msInState = 8000;
        Check(DecidePull(f, kPull) == PullState::Failed, "in combat with something unrelated past the timeout -> Failed");

        f = Pull(PullState::Initiating);
        f.pullablePack = false;
        Check(DecidePull(f, kPull) == PullState::None, "pack cleared/skipped -> None");

        // a CC'd leftover keeps the tank in combat - the next pull waits for it
        f = Pull(PullState::Approaching);
        f.leaderInCombat = true;
        Check(DecidePull(f, kPull) == PullState::Approaching, "in a fight with something else -> no marking yet");
        f = Pull(PullState::Established);
        f.leaderInCombat = true;
        Check(DecidePull(f, kPull) == PullState::Approaching, "fight with the pack's trash goes on -> approach, not a new pull");

        // brain: pull phases
        ActiveFacts a = Active(LeadState::Travelling);
        a.preparingPull = true;
        Check(DecideActive(a).next == LeadState::PrePull, "marking -> PrePull");
        a.pulling = true;
        Check(DecideActive(a).next == LeadState::Pulling, "attack ordered -> Pulling");
        a.walkReady = false;
        Check(DecideActive(a).next == LeadState::Pulling, "pull in flight is not aborted by a readiness blip");
        a.anyInCombat = true;
        Check(DecideActive(a).next == LeadState::Combat, "fight started -> Combat");
    }
}

namespace
{
    void TestStaleWalk()
    {
        // the tank fights a unit 3 yd away and its old walk ends 60 yd down the hall
        StaleWalkFacts f;
        f.fights = true;
        f.walking = true;
        f.restYd = 60.0f;
        f.destAnchorYd = 58.0f;
        f.victim.known = true;
        f.victim.leaderYd = 3.0f;
        f.victim.destYd = 61.0f;
        f.chosen = f.victim;
        Check(DecideStaleWalk(f) == StaleWalk::PastTarget, "a walk away from the unit the leader fights is cut");
        StaleWalkFacts g = f;
        g.fights = false;
        Check(DecideStaleWalk(g) == StaleWalk::Keep, "no fight: the route walk goes on");
        g = f;
        g.walking = false;
        Check(DecideStaleWalk(g) == StaleWalk::Keep, "a chase, a follow or a knockback is no order's walk");
        g = f;
        g.deliberate = true;
        Check(DecideStaleWalk(g) == StaleWalk::Keep, "a dodge, an order or a jump is left alone");
        g = f;
        g.bossFight = true;
        Check(DecideStaleWalk(g) == StaleWalk::Keep, "a boss fight's positioning is left alone");
        g = f;
        g.restYd = kStaleWalkRestYd;
        Check(DecideStaleWalk(g) == StaleWalk::Keep, "a walk that is nearly over ends by itself");
        g = f;
        g.destAnchorYd = kStaleWalkReachYd;
        Check(DecideStaleWalk(g) == StaleWalk::Keep, "the way back to the fight's place is kept");
        // the walk to a unit that is far away: straight to it, or half of the way
        g = f;
        g.victim.leaderYd = 28.0f;
        g.victim.destYd = 2.0f;
        Check(DecideStaleWalk(g) == StaleWalk::Keep, "a walk to the unit it fights is kept");
        g.victim.destYd = 16.0f;
        Check(DecideStaleWalk(g) == StaleWalk::Keep, "... and one that ends half of the way to it");
        g.victim.destYd = 26.0f;
        Check(DecideStaleWalk(g) == StaleWalk::PastTarget, "... but not one that brings it no nearer");
        // the unit it hits and the unit it has chosen are two: the walk to either is kept
        g = f;
        g.chosen.leaderYd = 35.0f;
        g.chosen.destYd = 2.0f;
        Check(DecideStaleWalk(g) == StaleWalk::Keep, "a walk to the unit it has chosen (off a healer) is kept");
        g.chosen.chaseAllowed = false;
        Check(DecideStaleWalk(g) == StaleWalk::Leash, "... unless the leash keeps it from that unit");
        // nothing but the marked boss down the hall, beyond the leash
        g = f;
        g.victim.leaderYd = 83.0f;
        g.victim.destYd = 14.0f;
        g.victim.chaseAllowed = false;
        g.chosen = g.victim;
        Check(DecideStaleWalk(g) == StaleWalk::Leash, "the walk to a unit beyond the leash is cut");
        g.victim = WalkTarget{};
        g.chosen = WalkTarget{};
        Check(DecideStaleWalk(g) == StaleWalk::NoTarget, "a fight without a unit of its own: the old walk is cut");
        StaleWalkFacts unknownAnchor = f;
        unknownAnchor.destAnchorYd = kUnknownDist;
        Check(DecideStaleWalk(unknownAnchor) == StaleWalk::PastTarget, "before the fight has an anchor the rule holds too");
        Check(std::string(ToString(StaleWalk::PastTarget)) == "past_target" && std::string(ToString(StaleWalk::Leash)) == "leash" &&
                  std::string(ToString(StaleWalk::NoTarget)) == "no_target" && std::string(ToString(StaleWalk::Keep)) == "keep",
              "stale walk names");
        Check(!LivenessCountsEvent("walk_cut"), "a cut walk is no progress for the stall watch");
    }
}

namespace
{
    void TestLeash()
    {
        LeashFacts f;
        f.anchorSet = true;
        f.inCombat = true;
        f.hasTarget = true;
        f.targetDistFromAnchor = 20.0f;
        float const pickup = 40.0f;
        Check(ChaseAllowed(f, 30.0f, pickup), "target inside leash -> chase allowed");
        f.targetDistFromAnchor = 45.0f;
        Check(!ChaseAllowed(f, 30.0f, pickup), "fleeing or standing-off target beyond leash -> no chase");
        f.targetAttackingParty = true;
        Check(!ChaseAllowed(f, 30.0f, pickup), "target 45 yd out beating a party member: beyond the pickup radius, the tank holds");
        f.targetDistFromAnchor = 35.0f;
        Check(ChaseAllowed(f, 30.0f, pickup), "target 35 yd out beating a party member -> the tank picks it up");
        f.targetDistFromAnchor = 40.0f;
        Check(ChaseAllowed(f, 30.0f, pickup), "exactly at the pickup radius -> picks it up");
        f.targetDistFromAnchor = 70.0f;
        Check(!ChaseAllowed(f, 30.0f, pickup), "a mob 70 yd out on a member is the next group's");
        f.targetAttackingParty = false;
        f.targetDistFromAnchor = 35.0f;
        Check(!ChaseAllowed(f, 30.0f, pickup), "a mob 35 yd out that is not beating a member is held to the leash");
        Check(ChaseBound(f, 30.0f, pickup) == 30.0f, "the bound for a mob not on a member is the leash");
        f.targetAttackingParty = true;
        Check(ChaseBound(f, 30.0f, pickup) == 40.0f, "the bound for a mob on a member is the pickup radius");
        Check(ChaseBound(f, 25.0f, 10.0f) == 25.0f, "never below the leash radius in force");
        Check(ChaseBound(f, 25.0f, 33.0f) == 33.0f, "a boss anchor's leash does not shorten the pickup");
        Check(ChaseBound(f, 30.0f, 200.0f) == 200.0f, "the default radius bounds a mob on a member at 200 yd");
        // a mob beating a member next to the tank is reachable wherever the mob stands
        f.targetDistFromAnchor = 70.0f;
        f.victimDistFromTank = 10.0f;
        Check(ChaseAllowed(f, 30.0f, pickup), "a mob 70 yd out beating the healer 10 yd from the tank -> the tank goes");
        f.victimDistFromTank = 30.0f;
        Check(ChaseAllowed(f, 30.0f, pickup), "... the victim at the leash radius: still");
        f.victimDistFromTank = 31.0f;
        Check(!ChaseAllowed(f, 30.0f, pickup), "... the victim beyond it: no");
        f.targetAttackingParty = false;
        f.victimDistFromTank = 5.0f;
        Check(!ChaseAllowed(f, 30.0f, pickup), "a victim near the tank does not matter for a mob that is not beating a member");
        f.victimDistFromTank = kUnknownDist;
        f.inCombat = false;
        Check(ChaseAllowed(f, 30.0f, pickup), "out of combat the leash does not apply");
        f.inCombat = true;
        f.anchorSet = false;
        Check(ChaseAllowed(f, 30.0f, pickup), "no anchor (no fight began yet) -> no leash");

        Check(FleeingIsTarget(true, 25.0f, 30.0f), "a mob running for help inside the leash is the first kill target");
        Check(FleeingIsTarget(true, 30.0f, 30.0f), "... also at the leash radius");
        Check(!FleeingIsTarget(true, 31.0f, 30.0f), "... not beyond it: ranged members finish it or it comes back");
        Check(!FleeingIsTarget(false, 5.0f, 30.0f), "a mob that is not running is not");

        // a fight takes its own anchor, and keeps it for as long as it is the same fight
        Check(ReanchorFight(false, 0, 0, false), "no anchor yet: take one");
        Check(ReanchorFight(true, 4, 5, true), "the anchor belongs to an earlier fight: a new fight anchors again");
        Check(ReanchorFight(true, 4, 4, false), "the evidence has no open fight (the last one ended): anchor again");
        Check(ReanchorFight(true, 0, 5, true), "an anchor taken before any fight was seen is not this fight's");
        Check(!ReanchorFight(true, 5, 5, true),
              "Combat left and entered again inside one fight: the anchor stays, whatever the tank did meanwhile");
        Check(AnchorFightId(5, true) == 5 && AnchorFightId(5, false) == 0, "the anchor takes the open fight's number, else none");
        // fight 5 anchored; it ends; fight 6 starts: the first Combat entry sees either no open fight
        // or fight 6, and anchors again in both cases
        Check(ReanchorFight(true, AnchorFightId(5, true), 5, false) && ReanchorFight(true, AnchorFightId(5, true), 6, true),
              "a new fight never inherits the last one's anchor");

        // the boss anchor: at the boss's home with the boss leash, unless the fight began far away
        Check(ChaseBound(f, 25.0f, 40.0f) == 25.0f, "boss leash 25: a mob not beating a member is held to it");
        f.targetAttackingParty = true;
        Check(ChaseBound(f, 25.0f, 40.0f) == 40.0f, "boss anchor: a mob on a member is picked up within 40 yd of it");
        f.targetAttackingParty = false;
        {
            LeashFacts b = MakeLeashFacts(true, true, true, 38.0f, true, false, 20.0f);
            Check(ChaseAllowed(b, 25.0f, 40.0f), "boss fight: an add on a member 38 yd from the boss's home is picked up");
            b = MakeLeashFacts(true, true, true, 44.0f, true, false, 20.0f);
            Check(ChaseAllowed(b, 25.0f, 40.0f), "... 44 yd out, with the member 20 yd from the tank: also");
            b = MakeLeashFacts(true, true, true, 44.0f, true, false, 45.0f);
            Check(!ChaseAllowed(b, 25.0f, 40.0f), "... 44 yd out, member 45 yd from the tank: not");
        }

        // what the world says about the target -> the facts the decision is made on
        {
            // the tank holds the anchor; the healer trails 55 yd behind with a mob on it
            LeashFacts w = MakeLeashFacts(true, true, true, 70.0f, true, false, 55.0f);
            Check(w.targetAttackingParty && w.victimDistFromTank == 55.0f && w.targetDistFromAnchor == 70.0f, "facts of a mob on a member");
            Check(!ChaseAllowed(w, 30.0f, pickup), "a mob on a healer 55 yd behind the tank and 70 yd from the anchor: held");
            w = MakeLeashFacts(true, true, true, 70.0f, true, false, 12.0f);
            Check(ChaseAllowed(w, 30.0f, pickup), "the same mob on a healer next to the tank: the tank goes");
            w = MakeLeashFacts(true, true, true, 70.0f, false, false, 12.0f);
            Check(!w.targetAttackingParty && w.victimDistFromTank == kUnknownDist,
                  "a victim that is not in the party carries no distance");
            Check(!ChaseAllowed(w, 30.0f, pickup), "a mob on a stranger or a pet far out is held to the leash");
            // the tank itself is the victim: no distance to itself, only the anchor bound applies
            w = MakeLeashFacts(true, true, true, 60.0f, true, true, 0.0f);
            Check(w.targetAttackingParty && w.victimDistFromTank == kUnknownDist, "the tank as victim carries no distance");
            Check(!ChaseAllowed(w, 30.0f, pickup), "a caster 60 yd out beating the tank is left to the ranged members");
            w = MakeLeashFacts(true, true, true, 38.0f, true, true, 0.0f);
            Check(ChaseAllowed(w, 30.0f, pickup), "a mob beating the tank within the pickup radius: the tank goes");
            // the cap on the victim-near-tank clause: pickup + leash from the anchor
            w = MakeLeashFacts(true, true, true, 80.0f, true, false, 10.0f);
            Check(!ChaseAllowed(w, 30.0f, pickup), "a mob 80 yd out beating a healer next to the tank: held (a kiting healer cannot pull the tank along)");
            w = MakeLeashFacts(true, true, true, 70.0f, true, false, 10.0f);
            Check(ChaseAllowed(w, 30.0f, pickup), "... 70 yd out (pickup + leash): the cap itself is in");
            w = MakeLeashFacts(true, true, true, 50.0f, true, false, 10.0f);
            Check(ChaseAllowed(w, 30.0f, pickup), "a mob 50 yd out beating a healer 10 yd from the tank: the tank goes");
            Check(!ChaseAllowed(MakeLeashFacts(true, true, true, 71.0f, true, false, 10.0f), 30.0f, pickup), "... just beyond the cap: no");
            Check(!ChaseAllowed(MakeLeashFacts(true, true, true, 64.0f, true, false, 10.0f), 25.0f, 33.0f),
                  "a boss anchor's cap is pickup + its own leash (33 + 25 = 58)");
            Check(ChaseAllowed(MakeLeashFacts(true, true, true, 58.0f, true, false, 10.0f), 25.0f, 33.0f), "... and 58 is in");
            w = MakeLeashFacts(true, true, false, 99.0f, true, false, 1.0f);
            Check(!w.hasTarget && w.targetDistFromAnchor == 0.0f && ChaseAllowed(w, 30.0f, pickup), "no target: nothing to judge");
            w = MakeLeashFacts(false, true, true, 99.0f, true, false, 99.0f);
            Check(ChaseAllowed(w, 30.0f, pickup), "no anchor: no leash");
            w = MakeLeashFacts(true, false, true, 99.0f, true, false, 99.0f);
            Check(ChaseAllowed(w, 30.0f, pickup), "out of combat: no leash");
        }

        Check(BossAnchorAtHome(false, 0.f, 25.f), "boss pulled directly -> fight at its home");
        Check(BossAnchorAtHome(true, 12.f, 25.f), "trash fight next to the boss -> fight at its home");
        Check(!BossAnchorAtHome(true, 85.f, 25.f), "boss joined a fight 85 yd away -> fight stays there");
        f.anchorSet = true;
        f.hasTarget = false;
        Check(ChaseAllowed(f, 30.0f, pickup), "no target -> nothing to judge");
    }
}

namespace
{
    TargetCandidate T(uint64_t id, bool boss, bool caster, bool elite, float dist)
    {
        TargetCandidate c;
        c.id = id;
        c.boss = boss;
        c.caster = caster;
        c.elite = elite;
        c.distToAnchor = dist;
        return c;
    }

    void TestTargets()
    {
        {
            // a mob running for help takes the skull from a kept primary and from a totem
            std::vector<TargetCandidate> c(3);
            c[0].id = 1; c[0].elite = true; c[0].caster = true;
            c[1].id = 2; c[1].totem = true;
            c[2].id = 3; c[2].elite = true; c[2].healthPct = 12; c[2].fleeing = true;
            TargetPlan prev; prev.primary = 1;
            TargetPlan const p = PickTargetPlan(c, prev, false);
            Check(p.primary == 3, "a fleeing mob becomes the kill target over a kept primary and a totem");
            FightCandidateFacts f; f.inCombat = true; f.fleeing = true; f.distToAnchor = 50.f;
            Check(IsFightCandidate(f, 30.f, 30.f, 40.f), "a fleeing fight member stays a candidate beyond the anchor radius");
            f.fleeing = false;
            Check(!IsFightCandidate(f, 30.f, 30.f, 40.f), "an idle unit 50 yd away is not");
        }

        std::vector<TargetCandidate> pack{T(1, false, false, true, 5), T(2, false, true, true, 8),
                                          T(3, true, false, true, 10), T(4, false, false, false, 3)};
        TargetPlan p = PickTargetPlan(pack, TargetPlan(), true);
        Check(p.primary == 3, "boss is primary");
        Check(p.secondary == 2, "elite caster is secondary");
        Check(p.cc == 1, "remaining elite is the CC target");
        // no bot in the party can CC it -> no moon; the plan is otherwise the same
        {
            std::vector<TargetCandidate> noCaster = pack;
            noCaster[0].ccCastable = false;
            TargetPlan q = PickTargetPlan(noCaster, TargetPlan(), true);
            Check(q.cc == 0 && q.primary == 3 && q.secondary == 2, "no usable CC caster -> no moon");
            TargetPlan keep;
            keep.cc = 1;
            Check(PickTargetPlan(noCaster, keep, true).cc == 1,
                  "a kept moon stays through a moment of no castable CC (GCD, casting) - no flapping");
            noCaster[0].controlled = true;
            Check(PickTargetPlan(noCaster, keep, true).cc == 1, "a mob already controlled keeps its moon");
        }

        std::vector<TargetCandidate> trash{T(10, false, false, false, 9), T(11, false, true, false, 12),
                                           T(12, false, false, true, 4)};
        p = PickTargetPlan(trash, TargetPlan(), true);
        Check(p.primary == 11 && p.secondary == 12, "caster before elite before normal");
        Check(p.cc == 0, "no elite left for CC -> none");

        std::vector<TargetCandidate> twins{T(21, false, false, true, 6), T(20, false, false, true, 6)};
        Check(PickTargetPlan(twins, TargetPlan(), false).primary == 20, "equal rank and distance -> lower id (deterministic)");

        // stability: a kept target holds its slot even if something better shows up
        TargetPlan prev;
        prev.primary = 12;
        prev.secondary = 10;
        std::vector<TargetCandidate> more = trash;
        more.push_back(T(13, true, false, true, 30));
        p = PickTargetPlan(more, prev, false);
        Check(p.primary == 12 && p.secondary == 10, "plan is stable while its targets live");
        // primary died -> the best remaining takes over, secondary stays
        std::vector<TargetCandidate> after{T(10, false, false, false, 9), T(11, false, true, false, 12),
                                           T(13, true, false, true, 30)};
        p = PickTargetPlan(after, prev, false);
        Check(p.primary == 13 && p.secondary == 10, "dead primary replaced by the best remaining, secondary kept");

        // CC stability: a kept CC target is not promoted to a kill target
        TargetPlan prevCc;
        prevCc.cc = 1;
        p = PickTargetPlan(pack, prevCc, true);
        Check(p.cc == 1 && p.primary != 1 && p.secondary != 1, "kept CC target stays CC");

        Check(PickTargetPlan({}, TargetPlan(), true) == TargetPlan(), "no candidates -> empty plan");

        // what a rogue's Sap can do
        {
            SapFacts f;
            f.rank = 3; f.rogueLevel = 70; f.unitType = 7; f.unitLevel = 71;
            Check(JudgeSap(f) == SapVerdict::Possible, "sap: rank 3 on a humanoid");
            f.unitType = 1;
            Check(JudgeSap(f) == SapVerdict::RankTooLowForType, "sap: rank 3 does not hit a beast");
            f.rank = 4;
            Check(JudgeSap(f) == SapVerdict::RankTooLowForType, "sap: rank 4 below level 71 does not hit a beast either");
            f.rogueLevel = 71; f.unitLevel = 72;
            Check(JudgeSap(f) == SapVerdict::Possible, "sap: rank 4 from level 71 hits a beast");
            f.unitType = 3;
            Check(JudgeSap(f) == SapVerdict::Possible, "sap: ... and a demon");
            f.unitType = 6;
            Check(JudgeSap(f) == SapVerdict::TypeNotHit, "sap: never an undead");
            f.unitType = 7; f.unitLevel = 80;
            Check(JudgeSap(f) == SapVerdict::LevelTooHigh, "sap: a unit far above the rogue is not tried");
            f.unitLevel = 72; f.spellMaxLevel = 70;
            Check(JudgeSap(f) == SapVerdict::LevelTooHigh, "sap: the spell's own highest level counts");
            f.spellMaxLevel = 0; f.spellTypeMask = 1u << 0;
            Check(JudgeSap(f) == SapVerdict::TypeNotHit, "sap: the spell's own creature types must name the unit's");
            f = SapFacts();
            Check(JudgeSap(f) == SapVerdict::NoRank, "sap: a rogue without the spell");
        }
        // follower spacing
        {
            SpacingSpot s = ComputeSpacingSpot(0.f, 0.f, 20.f, 0.f, 8.f, 0);
            Check(s.ok && std::fabs(s.x + 8.f) < 0.01f && std::fabs(s.y) < 0.01f, "spacing: behind the tank, away from the pack");
            s = ComputeSpacingSpot(0.f, 0.f, 20.f, 0.f, 8.f, 2);
            Check(s.ok && std::fabs(s.x + 8.f) < 0.01f && std::fabs(std::fabs(s.y) - 4.f) < 0.01f, "spacing: sideways by 2 yards a slot");
            Check(!ComputeSpacingSpot(0.f, 0.f, 3.f, 0.f, 8.f, 0).ok, "spacing: a pack that is at the tank is too late");
            Check(!ComputeSpacingSpot(0.f, 0.f, 200.f, 0.f, 8.f, 0).ok, "spacing: a pack far away is no case");
            float const pd = std::sqrt(9.f * 9.f + 12.f * 12.f);
            s = ComputeSpacingSpot(0.f, 0.f, 12.f, 9.f, 10.f, 0);
            Check(s.ok && std::fabs(std::sqrt((s.x - 12.f) * (s.x - 12.f) + (s.y - 9.f) * (s.y - 9.f)) - (pd + 10.f)) < 0.01f,
                  "spacing: the spot is yards farther from the pack than the tank");
            Check(SpacingKeepsSpot(0.f, 0.f, 2.f, 2.f) && !SpacingKeepsSpot(0.f, 0.f, 4.f, 0.f), "spacing: a spot is kept while the new one is near");
            Check(SpacingOtherEnemyBlocks(18.f, 24.f), "spacing: no place toward another pack");
            Check(!SpacingOtherEnemyBlocks(18.f, 14.f), "spacing: a place farther from the other enemy than the tank is fine");
            Check(!SpacingOtherEnemyBlocks(61.f, 64.f), "spacing: an enemy on another floor is not near");
            Check(HoldPackLooksUp(PullState::Approaching) && HoldPackLooksUp(PullState::Marking) && !HoldPackLooksUp(PullState::Initiating) &&
                      HoldPackKept(PullState::Initiating) && HoldPackKept(PullState::Establishing) && !HoldPackKept(PullState::Established) &&
                      !HoldPackKept(PullState::None), "the pack of the holds is looked up before the order and kept until the fight");
            Check(SpacingKeepsOldSpot(false, true, true) && !SpacingKeepsOldSpot(true, true, true) &&
                      !SpacingKeepsOldSpot(false, false, true) && !SpacingKeepsOldSpot(false, true, false),
                  "spacing: the old spot stays while the hold is live and the pack is too near the tank for a new one");
            Check(SpacingSlot(5) == -2 && SpacingSlot(9) == 2 && SpacingSlot(7) == 0, "spacing: five slots from the guid");
        }
        // the standing spot: no rail top, no plank
        {
            SpotRingSample deck[kSpotRingPoints], rail[kSpotRingPoints], dais[kSpotRingPoints], ledge[kSpotRingPoints];
            for (size_t i = 0; i < kSpotRingPoints; ++i)
            {
                deck[i] = {true, 10.f};
                dais[i] = {true, 11.f};
                rail[i] = {false, 0.f};
                ledge[i] = {false, 0.f};
            }
            // a rail along x: level at two points of the ring, the deck below it at the points on one side, nothing on the other
            rail[0] = {true, 11.2f};
            rail[4] = {true, 11.2f};
            for (size_t i : {1, 2, 3})
                rail[i] = {true, 10.f};
            // a ledge as wide as a plank, walkable at its own height at three points
            for (size_t i : {0, 1, 4})
                ledge[i] = {true, 10.f};
            Check(JudgeStandingSpot(10.f, 10.f, deck, kSpotRingPoints) == SpotVerdict::Ok, "spot: open deck at the floor is fine");
            Check(JudgeStandingSpot(11.2f, 10.f, rail, kSpotRingPoints) == SpotVerdict::Raised, "spot: a rail top above the deck is out");
            Check(JudgeStandingSpot(10.4f, 10.f, rail, kSpotRingPoints) == SpotVerdict::Thin,
                  "spot: a small rise is not raised, but the ring is still thin");
            Check(JudgeStandingSpot(11.f, 10.f, dais, kSpotRingPoints) == SpotVerdict::Ok, "spot: a broad raised ground is no rail");
            Check(JudgeStandingSpot(10.f, 10.f, ledge, kSpotRingPoints) == SpotVerdict::Thin, "spot: a plank-wide ledge at the floor is thin");
            Check(JudgeStandingSpot(11.2f, 10.f, nullptr, 0) == SpotVerdict::Ok, "spot: nothing sampled gives no verdict");
            SpotRingSample half[kSpotRingPoints];
            for (size_t i = 0; i < kSpotRingPoints; ++i)
                half[i] = {i < 4, 10.f};
            Check(JudgeStandingSpot(10.f, 10.f, half, kSpotRingPoints) == SpotVerdict::Ok, "spot: half of the ring level is enough");
            half[3].walkable = false;
            Check(JudgeStandingSpot(10.f, 10.f, half, kSpotRingPoints) == SpotVerdict::Thin, "spot: under half of the ring level is thin");
            SpotRingSample steep[kSpotRingPoints];
            for (size_t i = 0; i < kSpotRingPoints; ++i)
                steep[i] = {true, 10.f + 2.f * (i % 2)};
            Check(JudgeStandingSpot(10.f, 10.f, steep, kSpotRingPoints) == SpotVerdict::Ok, "spot: ground that falls away on every second point holds exactly half");
            // the ring
            float dx = 0.f, dy = 0.f;
            SpotRingOffset(0, kSpotRingPoints, dx, dy);
            Check(std::fabs(dx - kSpotRingRadiusYd) < 0.001f && std::fabs(dy) < 0.001f, "spot: ring point 0 lies on the x axis");
            SpotRingOffset(2, kSpotRingPoints, dx, dy);
            Check(std::fabs(dx) < 0.001f && std::fabs(dy - kSpotRingRadiusYd) < 0.001f, "spot: ring point 2 of 8 is a quarter turn on");
            // the fall back toward the anchor
            SpacingSpot f0 = SpotFallbackPoint(0.f, 0.f, -8.f, 4.f, 0);
            Check(f0.ok && std::fabs(f0.x + 8.f) < 0.001f && std::fabs(f0.y - 4.f) < 0.001f, "spot: the first try is the spot");
            SpacingSpot f2 = SpotFallbackPoint(0.f, 0.f, -8.f, 4.f, 2);
            Check(f2.ok && std::fabs(f2.x + 4.f) < 0.001f && std::fabs(f2.y - 2.f) < 0.001f, "spot: the third try is half way to the anchor");
            SpacingSpot f3 = SpotFallbackPoint(10.f, 10.f, 2.f, 10.f, 3);
            Check(f3.ok && std::fabs(f3.x - 8.f) < 0.001f && std::fabs(f3.y - 10.f) < 0.001f, "spot: the last try is a quarter of the way out");
            Check(!SpotFallbackPoint(0.f, 0.f, -8.f, 4.f, kSpotFallbackTries).ok, "spot: no more tries after the last");
        }
        // the pet hold
        {
            PetHoldFacts f;
            Check(DecidePetHold(f) == PetHoldStep::Hold, "pet hold: no fight, a pet that is not passive is held");
            f.petPassive = true; f.weHold = true;
            Check(DecidePetHold(f) == PetHoldStep::None, "pet hold: held and quiet, nothing to do");
            f.petHasVictim = true;
            Check(DecidePetHold(f) == PetHoldStep::Hold, "pet hold: a held pet that got a victim is called off");
            f.weHold = false; f.petHasVictim = false;
            Check(DecidePetHold(f) == PetHoldStep::None, "pet hold: a pet the player set to passive is left alone");
            f = PetHoldFacts(); f.fighting = true; f.petPassive = true; f.weHold = true;
            Check(DecidePetHold(f) == PetHoldStep::Restore, "pet hold: the stance is put back when a fight is on");
            f = PetHoldFacts(); f.fighting = true; f.petHasVictim = true;
            Check(DecidePetHold(f) == PetHoldStep::None, "pet hold: in a fight a pet on a normal target is left alone");
            f.victimHeld = true;
            Check(DecidePetHold(f) == PetHoldStep::Release, "pet hold: a pet on a held unit is called off");
            f = PetHoldFacts(); f.petPassive = true; f.petRecreated = true;
            Check(DecidePetHold(f) == PetHoldStep::Default, "pet hold: a called pet that is passive with no record of ours gets the default stance");
            f.fighting = true;
            Check(DecidePetHold(f) == PetHoldStep::Default, "pet hold: ... in a fight as well");
            f.weHold = true;
            Check(DecidePetHold(f) == PetHoldStep::Restore, "pet hold: a called pet with a record of ours gets the kept stance back in a fight");
            f = PetHoldFacts(); f.petPassive = true; f.weHold = true; f.petRecreated = false;
            Check(DecidePetHold(f) == PetHoldStep::None, "pet hold: a called pet that is held already is left");
            f = PetHoldFacts(); f.orderLive = true; f.fighting = true; f.petHasVictim = true;
            Check(DecidePetHold(f) == PetHoldStep::Hold, "pet hold: while a trap order is live the pet is called off, fight or not");
            f.petPassive = true; f.petHasVictim = false; f.weHold = true;
            Check(DecidePetHold(f) == PetHoldStep::None, "pet hold: ... and left passive while the order lasts");
            f.orderLive = false;
            Check(DecidePetHold(f) == PetHoldStep::Restore, "pet hold: the stance comes back once the order is over and the fight is on");
            Check(PetHoldClass(3) && PetHoldClass(9) && !PetHoldClass(5), "pet hold: hunters and warlocks only");
            auto const keep = WithPetHold({}, true);
            Check(keep.size() == 1 && std::string(keep[0].name) == "dungeon lead pet" && keep[0].on, "pet hold strategy is owned when covered");
        }

        // the kill order skull, cross, square: the marked move up when the one before them is gone
        {
            std::vector<TargetCandidate> five{T(1, false, false, true, 5), T(2, false, false, true, 6), T(3, false, false, true, 7),
                                              T(4, false, false, false, 8), T(5, false, false, false, 9)};
            TargetPlan first = PickKillOrder(five, TargetPlan(), false, true);
            Check(first.primary == 1 && first.secondary == 2 && first.third == 3, "kill order: three marks by rank");
            std::vector<TargetCandidate> skullDead(five.begin() + 1, five.end());
            TargetPlan const next = PickKillOrder(skullDead, first, false, true);
            Check(next.primary == 2 && next.secondary == 3 && next.third == 4,
                  "kill order: the cross becomes the skull, the square the cross, a new square is picked");
            std::vector<TargetCandidate> crossDead{five[0], five[2], five[3], five[4]};
            TargetPlan const mid = PickKillOrder(crossDead, first, false, true);
            Check(mid.primary == 1 && mid.secondary == 3 && mid.third == 4, "kill order: a dead cross is replaced by the square");
            TargetPlan const noSquare = PickKillOrder(five, TargetPlan(), false, false);
            Check(noSquare.third == 0 && noSquare.primary == 1 && noSquare.secondary == 2,
                  "kill order: no square while a crowd control order wants it");
            std::vector<TargetCandidate> held = five;
            held[2].controlled = true;  // a unit under a hold (or ordered to be held) is never the square
            TargetPlan const skipHeld = PickKillOrder(held, TargetPlan(), false, true);
            Check(skipHeld.third == 4, "kill order: a held unit is not the third target");
            std::vector<TargetCandidate> twoLeft{five[0], five[1]};
            TargetPlan const few = PickKillOrder(twoLeft, first, false, true);
            Check(few.third == 0 && few.primary == 1 && few.secondary == 2, "kill order: nothing left for the square");
            // a kept square holds its slot against a better-ranked newcomer, but not against a totem
            std::vector<TargetCandidate> kept = five;
            kept.push_back(T(6, true, false, true, 4));
            TargetPlan const stay = PickKillOrder(kept, first, false, true);
            Check(stay.third == 3 || stay.primary == 6, "kill order: a kept square is not shuffled by a newcomer");
            kept.back().boss = false; kept.back().totem = true;
            Check(PickKillOrder(kept, first, false, true).primary == 6, "kill order: a totem still takes the skull");
        }

        // polymorph on the last, almost dead mob would hold the whole party
        std::vector<TargetCandidate> lastOne{T(1, false, false, true, 5)};
        p = PickTargetPlan(lastOne, prevCc, true);
        Check(p.cc == 0 && p.primary == 1, "CC'd mob is the only enemy left -> released, it is the kill target");
        std::vector<TargetCandidate> hurt = pack;
        hurt[0].healthPct = 30;  // the would-be CC target, already half dead
        p = PickTargetPlan(hurt, TargetPlan(), true);
        Check(p.cc == 0, "no new CC on a mob the party has already damaged");
        hurt[0].healthPct = 90;
        Check(PickTargetPlan(hurt, TargetPlan(), true).cc == 1, "a fresh elite still gets CC");

        // totems left standing, and a sheeped mob, must not keep the skull
        std::vector<TargetCandidate> withTotem = pack;
        withTotem.push_back(T(9, false, false, false, 20));
        withTotem.back().totem = true;
        TargetPlan prevKill;
        prevKill.primary = 3;
        p = PickTargetPlan(withTotem, prevKill, true);
        Check(p.primary == 9, "an enemy totem takes the skull, even from the kept primary");
        std::vector<TargetCandidate> sheep = trash;  // 10 normal, 11 caster, 12 elite
        sheep[1].controlled = true;                  // the caster is a sheep already
        p = PickTargetPlan(sheep, TargetPlan(), true);
        Check(p.primary != 11 && p.secondary != 11, "a crowd-controlled mob is not a kill target while others are up");
        Check(p.cc == 11, "the mob already under CC keeps the moon");
        TargetPlan prevSheep;
        prevSheep.primary = 11;
        sheep[1].controlled = true;
        Check(PickTargetPlan(sheep, prevSheep, false).primary != 11, "a kept primary that got sheeped is replaced");
        // a CC that never landed: the mob is not re-marked while it beats the healer
        std::vector<TargetCandidate> immune = pack;
        immune[0].ccRefused = true;
        TargetPlan prevImmune;
        prevImmune.cc = 1;
        p = PickTargetPlan(immune, prevImmune, true);
        Check(p.cc != 1, "a mob our CC failed on is not kept or marked for CC again");

        // fight membership is measured from the combat anchor, not the tank
        float const radius = 40.0f, leash = 30.0f, pickup = 40.0f;
        auto fight = [](bool combat, bool attacking, float dist, float victimFromTank = kUnknownDist)
        {
            FightCandidateFacts f;
            f.inCombat = combat;
            f.attackingParty = attacking;
            f.distToAnchor = dist;
            f.victimDistFromTank = victimFromTank;
            return f;
        };
        Check(IsFightCandidate(fight(true, true, 5.0f), radius, leash, pickup), "tank at the anchor: its target counts");
        // the tank moved 15 yd; a mob 10 yd from the tank's new spot is 50 yd from the anchor
        Check(!IsFightCandidate(fight(true, false, 50.0f), radius, leash, pickup),
              "neighbour near the moved tank but outside the anchor radius is not promoted");
        Check(IsFightCandidate(fight(true, false, 35.0f), radius, leash, pickup), "pack member still inside the anchor radius counts");
        Check(!IsFightCandidate(fight(true, true, 70.0f), radius, leash, pickup),
              "a mob 70 yd out beating a member far from the tank is the next group's: not in the plan");
        Check(!IsFightCandidate(fight(true, true, 60.0f, 50.0f), radius, leash, pickup),
              "a mob 60 yd out beating a member 50 yd from the tank: not in the plan");
        Check(IsFightCandidate(fight(true, true, 60.0f, 12.0f), radius, leash, pickup),
              "a mob 60 yd out beating the healer next to the tank is in the plan");
        Check(IsFightCandidate(fight(true, true, 60.0f, 30.0f), radius, leash, pickup), "... also with the victim at the leash radius");
        Check(!IsFightCandidate(fight(true, true, 80.0f, 10.0f), radius, leash, pickup),
              "a mob 80 yd out beating a healer next to the tank is beyond the cap: not in the plan");
        Check(IsFightCandidate(fight(true, true, 70.0f, 10.0f), radius, leash, pickup), "... 70 yd out: in");
        Check(!IsFightCandidate(fight(true, true, 60.0f), radius, leash, pickup),
              "a caster 60 yd out beating the tank (no distance from the tank): left to the ranged members, not in the plan");
        Check(IsFightCandidate(fight(true, true, 38.0f), radius, leash, pickup), "a mob beating the tank within the fight radius is in");
        Check(!IsFightCandidate(fight(true, true, 60.0f, 30.5f), radius, leash, pickup), "... not just beyond it");
        Check(IsFightCandidate(fight(true, true, 45.0f), radius, leash, 50.0f), "a wider pickup radius takes in a mob 45 yd out on a member");
        Check(!IsFightCandidate(fight(true, true, 45.0f), radius, leash, pickup), "... a 40 yd radius does not");
        Check(IsFightCandidate(fight(true, true, 40.0f), radius, leash, pickup), "a mob on a member at the anchor radius is in");
        Check(IsFightCandidate(fight(true, true, 150.0f), radius, leash, 200.0f),
              "with the default 200 yd radius a mob 150 yd out beating the tank is in");
        Check(!IsFightCandidate(fight(true, true, 201.0f), radius, leash, 200.0f), "... 201 yd out on the tank is not");
        Check(!IsFightCandidate(fight(true, false, 150.0f), radius, leash, 200.0f),
              "... and a mob 150 yd out that beats no member is not, whatever the radius");
        Check(!IsFightCandidate(fight(true, false, 60.0f, 5.0f), radius, leash, pickup),
              "a mob not beating a member is not helped by a member near the tank");
        Check(!IsFightCandidate(fight(false, true, 10.0f, 5.0f), radius, leash, pickup), "a unit out of combat is never a candidate");
        Check(!IsFightCandidate(fight(false, false, 3.0f), radius, leash, pickup), "idle mob next to the anchor is not part of the fight");
    }
}

namespace
{
    void TestRecovery()
    {
        {
            using G = EscalationGate;
            Check(DecideEscalationGate(false, 0, true) == G::Escalate, "leader on the ground: escalate");
            Check(DecideEscalationGate(true, 10000, true) == G::Defer, "off the ground: wait a little");
            Check(DecideEscalationGate(true, 30000, true) == G::LeaderToLastGood, "waited 30 s: leader back to its last good spot");
            Check(DecideEscalationGate(true, 30000, false) == G::Escalate, "no good spot to go to: escalate anyway, never wait forever");
        }

        RecoveryPolicy const p{60000, 60000};
        Check(DecideRecovery(RecoveryReason::None, 999999, 999999, p) == RecoveryStep::None, "no problem -> nothing to do");
        Check(DecideRecovery(RecoveryReason::PartyFragmented, 0, 0, p) == RecoveryStep::Act, "new problem -> act");
        Check(DecideRecovery(RecoveryReason::PartyFragmented, 59999, 59999, p) == RecoveryStep::Act, "inside the act window -> act");
        Check(DecideRecovery(RecoveryReason::MemberLost, 60000, 60000, p) == RecoveryStep::Escalate, "act window over -> escalate");
        Check(DecideRecovery(RecoveryReason::MemberDead, 119999, 119999, p) == RecoveryStep::Escalate, "inside escalation -> escalate");
        Check(DecideRecovery(RecoveryReason::MemberDead, 120000, 120000, p) == RecoveryStep::Abort, "escalation over -> abort (bounded)");
        Check(DecideRecovery(RecoveryReason::LeadershipLost, 500000, 500000, p) == RecoveryStep::Abort, "never an endless loop");

        // a session a player started waits for its player, bounded by kPlayerWaitMaxMs
        MasterFacts gone;  // offline: assigned, not online
        gone.assigned = true;
        Check(RecoveryWaitsForPlayer(RecoveryReason::MasterUnavailable, true, gone), "player's session: waits for a dead/offline player");
        Check(RecoveryWaitsForPlayer(RecoveryReason::MasterTooFar, true, gone), "player's session: waits for a player far away");
        Check(!RecoveryWaitsForPlayer(RecoveryReason::MasterUnavailable, false, gone), "canary session: no player to wait for");
        Check(!RecoveryWaitsForPlayer(RecoveryReason::MemberDead, true, gone), "a dead bot is not the player");
        Check(!RecoveryWaitsForPlayer(RecoveryReason::PersistentWait, true, gone), "a resource wait keeps its windows");
        MasterFacts left = gone;
        left.online = true;
        left.inGroup = false;
        Check(!RecoveryWaitsForPlayer(RecoveryReason::MasterUnavailable, true, left), "a player who left the group: the windows apply");
        MasterFacts leftOffline = gone;  // left the group, then logged out: no longer a member
        leftOffline.inGroup = false;
        Check(!RecoveryWaitsForPlayer(RecoveryReason::MasterUnavailable, true, leftOffline),
              "a player who left the group and logged out: the windows apply, online or not");
        Check(RecoveryWaitsForPlayer(RecoveryReason::MasterUnavailable, true, gone),
              "a player who only lost the connection is still a member: waited for");

        ReadinessPolicy rp;
        auto const facts = [](bool online, bool alive, bool inGroup, float distance) {
            PartyFacts f;
            f.hasGroup = true;
            f.master.assigned = true;
            f.master.online = online;
            f.master.alive = alive;
            f.master.inGroup = inGroup;
            f.master.sameMap = online;
            f.master.distance = distance;
            return f;
        };
        PartyFacts const here = facts(true, true, true, rp.leash - 1.0f);
        PartyFacts const dead = facts(true, false, true, 0.0f);
        PartyFacts const offline = facts(false, false, true, 0.0f);
        PartyFacts const far = facts(true, true, true, rp.leash + 1.0f);
        PartyFacts const outside = facts(true, true, false, 0.0f);  // online again, not (yet) in the group
        PartyFacts const nobody;

        Check(PlayerPresent(here, rp), "online, alive, in the group, within the leash: present");
        Check(!PlayerPresent(dead, rp), "a dead player is not present");
        Check(!PlayerPresent(far, rp), "a player on the map beyond the leash is not present");
        Check(!PlayerPresent(outside, rp), "a player outside the group is not present");
        Check(!PlayerPresent(nobody, rp), "no player: nobody present");

        // One guard pass as the controller runs it: the presence clock first, whatever happens next;
        // then, when the controller may judge, the recovery with its player wait. `early`: the pass
        // leaves right after opening the recovery (a bot's run back holds it). Returns the step
        // decided (None when nothing was decided).
        auto const pass = [&](RecoveryTimers& t, PartyFacts const& f, RecoveryReason observed, bool eligible, bool early,
                              uint32_t now) {
            ObservePlayerPresence(t, f, rp, now);
            if (!eligible)
            {
                if (RecoveryClosesWhenIneligible(t.reason))
                    ObserveRecovery(t, RecoveryReason::None, now);
                return RecoveryStep::None;
            }
            if (observed == RecoveryReason::None)
            {
                ObserveRecovery(t, observed, now);
                return RecoveryStep::None;
            }
            ObserveRecovery(t, observed, now);
            if (early)
                return RecoveryStep::Act;
            bool const waits = RecoveryWaitsForPlayer(observed, true, f.master, LeaderIsReference(f));
            uint32_t const away = PlayerWaitClock(t, waits, now);
            RecoveryStep step = DecideRecovery(observed, now - t.reasonSince, now - t.episodeSince, p);
            if (waits)
                step = DecidePlayerWait(away);
            return step;
        };
        using R = RecoveryReason;
        uint32_t const kSec = 1000;
        uint32_t const kMin = 60000;

        // dead, then alive at the graveyard, then on the way back: one wait, one bound
        {
            RecoveryTimers w;
            uint32_t const t0 = 1000;
            Check(pass(w, dead, R::MasterUnavailable, true, false, t0) == RecoveryStep::Act, "player wait starts");
            Check(pass(w, far, R::MasterTooFar, true, false, t0 + 5 * kMin) == RecoveryStep::Act,
                  "dead, then alive far away: the same wait goes on");
            Check(pass(w, far, R::MasterTooFar, true, false, t0 + kPlayerWaitMaxMs - kSec) == RecoveryStep::Act,
                  "inside the bound of the absence: wait");
            Check(pass(w, far, R::MasterTooFar, true, false, t0 + kPlayerWaitMaxMs) == RecoveryStep::Abort,
                  "switching reasons does not restart the wait: bounded from the first pass that missed the player");
        }
        // an absence that starts while the leader cannot judge (the party's own wipe recovery) is
        // timed from then, not from the first pass of the controller
        {
            RecoveryTimers w;
            uint32_t const t0 = 1000;
            for (uint32_t t = t0; t < t0 + 6 * kMin; t += 2 * kSec)
                pass(w, dead, R::None, false, false, t);  // the leader is dead: the player died with it
            Check(pass(w, dead, R::MasterUnavailable, true, false, t0 + 6 * kMin) == RecoveryStep::Act,
                  "the wait starts after the wipe recovery");
            Check(pass(w, far, R::MasterTooFar, true, false, t0 + kPlayerWaitMaxMs) == RecoveryStep::Abort,
                  "the 15 minutes count from the player's death, not from the end of the wipe recovery");
            RecoveryTimers v;
            for (uint32_t t = t0; t < t0 + 6 * kMin; t += 2 * kSec)
                pass(v, dead, R::None, false, false, t);
            Check(pass(v, far, R::MasterTooFar, true, false, t0 + kPlayerWaitMaxMs - kSec) == RecoveryStep::Act,
                  "an absence under 15 minutes is waited for, wipe recovery or not");
        }
        // the wait gives way: the following reason's windows start then, not at the start of the absence
        {
            RecoveryTimers w;
            uint32_t const t0 = 1000;
            pass(w, offline, R::MasterUnavailable, true, false, t0);
            pass(w, offline, R::MasterUnavailable, true, false, t0 + 150 * kSec);
            // online again, not yet back in the group: the same reason, now under the windows
            Check(pass(w, outside, R::MasterUnavailable, true, false, t0 + 152 * kSec) == RecoveryStep::Act,
                  "after a 150 s logout the player outside the group gets the full windows, not an abort");
            Check(pass(w, outside, R::MasterUnavailable, true, false, t0 + 152 * kSec + p.actMs + p.escalateMs) == RecoveryStep::Abort,
                  "a player who stays out of the group: the windows still end the session");
            // the group again within seconds: waited for as before, with the same absence
            RecoveryTimers v;
            pass(v, offline, R::MasterUnavailable, true, false, t0);
            pass(v, outside, R::MasterUnavailable, true, false, t0 + 150 * kSec);
            Check(pass(v, far, R::MasterTooFar, true, false, t0 + 154 * kSec) == RecoveryStep::Act,
                  "online and back in the group a few seconds later: the wait goes on");
            Check(pass(v, far, R::MasterTooFar, true, false, t0 + kPlayerWaitMaxMs) == RecoveryStep::Abort,
                  "... and stays bounded from the start of the absence");
        }
        // a bot's resource wait that a fight closes does not end the player's absence nor restart its bound
        {
            RecoveryTimers w;
            uint32_t const t0 = 1000;
            uint32_t t = t0;
            uint32_t firstAbort = 0;
            bool earlyAbort = false;
            while (t < t0 + kPlayerWaitMaxMs + 6 * kMin && !firstAbort)
            {
                for (uint32_t u = 0; u < 2 * kMin && !firstAbort; u += 10 * kSec, t += 10 * kSec)
                {
                    RecoveryStep const s = pass(w, far, R::MasterTooFar, true, false, t);
                    if (s != RecoveryStep::Abort)
                        continue;
                    if (t - t0 < kPlayerWaitMaxMs)
                        earlyAbort = true;
                    firstAbort = t;
                }
                if (firstAbort)
                    break;
                for (uint32_t u = 0; u < 30 * kSec; u += 10 * kSec, t += 10 * kSec)
                    pass(w, far, R::PersistentWait, true, false, t);   // a bot drinks
                for (uint32_t u = 0; u < 60 * kSec; u += 10 * kSec, t += 10 * kSec)
                    pass(w, far, R::None, false, false, t);            // a fight: the drink wait is closed
            }
            Check(!earlyAbort, "a player far away: no abort before 15 minutes of the absence");
            Check(firstAbort != 0 && firstAbort - t0 < kPlayerWaitMaxMs + 4 * kMin,
                  "fights closing a drink wait in between do not restart the 15 minutes: a player who never returns ends the session");
            Check(w.absence.since == t0, "the absence began with the first pass that missed the player");
        }
        // reasons of both kinds alternating while the player stays away: one bound
        {
            RecoveryTimers w;
            uint32_t const t0 = 1000;
            pass(w, dead, R::MasterUnavailable, true, false, t0);
            pass(w, dead, R::MemberDead, true, false, t0 + 4 * kMin);
            pass(w, dead, R::PersistentWait, true, false, t0 + 5 * kMin);
            pass(w, far, R::None, true, false, t0 + 6 * kMin);  // a pass that sees no reason at all
            Check(w.absence.since == t0, "no recovery open or closed ends the absence");
            Check(pass(w, far, R::MasterTooFar, true, false, t0 + kPlayerWaitMaxMs) == RecoveryStep::Abort,
                  "bot and player reasons in between: still one absence");
        }
        // the player back: only a minute of presence ends the absence
        {
            RecoveryTimers w;
            uint32_t const t0 = 1000;
            pass(w, far, R::MasterTooFar, true, false, t0);
            uint32_t t = t0 + 30 * kSec;
            for (; t < t0 + 30 * kSec + 50 * kSec; t += 2 * kSec)
                pass(w, here, R::None, true, false, t);
            Check(w.absence.since == t0, "present for less than a minute: still the same absence");
            pass(w, far, R::MasterTooFar, true, false, t);
            Check(w.absence.backSince == 0, "away again: the presence minute starts over");
            Check(w.absence.since == t0, "... within the same absence");
            for (t += 2 * kSec; t < t0 + 200 * kSec; t += 2 * kSec)
                pass(w, here, R::None, true, false, t);
            Check(w.absence.since == 0, "present for a minute: the absence ends");
            Check(pass(w, offline, R::MasterUnavailable, true, false, t0 + 16 * kMin) == RecoveryStep::Act,
                  "the next absence 16 minutes later: a new wait, not an abort");
        }
        // the telemetry of an absence: one start, one end, nothing in between
        {
            RecoveryTimers w;
            uint32_t const t0 = 1000;
            int starts = 0, ends = 0;
            uint32_t endMs = 0;
            AbsenceCause startCause = AbsenceCause::None, endCause = AbsenceCause::None;
            auto const tick = [&](PartyFacts const& f, uint32_t now) {
                PresenceChange const c = ObservePlayerPresence(w, f, rp, now);
                starts += c.kind == PresenceChange::Kind::Started;
                if (c.kind == PresenceChange::Kind::Started && starts == 1)
                    startCause = c.cause;
                if (c.kind == PresenceChange::Kind::Ended)
                {
                    ++ends;
                    endMs = c.awayMs;
                    endCause = c.cause;
                }
            };
            tick(here, t0);
            Check(starts == 0 && ends == 0, "a present player: no absence, no event");
            for (uint32_t t = t0 + 2 * kSec; t < t0 + 3 * kMin; t += 2 * kSec)
                tick(t < t0 + 20 * kSec ? dead : far, t);  // dead, then alive far away: one absence
            Check(starts == 1 && ends == 0, "dead, then far away: one start, no end");
            for (uint32_t t = t0 + 3 * kMin; t < t0 + 3 * kMin + 50 * kSec; t += 2 * kSec)
                tick(here, t);
            tick(far, t0 + 3 * kMin + 50 * kSec);  // back for under a minute, away again
            Check(starts == 1 && ends == 0, "a short return does not end the absence nor start another");
            for (uint32_t t = t0 + 4 * kMin; t <= t0 + 4 * kMin + kMin; t += 2 * kSec)
                tick(here, t);
            Check(starts == 1 && ends == 1, "back for a minute: one end");
            Check(endMs == t0 + 4 * kMin - (t0 + 2 * kSec), "the end reports the time away until the player came back");
            tick(here, t0 + 6 * kMin);
            Check(starts == 1 && ends == 1, "present again: nothing more");
            tick(offline, t0 + 7 * kMin);
            Check(starts == 2, "the next absence starts again");
            Check(startCause == AbsenceCause::Dead && endCause == AbsenceCause::BeyondLeash,
                  "the start says dead, the end says beyond the leash: the cause in force when it ended");
            Check(AbsenceCauseOf(offline, rp) == AbsenceCause::Offline && AbsenceCauseOf(dead, rp) == AbsenceCause::Dead &&
                      AbsenceCauseOf(outside, rp) == AbsenceCause::LeftGroup && AbsenceCauseOf(far, rp) == AbsenceCause::BeyondLeash &&
                      AbsenceCauseOf(here, rp) == AbsenceCause::None,
                  "why the player is missing");
            PartyFacts otherMap = here;
            otherMap.master.sameMap = false;
            Check(AbsenceCauseOf(otherMap, rp) == AbsenceCause::OtherMap, "... on another map");
        }
        // The leader's own absence is not the player's: the party's position is the leader's only while
        // it is alive, in the world and on the dungeon's map.
        {
            auto const leader = [](PartyFacts f, bool alive, bool onDungeonMap) {
                f.leaderAlive = alive;
                f.leaderOnDungeonMap = onDungeonMap;
                return f;
            };
            // as the party state sees them with the leader in the graveyard's map: the player is
            // alive in the dungeon, which is another map from there
            PartyFacts inDungeon = here;
            inDungeon.master.sameMap = false;
            Check(LeaderIsReference(here) && !LeaderIsReference(leader(here, false, true)) &&
                      !LeaderIsReference(leader(here, true, false)),
                  "alive and on the dungeon's map: the reference; a corpse beside the player or a leader on another map: not");
            PartyFacts gone = here;
            gone.leaderInWorld = false;
            Check(!LeaderIsReference(gone), "a leader out of the world is no reference");

            // wipe -> the leader released to the graveyard's map, the player alive in the dungeon -> the
            // leader runs back -> the player is present: no absence at all
            {
                RecoveryTimers w;
                bool everAbsent = false, everRecovering = false;
                auto const tick = [&](PartyFacts const& f, uint32_t now, bool eligible) {
                    // the controller's view: the player too far from a leader that is not the party is no reason
                    pass(w, f, PlayerPresent(f, rp) ? R::None : RecoveryObservedFor(R::MasterTooFar, f), eligible, false, now);
                    everAbsent = everAbsent || w.absence.since != 0;
                    everRecovering = everRecovering || w.reason != R::None;
                };
                uint32_t t = 1000;
                for (; t < 1000 + 30 * kSec; t += 2 * kSec)
                    tick(here, t, true);
                for (; t < 1000 + 2 * kMin; t += 2 * kSec)
                    tick(leader(here, false, true), t, false);                  // the leader dies in the dungeon
                for (; t < 1000 + 9 * kMin; t += 2 * kSec)
                    tick(leader(inDungeon, false, false), t, false);            // a ghost at the graveyard, running back
                for (; t < 1000 + 13 * kMin; t += 2 * kSec)
                    tick(leader(inDungeon, true, false), t, true);              // revived outside, walking to the portal
                for (; t < 1000 + 15 * kMin; t += 2 * kSec)
                    tick(leader(here, true, true), t, true);                    // back in the dungeon
                Check(!everAbsent, "the leader's own run back: the player never counted as missing");
                Check(!everRecovering, "... and it opened no recovery");
            }
            // an open absence is frozen while the leader is not the reference: its time is left out
            {
                RecoveryTimers w;
                uint32_t const t0 = 1000;
                uint32_t t = t0;
                for (; t < t0 + 5 * kMin; t += 10 * kSec)
                    pass(w, far, R::MasterTooFar, true, false, t);
                uint32_t const frozenFrom = t;
                PartyFacts const farGhost = leader(far, false, false);
                for (; t < frozenFrom + 10 * kMin; t += 10 * kSec)
                    pass(w, farGhost, RecoveryObservedFor(R::MasterTooFar, farGhost), false, false, t);
                Check(w.absence.since != 0, "the leader's absence does not end the player's");
                Check(pass(w, far, R::MasterTooFar, true, false, t) == RecoveryStep::Act, "the leader back: still waiting");
                Check(pass(w, far, R::MasterTooFar, true, false, t + 10 * kMin - 10 * kSec) == RecoveryStep::Act,
                      "10 minutes of the leader's run back are not charged: 5 + 10 minutes of observed absence not yet over");
                Check(pass(w, far, R::MasterTooFar, true, false, t + 10 * kMin) == RecoveryStep::Abort,
                      "a player who never comes back is waited for 15 minutes of observed absence, then it ends");
            }
            // a leader that is dead beside the player is not a presence either: the minute needs the leader back
            {
                RecoveryTimers w;
                uint32_t const t0 = 1000;
                pass(w, far, R::MasterTooFar, true, false, t0);
                uint32_t t = t0 + 10 * kSec;
                for (; t < t0 + 4 * kMin; t += 2 * kSec)
                    pass(w, leader(here, false, true), R::None, false, false, t);
                Check(w.absence.since != 0, "the player beside a dead leader is not back");
                for (uint32_t u = 0; u < 50 * kSec; u += 2 * kSec, t += 2 * kSec)
                    pass(w, here, R::None, true, false, t);
                Check(w.absence.since != 0, "less than a minute beside the revived leader");
                for (uint32_t u = 0; u < 20 * kSec; u += 2 * kSec, t += 2 * kSec)
                    pass(w, here, R::None, true, false, t);
                Check(w.absence.since == 0, "a minute beside the leader: back");
            }
            // causes that do not depend on the leader count whatever it does
            {
                RecoveryTimers w;
                uint32_t const t0 = 1000;
                PartyFacts const ghostDead = leader(dead, false, false);
                pass(w, leader(here, false, false), R::None, false, false, t0);
                Check(w.absence.since == 0, "alive with the leader away: nothing");
                PresenceChange c = ObservePlayerPresence(w, ghostDead, rp, t0 + 10 * kSec);
                Check(c.kind == PresenceChange::Kind::Started && c.cause == AbsenceCause::Dead,
                      "the player dies while the leader runs back: counted from the death");
                for (uint32_t t = t0 + 20 * kSec; t < t0 + 6 * kMin; t += 10 * kSec)
                    pass(w, ghostDead, R::None, false, false, t);
                Check(pass(w, dead, R::MasterUnavailable, true, false, t0 + 6 * kMin) == RecoveryStep::Act, "the wait goes on");
                Check(pass(w, dead, R::MasterUnavailable, true, false, t0 + 10 * kSec + kPlayerWaitMaxMs) == RecoveryStep::Abort,
                      "15 minutes from the player's death, the leader's walk or not");
                RecoveryTimers o;
                PresenceChange c2 = ObservePlayerPresence(o, leader(offline, false, false), rp, t0);
                Check(c2.kind == PresenceChange::Kind::Started && c2.cause == AbsenceCause::Offline, "offline counts too");
                RecoveryTimers g;
                PresenceChange c3 = ObservePlayerPresence(g, leader(outside, true, false), rp, t0);
                Check(c3.kind == PresenceChange::Kind::Started && c3.cause == AbsenceCause::LeftGroup, "... and leaving the group");
            }
            // a player who left the dungeon while the leader is inside is absent
            {
                RecoveryTimers w;
                PartyFacts outOfDungeon = here;
                outOfDungeon.master.sameMap = false;
                PresenceChange const c = ObservePlayerPresence(w, outOfDungeon, rp, 1000);
                Check(c.kind == PresenceChange::Kind::Started && c.cause == AbsenceCause::OtherMap,
                      "the leader in the dungeon, the player outside: an absence on another map");
                Check(RecoveryObservedFor(R::MasterTooFar, outOfDungeon) == R::MasterTooFar, "a recovery for it");
            }
            Check(RecoveryObservedFor(R::MasterTooFar, leader(far, false, false)) == R::None,
                  "too far from a leader that is not the party: no recovery");
            Check(RecoveryObservedFor(R::MasterUnavailable, leader(offline, false, false)) == R::MasterUnavailable &&
                      RecoveryObservedFor(R::PartyFragmented, leader(far, false, false)) == R::PartyFragmented,
                  "other reasons are untouched");
            Check(!RecoveryWaitsForPlayer(R::MasterTooFar, true, far.master, false) &&
                      RecoveryWaitsForPlayer(R::MasterUnavailable, true, offline.master, false),
                  "no wait for 'too far' from a leader that is not the party; one for an offline player");
            // the stall watch: a leader that does not get back is watched, a gone player still waited for
            Check(!LivenessWaitsForPlayer(true, leader(far, true, false), rp, 0, 0),
                  "a leader outside the dungeon, the player 'far': not exempt - the leader is what is stuck");
            Check(LivenessWaitsForPlayer(true, leader(dead, false, false), rp, kPlayerWaitMaxMs - 1, 0) &&
                      !LivenessWaitsForPlayer(true, leader(dead, false, false), rp, kPlayerWaitMaxMs, 0),
                  "a dead player: exempt for 15 minutes whatever the leader does");
        }
        // left the group and logged out: the windows from the first pass, not 15 minutes
        {
            PartyFacts const leftAndGone = facts(false, false, false, 0.0f);
            RecoveryTimers w;
            uint32_t const t0 = 1000;
            Check(pass(w, leftAndGone, R::MasterUnavailable, true, false, t0) == RecoveryStep::Act, "windows start");
            Check(pass(w, leftAndGone, R::MasterUnavailable, true, false, t0 + p.actMs + p.escalateMs) == RecoveryStep::Abort,
                  "a player who left and logged out ends the session at the windows, not at 15 minutes");
            RecoveryTimers v;  // a dropped connection: still a member, waited for
            pass(v, offline, R::MasterUnavailable, true, false, t0);
            Check(pass(v, offline, R::MasterUnavailable, true, false, t0 + 10 * kMin) == RecoveryStep::Act,
                  "a player who crashed: waited for");
            Check(AbsenceCauseOf(leftAndGone, rp) == AbsenceCause::LeftGroup, "leaving the group is named before the disconnect");
        }
        // a wait that closes for a moment is not resumed with its old clocks
        {
            PartyFacts const leftAndBack = outside;
            RecoveryTimers w;
            uint32_t const t0 = 1000;
            for (uint32_t t = t0; t < t0 + 10 * kMin; t += 10 * kSec)
                pass(w, offline, R::MasterUnavailable, true, false, t);
            pass(w, here, R::None, true, false, t0 + 10 * kMin);  // online and with the party for a pass
            Check(pass(w, leftAndBack, R::MasterUnavailable, true, false, t0 + 10 * kMin + 20 * kSec) == RecoveryStep::Act,
                  "left the group right after a long wait: the windows start then, not an old episode");
        }
        // the leash itself is within it
        {
            PartyFacts atLeash = here;
            atLeash.master.distance = rp.leash;
            Check(PlayerPresent(atLeash, rp) && AbsenceCauseOf(atLeash, rp) == AbsenceCause::None, "exactly at the leash: present");
            atLeash.master.distance = std::nextafter(rp.leash, 1e9f);
            Check(!PlayerPresent(atLeash, rp) && AbsenceCauseOf(atLeash, rp) == AbsenceCause::BeyondLeash,
                  "just beyond the leash: absent, and the cause agrees");
        }
        // a clock reading of 0 is a time like any other
        {
            RecoveryTimers w;
            PresenceChange const c = ObservePlayerPresence(w, far, rp, 0);
            Check(c.kind == PresenceChange::Kind::Started && w.absence.since != 0, "an absence that starts at clock 0 is open");
            Check(ObservePlayerPresence(w, far, rp, 2000).kind == PresenceChange::Kind::None, "... and starts once");
            RecoveryTimers v;
            Check(PlayerWaitClock(v, true, 0) == 0 && v.absence.since != 0, "a wait at clock 0 starts its clock");
            Check(PlayerAbsentMs(v, 0) == 0 && PlayerAfkMs(v, 0) == 0, "no time away at the same reading");
            // the freeze never leaves an open absence at 0 (which would mean "none")
            RecoveryTimers f;
            f.absence.since = 0xFFFFFF00u;
            f.absence.cause = AbsenceCause::BeyondLeash;
            f.presenceSeen = 1000;
            PartyFacts const gap = [&] { PartyFacts g = far; g.leaderAlive = false; return g; }();
            ObservePlayerPresence(f, gap, rp, 1000 + 0x100);
            Check(f.absence.since == 1, "a frozen absence whose clock wraps to 0 stays open");
        }
        // presence counts through fights, where the controller does not judge: a closed drink wait
        // neither ends the absence at once nor needs more than the minute
        {
            RecoveryTimers w;
            uint32_t const t0 = 1000;
            pass(w, far, R::MasterTooFar, true, false, t0);
            pass(w, here, R::PersistentWait, true, false, t0 + 20 * kSec);
            pass(w, here, R::None, false, false, t0 + 22 * kSec);  // the fight closes the drink wait
            Check(w.reason == R::None && w.absence.since == t0,
                  "closing the wait of a fight leaves the absence alone: the player was not back for a minute");
            for (uint32_t t = t0 + 24 * kSec; t < t0 + 3 * kMin; t += 2 * kSec)
                pass(w, here, R::None, false, false, t);
            Check(w.absence.since == 0, "a fight with the player in the party for a minute ends the absence");
        }
        // a bot's run back returns early: the presence clock still runs, and a new absence is new
        {
            RecoveryTimers w;
            uint32_t const t0 = 1000;
            pass(w, far, R::MasterTooFar, true, false, t0);
            uint32_t t = t0 + 10 * kSec;
            for (; t < t0 + 3 * kMin; t += 2 * kSec)
                pass(w, here, R::MemberDead, true, true, t);  // a dead bot walks back; the controller leaves early
            Check(w.absence.since == 0, "the player back during a run back: the absence ends");
            uint32_t const t1 = t0 + 10 * kMin;
            pass(w, dead, R::MemberDead, true, true, t1);  // the player dies while the run back goes on
            Check(w.absence.since == t1, "a new absence starts at its own first pass");
            Check(pass(w, dead, R::MasterUnavailable, true, false, t1 + 2 * kMin) == RecoveryStep::Act, "a new wait");
            Check(pass(w, far, R::MasterTooFar, true, false, t1 + kPlayerWaitMaxMs - kSec) == RecoveryStep::Act,
                  "the new absence gets its own full 15 minutes");
            Check(pass(w, far, R::MasterTooFar, true, false, t1 + kPlayerWaitMaxMs) == RecoveryStep::Abort,
                  "... and no more");
        }
        // passes with a gap (a pause) do not add up to a minute
        {
            RecoveryTimers w;
            uint32_t const t0 = 1000;
            pass(w, far, R::MasterUnavailable, true, false, t0);
            pass(w, here, R::None, true, false, t0 + 2 * kSec);
            pass(w, here, R::None, true, false, t0 + 182 * kSec);
            Check(w.absence.since == t0, "one sample before and one after a 3 min pause: not a minute present");
        }
        // a session without a player has no absence
        {
            RecoveryTimers w;
            pass(w, offline, R::MasterUnavailable, true, false, 1000);
            Check(w.absence.since == 1000, "a player's session counts the absence");
            pass(w, nobody, R::None, true, false, 3000);
            Check(w.absence.since == 0, "no player owns the session: nothing to time");
        }
        Check(DecidePlayerWait(240000) == RecoveryStep::Act, "a player back from the graveyard after 4 min: still waited for");
        Check(DecidePlayerWait(kPlayerWaitMaxMs - 1) == RecoveryStep::Act, "inside the player wait: wait");
        Check(DecidePlayerWait(kPlayerWaitMaxMs) == RecoveryStep::Abort, "the player wait is bounded");

        // a reason change restarts that reason's clock; the episode stays bounded
        RecoveryTimers t;
        uint32_t now = 1000;
        Check(ObserveRecovery(t, RecoveryReason::PartyFragmented, now), "first problem starts a recovery");
        now += 20000;  // fragmented for 20 s
        Check(ObserveRecovery(t, RecoveryReason::MemberLost, now), "reason change starts a new recovery");
        Check(now - t.reasonSince == 0 && t.step == RecoveryStep::None, "fragmented 20 s -> lost: elapsed restarts from 0");
        Check(now - t.episodeSince == 20000, "the episode clock keeps running across the change");
        Check(DecideRecovery(t.reason, now - t.reasonSince, now - t.episodeSince, p) == RecoveryStep::Act,
              "new reason starts at act, not near escalation");

        t = RecoveryTimers();
        now = 5000;
        ObserveRecovery(t, RecoveryReason::MemberDead, now);  // healer dead
        now += 70000;  // past its act window
        Check(DecideRecovery(t.reason, now - t.reasonSince, now - t.episodeSince, p) == RecoveryStep::Escalate,
              "dead healer after 70 s -> escalate");
        ObserveRecovery(t, RecoveryReason::PartyFragmented, now);
        Check(DecideRecovery(t.reason, now - t.reasonSince, now - t.episodeSince, p) == RecoveryStep::Act,
              "dead -> fragmented gets its own independent timeout");

        t = RecoveryTimers();
        now = 0;
        ObserveRecovery(t, RecoveryReason::PartyFragmented, now);
        Check(!ObserveRecovery(t, RecoveryReason::PartyFragmented, now + 30000) && t.reasonSince == 0,
              "same reason again keeps its clock");

        // flapping between two reasons every 50 s never escalates per reason, but the episode cap ends it
        t = RecoveryTimers();
        now = 0;
        RecoveryStep last = RecoveryStep::None;
        uint32_t abortAt = 0;
        for (int i = 0; i < 20 && last != RecoveryStep::Abort; ++i)
        {
            ObserveRecovery(t, i % 2 ? RecoveryReason::MemberLost : RecoveryReason::PartyFragmented, now);
            last = DecideRecovery(t.reason, now - t.reasonSince, now - t.episodeSince, p);
            abortAt = now;
            now += 50000;
        }
        Check(last == RecoveryStep::Abort && abortAt < p.EpisodeCapMs() + 50000,
              "flapping reasons are bounded by the episode cap");

        Check(!ObserveRecovery(t, RecoveryReason::None, now) && t.reason == RecoveryReason::None && t.episodeSince == 0,
              "problem gone -> clocks cleared");

        // a straggler stuck on terrain - caught up while the leader walks back, behind again
        // 20 s after it walks on - is one episode that reaches escalation, not a fresh act forever
        t = RecoveryTimers();
        now = 0;
        bool escalated = false;
        for (int i = 0; i < 10 && !escalated; ++i)
        {
            ObserveRecovery(t, RecoveryReason::PartyFragmented, now, 7);
            escalated = DecideRecovery(t.reason, now - t.reasonSince, now - t.episodeSince, p) == RecoveryStep::Escalate;
            now += 12000;
            ObserveRecovery(t, RecoveryReason::None, now);
            now += 20000;
        }
        Check(escalated && now < 160000, "relapsing straggler escalates within ~2 act windows");
        t = RecoveryTimers();
        ObserveRecovery(t, RecoveryReason::PartyFragmented, 0, 7);
        ObserveRecovery(t, RecoveryReason::None, 10000);
        Check(ObserveRecovery(t, RecoveryReason::PartyFragmented, 30000, 7) && t.relapse && t.reasonSince == 0,
              "same reason + member soon after -> resumes the old clock");
        t = RecoveryTimers();
        ObserveRecovery(t, RecoveryReason::PartyFragmented, 0, 7);
        ObserveRecovery(t, RecoveryReason::None, 10000);
        ObserveRecovery(t, RecoveryReason::PartyFragmented, 30000, 8);
        Check(!t.relapse && t.reasonSince == 30000, "another member -> fresh recovery");
        t = RecoveryTimers();
        ObserveRecovery(t, RecoveryReason::PartyFragmented, 0, 7);
        ObserveRecovery(t, RecoveryReason::None, 10000);
        ObserveRecovery(t, RecoveryReason::PartyFragmented, 10000 + kRecoveryRelapseMs, 7);
        Check(!t.relapse && t.reasonSince == 10000 + kRecoveryRelapseMs, "long after it cleared -> fresh recovery");

        // A straggler brought to the leader (escalated) and stuck again soon after is a new problem
        // with fresh windows - not the old clocks run on into Abort
        t = RecoveryTimers();
        ObserveRecovery(t, RecoveryReason::PartyFragmented, 0, 7);
        t.step = RecoveryStep::Escalate;
        ObserveRecovery(t, RecoveryReason::None, 62000);
        Check(ObserveRecovery(t, RecoveryReason::PartyFragmented, 100000, 7) && !t.relapse && t.reasonSince == 100000 &&
                  t.step == RecoveryStep::None,
              "stuck again after an escalation -> fresh recovery");
        Check(DecideRecovery(t.reason, 0, 100000 - t.episodeSince, p) == RecoveryStep::Act,
              "...which starts at act, not at abort");
        t = RecoveryTimers();
        ObserveRecovery(t, RecoveryReason::PartyFragmented, 0, 7);  // still at Act when it cleared
        ObserveRecovery(t, RecoveryReason::None, 20000);
        Check(ObserveRecovery(t, RecoveryReason::PartyFragmented, 40000, 7) && t.relapse,
              "a relapse of a recovery that never escalated still resumes (the walk-back loop)");

        // A straggler standing still is stuck: no walk back, bring it (after kStuckStragglerMs)
        Check(EscalateStuckStraggler(RecoveryStep::Act, RecoveryReason::PartyFragmented, kStuckStragglerMs) ==
                  RecoveryStep::Escalate,
              "a straggler still for 10 s -> escalate at once");
        Check(EscalateStuckStraggler(RecoveryStep::Act, RecoveryReason::PartyFragmented, kStuckStragglerMs - 1) ==
                  RecoveryStep::Act,
              "a straggler that moved a moment ago -> keep walking back");
        Check(EscalateStuckStraggler(RecoveryStep::Act, RecoveryReason::PersistentWait, 600000) == RecoveryStep::Act,
              "only a fragmented party escalates early (never a human-only wait)");

        // Ordinary waits are timed one by one: drinking again 40 s after the last drink is a fresh
        // wait, not the old one resumed (it would reach Abort from the first drink's start)
        t = RecoveryTimers();
        ObserveRecovery(t, RecoveryReason::PersistentWait, 1900);
        ObserveRecovery(t, RecoveryReason::None, 9900);
        Check(ObserveRecovery(t, RecoveryReason::PersistentWait, 64000) && !t.relapse && t.reasonSince == 64000 &&
                  t.episodeSince == 64000,
              "persistent wait soon after another -> fresh clocks");
        Check(DecideRecovery(t.reason, 118000 - 64000, 118000 - t.episodeSince, p) == RecoveryStep::Act,
              "the third minute of a run is not an abort for a 54 s wait");

        // straggler A escalated, then B falls behind - B gets its own window
        t = RecoveryTimers();
        ObserveRecovery(t, RecoveryReason::PartyFragmented, 0, 7);
        t.step = RecoveryStep::Escalate;
        Check(ObserveRecovery(t, RecoveryReason::PartyFragmented, 70000, 8) && t.reasonSince == 70000 &&
                  t.step == RecoveryStep::None && t.episodeSince == 0,
              "same reason, another member -> new recovery, episode goes on");
        Check(DecideRecovery(t.reason, 70000 - t.reasonSince, 70000 - t.episodeSince, p) == RecoveryStep::Act,
              "the second straggler starts at act, not at abort");
        Check(!ObserveRecovery(t, RecoveryReason::PartyFragmented, 80000, 8), "same member again -> same recovery");
        t = RecoveryTimers();
        ObserveRecovery(t, RecoveryReason::PartyFragmented, 0, 7);
        Check(!ObserveRecovery(t, RecoveryReason::PartyFragmented, 30000, 8) && t.reasonSince == 0,
              "farthest member swaps while still acting -> clock keeps running (escalation is reached)");

        Check(RecoveryFor(ReadyStatus::Fragmented, true) == RecoveryReason::PartyFragmented, "fragmented -> regroup");
        Check(RecoveryFor(ReadyStatus::MemberLost, true) == RecoveryReason::MemberLost, "lost member -> recovery");
        Check(RecoveryFor(ReadyStatus::MemberDead, true) == RecoveryReason::MemberDead, "dead member -> recovery");
        Check(RecoveryFor(ReadyStatus::HealerUnavailable, false) == RecoveryReason::MemberDead, "dead healer -> member dead");
        Check(RecoveryFor(ReadyStatus::HealerUnavailable, true) == RecoveryReason::MemberLost, "healer elsewhere -> member lost");

        // these five map to recoveries, so none of them can hold a manual session open forever -
        // see DungeonLeadKernels.h's RecoveryFor.
        Check(RecoveryFor(ReadyStatus::MasterUnavailable, true) == RecoveryReason::MasterUnavailable,
              "dead/disconnected/departed master -> bounded recovery, not an indefinite wait");
        Check(RecoveryFor(ReadyStatus::MasterTooFar, true) == RecoveryReason::MasterTooFar,
              "master beyond the leash -> bounded recovery, distinct from MasterUnavailable");
        Check(RecoveryFor(ReadyStatus::Drinking, true) == RecoveryReason::PersistentWait, "drinking -> persistent wait");
        Check(RecoveryFor(ReadyStatus::LowHealth, true) == RecoveryReason::PersistentWait, "low health -> persistent wait");
        Check(RecoveryFor(ReadyStatus::LowHealerMana, true) == RecoveryReason::PersistentWait, "low healer mana -> persistent wait");
        // still not recoveries: these three are not in RecoveryFor's switch at all
        Check(RecoveryFor(ReadyStatus::Ready, true) == RecoveryReason::None, "ready -> no recovery");
        Check(RecoveryFor(ReadyStatus::PartyInCombat, true) == RecoveryReason::None, "a fight is the class AI's business, not a recovery");
        Check(RecoveryFor(ReadyStatus::PartySpread, true) == RecoveryReason::None, "spread (pulls only) holds the pull itself, no recovery needed");

        // A dead/departed master never comes back: the clock reaches Abort within the normal
        // act+escalate window, same bound as every other reason (RecoveryController's Escalate
        // step is a no-op for it either way - who is never a bot - so Act and Escalate are
        // functionally identical waits; Abort is what actually ends it).
        Check(DecideRecovery(RecoveryReason::MasterUnavailable, 0, 0, p) == RecoveryStep::Act,
              "master just went unavailable -> act (wait)");
        Check(DecideRecovery(RecoveryReason::MasterUnavailable, 119999, 119999, p) == RecoveryStep::Escalate,
              "master still unavailable, inside escalation -> escalate (still just a wait)");
        Check(DecideRecovery(RecoveryReason::MasterUnavailable, 120000, 120000, p) == RecoveryStep::Abort,
              "master never came back -> abort, bounded like every other reason");

        // A master 70 yd away is beyond the 60 yd leash (MasterTooFar) but inside the 90 yd hard
        // range (not Fragmented) - distinguishing the two matters: MasterTooFar is "wait for the
        // human", Fragmented would (for a bot) imply walking back to them instead.
        {
            PartyFacts tooFar = Party();
            tooFar.master.distance = 70.0f;
            Readiness const r = EvaluateReadiness(tooFar, kReady, ReadyPurpose::Walk);
            Check(r.status == ReadyStatus::MasterTooFar, "master 70 yd away (past 60 leash, inside 90 hard range) -> MasterTooFar");
            Check(RecoveryFor(r.status, true) == RecoveryReason::MasterTooFar, "-> bounded recovery, not silently stalled");
            Check(DecideRecovery(RecoveryReason::MasterTooFar, 120000, 120000, p) == RecoveryStep::Abort,
                  "master still too far after the full window -> abort");
        }

        // Persistent vs. momentary waits (Drinking/LowHealth/LowHealerMana): DecideRecovery itself
        // already bounds this with no extra grace period needed - a momentary instance clears
        // (observed -> None) long before the act window, same as every other reason; a persistent
        // one reaches Abort exactly like MasterUnavailable above.
        Check(DecideRecovery(RecoveryReason::PersistentWait, 0, 0, p) == RecoveryStep::Act,
              "someone just sat down / dropped low -> act (wait), not an immediate escalation");
        Check(DecideRecovery(RecoveryReason::PersistentWait, 500, 500, p) == RecoveryStep::Act,
              "half a second of drinking -> still just a wait, nowhere near escalate/abort");
        Check(DecideRecovery(RecoveryReason::PersistentWait, 120000, 120000, p) == RecoveryStep::Abort,
              "someone stuck drinking/low/out of mana for the full window -> abort, bounded");
        {
            // A momentary sit (one tick, then up again) clears via the generic None branch before
            // the clock ever advances past Act - RecoveryTimers never even reaches Escalate.
            RecoveryTimers mt;
            uint32_t mNow = 0;
            Check(ObserveRecovery(mt, RecoveryReason::PersistentWait, mNow), "member sits down -> recovery starts");
            mNow += 2000;  // two seconds of drinking
            Check(DecideRecovery(mt.reason, mNow - mt.reasonSince, mNow - mt.episodeSince, p) == RecoveryStep::Act,
                  "2 s into drinking -> still act, far from escalate");
            Check(!ObserveRecovery(mt, RecoveryReason::None, mNow) && mt.reason == RecoveryReason::None,
                  "member stands back up -> recovery clears, never escalated");
        }

        ActiveFacts a = Active(LeadState::WaitingReady);
        a.walkReady = false;
        a.recovering = true;
        Check(DecideActive(a).next == LeadState::Recovery, "open recovery -> Recovery state");
        a.anyInCombat = true;
        Check(DecideActive(a).next == LeadState::Combat, "combat interrupts recovery");
        a = Active(LeadState::Recovery);
        Check(DecideActive(a).next == LeadState::Travelling, "recovery resolved, ready -> Travelling");
    }

    // How often a bot is brought to the leader before the run gives up on keeping the party together.
    void TestStragglerLimits()
    {
        StragglerBrought c;
        Check(StragglerLimitHit(c, 2) == StragglerLimit::None, "never brought: no limit");
        CountStragglerBrought(c, 2);
        CountStragglerBrought(c, 2);
        Check(StragglerLimitHit(c, 2) == StragglerLimit::None, "twice on a step: no limit");
        CountStragglerBrought(c, 2);
        Check(StragglerBroughtOnStep(c, 2) == kMaxStragglerBroughtPerStep, "three on the step");
        Check(StragglerLimitHit(c, 2) == StragglerLimit::Step, "the third bring on one step is the step's limit");
        Check(StragglerLimitHit(c, 3) == StragglerLimit::None, "the party on another step is not at the limit");
        Check(StragglerBroughtOnStep(c, 3) == 0, "a count made on another step is not this step's");
        CountStragglerBrought(c, 3);
        Check(c.onStep == 1 && c.inRun == 4, "route progress starts the step's count over, not the run's");
        Check(StragglerLimitHit(c, 3) == StragglerLimit::None, "the fourth bring of the run, the first on its step: allowed");
        // a bot brought on steps 2, 6, 6 and then at step 11
        StragglerBrought g;
        CountStragglerBrought(g, 2);
        CountStragglerBrought(g, 6);
        CountStragglerBrought(g, 6);
        Check(StragglerLimitHit(g, 11) == StragglerLimit::None, "brought three times at earlier steps: still fine at a new one");
        CountStragglerBrought(g, 11);
        Check(StragglerLimitHit(g, 11) == StragglerLimit::None, "the fourth bring of the run, on a new step, does not abort");
        // a bot that has to be brought on every step still has a bound
        StragglerBrought h;
        for (uint32_t step = 0; step < kMaxStragglerBroughtPerRun - 1; ++step)
            CountStragglerBrought(h, step + 1);
        Check(StragglerLimitHit(h, kMaxStragglerBroughtPerRun) == StragglerLimit::None, "just under the run's bound");
        CountStragglerBrought(h, kMaxStragglerBroughtPerRun);
        Check(StragglerLimitHit(h, kMaxStragglerBroughtPerRun) == StragglerLimit::Run, "the run's hard bound");
        Check(StragglerLimitHit(h, 99) == StragglerLimit::Run, "which route progress does not lift");
        StragglerBrought both;
        for (uint32_t i = 0; i < kMaxStragglerBroughtPerRun; ++i)
            CountStragglerBrought(both, 5);
        Check(StragglerLimitHit(both, 5) == StragglerLimit::Run, "both reached: the run's is named");
        Check(kMaxStragglerBroughtPerRun >= 3 * kMaxStragglerBroughtPerStep, "the run's bound is clearly higher than the step's");
        Check(std::string(ToString(StragglerLimit::Step)) == "step" && std::string(ToString(StragglerLimit::Run)) == "run" &&
                  std::string(ToString(StragglerLimit::None)) == "none",
              "the limits have names");
    }
}

namespace
{
    void TestCheckpoint()
    {
        Check(ResumeStepAfterWipe(-1, 0) == 0, "no checkpoint, at the start -> start");
        Check(ResumeStepAfterWipe(-1, 3) == 0, "no checkpoint, steps passed over -> back to the start");
        Check(ResumeStepAfterWipe(2, 3) == 3, "wiped on the step right after the checkpoint -> stay");
        Check(ResumeStepAfterWipe(2, 6) == 3, "steps skipped after the checkpoint -> resume right after it");
        Check(ResumeStepAfterWipe(5, 4) == 4, "never jump ahead of the route");
    }
}

namespace
{
    AssemblyMember Here()
    {
        AssemblyMember m;
        m.online = m.alive = m.onMap = m.sameInstance = true;
        m.distanceToTank = 5.0f;
        return m;
    }

    void TestAssembly()
    {
        std::vector<AssemblyMember> party(5, Here());
        Check(DecideAssembly(party, 0, 30.0f, 180000) == AssemblyStep::Start, "everyone here -> start");
        party[3].onMap = false;
        Check(DecideAssembly(party, 10000, 30.0f, 180000) == AssemblyStep::Wait, "teleport requested, not landed -> wait");
        party[3].onMap = true;
        party[3].sameInstance = false;
        Check(DecideAssembly(party, 10000, 30.0f, 180000) == AssemblyStep::Wait, "landed in another instance -> wait");
        party[3].sameInstance = true;
        party[3].distanceToTank = 80.0f;
        Check(DecideAssembly(party, 10000, 30.0f, 180000) == AssemblyStep::Wait, "not gathered near the tank -> wait");
        party[3].distanceToTank = 5.0f;
        party[1].alive = false;
        Check(DecideAssembly(party, 10000, 30.0f, 180000) == AssemblyStep::Wait, "dead member -> wait");
        Check(DecideAssembly(party, 180000, 30.0f, 180000) == AssemblyStep::Abort, "never assembled -> abort, not a partial start");
        Check(DecideAssembly({}, 0, 30.0f, 180000) == AssemblyStep::Wait, "no members -> never a start");

        Check(std::string(EnterRefusalName(0)) == "can enter", "refusal name: none");
        Check(std::string(EnterRefusalName(7)).find("bind") != std::string::npos, "refusal name: bind mismatch");
        Check(std::string(EnterRefusalName(8)).find("too many") != std::string::npos, "refusal name: instance count");
        Check(std::string(EnterRefusalName(99)) == "unknown state", "refusal name: a state this core does not know");
        Check(TeleportRefusalCause(0).find("pre-check") != std::string::npos &&
                  TeleportRefusalCause(0).find("hook") != std::string::npos,
              "entry check passes -> the refusal is blamed on a pre-check or a hook, not on 'can enter'");
        Check(TeleportRefusalCause(8).find("too many") != std::string::npos, "entry check refuses -> its reason");
    }

    void TestDungeonDifficulty()
    {
        // which difficulty a dungeon finder entry stands for: lfg 136 Hellfire Ramparts (type 1, difficulty 0),
        // lfg 188 its heroic (type 5, difficulty 1), lfg 242 Utgarde Keep heroic (type 5, difficulty 1)
        Check(ExpectedDungeonDifficulty(1, 0) == 0, "a normal dungeon entry asks for normal");
        Check(ExpectedDungeonDifficulty(5, 1) == 1, "a heroic dungeon entry asks for heroic");
        Check(ExpectedDungeonDifficulty(1, 1) == 1, "a dungeon entry with the heroic field asks for heroic");
        Check(ExpectedDungeonDifficulty(5, 0) == 0, "the difficulty field decides, not the type alone");
        Check(ExpectedDungeonDifficulty(2, 1) == kNoExpectedDifficulty, "a raid entry's field is a raid difficulty: nothing asked");
        Check(ExpectedDungeonDifficulty(6, 1) == kNoExpectedDifficulty, "a random entry asks for nothing");
        Check(ExpectedDungeonDifficulty(4, 0) == kNoExpectedDifficulty, "a zone entry asks for nothing");
        Check(ExpectedDungeonDifficulty(0, 0) == kNoExpectedDifficulty, "no type asks for nothing");
        Check(ExpectedDungeonDifficulty(5, 2) == kNoExpectedDifficulty, "a field outside normal and heroic asks for nothing");

        // verify or fail
        Check(VerifyDungeonDifficulty(1, 1) == DifficultyVerdict::Match, "a heroic instance for a heroic request matches");
        Check(VerifyDungeonDifficulty(0, 0) == DifficultyVerdict::Match, "a normal instance for a normal request matches");
        Check(VerifyDungeonDifficulty(1, 0) == DifficultyVerdict::Mismatch,
              "a normal instance for a heroic request ends the run, it is never labelled heroic");
        Check(VerifyDungeonDifficulty(0, 1) == DifficultyVerdict::Mismatch, "a heroic instance for a normal request ends the run");
        Check(VerifyDungeonDifficulty(kNoExpectedDifficulty, 0) == DifficultyVerdict::NotRequested, "nothing asked: not checked");
        Check(VerifyDungeonDifficulty(kNoExpectedDifficulty, 1) == DifficultyVerdict::NotRequested,
              "nothing asked: a heroic instance is not checked either");
        Check(VerifyDungeonDifficulty(1, 2) == DifficultyVerdict::Mismatch, "an epic instance is no heroic one");

        // the end to end of the two: a heroic id on an instance that came up normal fails
        Check(VerifyDungeonDifficulty(ExpectedDungeonDifficulty(5, 1), 0) == DifficultyVerdict::Mismatch,
              "lfg 188 in a normal instance: mismatch");
        Check(VerifyDungeonDifficulty(ExpectedDungeonDifficulty(5, 1), 1) == DifficultyVerdict::Match, "lfg 188 in a heroic instance: match");
        Check(VerifyDungeonDifficulty(ExpectedDungeonDifficulty(1, 0), 0) == DifficultyVerdict::Match, "lfg 136 in a normal instance: match");

        Check(std::string(DungeonDifficultyName(0)) == "normal" && std::string(DungeonDifficultyName(1)) == "heroic" &&
                  std::string(DungeonDifficultyName(2)) == "other",
              "difficulty names");
    }
}

namespace
{
    // Lines lost after the drain (open/write/flush failure) are counted per file, a file
    // turns failing on its first loss and ok again on its next successful write; the total never
    // decreases, so a run that lost evidence stays marked.
    void TestSinkHealth()
    {
        TelemetrySinkHealth h;
        Check(!h.Record(TelemetryFile::EventsV2, 10, 0) && !h.AnyFailing(), "healthy write: no change");
        Check(h.Record(TelemetryFile::EventsV2, 0, 4) && h.failing[size_t(TelemetryFile::EventsV2)],
              "open/write failure -> failing, reported once");
        Check(!h.Record(TelemetryFile::EventsV2, 0, 3), "still failing: no second transition");
        Check(h.lost[size_t(TelemetryFile::EventsV2)] == 7 && h.TotalLost() == 7, "losses accumulate");
        Check(!h.Record(TelemetryFile::Sessions, 5, 0) && h.AnyFailing(), "another file healthy, events still failing");
        Check(h.Record(TelemetryFile::EventsV2, 2, 0) && !h.AnyFailing(), "writing again -> recovered");
        Check(h.TotalLost() == 7, "recovery does not erase the loss count");
        Check(!h.Record(TelemetryFile::Runs, 0, 0), "nothing to write: no change");
    }

    void TestTelemetryBuffer()
    {
        TelemetryBuffer buf(3);
        Check(buf.Push(TelemetryFile::Sessions, "a\n") && buf.Push(TelemetryFile::Runs, "b\n") &&
                  buf.Push(TelemetryFile::Debug, "c\n"),
              "lines up to capacity are accepted");
        Check(!buf.Push(TelemetryFile::Sessions, "d\n"), "full buffer refuses, does not grow");
        uint64_t dropped = 0;
        std::vector<TelemetryLine> lines = buf.Drain(dropped);
        Check(lines.size() == 3 && dropped == 1, "drain returns everything queued and the drop count");
        Check(lines[0].text == "a\n" && lines[1].file == TelemetryFile::Runs, "order and target file kept");
        Check(buf.Size() == 0 && buf.Drain(dropped).empty() && dropped == 0, "drained buffer is empty, count reset");
        Check(buf.Push(TelemetryFile::Sessions, "e\n"), "accepts again after a drain");
    }
}

namespace
{
    // A fresh directory per case, removed at its end.
    struct LogDir
    {
        std::filesystem::path path;
        explicit LogDir(char const* name)
            : path(std::filesystem::temp_directory_path() / ("dl_log_test_" + std::to_string(std::random_device{}()) + name))
        {
            std::filesystem::remove_all(path);
            std::filesystem::create_directories(path);
        }
        ~LogDir()
        {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
        std::string Read(std::string const& name) const
        {
            std::ifstream f(path / name, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(f), {});
        }
        void Put(std::string const& name, std::string const& text, int ageHours = 0) const
        {
            std::ofstream(path / name, std::ios::binary) << text;
            std::filesystem::last_write_time(path / name,
                                             std::filesystem::file_time_type::clock::now() - std::chrono::hours(ageHours));
        }
        bool Has(std::string const& name) const { return std::filesystem::exists(path / name); }
        uint64_t Bytes() const
        {
            uint64_t n = 0;
            for (auto const& e : std::filesystem::directory_iterator(path))
                if (e.is_regular_file())
                    n += e.file_size();
            return n;
        }
    };

    LogLimits Limits(uint64_t file, uint32_t keep, uint64_t total)
    {
        LogLimits l;
        l.maxFileBytes = file;
        l.keepFiles = keep;
        l.totalBytes = total;
        return l;
    }

    void TestLogFilesRotation()
    {
        LogDir d("rotate");
        LogFiles f(d.path.string(), {{"a.csv", "head\n"}, {"b.jsonl", ""}});
        f.SetLimits(Limits(50, 3, 100000));
        std::string all;
        for (int i = 0; i < 20; ++i)
        {
            std::string const line = "line-" + std::to_string(100 + i) + "\n";  // 9 bytes
            all += line;
            Check(f.Write(0, line, 0) && f.Write(1, line, 0), "a line is written");
        }
        Check(f.Flush(0) && f.Flush(1), "flush");
        Check(d.Has("a.csv.1") && d.Has("a.csv.3") && !d.Has("a.csv.4"), "renamed files up to the number kept");
        std::string joined;
        for (char const* n : {"b.jsonl.3", "b.jsonl.2", "b.jsonl.1", "b.jsonl"})
        {
            std::string const part = d.Read(n);
            Check(!part.empty() && part.size() <= 50 && part.back() == '\n', "a file ends with a whole line and keeps its limit");
            joined += part;
        }
        Check(joined == all, "oldest first, the files hold every line in order");
        for (char const* n : {"a.csv.3", "a.csv.2", "a.csv.1", "a.csv"})
            Check(d.Read(n).rfind("head\n", 0) == 0, "every new file starts with the header");
        Check(f.TakeProblems().empty(), "no problem to report");
    }

    void TestLogFilesTotal()
    {
        LogDir d("total");
        d.Put("a.csv.2", std::string(120, 'o'), 5);
        d.Put("a.csv.1", std::string(120, 'n'), 4);
        d.Put("a.csv.20261201", std::string(10, 'x'), 900);  // the owner's own copy
        d.Put("scan_1.jsonl", std::string(100, 's'), 9);
        d.Put("scan_2.jsonl", std::string(100, 's'), 1);
        std::filesystem::last_write_time(d.path / "scan_2.jsonl", std::filesystem::file_time_type::clock::now());
        LogFiles f(d.path.string(), {{"a.csv", ""}, {"b.jsonl", ""}});
        f.SetExtras(d.path.string(), "scan_");
        f.SetLimits(Limits(200, 9, 360));
        f.Enforce(0);
        Check(!d.Has("scan_1.jsonl") && d.Has("a.csv.2") && d.Has("a.csv.1") && d.Has("scan_2.jsonl"),
              "over the total: the oldest files go first, an extra file being written stays");
        Check(d.Has("a.csv.20261201"), "a file with another ending is not touched");
        Check(f.TakeRemoved().size() == 1 && f.TakeRemoved().empty(), "what was deleted is reported once");
        for (int i = 0; i < 400; ++i)
        {
            Check(f.Write(size_t(i % 2), "0123456789\n", 0), "a line is written");
            f.Flush(size_t(i % 2));
            Check(d.Bytes() - 10 <= 360, "all files together never pass the total");
        }
        f.SetLimits(Limits(200, 0, 360));
        Check(f.Write(0, "x\n", 0) && !d.Has("a.csv.1") && !d.Has("b.jsonl.1"), "no renamed files kept: they are deleted");
    }

    // An owner's file from before the limit existed: far over it, dealt with before the first line.
    void TestLogFilesOldBigFile()
    {
        LogDir d("big");
        d.Put("a.csv", std::string(5000, 'z'));
        LogFiles f(d.path.string(), {{"a.csv", "head\n"}});
        f.SetLimits(Limits(100, 3, 1000));
        f.Enforce(0);
        Check(!d.Has("a.csv") && !d.Has("a.csv.1") && f.TakeRemoved().size() == 1, "larger than the total: deleted and reported");
        Check(f.Write(0, "x\n", 0) && f.Flush(0) && d.Read("a.csv") == "head\nx\n", "a new file starts");
        std::filesystem::remove(d.path / "a.csv");
        f.Refresh();
        Check(f.Write(0, "y\n", 0) && f.Flush(0) && d.Read("a.csv") == "head\ny\n", "a file the owner deleted starts again");
    }

    // The first start with old files: the giant goes, not the small ones beside it. A finished extra file
    // that is larger than the total does not stop the log, and a total that the live files fill alone goes on.
    void TestLogFilesKeepsWriting()
    {
        LogDir d("giant");
        d.Put("a.csv", std::string(9000, 'z'));
        d.Put("b.jsonl.1", std::string(80, 'b'), 50);
        d.Put("scan_1.jsonl", std::string(80, 's'), 60);
        LogFiles f(d.path.string(), {{"a.csv", ""}, {"b.jsonl", ""}});
        f.SetExtras(d.path.string(), "scan_");
        f.SetLimits(Limits(100, 3, 600));
        f.Enforce(0);
        Check(d.Has("b.jsonl.1") && d.Has("scan_1.jsonl") && !d.Has("a.csv.1"), "the file over the limit goes before older small ones");
        d.Put("a.csv.1", std::string(300, 'z'), 90);
        d.Put("b.jsonl.2", std::string(900, 'b'), 40);
        f.Refresh();
        Check(d.Has("a.csv.1") && !d.Has("b.jsonl.2"), "a file over the total goes before an older one over the file limit");
        d.Put("scan_9.jsonl", std::string(5000, 's'), 1);
        f.Refresh();
        Check(f.Write(0, "x\n", 0) && !d.Has("scan_9.jsonl"), "a finished extra file over the total is deleted, the log goes on");
        d.Put("scan_live.jsonl", std::string(300, 's'));
        f.Refresh();
        for (int i = 0; i < 200; ++i)
        {
            Check(f.Write(size_t(i % 2), "0123456789\n", uint64_t(i)), "the log goes on beside an extra file being written");
            f.Flush(size_t(i % 2));
            Check(d.Bytes() <= 600, "and the total holds");
        }
        Check(d.Has("scan_live.jsonl"), "the extra file being written stays");
        d.Put("scan_live.jsonl", std::string(590, 's'));
        f.BeginBatch();
        uint64_t const before = d.Bytes();
        bool any = false;
        for (int i = 0; i < 5; ++i)
            any = f.Write(0, "0123456789\n", 0) || any;
        Check(!any && f.Flush(0) && d.Bytes() == before, "no room beside it: lines are lost, nothing is deleted in vain");
    }

    void TestLogFilesFailure()
    {
        LogDir d("fail");
        // a directory with something in it stands where the renamed file should go
        std::filesystem::create_directories(d.path / "a.csv.1" / "x");
        LogFiles f(d.path.string(), {{"a.csv", ""}});
        f.SetLimits(Limits(20, 1, 200));
        size_t written = 0;
        for (int i = 0; i < 12; ++i)
            written += f.Write(0, "0123456789\n", uint64_t(i)) ? 1 : 0;
        Check(written == 12 && f.Flush(0) && d.Read("a.csv").size() == 132, "a failed rotation loses no line");
        Check(f.TakeProblems().size() == 1, "and is reported once");
        for (int i = 0; i < 12; ++i)
            f.Write(0, "0123456789\n", LogFiles::kRetryMs + 100);
        Check(f.Flush(0) && d.Read("a.csv").size() <= 200, "the total holds even then: further lines are lost");
        Check(f.TakeProblems().empty(), "the same problem is not reported again");
        std::filesystem::remove_all(d.path / "a.csv.1");
        Check(f.Write(0, "0123456789\n", 3 * LogFiles::kRetryMs) && f.Flush(0) && d.Read("a.csv") == "0123456789\n",
              "it rotates again when the cause is gone");
        // Only the rename of the live file fails, again and again (here it is gone each time; on Windows a
        // program that holds it open is enough): the older files stay.
        LogDir h("hold");
        for (int n = 1; n <= 5; ++n)
            h.Put("b.csv." + std::to_string(n), "old " + std::to_string(n), 10 * n);
        LogFiles g(h.path.string(), {{"b.csv", ""}});
        g.SetLimits(Limits(20, 5, 2000));
        for (uint64_t i = 1; i <= 6; ++i)
        {
            Check(g.Write(0, "0123456789\n", i * LogFiles::kRetryMs * 2) && g.Flush(0), "a line is written");
            std::filesystem::remove(h.path / "b.csv");
            g.Write(0, "0123456789\n", i * LogFiles::kRetryMs * 2 + 1);
            std::filesystem::remove(h.path / "b.csv");
            g.Refresh();
        }
        Check(h.Read("b.csv.2") == "old 1" && h.Read("b.csv.5") == "old 4" && !h.Has("b.csv.1"),
              "a rename that keeps failing costs the oldest file once, not one file per attempt");

        LogFiles none((d.path / "missing").string(), {{"a.csv", ""}});
        Check(!none.Write(0, "x\n", 0) && !none.Write(7, "x\n", 0), "a file that cannot be opened: the line counts as lost");
        std::filesystem::create_directories(d.path / "missing");
        Check(!none.Write(0, "x\n", 0) && !none.Write(0, "x\n", 0), "one attempt per flush");
        none.BeginBatch();
        Check(none.Write(0, "x\n", 0), "and the next one with the next flush");
    }
}

namespace
{
    void TestObjectivePolicy()
    {
        using R = DungeonObjectiveRequirement;
        Check(ClassifyRequirement(DungeonRouteKind::Boss, 3653) == R::Boss, "boss row -> Boss");
        Check(ClassifyRequirement(DungeonRouteKind::Optional, 3654) == R::Optional, "optional trash -> Optional");
        Check(ClassifyRequirement(DungeonRouteKind::Boss, 1) == R::Optional, "path anchor is never mandatory");
        Check(ClassifyRequirement(DungeonRouteKind::Event, 42) == R::Optional, "event row -> Optional");
        // explicit requirement in the route data
        Check(ParseRouteKind("required") == DungeonRouteKind::Required, "kind 'required' parses");
        Check(ClassifyRequirement(DungeonRouteKind::Required, 4424) == R::Required, "required trash -> Required");
        Check(ClassifyRouteStep(DungeonRouteKind::Required, 4424) == DungeonRouteNodeType::Pull,
              "required trash is fought like a pull");
        Check(ClassifyRequirement(DungeonRouteKind::Door, 16397) == R::Required, "a door is never skipped");
        // use / talk steps (Zul'Farrak pyramid event: cage, Sergeant Bly)
        Check(ParseRouteKind("use") == DungeonRouteKind::Use && ParseRouteKind("talk") == DungeonRouteKind::Talk,
              "kinds 'use' and 'talk' parse");
        Check(ClassifyRouteStep(DungeonRouteKind::Use, 141070) == DungeonRouteNodeType::Interaction &&
                  ClassifyRouteStep(DungeonRouteKind::Talk, 7604) == DungeonRouteNodeType::Interaction,
              "use/talk are interaction nodes");
        Check(ClassifyRequirement(DungeonRouteKind::Use, 141070) == R::Required &&
                  ClassifyRequirement(DungeonRouteKind::Talk, 7604) == R::Required,
              "an event that gates progress is never skipped");
        Check(DecideObjectiveFailure(R::Required, 1, 2) == ObjectiveFailureAction::Retry &&
                  DecideObjectiveFailure(R::Required, 2, 2) == ObjectiveFailureAction::Abort,
              "required objective: retry, then abort - never skip");
        // door heuristic: on the way = near the line leader -> destination
        Check(DistanceToSegment2D(5, 2, 0, 0, 10, 0) < 2.01f, "door 2 yd off the corridor line is on the way");
        Check(DistanceToSegment2D(5, 14, 0, 0, 10, 0) > 10.f, "side-room door 14 yd off the line is not");
        Check(DistanceToSegment2D(-3, 0, 0, 0, 10, 0) > 2.99f, "behind the leader measures to the leader");
        // walking through a closed door: plane crossing, not just nearness
        // SFK Courtyard Door at (-242.6, 2159.05), orientation -1.946 - the way north goes through it
        Check(SegmentCrossesDoor(-242.6f, 2159.05f, -1.946f, -243.f, 2145.f, -241.f, 2172.f, 6.f),
              "path north through the Courtyard Door crosses it");
        // SFK cells at (-244.1, 2134.4), orientation -0.375, lined along the corridor wall
        Check(!SegmentCrossesDoor(-244.1f, 2134.4f, -0.375f, -251.f, 2120.f, -240.f, 2147.f, 6.f),
              "path along the corridor past a cell door does not cross it");
        Check(!SegmentCrossesDoor(0.f, 0.f, 0.f, -5.f, 20.f, 5.f, 20.f, 6.f),
              "crossing the door's plane far from the door doesn't count");
        // SM Cathedral: the leader 32 yd from the Secret Door issues one path to Fairbanks, 11 yd
        // behind the door - the door is checked although the leader is not near it yet
        Check(DoorOnPathCandidate(32.f, 11.f, 25.f), "a door by the destination is checked from afar");
        Check(DoorOnPathCandidate(10.f, 60.f, 25.f), "a door near the leader is checked");
        Check(!DoorOnPathCandidate(40.f, 40.f, 25.f), "a door far from both is not");
        Check(!DoorOnPathCandidate(70.f, 11.f, 25.f), "a door by the destination is not stopped at from far away");
        // from the walkway above the cells down to the next boss - crosses a cell's plane 8.6 yd
        // from the cell door: not through the door
        Check(!SegmentCrossesDoor(-244.14f, 2134.41f, -0.375f, -237.35f, 2133.24f, -252.09f, 2123.11f, 3.5f),
              "passing a cell 8 yd from its door is not walking through it");
        float t = -1.f;
        SegmentCrossesDoor(0.f, 0.f, 0.f, -2.f, 0.f, 2.f, 0.f, 3.5f, &t);
        Check(t > 0.49f && t < 0.51f, "crossing parameter reported for the height check");

        for (uint32_t rounds = 1; rounds <= 3; ++rounds)
            Check(DecideObjectiveFailure(R::Optional, rounds, 2) == ObjectiveFailureAction::Skip,
                  "optional trash failing (1-3 rounds) may be skipped");
        Check(DecideObjectiveFailure(R::Required, 1, 2) == ObjectiveFailureAction::Retry,
              "required trash failing -> retried, not skipped");
        Check(DecideObjectiveFailure(R::Required, 2, 2) == ObjectiveFailureAction::Abort,
              "required trash still failing -> run stops, never silently advances");
        Check(DecideObjectiveFailure(R::Boss, 1, 2) == ObjectiveFailureAction::Retry, "boss pull fails -> retried");
        Check(DecideObjectiveFailure(R::Boss, 2, 2) == ObjectiveFailureAction::Abort, "boss still unresolved -> run stops");
        bool neverSkips = true;
        for (uint32_t rounds = 1; rounds < 10; ++rounds)
            neverSkips = neverSkips && DecideObjectiveFailure(R::Boss, rounds, 2) != ObjectiveFailureAction::Skip &&
                         DecideObjectiveFailure(R::Required, rounds, 2) != ObjectiveFailureAction::Skip;
        Check(neverSkips, "a boss or required objective is never skipped, whatever the count");
    }
}

namespace
{
    // DungeonRouteStep::IsMandatory() is `return Requirement() != Optional;` (see
    // DungeonRouteMgr.h), so IsMandatory()/HasAnyMandatory() and ClassifyRequirement() agree by
    // construction - a Door/Use/Talk row (Required) counts as mandatory.
    //
    // DungeonRouteStep/DungeonRoute themselves live in DungeonRouteMgr.h, which pulls in
    // AzerothCore's Common.h/ObjectGuid.h - not available to this dependency-free test binary (see
    // tools/run_tests.sh's include path: only src/DungeonLead, and this file only ever includes
    // DungeonRouteTypes.h). So this exercises the definition at the one layer that IS testable
    // here, ClassifyRequirement() - the function IsMandatory() delegates to - plus a local mirror
    // of HasAnyMandatory()'s "any row mandatory" aggregation.
    bool IsMandatoryMirror(DungeonRouteKind kind, uint32_t entry)
    {
        return ClassifyRequirement(kind, entry) != DungeonObjectiveRequirement::Optional;
    }

    // Mirrors DungeonRoute::HasAnyMandatory(): true iff any step in the route is mandatory.
    bool HasAnyMandatoryMirror(std::vector<std::pair<DungeonRouteKind, uint32_t>> const& steps)
    {
        for (auto const& s : steps)
            if (IsMandatoryMirror(s.first, s.second))
                return true;
        return false;
    }

    void TestRequiredRouteContract()
    {
        // Required/Door/Use/Talk report mandatory: a Door/Use/Talk row counts toward
        // HasAnyMandatory()/the route-completion check.
        Check(IsMandatoryMirror(DungeonRouteKind::Required, 4424), "required trash is mandatory");
        Check(IsMandatoryMirror(DungeonRouteKind::Door, 16397), "a door is mandatory");
        Check(IsMandatoryMirror(DungeonRouteKind::Use, 141070), "a use objective is mandatory");
        Check(IsMandatoryMirror(DungeonRouteKind::Talk, 7604), "a talk objective is mandatory");
        Check(IsMandatoryMirror(DungeonRouteKind::Boss, 3653), "a boss is (and always was) mandatory");

        // Optional/HeroicOnly/Event/Skip/Unknown all stay non-mandatory.
        Check(!IsMandatoryMirror(DungeonRouteKind::Optional, 3654), "optional trash is not mandatory");
        Check(!IsMandatoryMirror(DungeonRouteKind::HeroicOnly, 500),
              "heroic_only is not mandatory - a separately tracked, already-acknowledged gap (DL-021), "
              "not this finding's silently-bypassed-required-objective failure mode");
        Check(!IsMandatoryMirror(DungeonRouteKind::Event, 42), "an event row is not mandatory");
        Check(!IsMandatoryMirror(DungeonRouteKind::Skip, 0), "a skip row is not mandatory");
        Check(!IsMandatoryMirror(DungeonRouteKind::Unknown, 0), "an unparsed/unknown kind is not mandatory");

        // The path-anchor exemption survives the rewrite regardless of declared kind - a path
        // anchor on an otherwise-mandatory kind must stay non-mandatory (and, per IsWalkable(),
        // always walkable), exactly as it must stay non-skippable in the route-advance loop.
        Check(!IsMandatoryMirror(DungeonRouteKind::Boss, kPathAnchorEntry),
              "a path anchor stays non-mandatory even declared as kind=boss");
        Check(!IsMandatoryMirror(DungeonRouteKind::Required, kPathAnchorEntry),
              "a path anchor stays non-mandatory even declared as kind=required");
        Check(!IsMandatoryMirror(DungeonRouteKind::Door, kPathAnchorEntry),
              "a path anchor stays non-mandatory even declared as kind=door");

        // HasAnyMandatory(): a route built only from optional/event/path-anchor rows reports no
        // mandatory step at all - the "zero executable mandatory route -> Blocked, not Complete"
        // downgrade (hadNothingToVerify in DungeonLeadNextAction::Execute) fires for this case.
        Check(!HasAnyMandatoryMirror({{DungeonRouteKind::Optional, 100},
                                      {DungeonRouteKind::Event, 101},
                                      {DungeonRouteKind::Boss, kPathAnchorEntry}}),
              "an all-optional/event/path-anchor route has no mandatory step -> still Blocked, not Complete");

        // The same route with one genuinely mandatory row (any of boss/required/door/use/talk)
        // added anywhere flips HasAnyMandatory() true - including when that row is a Door/Use/Talk.
        Check(HasAnyMandatoryMirror({{DungeonRouteKind::Optional, 100}, {DungeonRouteKind::Door, 102}}),
              "a required door among otherwise-optional rows now makes the route report a mandatory step");
        Check(HasAnyMandatoryMirror({{DungeonRouteKind::Optional, 100}, {DungeonRouteKind::Talk, 103}}),
              "a required talk objective among otherwise-optional rows now makes the route report a mandatory step");
        Check(HasAnyMandatoryMirror({{DungeonRouteKind::Boss, 200}}), "a route with a boss has a mandatory step");
    }
}

namespace
{
    PackUnitFacts U(uint64_t id, bool expected, bool alive, bool inCombat, bool attacking, float dist, float spawn)
    {
        PackUnitFacts u;
        u.id = id;
        u.expectedEntry = expected;
        u.alive = alive;
        u.inCombat = inCombat;
        u.attackingParty = attacking;
        u.distToPack = dist;
        u.spawnDistToPack = spawn;
        return u;
    }

    bool Has(std::vector<uint64_t> const& v, uint64_t id)
    {
        for (uint64_t m : v)
            if (m == id)
                return true;
        return false;
    }

    void TestPackIdentity()
    {
        float const radius = 10.0f;
        // pack A at its spot (ids 1-3), pack B with the same entry 15 yd away (ids 4-6)
        std::vector<PackUnitFacts> room{U(1, true, true, false, false, 2, 2), U(2, true, true, false, false, 4, 4),
                                        U(3, true, true, false, false, 5, 5), U(4, true, true, false, false, 15, 15),
                                        U(5, true, true, false, false, 16, 16), U(6, true, true, false, false, 17, 17)};
        PackResolution r = ResolvePack(room, {}, radius);
        Check(r.core.size() == 3 && Has(r.core, 1) && !Has(r.core, 4) && r.rejected == 3,
              "two packs 15 yd apart, same entry: only the near one is this pack");
        Check(r.lead == 1, "lead is the nearest live member");

        // tank engages pack A only: lock it, pack B stays out
        std::vector<uint64_t> locked = r.core;
        room[0].inCombat = room[1].inCombat = true;
        room[0].attackingParty = true;
        r = ResolvePack(room, locked, radius);
        Check(r.core.size() == 3 && !Has(r.core, 4) && r.observation.engaged == 2, "engaged pack A locked, B not merged");

        // an unexpected add (other entry) joins the fight
        room.push_back(U(9, false, true, true, true, 25, 40));
        r = ResolvePack(room, locked, radius);
        Check(Has(r.adds, 9) && r.adds.size() == 1, "add attacking the party becomes an encounter member");
        // a pack-B unit pulled into the fight joins as an add, the rest of B does not
        room[3].inCombat = room[3].attackingParty = true;
        r = ResolvePack(room, locked, radius);
        Check(Has(r.adds, 4) && !Has(r.adds, 5) && !Has(r.core, 5) && r.adds.size() == 2,
              "neighbour that actually joins counts, its idle friends don't");

        // a locked member that died and then despawned/moved out of sight: still bounded and stable
        std::vector<PackUnitFacts> later{U(2, true, false, false, false, 4, 4), U(3, true, false, false, false, 5, 5)};
        r = ResolvePack(later, locked, radius);
        Check(r.core.size() == 2 && r.observation.alive == 0 &&
                  DecidePackState(PackState::Engaged, r.observation) == PackState::Cleared,
              "locked members dead (one missing) -> cleared");

        // fighting a boss's trash is not fighting the boss
        std::vector<PackUnitFacts> bossRoom{U(20, true, true, false, false, 3, 3), U(21, false, true, true, true, 15, 25)};
        r = ResolvePack(bossRoom, {}, radius);
        Check(r.observation.engaged == 0 && r.adds.size() == 1 && r.lead == 20,
              "trash attacking the party is an add; the idle boss is not engaged");

        // a patrolling named mob far from its spot is still the pack (the lead)
        std::vector<PackUnitFacts> patrol{U(7, true, true, false, false, 90, 0)};
        r = ResolvePack(patrol, {}, radius);
        Check(r.lead == 7 && r.core.size() == 1, "patrol away from its spot is still the pack's lead");

        Check(ResolvePack({}, {}, radius).core.empty(), "nothing around -> empty, Unknown");
    }

    // A trash row whose own group is dead is satisfied by that, not by a far group of the entry.
    // A unit that dropped through the deck of its row is not followed below.
    void TestUnitFellFromRow()
    {
        Check(UnitFellFromRow(true, false, false, false, false, 6.0f, -18.0f), "idle, 18 yd straight below its home: gone for the row");
        Check(UnitFellFromRow(true, false, false, false, false, 2.0f, 12.0f), "the same above it");
        Check(!UnitFellFromRow(true, false, false, false, false, 30.0f, -18.0f), "far off down a slope: a walk, not a drop");
        Check(!UnitFellFromRow(true, false, false, false, false, 1.0f, -7.5f), "a few steps of a stair are the same floor");
        Check(!UnitFellFromRow(true, false, true, false, false, 6.0f, -18.0f), "a unit in a fight is fought");
        Check(!UnitFellFromRow(true, false, false, true, false, 6.0f, -18.0f), "a patrol changes floors by itself");
        Check(!UnitFellFromRow(true, false, false, false, true, 6.0f, -18.0f), "a flyer has no floor");
        Check(!UnitFellFromRow(false, false, false, false, false, 6.0f, -18.0f), "a mandatory row is not given up");
        Check(!UnitFellFromRow(true, true, false, false, false, 6.0f, -18.0f), "nor a boss row");
    }

    // The walk ends before an idle enemy beside the path, in pull range and in sight of it.
    void TestStandMove()
    {
        Check(DecideStandMove(true, false, false, 26.0f, false, 0) == StandMove::Hold, "no charge from the spot before the pull");
        Check(DecideStandMove(true, true, false, 26.0f, false, 0) == StandMove::Arm, "a fight that began otherwise is held from the spot");
        Check(DecideStandMove(false, false, false, 26.0f, false, 0) == StandMove::Free, "away from the spot it is no stand");
        Check(DecideStandMove(true, true, true, 26.0f, false, 0) == StandMove::Free, "a unit on a member is fetched");
        Check(DecideStandMove(true, true, false, kPullStandReachYd, false, 0) == StandMove::Free, "a unit that has come is fought");
        Check(DecideStandMove(true, true, false, 26.0f, true, kStandArmAgainMs - 1) == StandMove::Free, "a wait that has ended is not begun again");
        Check(DecideStandMove(true, true, false, 26.0f, true, kStandArmAgainMs) == StandMove::Arm, "a later fight is a new one");
        Check(DecideStandMove(true, false, false, 26.0f, true, 0) == StandMove::Hold, "before a fight it always waits");
        // a charge is an opening of its own: the hold before the pull covers it
        Check(IsGapCloserAction("charge") && !IsLeaderOpeningAction("charge"), "two lists, both asked");
    }

    void TestMeleeStand()
    {
        MeleeStandFacts f;
        f.tankUp = true;
        f.targetYd = 25.0f;
        f.targetTankYd = 24.0f;
        f.idleNearTarget = true;
        Check(DecideMeleeStand(f) == MeleeStand::Stay, "a caster beside the next group is not run at");
        auto with = [&](auto change)
        {
            MeleeStandFacts g = f;
            change(g);
            return DecideMeleeStand(g);
        };
        Check(with([](MeleeStandFacts& g) { g.idleNearTarget = false; }) == MeleeStand::Clear, "nobody idle there: go");
        Check(with([](MeleeStandFacts& g) { g.targetYd = kMeleeStandReachYd; }) == MeleeStand::Close, "the target has come to the member");
        Check(with([](MeleeStandFacts& g) { g.targetTankYd = kMeleeStandTankYd; }) == MeleeStand::Close, "the tank fights it there");
        Check(with([](MeleeStandFacts& g) { g.tankUp = false; }) == MeleeStand::NoTank, "no tank to stay with");
        Check(with([](MeleeStandFacts& g) { g.msHeld = kMeleeStandMaxMs - 1; }) == MeleeStand::Stay, "still waiting before the bound");
        Check(with([](MeleeStandFacts& g) { g.msHeld = kMeleeStandMaxMs; }) == MeleeStand::TimeLimit, "the wait is bounded");
        // the bound of a fight is not started again by the pause between two questions in it
        Check(kMeleeStandLookMs < kMeleeStandQuietMs && kMeleeStandQuietMs < kMeleeStandMaxMs, "the times fit together");
    }

    void TestThreatHold()
    {
        ThreatHoldFacts f;
        f.onTank = true;
        f.mine = 800.0f;
        f.tank = 1000.0f;
        f.hit = 100.0f;
        f.melee = true;
        auto with = [&](auto change)
        {
            ThreatHoldFacts g = f;
            change(g);
            return DecideThreatHold(g);
        };
        Check(DecideThreatHold(f) == ThreatHoldVerdict::Below, "one more hit stays below the limit");
        Check(with([](ThreatHoldFacts& g) { g.hit = 300.0f; }) == ThreatHoldVerdict::Stay, "one more hit would take it in melee");
        Check(with([](ThreatHoldFacts& g) { g.hit = 300.0f; g.melee = false; }) == ThreatHoldVerdict::Below,
              "from afar the limit is higher");
        Check(with([](ThreatHoldFacts& g) { g.hit = 500.0f; g.melee = false; }) == ThreatHoldVerdict::Stay, "but there is one");
        Check(with([](ThreatHoldFacts& g) { g.mine = 5000.0f; g.onTank = false; }) == ThreatHoldVerdict::NotOnTank,
              "a unit that is not on the tank is fought");
        Check(with([](ThreatHoldFacts& g) { g.mine = 5000.0f; g.unitHpPct = kThreatHoldDyingPct - 1.0f; }) == ThreatHoldVerdict::Dying,
              "a unit that is nearly dead is finished");
        Check(with([](ThreatHoldFacts& g) { g.mine = g.hit = g.tank = 0.0f; }) == ThreatHoldVerdict::Stay,
              "the tank has not hit it yet: wait");
        Check(with([](ThreatHoldFacts& g) { g.mine = 0.0f; g.hit = 0.0f; }) == ThreatHoldVerdict::Below, "the first hit is free");

        Check(ThreatHitEstimate(0.0f, 200.0f) == 200.0f, "the first growth is the estimate");
        Check(ThreatHitEstimate(200.0f, 0.0f) == 200.0f && ThreatHitEstimate(200.0f, -50.0f) == 200.0f, "no growth says nothing");
        Check(ThreatHitEstimate(200.0f, 10.0f) == 200.0f * kThreatHitDecay, "a small tick lets it fade");
        Check(ThreatHitEstimate(200.0f, 400.0f) == 400.0f, "a larger hit counts at once");
        Check(kThreatHoldGapMs < kThreatHoldLiftMs && kThreatHoldLiftMs < kThreatHoldMaxMs, "a lift ends the hold it belongs to");
    }

    void TestShotRange()
    {
        for (uint32_t w : {kWeaponBow, kWeaponGun, kWeaponCrossbow})
        {
            Check(ShotRangeDue(true, w, 0.0f), "a shot whose range is not found gets the spell's");
            Check(!ShotRangeDue(true, w, 25.0f), "a range set by the player is kept");
            Check(!ShotRangeDue(true, w, kShotPullYd), "given once");
            Check(!ShotRangeDue(false, w, 0.0f), "a class that does not pull with its shot is left alone");
        }
        Check(!ShotRangeDue(true, 16, 0.0f), "a thrown weapon is found by its name");
    }

    void TestMarksWait()
    {
        Check(!MarksWait(kMarksAlways, false, LeadState::Recovery, PullState::None), "0: the marks go up as before");
        for (uint32_t mode : {kMarksNotInRest, kMarksWithPull})
        {
            Check(!MarksWait(mode, true, LeadState::Combat, PullState::None), "the marks of a fight stay");
            Check(!MarksWait(mode, true, LeadState::PostCombat, PullState::Approaching), "also when it begins in a rest");
            Check(MarksWait(mode, false, LeadState::PostCombat, PullState::None), "the fight is over: no mark on the next pack");
            Check(MarksWait(mode, false, LeadState::Recovery, PullState::Approaching), "a member is brought back");
            Check(MarksWait(mode, false, LeadState::WaitingReady, PullState::WaitingParty), "somebody drinks");
            Check(MarksWait(mode, false, LeadState::Travelling, PullState::None), "no pull: nothing to open");
            // the pull waits for its skull: held here it would never come
            for (PullState p : {PullState::Marking, PullState::Initiating, PullState::Establishing, PullState::Established})
                for (LeadState s : {LeadState::PostCombat, LeadState::WaitingReady, LeadState::Recovery, LeadState::PrePull})
                    Check(!MarksWait(mode, false, s, p), "a pull under way has its marks");
        }
        for (PullState p : {PullState::Approaching, PullState::WaitingParty, PullState::WaitingPatrol, PullState::Failed})
        {
            Check(!MarksWait(kMarksNotInRest, false, LeadState::Travelling, p), "1: on the way to the pack the mark is up");
            Check(MarksWait(kMarksWithPull, false, LeadState::Travelling, p), "2: the mark comes with the pull");
        }
    }

    void TestPullStand()
    {
        Check(!PullStandCovers(kPullStandOff, true) && PullStandCovers(kPullStandHeroic, true) && !PullStandCovers(kPullStandHeroic, false) &&
                  PullStandCovers(kPullStandAll, false), "off, heroic dungeons, every dungeon");
        PullStandFacts f;
        f.targetYd = 26.0f;
        Check(DecidePullStand(f) == PullStand::Stay, "the shot is in the air");
        f.msSinceOrder = kPullStandOffMs;
        Check(DecidePullStand(f) == PullStand::Stay, "not in combat yet: no caster that stands off");
        f.targetFights = f.targetMoves = true;
        Check(DecidePullStand(f) == PullStand::Stay, "it is on its way");
        f.targetMoves = false;
        Check(DecidePullStand(f) == PullStand::StandsOff, "a caster that stands alone is gone to");
        f.msSinceOrder = kPullStandOffMs - 1;
        Check(DecidePullStand(f) == PullStand::Stay, "but not at once");
        f.msSinceOrder = kPullStandMaxMs;
        f.idleNearTarget = true;
        Check(DecidePullStand(f) == PullStand::Stay, "a caster beside an idle group is not gone to");
        f.msSinceOrder = kPullStandIdleMaxMs;
        Check(DecidePullStand(f) == PullStand::TimeLimit, "for a time");
        f.idleNearTarget = false;
        f.targetMoves = true;
        f.msSinceOrder = kPullStandMaxMs;
        Check(DecidePullStand(f) == PullStand::TimeLimit, "a unit that never arrives");
        f.msSinceOrder = 0;
        f.targetYd = kPullStandReachYd;
        Check(DecidePullStand(f) == PullStand::Close, "close");
        f.targetYd = 26.0f;
        f.targetOnMember = true;
        f.idleNearTarget = true;
        Check(DecidePullStand(f) == PullStand::OnMember, "a unit on a member that is not known to fight yet is fetched");
        f.targetFights = true;
        f.targetMoves = true;
        Check(!StandsAwayOnMember(f) && DecidePullStand(f) == PullStand::OnMember, "one that runs at a member is fetched");
        f.targetMoves = false;
        Check(StandsAwayOnMember(f) && DecidePullStand(f) == PullStand::Stay,
              "a caster that shoots at a member beside an idle group, far off, is not gone to");
        f.msSinceOrder = kPullStandIdleMaxMs;
        Check(DecidePullStand(f) == PullStand::TimeLimit, "for a time");
        f.msSinceOrder = 0;
        f.targetYd = kPullStandAwayYd;
        Check(DecidePullStand(f) == PullStand::OnMember, "a nearer one is fetched");
        f.targetYd = 26.0f;
        f.idleNearTarget = false;
        Check(DecidePullStand(f) == PullStand::OnMember, "and one with nobody idle beside it, wherever it stands");
        Check(PullStandEnds(PullStand::StandsOff) && PullStandEnds(PullStand::TimeLimit) && !PullStandEnds(PullStand::Close) &&
                  !PullStandEnds(PullStand::OnMember) && !PullStandEnds(PullStand::Stay), "one unit met is not the end of the pull");
    }

    void TestWayStop()
    {
        Check(!WayStopCovers(kWayStopOff, true) && WayStopCovers(kWayStopHeroic, true) && !WayStopCovers(kWayStopHeroic, false) &&
                  WayStopCovers(kWayStopAll, false), "off, heroic dungeons, every dungeon");
        std::vector<WayPlace> const path{{0, 0, 0}, {30, 0, 0}, {30, 60, 0}};
        std::vector<WayPlace> const s = WaySamples(path);
        Check(s.size() == 23 && s[1].x == 2.0f && s[15].x == 30.0f && s[15].y == 0.0f && s[22].y == 14.0f,
              "a place every 2 yd along the path, round its corner, up to 45 yd");
        Check(WaySamples({}).empty() && WaySamples({{1, 1, 1}}).size() == 1 && WaySamples({{1, 1, 1}, {1, 1, 1}}).size() == 1,
              "no path, one point, no length");
        WayUnit u;
        u.at = {40, 0, 0};
        u.aggroYd = 12.0f;
        u.zReachYd = 4.0f;
        int const enters = WayEnters(s, u);
        Check(enters == 13, "15 yd (its range and the slack) before it: 26 yd along");
        auto const always = [](int) { return true; };
        Check(WayStopAt(s, u, enters, 28.0f, always) == 6, "the stop: 28 yd from it, 12 yd along");
        Check(WayStopAt(s, u, enters, 28.0f, [](int i) { return i >= 10; }) == 10, "the first place that sees it");
        Check(WayStopAt(s, u, enters, 28.0f, [](int) { return false; }) == -1, "never in sight before it notices: no stop");
        u.at.z = 9.0f;
        Check(WayEnters(s, u) == -1, "an enemy on the floor above does not notice the leader");
        u.at = {15, 40, 0};
        Check(WayEnters(s, u) == -1, "nor one the path passes far off");
        Check(DecideWayStop(-1, -1, 0) == WayStop::Walk && DecideWayStop(5, -1, 0) == WayStop::Walk, "nothing to stop for, nowhere to");
        Check(DecideWayStop(5, 3, 0) == WayStop::Cut && DecideWayStop(5, 0, 0) == WayStop::Hold && DecideWayStop(0, 0, 0) == WayStop::Hold,
              "walk up to the stop, stand at it");
        Check(DecideWayStop(5, 0, kWayStopMaxMs) == WayStop::Spent, "and no longer than the bound");
        Check(WayStopOrders(true, false, false, 0) && !WayStopOrders(false, false, false, 0) && !WayStopOrders(true, true, false, 0),
              "ordered when the party is ready and no pull is under way");
        Check(!WayStopOrders(true, false, true, kWayOrderGapMs - 1) && WayStopOrders(true, false, true, kWayOrderGapMs),
              "and again only after a while");
    }

    void TestRowOwnGroup()
    {
        float const radius = 12.0f;
        float const lead = kPackLeadRadius;
        Check(lead == 30.0f && kNoLeadLimit > 1.0e6f, "the lead radius and the no-limit value");

        // the row's own group is a corpse at its spot; the nearest living unit of the entry is a
        // group 70 yd off the track
        std::vector<PackUnitFacts> deadHere{U(1, true, false, false, false, 2, 2), U(2, true, false, false, false, 5, 5),
                                            U(3, true, true, false, false, 70, 70)};
        Check(OwnGroupDead(deadHere, radius), "corpses that spawned at the row: its own group is dead");
        PackResolution r = ResolvePack(deadHere, {}, radius, lead);
        Check(r.lead == 0 && r.observation.alive == 0 && r.observation.found == 2 && !Has(r.core, 3),
              "far living unit is not the row's: no lead, only the corpses");
        Check(DecidePackState(PackState::Unknown, r.observation) == PackState::Cleared, "-> the row is already cleared");
        Check(r.farRejected == 1 && r.farRejectedYd == 70.0f && r.rejected == 1, "and the far group is reported");
        // the unlimited behaviour, for a boss row
        r = ResolvePack(deadHere, {}, radius);
        Check(r.lead == 3 && r.observation.alive == 1, "no limit (boss row): the nearest living unit is the lead");
        r = ResolvePack(deadHere, {}, radius, kNoLeadLimit);
        Check(r.lead == 3 && r.farRejected == 0, "explicit no limit: same");

        std::vector<PackUnitFacts> noEvidence{U(3, true, true, false, false, 70, 70)};
        Check(!OwnGroupDead(noEvidence, radius), "nothing of the row's own group seen dead");
        r = ResolvePack(noEvidence, {}, radius, lead);
        Check(r.lead == 3 && r.farRejected == 0, "no evidence the own group is dead: the row relies on the unit it finds");
        std::vector<PackUnitFacts> farCorpse{U(1, true, false, false, false, 70, 70), U(3, true, true, false, false, 75, 75)};
        Check(!OwnGroupDead(farCorpse, radius), "a corpse that spawned elsewhere is not the row's own group");
        Check(ResolvePack(farCorpse, {}, radius, lead).lead == 3, "... so a far unit stays the lead");

        // the kill memory is the evidence once the corpse is gone
        std::vector<PackUnitFacts> gone{U(3, true, true, false, false, 70, 70)};
        r = ResolvePack(gone, {}, radius, lead, /*rowKilled*/ true);
        Check(r.lead == 0 && r.core.empty() && r.farRejected == 1, "a remembered kill at the row, corpse gone: far unit not taken");
        Check(DecidePackState(PackState::Unknown, r.observation) == PackState::Unknown,
              "... nothing found, so the remembered kill (leader near enough) settles it");
        Check(RememberedKillClears(true, false, r.observation.alive, 60.0f), "which it does");

        // what still belongs to the row once its group is partly dead
        std::vector<PackUnitFacts> partly{U(1, true, false, false, false, 2, 2), U(2, true, true, false, false, 8, 8),
                                          U(3, true, true, false, false, 70, 70)};
        r = ResolvePack(partly, {}, radius, lead);
        Check(r.lead == 2 && Has(r.core, 2) && !Has(r.core, 3), "a living member at the row stays the lead");
        // spawned near the row, standing far (a patrol, a unit pulled by someone else): still the row's
        std::vector<PackUnitFacts> patrol{U(1, true, false, false, false, 2, 2), U(4, true, true, false, false, 90, 5)};
        Check(ResolvePack(patrol, {}, radius, lead).lead == 4, "spawned at the row, standing 90 yd away: still the row's");
        // standing right at the row, spawned far (a unit that ran in): the row's too
        std::vector<PackUnitFacts> ranIn{U(1, true, false, false, false, 2, 2), U(5, true, true, false, false, 12, 80)};
        Check(ResolvePack(ranIn, {}, radius, lead).lead == 5, "standing at the row: the row's");
        // another group's patrol that comes by: pulling it would bring that group
        ranIn[1].distToPack = 17.0f;
        ranIn[1].spawnDistToPack = 34.0f;
        r = ResolvePack(ranIn, {}, radius, lead);
        Check(r.lead == 0 && r.farRejected == 1, "a patrol from elsewhere 17 yd from the row: not the row's once its own group is dead");
        ranIn.erase(ranIn.begin());
        Check(ResolvePack(ranIn, {}, radius, lead).lead == 5, "with no evidence that the own group is dead it is taken as before");
        // the radius itself
        std::vector<PackUnitFacts> edge{U(1, true, false, false, false, 2, 2), U(6, true, true, false, false, 30, 30)};
        Check(ResolvePack(edge, {}, radius, lead).lead == 6, "exactly at the lead radius: the row's");
        edge[1].distToPack = edge[1].spawnDistToPack = 30.5f;
        Check(ResolvePack(edge, {}, radius, lead).lead == 0, "just beyond it: not");
        // a row with a stand spot: the next group, 19 yd from the row, is out of reach from the spot
        Check(RowLeadLimit(true, true, radius) == kNoLeadLimit && RowLeadLimit(true, false, radius) == kNoLeadLimit,
              "a boss row has no limit, with or without a stand spot");
        Check(RowLeadLimit(false, false, radius) == lead && RowLeadLimit(false, true, radius) == radius,
              "a stand spot holds a pack row to its own group");
        std::vector<PackUnitFacts> nextGroup{U(1, true, false, false, false, 2, 2), U(7, true, true, false, false, 19, 19)};
        Check(ResolvePack(nextGroup, {}, radius, RowLeadLimit(false, false, radius)).lead == 7,
              "without a stand spot the unit of the next group keeps the row open");
        r = ResolvePack(nextGroup, {}, radius, RowLeadLimit(false, true, radius));
        Check(r.lead == 0 && DecidePackState(PackState::Unknown, r.observation) == PackState::Cleared,
              "with one the row is done with its own group");
        nextGroup[0].alive = true;
        Check(ResolvePack(nextGroup, {}, radius, RowLeadLimit(false, true, radius)).lead == 1,
              "while the own group lives it is the row's as before");
        nextGroup.erase(nextGroup.begin());
        Check(ResolvePack(nextGroup, {}, radius, RowLeadLimit(false, true, radius)).lead == 7,
              "and with nothing known of the own group the unit that is found counts");
        // a far unit that attacks the party is in the fight whatever the row says
        std::vector<PackUnitFacts> add{U(1, true, false, false, false, 2, 2), U(3, true, true, true, true, 70, 70)};
        r = ResolvePack(add, {}, radius, lead);
        Check(Has(r.core, 3) && r.lead == 3 && r.farRejected == 0, "a far unit attacking the party is not ignored");
        // the evidence is the whole group: a member of it still alive keeps the row from being written
        // off on a corpse, wherever that member stands
        std::vector<PackUnitFacts> partlyFar{U(1, true, false, false, false, 2, 2), U(4, true, true, false, false, 45, 8),
                                             U(3, true, true, false, false, 70, 70)};
        Check(!OwnGroupDead(partlyFar, radius), "a corpse at the row and a member of the group alive 45 yd away: not dead");
        Check(!OwnGroupDead(partlyFar, radius, /*rowKilled*/ true), "... nor with a remembered kill");
        r = ResolvePack(partlyFar, {}, radius, lead);
        Check(r.lead == 4 && r.observation.alive >= 1 && r.farRejected == 0, "the row waits for its far member, not for the other group");
        Check(DecidePackState(PackState::Unknown, r.observation) == PackState::Available, "... and stays available");

        // a patrol: one member dies at the row, the others walk their path and stand 35+ yd away. The
        // facts carry where units spawn, not where their home position has moved to, so the row's
        // group is not written off
        std::vector<PackUnitFacts> patrolGroup{U(1, true, false, false, false, 2, 2), U(7, true, true, false, false, 38, 3),
                                               U(8, true, true, false, false, 41, 4)};
        Check(!OwnGroupDead(patrolGroup, radius), "a patrol member dead at the row, the group alive 38 yd off: not dead");
        r = ResolvePack(patrolGroup, {}, radius, lead);
        Check(r.lead == 7 && r.observation.alive == 2 && r.farRejected == 0, "the row keeps its patrol");
        Check(DecidePackState(PackState::Unknown, r.observation) == PackState::Available, "... and is not cleared");
        // the whole patrol dead, a different group of the entry alive
        patrolGroup[1].alive = patrolGroup[2].alive = false;
        Check(OwnGroupDead(patrolGroup, radius), "the whole group dead");
        // a remembered kill with a member of the group alive at the row: not dead either
        std::vector<PackUnitFacts> aliveHere{U(9, true, true, false, false, 4, 4), U(3, true, true, false, false, 70, 70)};
        Check(!OwnGroupDead(aliveHere, radius, true), "a remembered kill, but a unit spawned at the row is alive");
        Check(ResolvePack(aliveHere, {}, radius, lead, true).lead == 9, "the row's own unit is the lead");

        // a unit of the entry on the floor under the row (a ramp) is not the row's: the row's own two are dead, it is cleared
        Check(SpawnOnOtherLevel(4.5f, -11.1f), "11 yd under the spot: another floor");
        Check(!SpawnOnOtherLevel(5.0f, -7.9f), "8 yd of a stair: the same group");
        Check(!SpawnOnOtherLevel(12.0f, 9.0f), "9 yd up over 12 yd of a slope: the same group");
        std::vector<PackUnitFacts> ramp{U(1, true, false, false, false, 2, 2), U(2, true, false, false, false, 6, 7),
                                        U(5, true, true, false, false, 11.9f, 11.9f)};
        Check(!OwnGroupDead(ramp, radius) && ResolvePack(ramp, {}, radius, lead).lead == 5, "by distance alone it would be");
        ramp[2].otherLevel = true;
        Check(OwnGroupDead(ramp, radius), "the group on the ramp is dead");
        r = ResolvePack(ramp, {}, radius, lead);
        Check(r.lead == 0 && DecidePackState(PackState::Unknown, r.observation) == PackState::Cleared, "the row is cleared");
        ramp[2].attackingParty = ramp[2].inCombat = true;
        Check(Has(ResolvePack(ramp, {}, radius, lead).core, 5), "it counts when it attacks the party");

        // an engaged (locked) pack is not re-judged
        std::vector<PackUnitFacts> locked{U(1, true, false, false, false, 2, 2), U(3, true, true, true, true, 70, 70)};
        r = ResolvePack(locked, {3}, radius, lead);
        Check(Has(r.core, 3) && r.farRejected == 0, "locked members stay members");
    }
}

namespace
{
    InteractionFacts I(InteractionState current, uint32_t ms, bool found, bool satisfied, bool canAct = false)
    {
        InteractionFacts f;
        f.current = current;
        f.msInInteraction = ms;
        f.targetFound = found;
        f.satisfied = satisfied;
        f.canAct = canAct;
        return f;
    }

    // A door missing from its spot advances only with the instance's saved open state
    // (Deadmines' Iron Clad Door despawns on map load when saved GO_STATE_ACTIVE); bad data or a
    // late load waits, then fails into the objective policy - never silent progress.
    void TestMissingDoor()
    {
        using M = MissingDoorStep;
        Check(DecideMissingDoor(true, 0, false) == M::Satisfied, "saved ACTIVE (opened, despawned) -> satisfied");
        Check(DecideMissingDoor(true, 2, false) == M::Satisfied, "saved ACTIVE_ALTERNATIVE (cannon) -> satisfied");
        Check(DecideMissingDoor(true, 0, true) == M::Satisfied, "saved open wins over an expired wait");
        Check(DecideMissingDoor(true, 1, false) == M::Wait, "saved closed (READY) -> wait, not progress");
        Check(DecideMissingDoor(true, 3, false) == M::Wait, "no saved state -> wait (late load)");
        Check(DecideMissingDoor(false, 0, false) == M::Wait, "no resolved spawn -> stored state is not consulted");
        Check(DecideMissingDoor(true, 3, true) == M::Fail, "no saved state, budget spent -> fail");
        Check(DecideMissingDoor(false, 3, true) == M::Fail, "bad data (no spawn), budget spent -> fail");
        Check(DecideObjectiveFailure(ClassifyRequirement(DungeonRouteKind::Door, 16397), 1, 2) ==
                  ObjectiveFailureAction::Retry &&
                  DecideObjectiveFailure(ClassifyRequirement(DungeonRouteKind::Door, 16397), 2, 2) ==
                      ObjectiveFailureAction::Abort,
              "a failed missing door is retried, then aborts the run - never skipped");
    }

    // A key is only ever used through a bot. A real player or a player's self-bot holding
    // the only key is asked, never acted through; dead/other-map holders don't count.
    void TestKeyUser()
    {
        auto C = [](bool key, bool alive, bool sameMap, bool bot) {
            KeyCandidate c;
            c.hasKey = key;
            c.alive = alive;
            c.sameMap = sameMap;
            c.botActor = bot;
            return c;
        };
        int i = -2;
        Check(ChooseKeyUser({C(false, true, true, true), C(true, true, true, true)}, i) == KeyUse::BotUses && i == 1,
              "bot holder -> that bot uses it");
        Check(ChooseKeyUser({C(true, true, true, false)}, i) == KeyUse::PlayerMustUse && i == -1,
              "only a player (or self-bot) holds it -> player must use it, no actor");
        Check(ChooseKeyUser({C(true, true, true, false), C(true, true, true, true)}, i) == KeyUse::BotUses && i == 1,
              "player and bot hold it -> the bot, never the player");
        Check(ChooseKeyUser({C(true, false, true, true), C(true, true, false, true)}, i) == KeyUse::NobodyHasKey,
              "dead or other-map bot holders don't count");
        Check(ChooseKeyUser({C(true, false, true, false)}, i) == KeyUse::NobodyHasKey,
              "a dead player holder is not asked");
        Check(ChooseKeyUser({}, i) == KeyUse::NobodyHasKey && i == -1, "empty group -> nobody");
    }

    // Pause holds route side effects - no new door/lever action while paused or
    // fighting, the interaction's clock stands outside Travelling, and the brain holds the
    // session in WaitingReady (combat still tracked).
    void TestPauseGates()
    {
        Check(InteractionMayAct(false, false, false), "idle, not acted -> may act");
        Check(!InteractionMayAct(false, true, false), "paused -> no Use");
        Check(!InteractionMayAct(false, false, true), "in combat -> no Use");
        Check(!InteractionMayAct(true, false, false), "acted once -> not again");
        Check(AdvanceInteractionClock(5000, 2000, /*holdingAtIt*/ false) == 5000,
              "paused (not Travelling) -> door wait clock stands still");
        InteractionFacts f = I(InteractionState::WaitingPrerequisite, 30000, true, false);
        f.canAct = InteractionMayAct(false, /*paused*/ true, false);
        Check(DecideInteraction(f, 120000) == InteractionState::WaitingPrerequisite, "paused door: still waiting");
        f.satisfied = true;
        Check(DecideInteraction(f, 120000) == InteractionState::Complete, "door opened while paused -> observed");
    }

    // A queued leader change is re-judged when it runs. Cancelled/restarted sessions,
    // group changes and a player taking the lead meanwhile reject it; the current request applies.
    void TestQueuedLeaderChange()
    {
        using Q = QueuedLeaderChange;
        QueuedLeaderFacts ok;
        ok.requestCurrent = ok.sameGroup = ok.targetMember = ok.leaderAsExpected = true;
        Check(DecideQueuedLeaderChange(ok) == Q::Apply, "current request, same group, expected leader -> apply");
        QueuedLeaderFacts f = ok;
        f.requestCurrent = false;
        Check(DecideQueuedLeaderChange(f) == Q::RejectSuperseded,
              "start cancelled / new session generation / session active already -> rejected");
        f = ok;
        f.sameGroup = false;
        f.targetMember = f.leaderAsExpected = false;
        Check(DecideQueuedLeaderChange(f) == Q::RejectGroup, "bot moved to another group (target there too) -> rejected");
        f = ok;
        f.targetMember = false;
        Check(DecideQueuedLeaderChange(f) == Q::RejectTarget, "target left the group -> rejected");
        f = ok;
        f.leaderAsExpected = false;
        Check(DecideQueuedLeaderChange(f) == Q::RejectLeader, "a player took the lead meanwhile -> not overwritten");
        f = ok;
        f.targetIsLeader = true;
        f.leaderAsExpected = false;
        Check(DecideQueuedLeaderChange(f) == Q::AlreadyDone, "a retry after the first one landed -> no change");
        f.requestCurrent = false;
        Check(DecideQueuedLeaderChange(f) == Q::RejectSuperseded, "superseded wins over already-done");
    }

    // Recovery clocks. An ordinary wait closes while the controller
    // cannot judge it and starts with fresh clocks after the fight; other recoveries keep running.
    // After a wipe, an anchor route walks back from the first anchor only past 150 yd, and that
    // reopens anchors only - cleared packs and killed bosses stay done.
    void TestRecoveryDelta()
    {
        Check(RecoveryClosesWhenIneligible(RecoveryReason::PersistentWait), "ordinary wait closes in combat");
        Check(!RecoveryClosesWhenIneligible(RecoveryReason::PartyFragmented) &&
                  !RecoveryClosesWhenIneligible(RecoveryReason::None),
              "a straggler recovery is kept through combat");

        RecoveryPolicy policy;  // 60 s act + 60 s escalate
        RecoveryTimers t;
        ObserveRecovery(t, RecoveryReason::PersistentWait, 1000);
        // a 150 s fight: closed at the fight's start (controller ineligible)
        ObserveRecovery(t, RecoveryReason::None, 2000);
        // after the fight the drink starts again: its clocks are new, nothing is near abort
        ObserveRecovery(t, RecoveryReason::PersistentWait, 152000);
        Check(t.reasonSince == 152000 && t.episodeSince == 152000, "post-combat wait: fresh clocks (no relapse)");
        Check(DecideRecovery(t.reason, 152500 - t.reasonSince, 152500 - t.episodeSince, policy) == RecoveryStep::Act,
              "post-combat wait acts, not aborts");
        // kept open through the fight, it would have aborted
        Check(DecideRecovery(RecoveryReason::PersistentWait, 152500 - 1000, 152500 - 1000, policy) == RecoveryStep::Abort,
              "control: a wait kept open through the fight is past the abort mark");

        // The measured sequence: a straggler recovery opens, a 232 s fight runs, and after it another
        // reason (a healer low on mana) is seen. Nothing waited through the fight.
        {
            constexpr uint32_t t0 = 667100;
            // control: the clocks left running through the fight abort on the first pass with another reason
            RecoveryTimers old;
            ObserveRecovery(old, RecoveryReason::PartyFragmented, t0, 7);
            Check(ObserveRecovery(old, RecoveryReason::PersistentWait, 905000), "the other reason starts a recovery");
            Check(DecideRecovery(old.reason, 909100 - old.reasonSince, 909100 - old.episodeSince, policy) == RecoveryStep::Abort,
                  "control: without the restart the episode cap (240 s) ends it 4 s into the new reason");

            RecoveryTimers r;
            ObserveRecovery(r, RecoveryReason::PartyFragmented, t0, 7);
            Check(!RestartAfterFight(r, false, t0 + 2000), "before the fight nothing restarts");
            for (uint32_t now = 669000; now < 903000; now += 2000)  // the fight: the controller is not eligible
                Check(!RestartAfterFight(r, true, now), "no restart while the fight runs");
            Check(r.reasonSince == t0 && r.episodeSince == t0, "the fight does not touch the clocks");
            Check(RestartAfterFight(r, false, 903000), "the first pass after the fight restarts them");
            Check(r.reasonSince == 903000 && r.episodeSince == 903000 && r.step == RecoveryStep::None, "reason, episode and step start over");
            Check(!RestartAfterFight(r, false, 905000), "once per fight");
            Check(ObserveRecovery(r, RecoveryReason::PersistentWait, 905000), "persistent_wait is a new recovery");
            Check(DecideRecovery(r.reason, 909100 - r.reasonSince, 909100 - r.episodeSince, policy) == RecoveryStep::Act,
                  "the run goes on 8 s after the boss died");
            Check(DecideRecovery(r.reason, 905000 + 60000 - r.reasonSince, 905000 + 60000 - r.episodeSince, policy) == RecoveryStep::Escalate &&
                      DecideRecovery(r.reason, 905000 + 120000 - r.reasonSince, 905000 + 120000 - r.episodeSince, policy) == RecoveryStep::Abort,
                  "the new reason has its own full windows, and still ends by them");

            // the same reason after the fight restarts as well
            RecoveryTimers same;
            ObserveRecovery(same, RecoveryReason::PartyFragmented, t0, 7);
            RestartAfterFight(same, true, 700000);
            Check(RestartAfterFight(same, false, 903000), "a recovery that goes on after the fight restarts too");
            Check(!ObserveRecovery(same, RecoveryReason::PartyFragmented, 904000, 7) &&
                      DecideRecovery(same.reason, 904000 - same.reasonSince, 904000 - same.episodeSince, policy) == RecoveryStep::Act,
                  "and acts afresh");

            // flapping between reasons without a fight is still bounded by the shared cap
            RecoveryTimers flap;
            uint32_t now = 1000;
            ObserveRecovery(flap, RecoveryReason::PartyFragmented, now);
            for (int i = 0; i < 9; ++i)  // 270 s
            {
                now += 30000;
                ObserveRecovery(flap, i % 2 ? RecoveryReason::PartyFragmented : RecoveryReason::PersistentWait, now);
            }
            Check(DecideRecovery(flap.reason, now - flap.reasonSince, now - flap.episodeSince, policy) == RecoveryStep::Abort,
                  "reasons that flap are capped as one episode");

            // nothing open: a fight leaves no mark, and a closed recovery is not restarted
            RecoveryTimers none;
            RestartAfterFight(none, true, 1000);
            Check(!none.fightSeen && !RestartAfterFight(none, false, 2000), "no recovery open: nothing to restart");
            RecoveryTimers closed;
            ObserveRecovery(closed, RecoveryReason::PartyFragmented, 1000);
            RestartAfterFight(closed, true, 2000);
            ObserveRecovery(closed, RecoveryReason::None, 3000);
            Check(!closed.fightSeen && !RestartAfterFight(closed, false, 4000), "a recovery that closed in the fight leaves no restart behind");

            // bounded: the fourth fight of one recovery does not restart its clocks
            {
                RecoveryTimers b;
                uint32_t at = 1000;
                ObserveRecovery(b, RecoveryReason::MemberLost, at, 5);
                for (int fight = 1; fight <= 3; ++fight)
                {
                    at += 100000;
                    RestartAfterFight(b, true, at);
                    at += 20000;
                    Check(RestartAfterFight(b, false, at) && b.reasonSince == at, "the first three fights restart the clocks");
                }
                uint32_t const lastRestart = at;
                at += 100000;
                RestartAfterFight(b, true, at);
                at += 20000;
                Check(!RestartAfterFight(b, false, at) && b.reasonSince == lastRestart && !b.fightSeen,
                      "the fourth fight does not: the clocks run through it");
                Check(DecideRecovery(b.reason, at - b.reasonSince, at - b.episodeSince, policy) == RecoveryStep::Abort,
                      "so the episode cap ends the wait");
                at += 100000;
                RestartAfterFight(b, true, at);
                Check(!RestartAfterFight(b, false, at + 1000), "and none of the later ones");
                // the count ends with the recovery
                ObserveRecovery(b, RecoveryReason::None, at + 2000);
                Check(b.fightRestarts == 0, "closing the recovery resets the count");
                ObserveRecovery(b, RecoveryReason::MemberDead, at + 3000, 6);
                RestartAfterFight(b, true, at + 4000);
                Check(RestartAfterFight(b, false, at + 5000), "a new recovery has its restarts again");
                // closed by RestartAfterFight's own reason-None branch
                RecoveryTimers c;
                c.fightRestarts = 3;
                RestartAfterFight(c, true, 1000);
                Check(c.fightRestarts == 0, "no recovery open: the count is cleared");
            }

            Check(IsFightState(LeadState::Combat) && IsFightState(LeadState::BossCombat) && !IsFightState(LeadState::PostCombat) &&
                      !IsFightState(LeadState::WaitingReady) && !IsFightState(LeadState::Recovery),
                  "a fight is Combat or BossCombat");
            Check(LivenessRepeatEvent("recovery_clock_restart") && !LivenessCountsEvent("recovery_clock_restart"),
                  "the restart is no progress of the session");
        }

        // The failure label: player_missing is the session's player
        {
            using R = RecoveryReason;
            using F = RecoveryFailure;
            Check(RecoveryFailureFor(R::PersistentWait, false, false) == F::RecoveryTimeout, "a bot healer's mana is no missing player");
            Check(RecoveryFailureFor(R::PartyFragmented, false, false) == F::RecoveryTimeout, "a bot straggler is no missing player");
            Check(RecoveryFailureFor(R::MemberLost, false, false) == F::RecoveryTimeout && RecoveryFailureFor(R::MemberDead, false, false) == F::RecoveryTimeout,
                  "a bot lost or dead is no missing player");
            Check(RecoveryFailureFor(R::MasterUnavailable, false, false) == F::PlayerMissing &&
                      RecoveryFailureFor(R::MasterTooFar, false, false) == F::PlayerMissing,
                  "the player dead, gone or too far is a missing player");
            Check(RecoveryFailureFor(R::PersistentWait, false, true) == F::PlayerMissing &&
                      RecoveryFailureFor(R::PartyFragmented, false, true) == F::PlayerMissing,
                  "a reason whose subject is a real player is about the player");
            Check(RecoveryFailureFor(R::PartyFragmented, true, false) == F::StragglerLimit, "the straggler limit keeps its label");
            Check(RecoveryFailureFor(R::LeadershipLost, false, false) == F::InternalInvariant, "leadership lost keeps its label");
            Check(std::string(ToString(F::RecoveryTimeout)) == "recovery_timeout" && std::string(ToString(F::PlayerMissing)) == "player_missing",
                  "the labels the failure reasons are written with");
        }

        Check(!WalkBackFromEntrance(true, 5, true, 150.0f, 0.0f), "150 yd exactly -> resume directly");
        Check(WalkBackFromEntrance(true, 5, true, 150.5f, 0.0f), "past 150 yd on an anchor route -> walk back");
        Check(!WalkBackFromEntrance(false, 5, true, 630.0f, 0.0f), "no anchors -> resume directly however far");
        Check(!WalkBackFromEntrance(true, 0, true, 630.0f, 0.0f), "resume step 0 -> nothing to walk back");
        Check(!WalkBackFromEntrance(true, 5, false, 630.0f, 0.0f), "resume step without a position -> no walk back");
        Check(WalkBackFromEntrance(true, 18, true, 125.0f, 106.0f) && WalkBackFromEntrance(true, 18, true, 125.0f, -106.0f),
              "a near step several floors up or down -> walk back");
        Check(!WalkBackFromEntrance(true, 18, true, 125.0f, kWalkBackFloorsYd) && !WalkBackFromEntrance(false, 18, true, 125.0f, 106.0f),
              "a hill or a stair, or no anchors -> resume directly");

        // steps: anchor, pack (cleared), anchor, boss (killed), anchor, resume
        std::vector<uint8_t> visited = {1, 1, 1, 1, 1, 0};
        std::vector<bool> const isAnchor = {true, false, true, false, true, false};
        ReopenPathAnchors(visited, isAnchor, 5);
        Check(visited == std::vector<uint8_t>({0, 1, 0, 1, 0, 0}), "only anchors reopen; pack and boss stay done");
        std::vector<uint8_t> v2 = {1, 1, 1};
        ReopenPathAnchors(v2, {true, true, true}, 1);
        Check(v2 == std::vector<uint8_t>({0, 1, 1}), "anchors at or after the resume step are untouched");

        {
            // the walk back leaves out a dead end: in over 1 and 2, the boss 3, back over 4 and 5, on to 6
            AnchorSpot const a0{true, false, 0.f, 0.f, 0.f}, a1{true, false, 40.f, 0.f, 0.f}, a2{true, false, 80.f, 0.f, 0.f};
            AnchorSpot const boss{false, false, 100.f, 0.f, 0.f}, b2{true, false, 81.f, 2.f, 0.5f},
                b1{true, false, 41.f, 3.f, 0.5f}, on{true, false, 40.f, 50.f, 0.f};
            std::vector<AnchorSpot> const spots = {a0, a1, a2, boss, b2, b1, on};
            Check(AnchorsInDeadEnds(spots, 7) == std::vector<bool>({false, false, true, false, true, false, false}),
                  "past the dead end: in and out again are left out, both visits of the turn-off stay");
            Check(AnchorsInDeadEnds(spots, 3) == std::vector<bool>(7, false), "resume at the boss in the dead end: the way in stays");
            Check(AnchorsInDeadEnds(spots, 5) == std::vector<bool>(7, false), "resume on the way back: the way in stays");
            Check(AnchorsInDeadEnds(spots, 99) == AnchorsInDeadEnds(spots, 7), "a resume step past the end is the end");
            std::vector<AnchorSpot> floors = spots;
            floors[5].z = kAnchorSameSpotDz + 0.5f;
            floors[4].z = kAnchorSameSpotDz + 0.5f;
            Check(AnchorsInDeadEnds(floors, 7) == std::vector<bool>(7, false), "the same place on another floor is no loop");
            std::vector<AnchorSpot> zoned = spots;
            zoned[5].zone = zoned[4].zone = true;
            Check(AnchorsInDeadEnds(zoned, 7) == std::vector<bool>(7, false), "an anchor with a zone closes no loop");
            // two dead ends one after the other from the same turn-off go as one
            std::vector<AnchorSpot> const two = {a1, a2, b1, on, a1, on};
            Check(AnchorsInDeadEnds(two, 6) == std::vector<bool>({false, true, true, true, false, false}),
                  "the latest visit of the spot ends the loop");
            Check(AnchorsInDeadEnds({}, 0).empty(), "no steps");
        }

        Check(ResumeStepAfterWipe(-1, 7) == 0 && ResumeStepAfterWipe(3, 7) == 4 && ResumeStepAfterWipe(9, 7) == 7,
              "resume: no checkpoint -> 0, after the checkpoint, never ahead of the route");
    }

    // Each owned strategy component is repaired on its own; a stable session needs no
    // change at all, and session start applies the whole set.
    void TestStrategyDelta()
    {
        auto hasSet = [](std::vector<std::string> on) {
            return [on](char const* n) { return std::find(on.begin(), on.end(), n) != on.end(); };
        };
        std::vector<std::string> const followerOk = {"follow", "dungeon lead run back"};
        Check(StrategyDelta(FollowerNonCombatStrategies(), hasSet(followerOk)).empty(),
              "follower as set -> no non-combat change");
        Check(StrategyDelta(FollowerCombatStrategies(), hasSet({"cc"})).empty(), "follower combat as set -> no change");
        Check(StrategyDelta(FollowerCombatStrategies(), hasSet({})) == "+cc", "lost only cc -> +cc");
        Check(StrategyDelta(FollowerNonCombatStrategies(), hasSet({"follow", "dungeon lead run back", "rpg"})) == "-rpg",
              "rpg put back -> -rpg only (follow untouched)");
        Check(StrategyDelta(FollowerNonCombatStrategies(), hasSet({"follow", "dungeon lead run back", "loot", "new rpg"})) == "-new rpg,-loot",
              "several conflicts -> exactly those");
        Check(StrategyDelta(LeaderCombatStrategies(), hasSet({"dungeon lead", "cc", "mark rti"})).empty(),
              "leader combat as set -> no change");
        Check(StrategyDelta(LeaderCombatStrategies(), hasSet({"dungeon lead", "cc"})) == "+mark rti",
              "leader lost mark rti -> +mark rti");
        Check(StrategyDelta(LeaderNonCombatStrategies(), hasSet({"dungeon lead", "dungeon lead pull"})).empty(),
              "leader non-combat as set -> no change");
        Check(StrategyAll(FollowerNonCombatStrategies()) == "+follow,-passive,-stay,-grind,-dungeon lead,-new rpg,-rpg,-loot,+dungeon lead run back",
              "session start: the follower set, with the run back");
        Check(StrategyAll(DeadStrategies()) == "+dungeon lead run back", "session start: the dead state, leader and followers");
        Check(StrategyDelta(FollowerNonCombatStrategies(), hasSet({"follow"})) == "+dungeon lead run back",
              "lost the run back -> +dungeon lead run back only");
        Check(StrategyAll(LeaderNonCombatStrategies()) == "+dungeon lead,+dungeon lead pull,-grind,-passive,-stay,-new rpg,-rpg,-loot",
              "session start: the leader pulls with the module's own strategy");
        Check(StrategyDelta(LeaderNonCombatStrategies(), hasSet({"dungeon lead", "dungeon lead pull", "grind"})) == "-grind",
              "grind put back -> -grind only");
        Check(StrategyAll(LeaderCombatStrategies()) == "+dungeon lead,+cc,+mark rti", "session start: leader combat set");
        Check(StrategyAll(LeaderCombatStrategies(1)) == "+dungeon lead,+cc,+mark rti", "a warrior leader keeps the class's cc");
        Check(StrategyAll(LeaderCombatStrategies(kLeaderClassDruid)) == "+dungeon lead,-cc,+mark rti",
              "a druid leader runs without cc: its spells would take it out of bear form");
        Check(StrategyDelta(LeaderCombatStrategies(kLeaderClassDruid), hasSet({"dungeon lead", "cc", "mark rti"})) == "-cc",
              "a druid leader with cc on -> -cc only");
    }

    // The run context id changes with any part of the stack and is stable otherwise;
    // an unknown part or a dirty module tree marks the context incomplete.
    void TestRunContext()
    {
        Check(Hex64(Fnv1a64("")) == "cbf29ce484222325", "FNV-1a 64 offset basis");
        Check(Hex64(Fnv1a64("a")) == "af63dc4c8601ec8c", "FNV-1a 64 of 'a'");
        RunContext a;
        a.moduleSha = "02fc932";
        a.coreSha = "f19a18799a35";
        a.playerbotsSha = "037c01418b5d";
        a.routeDigest = "1111111111111111";
        a.configDigest = "2222222222222222";
        a.mmapDigest = "3333333333333333";
        RunContext b = a;
        Check(a.Id() == b.Id() && a.Id().size() == 16, "same stack -> same id");
        Check(!a.Incomplete(), "every part known, clean module -> complete");
        b.routeDigest = "1111111111111112";
        Check(a.Id() != b.Id(), "route change, same module -> different id");
        b = a;
        b.configDigest = "2222222222222223";
        Check(a.Id() != b.Id(), "config change -> different id");
        b = a;
        b.playerbotsSha = "unknown";
        Check(b.Incomplete(), "unknown playerbots commit -> incomplete");
        b = a;
        b.moduleSha = "02fc932-dirty";
        Check(b.Incomplete(), "dirty module tree -> incomplete");
    }

    // A route that skips or does not execute part of its dungeon is a modeled route,
    // not the dungeon; a route with nothing mandatory proves nothing.
    void TestRouteScope()
    {
        Check(UnmodeledContent(DungeonRouteKind::Skip, false) && UnmodeledContent(DungeonRouteKind::Event, true),
              "skip and generic event rows are not modeled");
        Check(UnmodeledContent(DungeonRouteKind::HeroicOnly, false) && !UnmodeledContent(DungeonRouteKind::HeroicOnly, true),
              "heroic-only without a position is not modeled; with one it is a boss");
        Check(!UnmodeledContent(DungeonRouteKind::Boss, true) && !UnmodeledContent(DungeonRouteKind::Door, true) &&
                  !UnmodeledContent(DungeonRouteKind::Talk, true) && !UnmodeledContent(DungeonRouteKind::Use, true) &&
                  !UnmodeledContent(DungeonRouteKind::Optional, true) && !UnmodeledContent(DungeonRouteKind::Required, true),
              "bosses, trash, doors and confirmed interactions are modeled");
        Check(ClassifyRouteScope(true, 0) == DungeonRouteScope::Full, "all modeled -> full");
        Check(ClassifyRouteScope(true, 1) == DungeonRouteScope::PartialModel, "Oculus after Drakos (skip) -> partial model");
        Check(ClassifyRouteScope(false, 0) == DungeonRouteScope::NoMandatory, "nothing mandatory -> no_mandatory");
        Check(std::string(ToString(DungeonRouteScope::PartialModel)) == "partial_model", "scope names");
    }

    // An idle creature of the talk NPC's event is attacked only if the route names its entry as
    // event content, it is alive and attackable, within 60 yd of the NPC; nearest to the leader.
    void TestEventCreature()
    {
        auto E = [](bool route, bool alive, bool attackable, float npc, float leader) {
            EventCreatureCandidate e;
            e.routeEventEntry = route;
            e.alive = alive;
            e.attackable = attackable;
            e.distToNpc = npc;
            e.distToLeader = leader;
            return e;
        };
        // an event creature 28-29 yd from the NPC
        Check(ChooseEventCreature({E(true, true, true, 28.f, 30.f), E(true, true, true, 29.f, 25.f)}) == 1,
              "both wave bosses idle -> the nearer one to the leader");
        Check(ChooseEventCreature({E(false, true, true, 10.f, 10.f)}) == -1, "not route event content -> never");
        Check(ChooseEventCreature({E(true, true, false, 10.f, 10.f)}) == -1, "friendly (escort NPC) -> never");
        Check(ChooseEventCreature({E(true, true, true, 61.f, 10.f)}) == -1, "beyond 60 yd of the NPC -> never");
        Check(ChooseEventCreature({}) == -1, "nothing there -> keep waiting");
    }

    // The heartbeat's controller cost summary.
    void TestDurationWindow()
    {
        DurationWindow w;
        Check(w.Summarize().count == 0 && w.Summarize().max == 0, "empty window");
        for (uint32_t v = 1; v <= 100; ++v)
            w.Add(v * 10);
        DurationWindow::Summary const s = w.Summarize();
        Check(s.count == 100 && s.max == 1000, "count and max");
        Check(s.p50 >= 500 && s.p50 <= 510 && s.p95 >= 950 && s.p95 <= 960, "p50 / p95 by rank");
        w.Reset();
        Check(w.Summarize().count == 0, "reset starts a new window");
    }

    // The signature of a member's talents: the same entries in any order give the same signature, any change another.
    void TestTalentSignature()
    {
        uint64_t const a = TalentEntrySignature(11111, 1) + TalentEntrySignature(22222, 3) + TalentEntrySignature(33333, 1);
        uint64_t const b = TalentEntrySignature(33333, 1) + TalentEntrySignature(11111, 1) + TalentEntrySignature(22222, 3);
        Check(TalentSignatureFinish(a, 5, 80, 1) == TalentSignatureFinish(b, 5, 80, 1), "the order of the entries does not count");
        uint64_t const swapped = TalentEntrySignature(11111, 1) + TalentEntrySignature(22223, 3) + TalentEntrySignature(33333, 1);
        Check(TalentSignatureFinish(a, 5, 80, 1) != TalentSignatureFinish(swapped, 5, 80, 1), "another talent rank is another signature");
        uint64_t const otherMask = TalentEntrySignature(11111, 1) + TalentEntrySignature(22222, 1) + TalentEntrySignature(33333, 1);
        Check(TalentSignatureFinish(a, 5, 80, 1) != TalentSignatureFinish(otherMask, 5, 80, 1), "another spec mask on an entry is another signature");
        Check(TalentSignatureFinish(a, 5, 80, 1) != TalentSignatureFinish(a, 5, 80, 2), "another active spec is another signature");
        Check(TalentSignatureFinish(a, 5, 80, 1) != TalentSignatureFinish(a, 5, 79, 1), "another level is another signature");
        Check(TalentSignatureFinish(a, 5, 80, 1) != TalentSignatureFinish(a, 2, 80, 1), "another class is another signature");
        Check(TalentSignatureFinish(0, 5, 80, 1) != TalentSignatureFinish(0, 5, 80, 3), "no talents: the spec still counts");
    }

    // The key of a kept strategy set: every switch, the class and the role tell sets apart.
    void TestStrategySetKey()
    {
        std::set<uint32_t> keys;
        for (uint32_t bits = 0; bits < 128; ++bits)
            for (uint32_t cls : {1u, 5u, 11u})
                keys.insert(StrategySetKey(bits & 1, bits & 2, bits & 4, bits & 8, bits & 16, bits & 32, cls, bits & 64));
        Check(keys.size() == 128u * 3u, "every combination of switches, class and role has its own key");
        Check(StrategySetKey(true, false, true, false, true, false, 7, false) ==
                  StrategySetKey(true, false, true, false, true, false, 7, false),
              "the key is stable");
    }

    // The guard pass's time by section: summed over the sessions of a pass, one sample per pass.
    void TestGuardParts()
    {
        GuardParts g;
        for (int pass = 0; pass < 10; ++pass)
        {
            g.Charge(GuardSection::Pull, 100);
            g.Charge(GuardSection::Pull, 50);  // a second session of the same pass adds up
            g.Charge(GuardSection::Observe, 10u * uint32_t(pass + 1));
            g.EndPass();
        }
        DurationWindow::Summary const pull = g.windows[size_t(GuardSection::Pull)].Summarize();
        Check(pull.count == 10 && pull.p50 == 150 && pull.max == 150, "a section is summed over the sessions of a pass");
        DurationWindow::Summary const obs = g.windows[size_t(GuardSection::Observe)].Summarize();
        Check(obs.count == 10 && obs.max == 100, "a section has one sample per pass");
        Check(g.windows[size_t(GuardSection::Target)].Summarize().count == 10 &&
                  g.windows[size_t(GuardSection::Target)].Summarize().max == 0,
              "a section no pass reached counts 0");
        g.Charge(GuardSection::Setup, UINT32_MAX);
        g.Charge(GuardSection::Setup, 5);
        g.EndPass();
        Check(g.windows[size_t(GuardSection::Setup)].Summarize().max == UINT32_MAX, "the sum saturates");
        g.Reset();
        Check(g.windows[size_t(GuardSection::Pull)].Summarize().count == 0, "reset starts a new window");
        Check(std::string(ToString(GuardSection::Controllers)) == "controllers" &&
                  std::string(ToString(GuardSection::Strategies)) == "strategies",
              "section names");
    }

    void TestMoonRelease()
    {
        Check(!ReleaseUnlandedMoon(false, false, false), "inside the grace window the moon stays");
        Check(ReleaseUnlandedMoon(true, false, false), "grace over, nobody casting: release");
        Check(!ReleaseUnlandedMoon(true, false, true), "grace over but a CC cast is on the way: keep");
        Check(ReleaseUnlandedMoon(true, true, true), "the absolute ceiling ends it even mid-cast");
        Check(ReleaseUnlandedMoon(false, true, false), "the absolute ceiling alone ends it");
    }

    void TestMasterGate()
    {
        Check(MasterGatesParty(true, false), "a player who asked for the session is waited for");
        Check(!MasterGatesParty(true, true), "a bot that mod-playerbots made master is not");
        Check(!MasterGatesParty(false, false), "a session nobody asked for has no master");
        Check(SessionRequestedByPlayer(false, false), "readiness outside a session waits for the player");
        Check(!ReportWalkBlocked(29000, false, 0), "a short block is not reported");
        Check(ReportWalkBlocked(30000, false, 0), "a block of 30 s is reported");
        Check(!ReportWalkBlocked(120000, true, 60000), "not again within the repeat interval");
        Check(ReportWalkBlocked(400000, true, 300000), "again after the repeat interval");
        Check(!SessionStalled(299999, 400000), "an event within 5 min keeps the session alive");
        Check(!SessionStalled(400000, 299999), "movement within 5 min keeps the session alive");
        Check(SessionStalled(300000, 300000), "5 min without event and movement is a stall");
        Check(LivenessApplies(LeadState::Travelling, false, false), "liveness watches a travelling session");
        Check(LivenessApplies(LeadState::WaitingReady, false, false), "and a waiting one");
        Check(!LivenessApplies(LeadState::Travelling, true, false), "not a paused one");
        Check(LivenessApplies(LeadState::PrePull, false, false) && LivenessApplies(LeadState::Pulling, false, false),
              "it watches pull preparation and the pull itself");
        Check(LivenessApplies(LeadState::PostCombat, false, false) && LivenessApplies(LeadState::BossPrep, false, false),
              "and the post-combat gate and boss preparation");
        Check(!LivenessApplies(LeadState::Starting, false, false) && !LivenessApplies(LeadState::Stopping, false, false),
              "leadership start and hand-back have their own limits");
        Check(!LivenessApplies(LeadState::Travelling, false, true), "a bounded wait is exempt");
        Check(LivenessBoundedWait(true, false, false, 0), "an interaction in progress is a bounded wait");
        Check(LivenessBoundedWait(false, true, false, 0), "so is an issued interaction");
        Check(LivenessBoundedWait(false, false, true, 14999), "so is an event wait that ticked just now");
        Check(!LivenessBoundedWait(false, false, true, 15000), "an event wait that stopped ticking is not");
        Check(!LivenessBoundedWait(false, false, false, 0), "a finished interaction is no wait at all");
        Check(LivenessCountsEvent("state_transition") && LivenessCountsEvent("mob_died"), "progress events count");
        Check(!LivenessCountsEvent("position_sample") && !LivenessCountsEvent("walk_blocked") &&
                  !LivenessCountsEvent("path_decision"),
              "samples, diagnostics and re-pathing in place do not");
        Check(!LivenessCountsEvent("player_absence_start") && !LivenessCountsEvent("player_absence_end"),
              "the player's comings and goings are not the leader's progress");
        Check(!LivenessCountsEvent("sim_player") && !LivenessCountsEvent("queue_run_end") &&
                  !LivenessCountsEvent("queue_breakup"),
              "what the simulated player and the queue start write on their own clocks is not the leader's progress");
        // One check per event type: what a session writes over and over while it only waits, holds or
        // flaps is no progress, and what moves the route on still is.
        for (char const* repeat : {"waiting", "pack_state", "pack_resolution", "pull_state", "leash_hold", "target_plan",
                                   "mark_moon", "combat_unit_joined", "mob_fleeing", "cc_outcome", "cc_landed",
                                   "cc_released", "dead_member_state", "strategy_restored", "pull_gate",
                                   "boss_state", "boss_state_conflict", "pickup_hold", "pickup_hold_end",
                                   "unit_evaded", "fall_rescue", "rest_hold", "heal_probe", "pre_pull", "mesh_end"})
            Check(LivenessRepeatEvent(repeat) && !LivenessCountsEvent(repeat),
                  (std::string("a repeating wait or flap report is not progress: ") + repeat).c_str());
        for (char const* progress : {"state_transition", "mob_died", "boss_killed", "pull_start", "pull_established",
                                     "pull_failed", "reached", "travel_reached", "door_open", "use", "talk",
                                     "objective_retry", "objective_failed", "objective_skipped", "checkpoint_restore",
                                     "route_complete", "member_revived", "recovery_complete", "event_assist",
                                     "pack_killed_by_state"})
            Check(LivenessCountsEvent(progress) && !LivenessRepeatEvent(progress),
                  (std::string("a step of the route is progress: ") + progress).c_str());
        {
            // A session flapping between two readings of one pack stalls, one that only waits at a
            // door or for an event does not (the exemption, not the events, keeps it alive).
            uint32_t sinceEvent = 0, sinceMove = 0;
            bool stalled = false;
            for (uint32_t t = 0; t < 600000 && !stalled; t += 2000)
            {
                char const* written = t % 22000 == 0 ? "pack_state" : t % 10000 == 0 ? "waiting" : "position_sample";
                sinceEvent = LivenessCountsEvent(written) ? 0 : sinceEvent + 2000;
                sinceMove += 2000;
                stalled = SessionStalled(sinceEvent, sinceMove);
            }
            Check(stalled, "a leader that stands while the pack flaps and the wait is reported every 10 s stalls after 5 minutes");
            Check(!LivenessApplies(LeadState::Travelling, false, LivenessBoundedWait(false, false, true, 5000)),
                  "a step's event wait that ticks is exempt however long it lasts");
        }
        Check(!LivenessApplies(LeadState::Travelling, false, true), "not a wait at a door or for an event");
        Check(!LivenessApplies(LeadState::Combat, false, false) && !LivenessApplies(LeadState::BossCombat, false, false),
              "not a fight: that has its own watch (FightWatchApplies)");
        Check(!LivenessApplies(LeadState::WipeRecovery, false, false), "not a wipe recovery (bounded on its own)");
        Check(!LivenessApplies(LeadState::Recovery, false, false), "not a recovery (bounded on its own)");
        Check(!LivenessApplies(LeadState::Completing, false, false), "not a finished route held for its player");
        Check(!LivenessApplies(LeadState::WaitingReady, false, false, true), "not a session waiting for its real player");
        Check(!LivenessApplies(LeadState::Travelling, false, false, true), "also while travelling");
        Check(SessionRequestedByPlayer(true, false), "a session a player started keeps its master");
        Check(!SessionRequestedByPlayer(true, true), "an AutoBot Canary session has no master");
    }

    void TestPlayerHold()
    {
        ReadinessPolicy const p;
        PartyFacts alive;
        alive.hasGroup = true;
        alive.master.assigned = true;
        alive.master.online = true;
        alive.master.alive = true;
        alive.master.inGroup = true;
        alive.master.sameMap = true;
        alive.master.distance = 10.0f;
        PartyFacts dead = alive;
        dead.master.alive = false;
        dead.master.distance = 35.0f;  // the corpse within the leash
        Check(!HoldForDeadPlayer(true, alive, p, 0), "a living player: no hold");
        Check(HoldForDeadPlayer(true, dead, p, 0), "the session's player dead within the leash: the party holds");
        Check(HoldForDeadPlayer(true, dead, p, kPlayerWaitMaxMs - 1), "for as long as the player's absence wait lasts");
        Check(!HoldForDeadPlayer(true, dead, p, kPlayerWaitMaxMs), "and not a moment longer: the absence clock bounds it");

        PartyFacts atLeash = dead;
        atLeash.master.distance = p.leash;
        PartyFacts beyond = dead;
        beyond.master.distance = p.leash + 1.0f;
        Check(HoldForDeadPlayer(true, atLeash, p, 0) && !HoldForDeadPlayer(true, beyond, p, 0),
              "a corpse beyond the leash is the absence wait's, not a hold");
        PartyFacts otherMap = dead;
        otherMap.master.sameMap = false;
        Check(!HoldForDeadPlayer(true, otherMap, p, 0), "a ghost on the graveyard's map, running back: not a hold");
        PartyFacts offline = dead;
        offline.master.online = false;
        Check(!HoldForDeadPlayer(true, offline, p, 0), "an offline player is not dead near: not a hold");
        PartyFacts left = dead;
        left.master.inGroup = false;
        Check(!HoldForDeadPlayer(true, left, p, 0), "one who left the group is not waited for");
        PartyFacts noMaster;
        noMaster.hasGroup = true;
        Check(!HoldForDeadPlayer(true, noMaster, p, 0), "nobody assigned: nothing to hold for");
        Check(!HoldForDeadPlayer(false, dead, p, 0), "a session nobody asked for (bots only, the canary): never");
        PartyFacts leaderDead = dead;
        leaderDead.leaderAlive = false;
        PartyFacts leaderAway = dead;
        leaderAway.leaderOnDungeonMap = false;
        Check(!HoldForDeadPlayer(true, leaderDead, p, 0) && !HoldForDeadPlayer(true, leaderAway, p, 0),
              "the distance is the leader's only while the leader is the party's position");

        // No walk and no new pull for as long as it holds: the readiness already says the master is unavailable
        Check(EvaluateReadiness(dead, p, ReadyPurpose::Walk).status == ReadyStatus::MasterUnavailable &&
                  EvaluateReadiness(dead, p, ReadyPurpose::Pull).status == ReadyStatus::MasterUnavailable,
              "no walk on, no new pull, while the player is dead");
        // ... and the same hold for the stall watch and the player wait that exist already
        Check(LivenessWaitsForPlayer(true, dead, p, 0, 0), "the stall watch waits for the player as before");

        // the chat line: once per hold, not again within a minute of the last one
        Check(TellPlayerHold(false, 0, false), "the first hold says why the party waits");
        Check(!TellPlayerHold(true, 5000, true), "not twice in one hold");
        Check(!TellPlayerHold(false, kPlayerHoldTellMs - 1, true), "a player who dies again at once is not told again");
        Check(TellPlayerHold(false, kPlayerHoldTellMs, true), "a minute later it is");

        // the hold ends when the player is up, or at the bound - whichever first - and a fight does not end it
        {
            uint32_t const tick = 2000;
            uint32_t held = 0, absent = 0;
            PartyFacts f = dead;
            for (; absent < kPlayerWaitMaxMs + 60000; absent += tick)
            {
                if (absent == 10 * 60 * 1000)
                    f = alive;  // up again after ten minutes
                if (HoldForDeadPlayer(true, f, p, absent))
                    held += tick;
            }
            Check(held == 10 * 60 * 1000, "ten minutes dead: held for ten minutes, then the party moves on");
        }
        Check(!LivenessCountsEvent("player_hold"), "start and end of the hold are no progress of the leader");

        // the leash edge: a hold that is on lasts a margin beyond it, one that is off starts only within
        {
            PartyFacts edge = dead;
            uint32_t flips = 0;
            bool holding = false;
            for (int i = 0; i < 40; ++i)  // the corpse's distance jitters across the leash
            {
                edge.master.distance = p.leash + (i % 2 ? 1.5f : -1.5f);
                bool const now = HoldForDeadPlayer(true, edge, p, 0, holding);
                flips += now != holding;
                holding = now;
            }
            Check(flips == 1 && holding, "a distance that jitters at the leash edge starts the hold once and keeps it");
            edge.master.distance = p.leash + kHoldLeashMarginYd + 0.5f;
            Check(!HoldForDeadPlayer(true, edge, p, 0, true), "a corpse well beyond the leash ends it");
            edge.master.distance = p.leash + 1.0f;
            Check(!HoldForDeadPlayer(true, edge, p, 0, false), "and it does not start there");
        }
        // what a hold does to the leader
        Check(HoldBlocksFollow(true, false) && !HoldBlocksFollow(true, true) && !HoldBlocksFollow(false, false),
              "follow is gated only by a hold, and not in a fight that is running");
        Check(HoldStopsLeader(true, false, true, false), "a walking leader is stopped");
        Check(!HoldStopsLeader(true, false, false, false) && !HoldStopsLeader(true, true, true, false) &&
                  !HoldStopsLeader(true, false, true, true) && !HoldStopsLeader(false, false, true, false),
              "not one that stands, one in a fight, one in the air, or without a hold");
    }

    void TestLivenessWaitsForPlayer()
    {
        ReadinessPolicy const p;
        PartyFacts here;
        here.hasGroup = true;
        here.master.assigned = true;
        here.master.online = true;
        here.master.alive = true;
        here.master.sameMap = true;
        here.master.distance = 10.0f;
        Check(!LivenessWaitsForPlayer(true, here, p), "a player-started session whose player is with the party stays watched");

        PartyFacts offline = here;
        offline.master.online = false;
        Check(LivenessWaitsForPlayer(true, offline, p), "player-started: an offline player is waited for, liveness exempt");
        Check(!LivenessWaitsForPlayer(false, offline, p), "AutoBot Canary: no real player, stays watched");

        PartyFacts far = here;
        far.master.distance = p.leash + 1.0f;
        Check(LivenessWaitsForPlayer(true, far, p), "player-started: a player beyond the leash is waited for");
        Check(!LivenessWaitsForPlayer(false, far, p), "AutoBot Canary: stays watched");

        PartyFacts otherMap = here;
        otherMap.master.sameMap = false;
        Check(LivenessWaitsForPlayer(true, otherMap, p), "player-started: a player on another map is waited for");

        PartyFacts away = here;
        away.master.away = true;
        Check(LivenessWaitsForPlayer(true, away, p), "player-started: a player marked away is waited for");
        Check(!LivenessWaitsForPlayer(false, away, p), "AutoBot Canary: stays watched");

        PartyFacts dead = here;
        dead.master.alive = false;
        Check(LivenessWaitsForPlayer(true, dead, p), "player-started: a dead player is waited for");

        PartyFacts left = here;
        left.master.inGroup = false;
        Check(!LivenessWaitsForPlayer(true, left, p), "player-started: a player who left the group is not waited for, stays watched");
        PartyFacts leftOffline = left;
        leftOffline.master.online = false;
        Check(!LivenessWaitsForPlayer(true, leftOffline, p), "... online or not");

        PartyFacts none;
        none.hasGroup = true;
        Check(!LivenessWaitsForPlayer(true, none, p), "no real master assigned: stays watched");

        // The exemption holds for one absence, not for ever. A pass of the guard: the presence clock,
        // then the stall watch with its clocks (restarted while exempt, as WatchSessionLiveness does).
        struct Watch
        {
            RecoveryTimers t;
            uint32_t sinceEvent = 0;
            bool stalled = false;
            void Pass(PartyFacts const& f, ReadinessPolicy const& pol, uint32_t now, bool sessionByPlayer = true,
                      bool progress = false)
            {
                ObservePlayerPresence(t, f, pol, now);
                if (progress)  // the leader works: an event this pass
                    sinceEvent = now;
                bool const exempt = LivenessWaitsForPlayer(sessionByPlayer, f, pol, PlayerAbsentMs(t, now), PlayerAfkMs(t, now));
                if (exempt || !sinceEvent)
                    sinceEvent = now;
                stalled = stalled || (!exempt && SessionStalled(now - sinceEvent, now - sinceEvent));
            }
        };
        uint32_t const sec = 1000, minute = 60000;
        {
            // a leader stuck in a state the recovery does not judge, the player gone for good
            Watch w;
            w.Pass(here, p, 1000);
            for (uint32_t t = 1000 + 2 * sec; t < 1000 + kPlayerWaitMaxMs + kSessionStallMs - 2 * sec; t += 2 * sec)
                w.Pass(dead, p, t);
            Check(!w.stalled, "a player away for under 15 minutes: the session is not stalled, 5 minutes after the bound neither");
            for (uint32_t t = 1000 + kPlayerWaitMaxMs + kSessionStallMs - 2 * sec; t < 1000 + kPlayerWaitMaxMs + kSessionStallMs + 10 * sec;
                 t += 2 * sec)
                w.Pass(dead, p, t);
            Check(w.stalled, "a player who never comes back: the stall ends it 15 + 5 minutes after the absence began");
            // within the bound a stuck session is exempt however far the player goes
            Watch v;
            for (uint32_t t = 1000; t < 1000 + kPlayerWaitMaxMs - sec; t += 2 * sec)
                v.Pass(t < 1000 + 8 * minute ? dead : far, p, t);
            Check(!v.stalled, "dead, then far away: exempt through the whole absence");
            Check(LivenessWaitsForPlayer(true, far, p, kPlayerWaitMaxMs - 1), "just inside the bound: exempt");
            Check(!LivenessWaitsForPlayer(true, far, p, kPlayerWaitMaxMs), "at the bound: watched again");
            // back for a minute, then gone again: a new absence with its own bound
            Watch u;
            u.Pass(dead, p, 1000);
            for (uint32_t t = 1000 + 2 * sec; t < 1000 + 10 * minute; t += 2 * sec)
                u.Pass(here, p, t, true, true);
            Check(u.t.absence.since == 0, "back for a minute");
            for (uint32_t t = 1000 + 10 * minute; t < 1000 + 10 * minute + kPlayerWaitMaxMs - 2 * sec; t += 2 * sec)
                u.Pass(far, p, t);
            Check(!u.stalled, "the new absence is exempt for its own 15 minutes");
            // a canary session has no player: never exempt
            Watch c;
            for (uint32_t t = 1000; t < 1000 + kSessionStallMs + 10 * sec; t += 2 * sec)
                c.Pass(offline, p, t, false);
            Check(c.stalled, "no player owns the session: watched as before");
        }
        {
            // a player marked away but present is not absent: no absence, no wait; only the mark is bounded
            PartyFacts afk = here;
            afk.master.away = true;
            Watch w;
            for (uint32_t t = 1000; t < 1000 + kPlayerWaitMaxMs - 2 * sec; t += 2 * sec)
                w.Pass(afk, p, t);
            Check(w.t.absence.since == 0, "marked away but with the party: not an absence");
            Check(!w.stalled, "marked away for under 15 minutes: exempt from the stall watch");
            for (uint32_t t = 1000 + kPlayerWaitMaxMs - 2 * sec; t < 1000 + kPlayerWaitMaxMs + kSessionStallMs + 10 * sec; t += 2 * sec)
                w.Pass(afk, p, t);
            Check(w.stalled, "marked away for 15 minutes with the leader stuck: the stall ends the session");
            Watch v;
            for (uint32_t t = 1000; t < 1000 + 14 * minute; t += 2 * sec)
                v.Pass(afk, p, t);
            v.Pass(here, p, 1000 + 14 * minute);  // the mark taken off
            Check(v.t.awaySince == 0, "the mark off: its clock ends");
            for (uint32_t t = 1000 + 14 * minute + 2 * sec; t < 1000 + 28 * minute; t += 2 * sec)
                v.Pass(t < 1000 + 15 * minute ? here : afk, p, t, true, t < 1000 + 15 * minute);
            Check(!v.stalled, "marked again later: a new mark with its own 15 minutes");
            // dead and marked away: the absence bound rules
            PartyFacts deadAfk = dead;
            deadAfk.master.away = true;
            Check(!LivenessWaitsForPlayer(true, deadAfk, p, kPlayerWaitMaxMs, 0), "absent past the bound and marked away: watched");
        }
    }

    void TestTalkTargetGone()
    {
        using G = TalkTargetGone;
        TalkTargetFacts f;
        f.waitLeftMs = 600000;
        Check(DecideTalkTargetGone(f) == G::Missing, "an NPC never seen: wait for it, bounded");
        f.hostileToUs = true;
        f.respawnInMs = 1000;
        Check(DecideTalkTargetGone(f) == G::Missing, "neither hostility nor a respawn counts while it is not known dead");
        f.effectDone = true;
        Check(DecideTalkTargetGone(f) == G::EffectDone,
              "an NPC that is not there while what the talk is for is done: the step is done at once");
        f.effectDone = false;
        f.msMissingAtSpot = kTalkMissingMaxMs - 1;
        Check(DecideTalkTargetGone(f) == G::Missing, "an NPC not found at its spot is waited for ...");
        f.msMissingAtSpot = kTalkMissingMaxMs;
        Check(DecideTalkTargetGone(f) == G::Lost, "... for a minute, then the step fails");
        Check(kTalkMissingMaxMs <= 120000 && kTalkMissingMaxMs * 10 <= 600000,
              "far below the event wait of two rounds of ten minutes");
        f.effectDone = true;
        Check(DecideTalkTargetGone(f) == G::EffectDone, "and the effect settles it even then");

        // known dead: the guard passes in order
        TalkTargetFacts d;
        d.knownDead = true;
        d.waitLeftMs = 600000;
        d.hostileToUs = true;
        Check(DecideTalkTargetGone(d) == G::NotOurs, "dead and hostile to the party (killed in passing): the talk was never ours, skip");
        d.respawnInMs = 60000;
        Check(DecideTalkTargetGone(d) == G::NotOurs, "a respawn of an NPC that is not ours changes nothing");
        d.effectDone = true;
        Check(DecideTalkTargetGone(d) == G::EffectDone, "what the talk is for is done: the step is done");
        d.hostileToUs = false;
        Check(DecideTalkTargetGone(d) == G::EffectDone, "also for the party's own NPC");

        TalkTargetFacts ours;
        ours.knownDead = true;
        ours.waitLeftMs = 600000;
        Check(DecideTalkTargetGone(ours) == G::Dead, "the party's NPC dead with no respawn: the objective fails at once");
        ours.respawnInMs = 700000;
        Check(DecideTalkTargetGone(ours) == G::Dead, "a respawn after the wait is over is not waited for");
        ours.respawnInMs = 600000;
        Check(DecideTalkTargetGone(ours) == G::WaitRespawn, "a respawn right at the end of the wait is");
        ours.respawnInMs = 0;
        Check(DecideTalkTargetGone(ours) == G::WaitRespawn, "and one that is due now");
        ours.respawnInMs = 300000;
        ours.waitLeftMs = 100000;
        Check(DecideTalkTargetGone(ours) == G::Dead, "what is left of the wait counts, not the whole wait");

        // The Alliance party that kills the Horde prisoner in passing: the first pass settles the step
        // where the wait used to run the whole event wait twice.
        {
            TalkTargetFacts adamant;
            adamant.knownDead = true;
            adamant.hostileToUs = true;
            adamant.waitLeftMs = 600000;
            adamant.respawnInMs = -1;
            Check(DecideTalkTargetGone(adamant) == G::NotOurs, "dead hostile prisoner: skipped on the first pass");
        }
        // The party's own NPC that is due back: waits, and once the NPC is alive the branch is not entered
        {
            uint32_t const wait = 600000, tick = 5000;
            uint32_t waited = 0;
            G last = G::Missing;
            int64_t respawn = 240000;
            while (waited < wait)
            {
                TalkTargetFacts r;
                r.knownDead = true;
                r.waitLeftMs = wait - waited;
                r.respawnInMs = respawn;
                last = DecideTalkTargetGone(r);
                if (last != G::WaitRespawn || respawn <= 0)
                    break;
                waited += tick;
                respawn -= tick;
            }
            Check(last == G::WaitRespawn && waited == 240000, "an NPC due back in four minutes is waited for until it is back");
        }
        Check(std::string(ToString(G::Missing)) == "missing" && std::string(ToString(G::Dead)) == "dead" &&
                  std::string(ToString(G::NotOurs)) == "not_ours" && std::string(ToString(G::Lost)) == "lost",
              "the outcomes have names for the event");

        // The door the talk opens, from the route's own notes
        Check(DoorOpenedBy("blown by Weegli (opener=7607); Ukorz is behind it", 7607), "an opener named in a door note");
        Check(!DoorOpenedBy("blown by Weegli (opener=7607); Ukorz is behind it", 7604), "another NPC is not the opener");
        Check(DoorOpenedBy("opened by a prisoner (opener=3849/3850)", 3849) && DoorOpenedBy("opened by a prisoner (opener=3849/3850)", 3850),
              "two openers in one token");
        Check(!DoorOpenedBy("opener=76070", 7607) && !DoorOpenedBy("opener=607", 7607), "whole numbers only");
        Check(!DoorOpenedBy("blown by Weegli", 7607) && !DoorOpenedBy("", 7607) && !DoorOpenedBy("opener=", 0),
              "no token, no opener");
        Check(DoorOpenedBy("first opener=1 then opener=7607", 7607), "a second token counts");

        // where a missing NPC is looked for: its step's spot, or where it was seen when it was
        Check(TalkLooksHere(10.0f, false, 0.0f) && TalkLooksHere(kTalkSpotYd, false, 0.0f), "at the step's spot: looking");
        Check(!TalkLooksHere(kTalkSpotYd + 1.0f, false, 0.0f), "away from the spot, the NPC never seen: not looking");
        Check(TalkLooksHere(110.0f, true, 18.0f), "a hundred yards from the spot but where the NPC was seen: looking");
        Check(!TalkLooksHere(110.0f, true, 90.0f), "seen once, but far from there now: not looking");

        // an NPC that is gone with its door still closed: the leader at its spot waits a minute, not
        // the whole event wait
        {
            uint32_t const tick = 5000;
            uint32_t atSpot = 0;
            G last = G::Missing;
            uint32_t waited = 0;
            while (last == G::Missing && waited < 1200000)
            {
                TalkTargetFacts w;
                w.waitLeftMs = 1200000 - waited;
                w.msMissingAtSpot = atSpot;
                last = DecideTalkTargetGone(w);
                atSpot += tick;
                waited += tick;
            }
            Check(last == G::Lost && waited <= kTalkMissingMaxMs + tick, "a gone NPC with a closed door ends the step within a minute at its spot");
        }
    }

    void TestUseByState()
    {
        Check(UseConfirmsByState("confirm=state") && UseConfirmsByState("frees Keristrasza; confirm=state"),
              "the token anywhere in a note");
        Check(UseConfirmsByState("confirm=state (the last sphere)") && UseConfirmsByState("a, confirm=state."),
              "followed by a space or punctuation");
        Check(!UseConfirmsByState("") && !UseConfirmsByState("confirm=") && !UseConfirmsByState("confirm=stated"),
              "no token, no state check");
        Check(!UseConfirmsByState("reconfirm=state") && !UseConfirmsByState("confirm=state_x"), "whole token only");
        Check(UseConfirmsByState("x confirm=statey confirm=state"), "a later token counts");
        Check(DecideUseGate(true, false, false) == UseGate::WaitSelectable, "an object not selectable yet is waited for");
        Check(DecideUseGate(true, true, false) == UseGate::Use, "a selectable one is used");
        Check(DecideUseGate(false, false, false) == UseGate::Use, "a row without the token is used as before");
        Check(DecideUseGate(true, false, true) == UseGate::AlreadyDone,
              "already used and not selectable (loaded again): done, not waited for");
        Check(DecideUseGate(true, true, true) == UseGate::AlreadyDone, "already used and selectable: done");
        Check(DecideUseGate(false, false, true) == UseGate::Use, "a row without the token never takes the state shortcut");
        Check(UseStateConfirmed(true, false), "an object that left its spawn state: confirmed");
        Check(!UseStateConfirmed(true, true), "still in its spawn state (a use the world ignored): not confirmed");
        Check(!UseStateConfirmed(false, false) && !UseStateConfirmed(false, true), "an object that is not found: not confirmed");
    }

    void TestChestUse()
    {
        using S = ChestState;
        using U = ChestUse;
        Check(DecideChestUse(true, S::Unopened, false, 1) == U::Done, "the loot window opened: done");
        Check(DecideChestUse(true, S::Looted, false, 3) == U::Done, "also on the last attempt");
        // no loot window, the chest not opened by anyone, the opener at the edge of reach
        Check(DecideChestUse(false, S::Unopened, false, 1) == U::Retry, "no window and nobody opened it: try again from closer");
        Check(DecideChestUse(false, S::Unopened, false, kChestAttemptsMax - 1) == U::Retry, "also on the next-to-last attempt");
        Check(DecideChestUse(false, S::Unopened, false, kChestAttemptsMax) == U::Fail, "the attempts are bounded");
        Check(DecideChestUse(false, S::Opened, false, 1) == U::Retry, "a chest opened by someone, with something left: try again");
        Check(DecideChestUse(false, S::Opened, true, 1) == U::Done, "a member holds an item that was in it: done");
        Check(DecideChestUse(false, S::Looted, true, 1) == U::Done, "taken by a member: done");
        Check(DecideChestUse(false, S::Gone, true, 1) == U::Done, "taken and gone, the member has it: done");
        Check(DecideChestUse(false, S::Looted, false, 1) == U::Fail, "taken, and nobody here has it: fails at once");
        Check(DecideChestUse(false, S::Gone, false, 1) == U::Fail, "gone and nobody has it: fails at once");
        Check(DecideChestUse(false, S::Unopened, true, 1) == U::Retry, "an item held while the chest was never opened says nothing about it");
        Check(kChestRetryDelayMs >= 2000 && kChestAttemptsMax >= 2, "a real pause, and more than one attempt");
        Check(ChestApproachNeeded(false, 0, 1.0f) && ChestApproachNeeded(false, 2, 1.0f),
              "outside the interaction reach the opener walks up, on every attempt");
        Check(!ChestApproachNeeded(true, 0, 5.5f), "the first attempt from anywhere in reach");
        Check(ChestApproachNeeded(true, 1, kChestRetryReachYd + 0.1f) && !ChestApproachNeeded(true, 1, kChestRetryReachYd),
              "a retry only from right at the chest, well inside its reach");
        // Everything a run of attempts can do ends: three attempts, then the objective policy
        {
            uint8_t attempts = 0;
            U last = U::Retry;
            while (last == U::Retry && attempts < 10)
                last = DecideChestUse(false, S::Unopened, false, ++attempts);
            Check(last == U::Fail && attempts == kChestAttemptsMax, "a chest that never opens fails after the attempts");
        }
        Check(std::string(ToString(S::Opened)) == "opened" && std::string(ToString(U::Retry)) == "retry",
              "the verdicts have names for the event");
    }

    void TestFightWatch()
    {
        // which events are the fight's progress: kills only
        Check(FightCountsEvent("mob_died") && FightCountsEvent("boss_killed"), "a kill is a fight's progress");
        Check(!FightCountsEvent("target_plan") && !FightCountsEvent("cc_landed") && !FightCountsEvent("cc_released") &&
                  !FightCountsEvent("mark_moon") && !FightCountsEvent("combat_unit_joined") &&
                  !FightCountsEvent("mob_fleeing"),
              "what an enemy that evades, flees or reappears keeps writing is not: plans, marks, joins");
        Check(!FightCountsEvent("member_died") && !FightCountsEvent("member_revived") && !FightCountsEvent("state_transition") &&
                  !FightCountsEvent("pack_state") && !FightCountsEvent("pull_state") && !FightCountsEvent("fight_started"),
              "nor are deaths of members, state, pack and pull changes");
        Check(!FightCountsEvent("waiting") && !FightCountsEvent("leash_hold") && !FightCountsEvent("dead_member_state") &&
                  !FightCountsEvent("pickup_hold") && !FightCountsEvent("pickup_hold_end"),
              "nor is what repeats while a fight stands still");
        Check(!FightCountsEvent("position_sample") && !FightCountsEvent("walk_blocked") && !FightCountsEvent("path_decision") &&
                  !FightCountsEvent("player_absence_start"),
              "nor is any diagnostic or sample");
        Check(!LivenessCountsEvent("waiting") && !LivenessCountsEvent("leash_hold") && !LivenessCountsEvent("target_plan"),
              "and the other states' watch no longer counts them either");

        // which states and sessions are watched
        Check(FightWatchApplies(LeadState::Combat, false, false) && FightWatchApplies(LeadState::BossCombat, false, false),
              "both fight states are watched");
        Check(!FightWatchApplies(LeadState::Travelling, false, false) && !FightWatchApplies(LeadState::PostCombat, false, false) &&
                  !FightWatchApplies(LeadState::WipeRecovery, false, false),
              "no other state is a fight");
        Check(!FightWatchApplies(LeadState::Combat, true, false), "not a paused session");
        Check(!FightWatchApplies(LeadState::BossCombat, false, true), "not one waiting for its real player");
        // the player's exemption of a fight is the stall watch's own, measured from the leader only while it is
        // the party's position: a player alive in the dungeon is no wait while the leader is outside, and
        // a stalled fight is watched; a player offline or dead is a wait whatever the leader does
        {
            ReadinessPolicy const rp;
            PartyFacts inFight;
            inFight.hasGroup = true;
            inFight.master.assigned = true;
            inFight.master.online = inFight.master.alive = inFight.master.sameMap = true;
            inFight.master.distance = 10.0f;
            PartyFacts tooFar = inFight;
            tooFar.master.distance = rp.leash + 100.0f;
            PartyFacts leaderOutside = tooFar;
            leaderOutside.leaderOnDungeonMap = false;
            leaderOutside.master.sameMap = false;
            PartyFacts deadMaster = leaderOutside;
            deadMaster.master.alive = false;
            auto const fightWatched = [&](PartyFacts const& f, uint32_t absentMs, uint32_t afkMs) {
                return FightWatchApplies(LeadState::Combat, false, LivenessWaitsForPlayer(true, f, rp, absentMs, afkMs));
            };
            Check(fightWatched(inFight, 0, 0), "a present player, the leader in the dungeon: the fight is watched");
            Check(!fightWatched(tooFar, 0, 0) && fightWatched(tooFar, kPlayerWaitMaxMs, 0),
                  "a player too far from a leader in the dungeon: the fight waits for 15 minutes of it, then is watched");
            Check(fightWatched(leaderOutside, 0, 0),
                  "a player too far from a leader that is outside says nothing: the fight is watched at once");
            Check(!fightWatched(deadMaster, 0, 0) && fightWatched(deadMaster, kPlayerWaitMaxMs, 0),
                  "a dead player counts whatever the leader does: 15 minutes, then watched");
            PartyFacts away = inFight;
            away.master.away = true;
            Check(!fightWatched(away, 0, 0) && fightWatched(away, 0, kPlayerWaitMaxMs),
                  "a player marked away: 15 minutes of the mark, then watched");
        }
        Check(kFightStallMs > kSessionStallMs, "a fight has the longer limit");

        // the enemies holding a fight as one number
        Check(FightEnemyMix(1) + FightEnemyMix(2) == FightEnemyMix(2) + FightEnemyMix(1), "the signature has no order");
        Check(FightEnemyMix(1) + FightEnemyMix(2) != FightEnemyMix(1) + FightEnemyMix(3), "another enemy, another signature");
        Check(FightEnemyMix(1) != FightEnemyMix(2), "units differ");
        Check(FightEnemyMix(1) + FightEnemyMix(4) != FightEnemyMix(2) + FightEnemyMix(3) &&
                  FightEnemyMix(1) + FightEnemyMix(2) + FightEnemyMix(3) != FightEnemyMix(6) &&
                  FightEnemyMix(5) != 0,
              "sets whose ids merely add up the same are not the same set");
        {
            // every pair of units among thirty consecutive ids has a signature of its own, and none is a single unit's
            std::vector<uint64_t> seen;
            for (uint64_t a = 1; a <= 30; ++a)
            {
                seen.push_back(FightEnemyMix(a));
                for (uint64_t b = a + 1; b <= 30; ++b)
                    seen.push_back(FightEnemyMix(a) + FightEnemyMix(b));
            }
            std::sort(seen.begin(), seen.end());
            Check(std::adjacent_find(seen.begin(), seen.end()) == seen.end(),
                  "no two of the sets of one or two units look alike: swapping one enemy for another shows");
        }

        // damage: a new low of at least a hundredth of the enemies' health
        {
            FightHealthMark m;
            Check(!FightDamageProgress(m, 7, 10000, 10000), "the first sample only sets the mark");
            Check(!FightDamageProgress(m, 7, 10000, 10000), "nothing lost");
            Check(!FightDamageProgress(m, 7, 9950, 10000), "half a percent is not yet damage");
            Check(FightDamageProgress(m, 7, 9890, 10000), "a percent below the mark is damage (the small losses add up)");
            Check(!FightDamageProgress(m, 7, 9890, 10000), "the same health again is none");
            Check(!FightDamageProgress(m, 7, 10000, 10000), "healing is none");
            Check(!FightDamageProgress(m, 7, 9890, 10000), "hurt back to the old low is none: an enemy that heals up and is hit again");
            Check(FightDamageProgress(m, 7, 9700, 10000), "a new low is");
            Check(!FightDamageProgress(m, 8, 5000, 10000), "a changed set starts the mark over without counting");
            Check(!FightDamageProgress(m, 8, 5000, 10000), "and from there nothing changed");
            Check(FightDamageProgress(m, 8, 4900, 10000), "damage to the new set counts");
            FightHealthMark tiny;
            FightDamageProgress(tiny, 1, 40, 40);
            Check(FightDamageProgress(tiny, 1, 39, 40), "enemies with little health: one point is damage");
            FightHealthMark none;
            FightDamageProgress(none, 0, 0, 0);
            Check(!FightDamageProgress(none, 0, 0, 0), "no enemies in reach: no damage");
        }
        Check(!FightStalled(kFightStallMs - 1, kFightStallMs + 1000), "an event within the limit keeps the fight alive");
        Check(!FightStalled(kFightStallMs + 1000, kFightStallMs - 1), "so does damage within the limit");
        Check(FightStalled(kFightStallMs, kFightStallMs), "neither for the limit is a stall");

        // Guard passes of a fight, as WatchSessionLiveness runs them every 2 s.
        struct Fight
        {
            FightHealthMark mark;
            uint32_t eventTs = 0, damageTs = 0, stalledAt = 0;
            bool stalled = false;
            void Pass(uint32_t now, LeadState state, bool paused, bool waitsForPlayer, uint64_t signature, uint64_t health,
                      uint64_t maxHealth, char const* event = nullptr)
            {
                if (!FightWatchApplies(state, paused, waitsForPlayer))
                {
                    eventTs = damageTs = now;
                    mark = FightHealthMark();
                    return;
                }
                if (event && FightCountsEvent(event))
                    eventTs = now;
                if (!eventTs)
                    eventTs = now;
                if (!damageTs)
                    damageTs = now;
                if (FightDamageProgress(mark, signature, health, maxHealth))
                    damageTs = now;
                if (!stalled && FightStalled(now - eventTs, now - damageTs))
                {
                    stalled = true;
                    stalledAt = now;
                }
            }
        };
        uint32_t const sec = 1000, minute = 60000;
        uint32_t const t0 = 10 * sec;
        {
            // the surviving add: unhurt, unreachable, a diagnostic every few seconds
            Fight f;
            for (uint32_t t = t0; t < t0 + kFightStallMs - 2 * sec; t += 2 * sec)
                f.Pass(t, LeadState::BossCombat, false, false, 5, 80000, 80000, t % (10 * sec) == 0 ? "waiting" : nullptr);
            Check(!f.stalled, "a fight with no progress for under the limit is not cut");
            for (uint32_t t = t0 + kFightStallMs - 2 * sec; t < t0 + kFightStallMs + 20 * sec; t += 2 * sec)
                f.Pass(t, LeadState::BossCombat, false, false, 5, 80000, 80000, t % (10 * sec) == 0 ? "leash_hold" : nullptr);
            Check(f.stalled && f.stalledAt <= t0 + kFightStallMs + 2 * sec,
                  "the readiness wait and the leash hold repeating do not hold the fight open: it stalls at the limit");
        }
        {
            // a long fight where only health bars move: no death for an hour, no event at all
            Fight f;
            uint64_t health = 3000000;
            for (uint32_t t = t0; t < t0 + 60 * minute; t += 2 * sec)
            {
                if ((t - t0) % (30 * sec) == 0)
                    health -= 20000;  // two thirds of a percent every 30 s: a percent every 45 s
                f.Pass(t, LeadState::BossCombat, false, false, 9, health, 3000000);
            }
            Check(!f.stalled, "damage alone keeps a fight alive for as long as it lasts");
        }
        {
            // damage that stops: the clock runs from the last drop
            Fight f;
            uint64_t health = 100000;
            for (uint32_t t = t0; t < t0 + 3 * minute; t += 2 * sec)
            {
                health = health > 100 ? health - 100 : health;
                f.Pass(t, LeadState::Combat, false, false, 9, health, 100000);
            }
            uint32_t const lastDrop = f.damageTs;  // the pass that saw the last percent go
            for (uint32_t t = t0 + 3 * minute; t < lastDrop + kFightStallMs + 10 * sec; t += 2 * sec)
                f.Pass(t, LeadState::Combat, false, false, 9, health, 100000);
            Check(f.stalled && f.stalledAt >= lastDrop + kFightStallMs - 4 * sec && f.stalledAt <= lastDrop + kFightStallMs + 4 * sec,
                  "after the last damage the fight stalls one limit later");
        }
        {
            // an enemy that evades, heals up, is hit again to the same low and heals again
            Fight f;
            for (uint32_t t = t0; t < t0 + kFightStallMs + 30 * sec; t += 2 * sec)
                f.Pass(t, LeadState::Combat, false, false, 3, ((t - t0) / (20 * sec)) % 2 ? 40000 : 50000, 100000);
            Check(f.stalled, "health going up and down between the same two values is no progress");
        }
        {
            // an add flickering in and out of reach, nobody hurting it
            Fight f;
            for (uint32_t t = t0; t < t0 + kFightStallMs + 30 * sec; t += 2 * sec)
                f.Pass(t, LeadState::Combat, false, false, ((t - t0) / (2 * sec)) % 2 ? 3 : 4, 70000, 70000);
            Check(f.stalled, "a set that keeps changing does not count as damage");
        }
        {
            // a kill every few minutes keeps a fight alive (the enemies change, nobody needs to be hurt in between)
            Fight f;
            for (uint32_t t = t0; t < t0 + 60 * minute; t += 2 * sec)
                f.Pass(t, LeadState::BossCombat, false, false, 9, 90000, 90000, (t - t0) % (8 * minute) == 0 ? "mob_died" : nullptr);
            Check(!f.stalled, "a kill every eight minutes keeps a fight alive");
        }
        {
            // an enemy that keeps evading, fleeing or reappearing: a new plan, a mark, a join every few
            // minutes, a member down now and then - none of it hurts anything
            char const* const churn[] = {"target_plan", "cc_landed", "combat_unit_joined", "mark_moon", "member_died",
                                         "member_revived", "mob_fleeing", "cc_released", "state_transition"};
            Fight f;
            uint32_t n = 0;
            for (uint32_t t = t0; t < t0 + 2 * kFightStallMs; t += 2 * sec)
                f.Pass(t, LeadState::Combat, false, false, 5, 80000, 80000,
                       (t - t0) % (90 * sec) == 0 ? churn[n++ % (sizeof(churn) / sizeof(churn[0]))] : nullptr);
            Check(f.stalled && f.stalledAt <= t0 + kFightStallMs + 2 * sec,
                  "events that repeat while nothing is hurt or killed do not reset the clock: it stalls at the limit");
        }
        {
            // the player's absence: exempt for the bounded time, then the fight limit
            Fight f;
            for (uint32_t t = t0; t < t0 + kPlayerWaitMaxMs; t += 2 * sec)
                f.Pass(t, LeadState::BossCombat, false, true, 5, 80000, 80000);
            Check(!f.stalled, "a fight held for an absent player is not watched while the wait is bounded");
            uint32_t const back = t0 + kPlayerWaitMaxMs;
            for (uint32_t t = back; t < back + kFightStallMs - 2 * sec; t += 2 * sec)
                f.Pass(t, LeadState::BossCombat, false, false, 5, 80000, 80000);
            Check(!f.stalled, "the limit counts from the end of the wait");
            for (uint32_t t = back + kFightStallMs - 2 * sec; t < back + kFightStallMs + 10 * sec; t += 2 * sec)
                f.Pass(t, LeadState::BossCombat, false, false, 5, 80000, 80000);
            Check(f.stalled, "and then ends the session");
        }
        {
            // a pause is a pause; leaving the fight starts the clocks over
            Fight f;
            for (uint32_t t = t0; t < t0 + 2 * kFightStallMs; t += 2 * sec)
                f.Pass(t, LeadState::Combat, true, false, 5, 80000, 80000);
            Check(!f.stalled, "a paused session is not cut");
            Fight g;
            for (uint32_t t = t0; t < t0 + kFightStallMs - 2 * sec; t += 2 * sec)
                g.Pass(t, LeadState::Combat, false, false, 5, 80000, 80000);
            g.Pass(t0 + kFightStallMs, LeadState::PostCombat, false, false, 0, 0, 0);
            for (uint32_t t = t0 + kFightStallMs + 2 * sec; t < t0 + 2 * kFightStallMs - 4 * sec; t += 2 * sec)
                g.Pass(t, t < t0 + kFightStallMs + 8 * sec ? LeadState::PostCombat : LeadState::Combat, false, false, 6, 50000, 50000);
            Check(!g.stalled, "the next fight starts with fresh clocks");
        }
    }

    void TestRunBack()
    {
        RezFacts rez;
        rez.resurrecterAlive = true;
        rez.partyInCombat = true;
        rez.msDead = 10000;
        Check(HoldRelease(rez), "release held during the fight while a resurrecter lives");
        rez.msDead = kRezHoldMaxMs;
        Check(!HoldRelease(rez), "but not past the hold limit");
        rez.msDead = 10000;
        rez.partyInCombat = false;
        rez.msOutOfCombat = 5000;
        Check(HoldRelease(rez), "after the fight the resurrecter gets its cast window");
        rez.msOutOfCombat = kRezCastWindowMs;
        Check(!HoldRelease(rez), "then the bot releases and runs back");
        rez.msOutOfCombat = 0;
        rez.resurrecterAlive = false;
        rez.partyInCombat = true;
        Check(!HoldRelease(rez), "nobody to resurrect: release at once");

        Check(RezOrderDue(false, false, false, 0), "out of combat: order the resurrecter now");
        Check(!RezOrderDue(true, false, false, 0), "not during a fight");
        Check(!RezOrderDue(false, true, false, 0), "not over a cast already running");
        Check(!RezOrderDue(false, false, true, kRezOrderGapMs - 1), "not again within the gap");
        Check(RezOrderDue(false, false, true, kRezOrderGapMs), "again after the gap");

        {
            RezOrderFacts o;
            o.ownTarget = true;
            o.range = 30.f;
            o.dist = 12.f;
            Check(RezOrderBlocked(o) == RezOrderWhy::None, "a resurrecter in reach with its own target and mana is ordered");
            o.partyInCombat = true;
            Check(RezOrderBlocked(o) == RezOrderWhy::PartyInCombat, "not in a fight");
            o.partyInCombat = false;
            o.ownTarget = false;
            Check(RezOrderBlocked(o) == RezOrderWhy::NotItsTarget, "only when the dead bot is the resurrecter's own target");
            o.ownTarget = true;
            o.resurrecterInCombat = true;
            Check(RezOrderBlocked(o) == RezOrderWhy::InCombat, "not a resurrecter that is itself in combat");
            o.resurrecterInCombat = false;
            o.casting = true;
            Check(RezOrderBlocked(o) == RezOrderWhy::Casting, "not over a running cast");
            o.casting = false;
            o.orderedBefore = true;
            o.msSinceOrder = kRezOrderGapMs - 1;
            Check(RezOrderBlocked(o) == RezOrderWhy::Gap, "not again within the gap, whatever else is wrong");
            o.moving = true;
            Check(RezOrderBlocked(o) == RezOrderWhy::Gap, "the gap comes before the rest");
            o.msSinceOrder = kRezOrderGapMs;
            Check(RezOrderBlocked(o) == RezOrderWhy::Moving, "not while it walks (the cast is refused)");
            o.moving = false;
            o.dist = 31.f;
            Check(RezOrderBlocked(o) == RezOrderWhy::OutOfRange, "not beyond the reach of the spell");
            o.dist = 30.f;
            o.manaEnough = false;
            Check(RezOrderBlocked(o) == RezOrderWhy::NoMana, "not a resurrecter that lacks the mana (it keeps drinking)");
            o.manaEnough = true;
            Check(RezOrderBlocked(o) == RezOrderWhy::None, "ordered again after the gap");
            Check(RezOrderWhy::NoMana > RezOrderWhy::NotItsTarget, "the later the check, the nearer the order");
        }

        Check(WalkLimitMs(10.0f, 7.0f, kRunBackMaxMs) == kRunBackMinMs, "a short walk gets the minimum limit");
        Check(WalkLimitMs(5000.0f, 7.0f, kRunBackMaxMs) == kRunBackMaxMs, "a long walk is capped");
        uint32_t const mid = WalkLimitMs(700.0f, 7.0f, kRunBackMaxMs);
        Check(mid > kRunBackMinMs && mid < kRunBackMaxMs, "a middle walk: distance at speed with detour and slack");
        Check(WalkLimitMs(100.0f, 0.0f, kRejoinMaxMs) == kRejoinMaxMs, "no speed known: the cap");

        WalkFacts w;
        w.limitMs = 100000;
        w.msWalking = 30000;
        w.msSinceProgress = 5000;
        Check(DecideWalk(w) == WalkFallback::None, "a walk making progress goes on");
        w.pathFound = false;
        Check(DecideWalk(w) == WalkFallback::None, "no path but progress (its own follow): the walk goes on");
        w.msSinceProgress = kWalkProgressMs;
        Check(DecideWalk(w) == WalkFallback::NoPath, "no path and no progress: fallback with reason no_path");
        w.pathFound = true;
        w.msSinceProgress = kWalkProgressMs;
        Check(DecideWalk(w) == WalkFallback::Stuck, "no progress: fallback with reason stuck");
        w.msSinceProgress = 0;
        w.msWalking = 100000;
        Check(DecideWalk(w) == WalkFallback::TimeLimit, "past the limit: fallback with reason time_limit");
        Check(std::string(ToString(WalkFallback::NoPortal)) == "no_portal", "fallback reasons have names");

        Check(RunBackOwnsGhost(RunBackPhase::Released, false), "the run back walks a ghost outside the dungeon");
        Check(!RunBackOwnsGhost(RunBackPhase::Released, true), "inside, the ghost reclaims its corpse on its own");
        Check(!RunBackOwnsGhost(RunBackPhase::Held, false), "a held corpse is not walked");
        Check(Rejoined(30.0f, 40.0f) && !Rejoined(50.0f, 40.0f), "rejoined within the soft range of the leader");
        Check(FollowWaits(RunBackPhase::Rejoining, true, true), "a walk order with a path: the bot's follow waits");
        Check(!FollowWaits(RunBackPhase::Rejoining, true, false), "no path: its follow may still bring it closer");
        Check(FollowWaits(RunBackPhase::Released, false, false), "a ghost walked outside: no follow");
        Check(!FollowWaits(RunBackPhase::Entered, true, true), "inside after the portal: free");
        Check(!FollowWaits(RunBackPhase::None, true, true), "not on its way back: free");

        Check(!TeleportReturnDue(true, true, false, 0), "run back on foot: no teleport return");
        Check(TeleportReturnDue(false, true, false, 0), "switched off: a dead bot outside is put back at the entrance");
        Check(!TeleportReturnDue(false, false, false, 0), "switched off: nothing to do for a bot inside");
        Check(!TeleportReturnDue(false, true, true, kTeleportReturnGapMs - 1), "switched off: not again within the gap");
        Check(TeleportReturnDue(false, true, true, kTeleportReturnGapMs), "switched off: again after the gap");
    }

    // A ghost's walk to a portal that first leads away from it, and where it goes when the walk fails.
    void TestGhostWalk()
    {
        // ---- a ghost's walk is measured by the ground it covers --------------------------------
        {
            std::vector<int64_t> cells;
            Check(WalkExplores(cells, 100.0f, 100.0f, 10.0f), "the first position of a walk is new ground");
            Check(!WalkExplores(cells, 101.0f, 99.0f, 12.0f), "a position in the same cell is not");
            Check(WalkExplores(cells, 100.0f + kWalkExploreCellYd, 100.0f, 10.0f), "the next cell along is new");
            Check(!WalkExplores(cells, 100.0f, 100.0f, 10.0f), "going back over ground covered is not new");
            Check(WalkExplores(cells, 100.0f, 100.0f, 10.0f + 2 * kWalkExploreBandYd),
                  "another floor above the same spot is new ground");
            Check(WalkExplores(cells, -4842.67f, -1813.33f, -52.0f), "negative coordinates are cells too");
            Check(!WalkExplores(cells, -4842.0f, -1812.0f, -52.0f), "and the same negative cell is not new");
            Check(WalkCell(-0.5f, 0.0f, 0.0f) != WalkCell(0.5f, 0.0f, 0.0f), "the cell on each side of zero differs");
            std::vector<int64_t> many;
            size_t added = 0;
            for (int i = 0; i < 2000; ++i)
                added += WalkExplores(many, float(i) * kWalkExploreCellYd, 0.0f, 0.0f) ? 1 : 0;
            Check(added == kWalkExploreMaxCells && many.size() == kWalkExploreMaxCells,
                  "the memory of one walk is bounded");
            Check(std::is_sorted(many.begin(), many.end()), "the cells are kept sorted");
        }
        {
            // The walk judged as the run back judges it: one pass every 2 s, closing the straight line by
            // kWalkProgressYd counts, so does entering new ground (what the walker does on its way round).
            auto run = [](bool leadsAway, bool moves, uint32_t passes, uint32_t limitMs) {
                std::vector<int64_t> cells;
                float best = -1.f;
                uint32_t progressTs = 0;
                for (uint32_t pass = 0; pass < passes; ++pass)
                {
                    uint32_t const now = pass * 2000;
                    float const walked = moves ? 10.0f * 2.0f * float(pass) : 0.0f;  // 10 yd/s
                    float const dist = leadsAway ? 260.0f + walked * 0.6f : 260.0f - walked;
                    if (best < 0.f || best - dist >= kWalkProgressYd)
                    {
                        best = dist;
                        progressTs = now;
                    }
                    if (WalkExplores(cells, walked, 0.0f, 0.0f))
                        progressTs = now;
                    WalkFacts f;
                    f.limitMs = limitMs;
                    f.msWalking = now;
                    f.msSinceProgress = now - progressTs;
                    WalkFallback const v = DecideWalk(f);
                    if (v != WalkFallback::None)
                        return v;
                }
                return WalkFallback::None;
            };
            uint32_t const limit = WalkLimitMs(260.0f, 10.5f, kRunBackMaxMs, kGhostDetourFactor);
            Check(run(true, true, 20, limit) == WalkFallback::None,
                  "a walk that leads away from the portal but covers new ground for 40 s is not stuck");
            Check(run(true, true, 200, limit) == WalkFallback::TimeLimit,
                  "and it still ends at its time limit");
            Check(run(false, true, 20, limit) == WalkFallback::None, "a walk that closes in goes on");
            Check(run(true, false, 40, limit) == WalkFallback::Stuck, "a walker that stands is stuck after 20 s");
            Check(WalkLimitMs(260.0f, 10.5f, kRunBackMaxMs, kGhostDetourFactor) >
                      WalkLimitMs(260.0f, 10.5f, kRunBackMaxMs),
                  "a ghost's walk gets the larger detour factor");
            Check(WalkLimitMs(5000.0f, 10.5f, kRunBackMaxMs, kGhostDetourFactor) == kRunBackMaxMs,
                  "and the same cap");
            Check(WalkLimitMs(700.0f, 7.0f, kRunBackMaxMs) == WalkLimitMs(700.0f, 7.0f, kRunBackMaxMs, kWalkDetourFactor),
                  "other walks keep their factor");
        }
        // walking back and forth over the ground already covered runs out of credit
        {
            std::vector<int64_t> cells;
            uint32_t news = 0;
            for (int pass = 0; pass < 30; ++pass)
            {
                float const x = (pass % 2) ? 120.0f : 0.0f;  // between two spots 120 yd apart
                news += WalkExplores(cells, x, 0.0f, 0.0f) ? 1 : 0;
            }
            Check(news == 2, "a walker going back and forth between two spots enters two cells in all");
        }

        // ---- where a ghost whose walk failed goes ------------------------------------------------
        Check(GhostFallbackTarget(true, true, false, false) == GhostFallback::Leader, "next to the leader");
        Check(GhostFallbackTarget(true, true, true, false) == GhostFallback::Hold, "not into the party's fight: it waits");
        Check(GhostFallbackTarget(true, true, false, true) == GhostFallback::Hold, "nor into a pull that is under way");
        Check(GhostFallbackTarget(false, true, false, false) == GhostFallback::Entrance, "a dead leader: the entrance, where the party gathers");
        Check(GhostFallbackTarget(false, true, true, true) == GhostFallback::Entrance, "a dead leader's party is no fight to wait for");
        Check(GhostFallbackTarget(true, false, false, false) == GhostFallback::Entrance, "a leader not in the dungeon: the entrance");
        Check(PullUnderWay(PullState::Initiating, LeadState::Travelling) && PullUnderWay(PullState::Establishing, LeadState::Combat),
              "an attack ordered, or a fight being established, is a pull under way");
        Check(PullUnderWay(PullState::None, LeadState::Pulling) && PullUnderWay(PullState::Marking, LeadState::BossPrep),
              "so is the brain's Pulling and BossPrep");
        Check(!PullUnderWay(PullState::Approaching, LeadState::Travelling) && !PullUnderWay(PullState::Established, LeadState::Combat) &&
                  !PullUnderWay(PullState::WaitingParty, LeadState::PrePull) && !PullUnderWay(PullState::None, LeadState::Recovery),
              "an approach, a wait at the pack and an established fight are not");
        Check(std::string(ToString(GhostFallback::Leader)) == "leader" && std::string(ToString(GhostFallback::Entrance)) == "entrance" &&
                  std::string(ToString(GhostFallback::Hold)) == "hold",
              "the targets have names");
    }

    // A bot that dies on its way back: its fight far from the party is not the party's, a dead
    // healer is named for the recovery, and a walk that kills it twice is not walked a third time.
    void TestRejoinBounds()
    {
        Check(RejoinerFightsApart(true, true, 100.0f, 90.0f), "returning after a death, beyond the hard range: fights apart");
        Check(!RejoinerFightsApart(true, true, 90.0f, 90.0f), "at the hard range: close enough to be the party's fight");
        Check(!RejoinerFightsApart(true, true, 30.0f, 90.0f), "close to the party: its fight is the party's");
        Check(!RejoinerFightsApart(false, true, 300.0f, 90.0f), "not returning after a death: its fight is the party's");
        Check(!RejoinerFightsApart(true, false, 300.0f, 90.0f), "on another map: no distance to judge");
        Check(!FightApartExpired(kRejoinFightApartMaxMs - 1) && FightApartExpired(kRejoinFightApartMaxMs),
              "the party's combat is not held for a far fight for ever");
        Check(kRejoinFightApartMaxMs < kFightStallMs, "shorter than the fight watch's own limit");

        PartyFacts f = Party();
        f.members[4].inCombat = true;
        f.members[4].distance = 150.0f;
        Check(Walk(f) == ReadyStatus::PartyInCombat, "a far member in combat holds the party");
        f.members[4].rejoiningFar = true;
        f.members[4].returningFar = true;
        Check(!AnyInCombat(f), "a far rejoiner's fight does not hold the party in combat");
        Check(Walk(f) == ReadyStatus::Fragmented, "it is a cohesion problem instead");
        Check(EvaluateReadiness(f, kReady, ReadyPurpose::Walk).offender == 4, "the rejoiner is named");
        Check(RecoveryFor(Walk(f), true) == RecoveryReason::PartyFragmented, "-> the recovery that waits for it");
        f.members[4].healthPct = 20.0f;
        Check(Walk(f) == ReadyStatus::Fragmented, "its low health in the fight is no resource wait either");
        f.members[4].inCombat = false;
        f.members[4].healthPct = 20.0f;
        Check(Walk(f) == ReadyStatus::Fragmented, "nor is its low health out of the fight");
        f.members[4].inCombat = true;
        f.members[3].inCombat = true;
        Check(AnyInCombat(f), "another member's fight still holds the party");
        Check(Walk(f) == ReadyStatus::PartyInCombat && EvaluateReadiness(f, kReady, ReadyPurpose::Walk).offender == 3,
              "and it is the one named");

        // a far healer rejoining, in a fight, low on mana or drinking: still only a cohesion problem
        f = Party();
        f.members[2].inCombat = true;
        f.members[2].returningFar = true;
        f.members[2].rejoiningFar = true;
        f.members[2].distance = 150.0f;
        f.members[2].manaPct = 5.0f;
        Check(Walk(f) == ReadyStatus::Fragmented, "a far healer in a fight at low mana: party_fragmented, not a resource wait");
        f.members[2].inCombat = false;
        f.members[2].sitting = true;
        Check(Walk(f) == ReadyStatus::Fragmented, "a far healer sitting at low mana: the same");
        f.members[2].rejoiningFar = false;
        Check(Walk(f) == ReadyStatus::Fragmented, "after the far-fight time is used up it is still only a cohesion problem");
        f.members[2].sitting = false;
        f.members[2].inCombat = true;
        Check(Walk(f) == ReadyStatus::PartyInCombat, "but its fight is the party's again");
        f.members[2].inCombat = false;
        f.members[2].healthPct = 10.0f;
        Check(Walk(f) == ReadyStatus::Fragmented, "and its low health out of a fight is no wait either");
        f.members[2].returningFar = false;
        f.members[2].sitting = true;
        Check(Walk(f) == ReadyStatus::Drinking, "the same healer not returning holds the party for its meal");
        f.members[2].sitting = false;
        Check(Walk(f) == ReadyStatus::LowHealth, "and for its health");

        f = Party();
        f.members[2].alive = false;
        Readiness const r = EvaluateReadiness(f, kReady, ReadyPurpose::Walk);
        Check(r.status == ReadyStatus::HealerUnavailable && r.offender == -1, "no healer alive: readiness names nobody");
        Check(FindDeadHealer(f) == 2, "the dead healer is the member the recovery waits for");
        f.members[3].isHealerBySpec = true;
        f.members[3].alive = false;
        f.members[2].online = false;
        Check(FindDeadHealer(f) == 3, "a dead healer in the world before an offline one");
        f.members[3].online = false;
        Check(FindDeadHealer(f) == 2, "else the first");
        f = Party();
        Check(FindDeadHealer(f) == -1, "healer alive: none");
        f.members[3].alive = false;
        Check(FindDeadHealer(f) == -1, "a dead member that is no healer: none");
        f.members[0].isHealerBySpec = true;
        f.members[0].alive = false;
        Check(FindDeadHealer(f) == -1, "the leader is no member to wait for");

        uint8_t n = CountRejoinDeath(0, 0);
        Check(n == 1, "a first death on the walk");
        Check(!BringInsteadOfWalk(n, 1000, false), "one death: walked again");
        n = CountRejoinDeath(n, 5 * 60 * 1000);
        Check(n == 2, "a second one, a cycle later");
        Check(BringInsteadOfWalk(n, 1000, false), "two deaths on the walk: brought to the leader");
        Check(!BringInsteadOfWalk(n, kRejoinDeathWindowMs, false), "but not on the strength of deaths long past");
        n = CountRejoinDeath(n, 5 * 60 * 1000);
        Check(n == 3 && BringInsteadOfWalk(n, 0, false), "further deaths keep it brought");
        Check(CountRejoinDeath(2, kRejoinDeathWindowMs) == 1, "deaths older than the window start the count over");
        Check(CountRejoinDeath(255, 0) == 255, "the count does not wrap");
        Check(kRejoinDeathWindowMs > kRezHoldMaxMs + kRunBackMaxMs + kRejoinMaxMs,
              "the window spans a whole cycle: hold for a resurrection, ghost walk, walk back");
        Check(CountRejoinDeath(2, kRejoinDeathWindowMs - 1) == 3, "a death just inside the window adds to the count");
        Check(BringInsteadOfWalk(2, kRejoinDeathWindowMs - 1, false), "deaths just inside the window still bring it");
        Check(!BringInsteadOfWalk(5, 0, true), "a living straggler's walk order is never a bring");

        // which deaths count: alone on the way back, not in the party's fight, not beside it
        Check(RejoinDeathCounts(false, true, false, true, 120.0f, 40.0f), "dead alone far from the party: counts");
        Check(!RejoinDeathCounts(true, true, false, true, 120.0f, 40.0f), "a straggler's walk order: no");
        Check(!RejoinDeathCounts(false, false, false, true, 120.0f, 40.0f), "the leader is dead (a wipe): no");
        Check(!RejoinDeathCounts(false, true, true, true, 120.0f, 40.0f), "in the party's fight: no");
        Check(!RejoinDeathCounts(false, true, false, true, 40.0f, 40.0f), "within the soft range of the party: no");
        Check(!RejoinDeathCounts(false, true, false, false, 120.0f, 40.0f), "not on the leader's map: no");

        // the hold of a run back entry: bounded for a dead bot, and for good once given up
        Check(RunBackHolds(false, true, 0) && RunBackHolds(false, true, kRunBackEntryMaxMs - 1), "a dead bot is held for");
        Check(!RunBackHolds(false, true, kRunBackEntryMaxMs), "dead past all its bounds together it is not");
        Check(!RunBackHolds(true, true, 0), "once given up it stays given up while it is dead");
        Check(RunBackHolds(false, false, kRunBackEntryMaxMs * 3),
              "a living bot's walk, paused by fights or late, is bounded by its own limit, not by the time since its death");
        Check(RunBackHolds(false, false, kRunBackEntryMaxMs) && !RunBackHolds(true, false, 0),
              "a given-up entry is held for again only once cleared (the bot alive)");
        Check(kRunBackEntryMaxMs > kRezHoldMaxMs + kRunBackMaxMs + kRejoinMaxMs, "the bound covers every phase of the way back");

        Check(ReturningAfterDeath(false, RunBackPhase::Rejoining), "walking back after a death");
        Check(!ReturningAfterDeath(true, RunBackPhase::Rejoining), "a straggler's walk order is no return");
        Check(!ReturningAfterDeath(false, RunBackPhase::Released), "a ghost outside is not walking back yet");
        Check(FightExemptReturning(false, false, RunBackPhase::Rejoining), "its far fights are exempt");
        Check(!FightExemptReturning(false, true, RunBackPhase::Rejoining), "until the time for them is used up");
        Check(ReturningAfterDeath(false, RunBackPhase::Rejoining), "which does not make it any less returning");
        Check(!FightExemptReturning(true, false, RunBackPhase::Rejoining), "a straggler's fights are the party's");
        Check(std::string(ToString(WalkFallback::RejoinDeaths)) == "rejoin_deaths", "a reason of its own, countable");
    }

    void TestValidationRefill()
    {
        Check(!ValidationRefills(1, 1), "repeat 1: one pass, no refill");
        Check(ValidationRefills(1, 3), "repeat 3: the list is queued again after the first pass");
        Check(ValidationRefills(2, 3), "repeat 3: and after the second");
        Check(!ValidationRefills(3, 3), "repeat 3: not after the third");
        Check(ValidationRefills(1, 0), "repeat 0: refill until stopped");
        Check(ValidationRefills(500, 0), "repeat 0: also after many passes");
    }

    void TestLeverChoice()
    {
        auto const L = [](float d, bool reach, LeverLink link, bool side = true)
        {
            LeverCandidate c;
            c.distToDoor = d;
            c.reachable = reach;
            c.link = link;
            c.sameSide = side;
            return c;
        };
        Check(ChooseLever({}) == -1, "no lever: none");
        // levers without a script link are judged as ever: the nearest reachable one
        Check(ChooseLever({L(5, true, LeverLink::Unknown), L(3, true, LeverLink::Unknown)}) == 1, "unknown links: the nearest");
        Check(ChooseLever({L(3, false, LeverLink::Unknown), L(5, true, LeverLink::Unknown)}) == 1, "unknown links: unreachable is left out");
        Check(ChooseLever({L(3, false, LeverLink::Unknown)}) == -1, "an unknown lever that cannot be reached is no lever");
        Check(ChooseLever({L(3, false, LeverLink::Unknown, true)}) == -1, "and its side changes nothing");
        // a lever of the next cell's door is never taken, however it stands
        Check(ChooseLever({L(7.4f, true, LeverLink::OtherDoor)}) == -1, "the lever of another door is not taken");
        // the lever of this door wins although the path test refused it and the other door's lever is in reach
        Check(ChooseLever({L(2.6f, false, LeverLink::ThisDoor), L(7.4f, true, LeverLink::OtherDoor)}) == 0,
              "the cell door's own lever is taken though its path test failed");
        // ... but not from the other side of the closed door
        Check(ChooseLever({L(2.6f, false, LeverLink::ThisDoor, false), L(7.4f, true, LeverLink::OtherDoor)}) == -1,
              "a refused linked lever behind the door is not taken from this side");
        Check(ChooseLever({L(2.6f, false, LeverLink::ThisDoor, false)}) == -1, "nor when it is the only one");
        Check(ChooseLever({L(2.6f, true, LeverLink::ThisDoor, false)}) == 0, "a reachable linked lever needs no side test");
        // linked and reachable beats an unlinked one nearer to the door
        Check(ChooseLever({L(2.0f, true, LeverLink::Unknown), L(4.0f, true, LeverLink::ThisDoor)}) == 1, "a linked lever beats a nearer unlinked one");
        // an unlinked reachable lever is kept over a linked one the path refused: the old choice stays
        Check(ChooseLever({L(2.0f, false, LeverLink::ThisDoor), L(4.0f, true, LeverLink::Unknown)}) == 1,
              "the old choice stays where there is one");
        Check(ChooseLever({L(4.0f, true, LeverLink::ThisDoor), L(2.0f, true, LeverLink::ThisDoor)}) == 1, "two linked: the nearest");
        Check(ChooseLever({L(4.0f, false, LeverLink::ThisDoor), L(2.0f, false, LeverLink::ThisDoor)}) == 1, "two refused linked: the nearest");
        Check(LeverLinkOf(false, false) == LeverLink::Unknown && LeverLinkOf(false, true) == LeverLink::Unknown,
              "no links named: unknown");
        Check(LeverLinkOf(true, true) == LeverLink::ThisDoor && LeverLinkOf(true, false) == LeverLink::OtherDoor,
              "links named: this door or another");
        // only a door says which door a lever opens
        Check(LinkTargetIsDoor(0), "a door (type 0) is a link");
        Check(!LinkTargetIsDoor(1) && !LinkTargetIsDoor(3) && !LinkTargetIsDoor(5), "a button, a chest, a decoration is not");

        // the side of the door, from the data of the levers of the five-man maps (door spawn, orientation, lever)
        struct Pair { char const* name; float dx, dy, o, lx, ly; };
        Pair const pairs[] = {
            {"sfk 18900", -251.24f, 2116.38f, -0.3752f, -252.70f, 2114.22f},
            {"sfk 18901", -247.76f, 2125.23f, -0.3752f, -249.22f, 2123.10f},
            {"sfk 101811", -244.14f, 2134.41f, -0.3752f, -245.60f, 2132.32f},
            {"sfk 18899", -118.11f, 2161.86f, 2.7664f, -113.46f, 2165.08f},
            {"dm 101831", -191.41f, -457.45f, 1.693f, -188.14f, -460.31f},
            {"dm 101832", -290.29f, -536.96f, 1.5533f, -287.28f, -539.88f},
            {"dm 101833", -100.50f, -668.77f, 1.8151f, -96.93f, -670.60f},
            {"dm 101834", -168.51f, -579.86f, 3.1241f, -165.40f, -576.92f},
            {"sm 104589", 1069.95f, 1399.14f, 3.1416f, 1073.91f, 1405.92f},
            {"sm 97701", 1167.79f, 1347.26f, -1.5708f, 1169.03f, 1345.63f},
            {"sm 101855", 1933.69f, -431.65f, 3.1416f, 1939.48f, -428.00f},
        };
        // the lever of every door lies clearly on one side of the door's plane (more than the margin)
        for (Pair const& p : pairs)
            Check(std::fabs(DoorSide(p.dx, p.dy, p.o, p.lx, p.ly)) > kDoorPlaneMargin, p.name);
        // the levers of the three cells are on the same, negative side; a leader of the wrong-lever runs
        // (x -259..-256, y 2121..2124) stands on it, a leader inside the cell does not
        float const sfkLever = DoorSide(-247.757f, 2125.23f, -0.375245f, -249.22f, 2123.1f);
        Check(sfkLever < 0.f && sfkLever > -1.f, "cell door lever: just on the corridor side");
        float const a = DoorSide(-247.757f, 2125.23f, -0.375245f, -259.3f, 2121.4f);
        float const b = DoorSide(-247.757f, 2125.23f, -0.375245f, -255.9f, 2124.4f);
        float const c = DoorSide(-247.757f, 2125.23f, -0.375245f, -258.7f, 2121.1f);
        Check(SameSideOfDoor(a, sfkLever) && SameSideOfDoor(b, sfkLever) && SameSideOfDoor(c, sfkLever),
              "the wrong-lever runs: the leader is on the lever's side of door 33219");
        float const inside = DoorSide(-247.757f, 2125.23f, -0.375245f, -243.7f, 2125.3f);
        Check(inside > 0.f && !SameSideOfDoor(inside, sfkLever), "a leader inside the cell is not on the lever's side");
        // a lever in the plane of the door counts for both sides, and so does a leader standing in it
        Check(SameSideOfDoor(5.f, 0.2f) && SameSideOfDoor(-5.f, -0.2f) && SameSideOfDoor(0.1f, -4.f),
              "in the plane: either side");
        Check(!SameSideOfDoor(5.f, -0.4f) && !SameSideOfDoor(-5.f, 0.4f), "just outside the margin: its own side");
        // the same sign test on the other doors, with the leader on the lever's side
        for (Pair const& p : pairs)
        {
            float const lever = DoorSide(p.dx, p.dy, p.o, p.lx, p.ly);
            float const mirror = lever > 0.f ? -6.f : 6.f;
            Check(SameSideOfDoor(lever * 3.f, lever) && !SameSideOfDoor(mirror, lever), p.name);
        }
    }

    void TestPoolStart()
    {
        // a run that never got going goes back to the queue a bounded number of times
        Check(RunRequeued(false, 0, 2), "a run that never started is queued again");
        Check(RunRequeued(false, 1, 2), "and again the second time");
        Check(!RunRequeued(false, 2, 2), "and then counts as lost: the retries are bounded");
        Check(!RunRequeued(true, 0, 2), "a run that started is never queued again");
        Check(!RunRequeued(false, 0, 0), "a cap of 0 queues nothing");

        // an idle bot: Ready, no group
        IdleBotFacts f;
        Check(JudgeIdleBot(f) == IdleCare::Calm, "an idle live bot is calmed");
        f.calmed = true;
        Check(JudgeIdleBot(f) == IdleCare::Nothing, "and left alone once it is");
        f.alive = false;
        Check(JudgeIdleBot(f) == IdleCare::Revive, "a dead idle bot is stood up");
        f.calmed = false;
        Check(JudgeIdleBot(f) == IdleCare::Revive, "also when it was never calmed");
        f.reachable = false;
        Check(JudgeIdleBot(f) == IdleCare::Nothing, "a bot in the middle of a teleport waits for the next look");
        f = IdleBotFacts{};
        f.idle = false;
        Check(JudgeIdleBot(f) == IdleCare::Nothing, "a bot a party took, never calmed: nothing to undo");
        f.alive = false;
        Check(JudgeIdleBot(f) == IdleCare::Nothing, "a dead bot in a party is the party's own business");
        f.calmed = true;
        Check(JudgeIdleBot(f) == IdleCare::Uncalm, "a calmed bot a party took is attackable again");
        f.reachable = false;
        Check(JudgeIdleBot(f) == IdleCare::Nothing, "out of reach: the next look");

        // a bot of the queue fill waits like a Ready one, until it has a group
        Check(BotWaitsForParty(true, false, false, false), "a Ready bot without a group waits");
        Check(BotWaitsForParty(false, true, false, false), "a bot taken for the queue fill waits in the finder");
        Check(!BotWaitsForParty(false, true, true, false), "with a group it is the party's");
        Check(!BotWaitsForParty(false, true, false, true), "on its way into a dungeon it is no longer idle");
        Check(!BotWaitsForParty(false, false, false, false), "a leased bot of a party does not wait");
        Check(JudgeQueueBot(true, false) == QueueBotCare::Nothing, "a live bot out of combat is ready for the proposal");
        Check(JudgeQueueBot(false, false) == QueueBotCare::StandUp, "a dead one is stood up");
        Check(JudgeQueueBot(false, true) == QueueBotCare::StandUp, "dead and in combat: stood up first");
        Check(JudgeQueueBot(true, true) == QueueBotCare::ClearCombat, "one in combat is taken out of it");

        // before a teleport into a dungeon
        Check(PrepareForTeleport(true, false).revive == false && PrepareForTeleport(true, false).uncalm == false,
              "alive and attackable: nothing to do");
        Check(PrepareForTeleport(false, false).revive && !PrepareForTeleport(false, false).uncalm, "dead: stood up");
        Check(!PrepareForTeleport(true, true).revive && PrepareForTeleport(true, true).uncalm,
              "calmed: attackable before it goes in");
        Check(PrepareForTeleport(false, true).revive && PrepareForTeleport(false, true).uncalm, "both");

        // a candidate for a party
        Check(JudgePoolCandidate(true, true, false, true) == PoolCandidate::Use, "a live idle bot is used");
        Check(JudgePoolCandidate(true, true, false, false) == PoolCandidate::UseAfterRevive,
              "a dead one is stood up and used, not left out");
        Check(JudgePoolCandidate(false, true, false, true) == PoolCandidate::Skip, "not logged in: skipped");
        Check(JudgePoolCandidate(true, false, false, true) == PoolCandidate::Skip, "no AI yet: skipped");
        Check(JudgePoolCandidate(true, true, true, true) == PoolCandidate::Skip, "in a group: left alone");
        Check(JudgePoolCandidate(true, true, true, false) == PoolCandidate::Skip, "dead in a group: left alone");
    }

    void TestPartyGroup()
    {
        PartyGroupFacts f;
        f.inGroup = true;
        Check(JudgePartyGroup(f).after == PartyGroupAfter::Nothing && !JudgePartyGroup(f).leaveOther,
              "a member in the party's group: nothing to do");

        // in a group of its own, the party's group holding its place: out of the other one, linked again
        f = PartyGroupFacts{};
        f.inOtherGroup = true;
        f.slotInGroup = true;
        PartyGroupStep s = JudgePartyGroup(f);
        Check(s.leaveOther && s.after == PartyGroupAfter::Relink, "in another group, slot kept: leaves it, linked again");

        // out of every group (it left): added again
        f = PartyGroupFacts{};
        s = JudgePartyGroup(f);
        Check(!s.leaveOther && s.after == PartyGroupAfter::Join, "in no group: added to the party's group");
        f.slotInGroup = true;
        s = JudgePartyGroup(f);
        Check(!s.leaveOther && s.after == PartyGroupAfter::Relink, "in no group, slot kept: linked again");

        // in another group, no slot: out of it, then added
        f = PartyGroupFacts{};
        f.inOtherGroup = true;
        s = JudgePartyGroup(f);
        Check(s.leaveOther && s.after == PartyGroupAfter::Join, "in another group, no slot: leaves it, then joins");

        // a group with a player in it is never the pool's to change
        f.otherForeign = true;
        s = JudgePartyGroup(f);
        Check(!s.leaveOther && s.after == PartyGroupAfter::Blocked, "the other group is foreign: left alone, said");
        f.slotInGroup = true;
        Check(JudgePartyGroup(f).after == PartyGroupAfter::Blocked && !JudgePartyGroup(f).leaveOther,
              "and the slot does not change that");

        // no room: nothing is left, nothing is joined
        f = PartyGroupFacts{};
        f.inOtherGroup = true;
        f.groupFull = true;
        s = JudgePartyGroup(f);
        Check(!s.leaveOther && s.after == PartyGroupAfter::Blocked, "the party's group is full: left as it is");
        f.slotInGroup = true;
        Check(JudgePartyGroup(f).after == PartyGroupAfter::Relink, "full, but the slot is its own: linked again");

        // the party's group is gone: the tank makes it again, the others wait for it
        f = PartyGroupFacts{};
        f.groupExists = false;
        s = JudgePartyGroup(f);
        Check(!s.leaveOther && s.after == PartyGroupAfter::Nothing, "group gone, not the tank: waits");
        f.isTank = true;
        s = JudgePartyGroup(f);
        Check(!s.leaveOther && s.after == PartyGroupAfter::Form, "group gone, the tank: makes it again");
        f.inOtherGroup = true;
        s = JudgePartyGroup(f);
        Check(s.leaveOther && s.after == PartyGroupAfter::Form, "the tank in another group: leaves it first");
        f.otherForeign = true;
        Check(JudgePartyGroup(f).after == PartyGroupAfter::Blocked, "or is left alone when that group is foreign");
        Check(!PartyGroupForeign(false, 2, 2), "a group of two members of this party is the pool's");
        Check(PartyGroupForeign(false, 3, 2), "a slot that is no member of this party (a player, offline or not, another bot) makes it foreign");
        Check(PartyGroupForeign(false, 2, 0), "a group of strangers is foreign");
        Check(PartyGroupForeign(true, 2, 2), "a battleground group is foreign");
        f = PartyGroupFacts{};
        f.groupExists = false;
        f.inGroup = true;  // a stale pointer is no membership of a group that is gone
        f.isTank = true;
        Check(JudgePartyGroup(f).after == PartyGroupAfter::Form, "a group that is gone holds nobody");
    }

    void TestPartyTeam()
    {
        Check(ChoosePartyTeam(10, 3) == 0, "more whole Alliance parties: Alliance");
        Check(ChoosePartyTeam(3, 10) == 1, "more whole Horde parties: Horde");
        Check(ChoosePartyTeam(5, 5) == 0, "a tie: Alliance");
        Check(ChoosePartyTeam(0, 1) == 1, "only Horde makes a whole party: Horde");
        Check(ChoosePartyTeam(0, 0) == 2, "neither faction makes a whole party: none");
        // warrior x2 (tank, dps), priest, mage, rogue
        uint32_t const need[] = {2, 1, 1, 0, 1, 1};
        uint32_t const plenty[] = {40, 30, 30, 0, 30, 30};
        Check(PartiesLeft(plenty, need, 6) == 20, "warriors (two per party) decide: 20 parties");
        uint32_t const fewPriests[] = {40, 3, 30, 0, 30, 30};
        Check(PartiesLeft(fewPriests, need, 6) == 3, "the scarcest class decides: 3 priests, 3 parties");
        uint32_t const oneWarrior[] = {1, 30, 30, 0, 30, 30};
        Check(PartiesLeft(oneWarrior, need, 6) == 0, "one warrior is no whole party");
        Check(PartiesLeft(plenty, need, 0) == 0, "no classes: no parties");
    }


    void TestPartySet()
    {
        // seats: one tank, one healer, three damage dealers; the classes of the set
        for (int p = 1; p <= kPartyMax; ++p)
        {
            std::vector<PartySeat> const seats = PartySeats(p);
            int tanks = 0, healers = 0, dps = 0;
            for (PartySeat const& s : seats)
                (s.role == SeatRole::Tank ? tanks : s.role == SeatRole::Healer ? healers : dps)++;
            Check(seats.size() == 5 && tanks == 1 && healers == 1 && dps == 3, "a party has a tank, a healer and three damage dealers");
        }
        Check(PartySeats(0).empty() && PartySeats(6).empty(), "no seats for the legacy party or an unknown one");
        Check(PartySeats(1)[0].classId == 1 && PartySeats(2)[0].classId == 2 && PartySeats(3)[0].classId == 11 &&
                  PartySeats(4)[0].classId == 1 && PartySeats(5)[0].classId == 6,
              "the tanks: warrior, paladin, druid, warrior, death knight");
        Check(PartySeats(3)[0].specNo == 1 && PartySeats(5)[0].specNo == 0, "a bear druid and a Blood death knight tank");
        Check(PartySeats(1)[2].classId == 1 && PartySeats(1)[2].specNo == 0, "P1 keeps its warrior, now Arms");

        // the slots of the set
        uint32_t bad = 99;
        std::vector<PartySlot> slots = ParsePartySet("1 2 3 4/5", &bad);
        Check(slots.size() == 4 && bad == 0 && slots[3].party == 4 && slots[3].replacement == 5, "a slot a/b names a replacement");
        slots = ParsePartySet(" 1,2,\t3  4 ", &bad);
        Check(slots.size() == 4 && bad == 0, "blanks and commas separate");
        slots = ParsePartySet("1 x 6 4/4 0 12 2/", &bad);
        Check(slots.size() == 1 && slots[0].party == 1 && bad == 6, "entries that are no party are counted, not used");
        Check(ParsePartySet("", &bad).empty() && bad == 0, "an empty set has no slots (the legacy party)");

        // levels
        Check(PartyUsableAt(1, 15) && PartyUsableAt(4, 15), "P1 and P4 at level 15");
        Check(!PartyUsableAt(2, 15) && PartyUsableAt(2, 16), "P2: Hand of Reckoning from 16");
        Check(!PartyUsableAt(3, 15) && PartyUsableAt(3, 16) && PartyUsableAt(3, 20) && PartyUsableAt(3, 21),
              "P3: the bear tanks from 16, through 20 and 21 too");
        Check(!PartyUsableAt(5, 54) && PartyUsableAt(5, 55), "P5: death knights from 55");

        // rotation: 16 passes give every usable slot the same number of runs, whatever the dungeon
        std::vector<PartySlot> const four = ParsePartySet("1 2 3 4");
        for (uint32_t dungeon = 0; dungeon < 12; ++dungeon)
        {
            int count[kPartyMax + 1] = {};
            for (uint32_t pass = 1; pass <= 16; ++pass)
                ++count[PartyForRun(four, 40, pass, dungeon)];
            Check(count[1] == 4 && count[2] == 4 && count[3] == 4 && count[4] == 4 && count[0] == 0 && count[5] == 0,
                  "16 passes: four runs of each of P1-P4");
        }
        // a party that cannot be formed at the level is left out; the rest share the passes
        {
            int count[kPartyMax + 1] = {};
            for (uint32_t pass = 1; pass <= 16; ++pass)
                ++count[PartyForRun(four, 15, pass, 5)];
            Check(count[2] == 0 && count[3] == 0 && count[1] == 8 && count[4] == 8, "level 15: P2 and P3 are out, P1 and P4 take 8 each");
            int at16[kPartyMax + 1] = {};
            for (uint32_t pass = 1; pass <= 16; ++pass)
                ++at16[PartyForRun(four, 16, pass, 5)];
            Check(at16[1] == 4 && at16[2] == 4 && at16[3] == 4 && at16[4] == 4, "level 16: the four parties take four runs each");
            int at17[kPartyMax + 1] = {};
            for (uint32_t pass = 1; pass <= 16; ++pass)
                ++at17[PartyForRun(four, 17, pass, 5)];
            Check(at17[1] == 4 && at17[2] == 4 && at17[3] == 4 && at17[4] == 4, "level 17: the four parties take four runs each");
        }
        // P5 takes the place of P4 where death knights exist, and only there
        std::vector<PartySlot> const withDk = ParsePartySet("1 2 3 4/5");
        for (uint32_t dungeon = 0; dungeon < 12; ++dungeon)
        {
            int high[kPartyMax + 1] = {}, low[kPartyMax + 1] = {};
            for (uint32_t pass = 1; pass <= 16; ++pass)
            {
                ++high[PartyForRun(withDk, 70, pass, dungeon)];
                ++low[PartyForRun(withDk, 40, pass, dungeon)];
            }
            Check(high[1] == 4 && high[2] == 4 && high[3] == 4 && high[4] == 0 && high[5] == 4,
                  "level 70: P5 replaces P4, four runs each of P1, P2, P3, P5");
            Check(low[1] == 4 && low[2] == 4 && low[3] == 4 && low[4] == 4 && low[5] == 0,
                  "level 40: no P5, four runs of P1-P4");
        }
        // the party depends on the run alone, not on the order of anything else
        Check(PartyForRun(four, 40, 7, 3) == PartyForRun(four, 40, 7, 3), "same dungeon, same pass: same party");
        {
            bool differ = false;
            for (uint32_t dungeon = 1; dungeon < 4; ++dungeon)
                differ = differ || PartyForRun(four, 40, 1, dungeon) != PartyForRun(four, 40, 1, 0);
            Check(differ, "the first pass does not send one party everywhere");
        }
        Check(PartyForRun(ParsePartySet("5"), 40, 1, 0) == 0, "no slot can be formed: the legacy party");
        Check(PartyForRun(ParsePartySet("5"), 70, 3, 2) == 5, "a lone P5 at level 70");
        Check(PartyForRun(std::vector<PartySlot>{}, 70, 1, 0) == 0, "no slots: the legacy party");
        Check(PartyForRun(four, 40, 0, 0) == 1, "pass 0 is read as the first");

        // names
        Check(PartyName(3) == "P3" && PartyName(0).empty() && PartyName(9).empty(), "party names");
        Check(PartyId(3, true) == "P3" && PartyId(3, false) == "P3", "the id of a party of the set");
        Check(PartyId(0, true) == "legacy" && PartyId(0, false).empty(),
              "the single party sent in by a campaign with a set is named, without a set it has no id");
        Check(PartyOfProfile(PartyProfile(4)) == 4 && PartyOfProfile(PartyProfile(0)) == 0, "profile round trip");
        Check(PartyProfile(0) == "bot5-wtank-phealer-wmr-dps-lfg-target-level", "the legacy profile name is kept");
        Check(PartyOfProfile("p6-bot5") == 0 && PartyOfProfile("p2x") == 0 && PartyOfProfile("") == 0, "not a party profile");

        // a seat whose spec is already there is left alone
        Check(SeatSpecMet(1, 2, 2, true) && !SeatSpecMet(1, 2, 0, false), "warrior Protection by tab");
        Check(SeatSpecMet(11, 1, 1, true) && !SeatSpecMet(11, 1, 1, false), "a Feral druid is a bear only as a tank");
        Check(!SeatSpecMet(11, 1, 2, false) && SeatSpecMet(11, 2, 2, false), "druid Restoration by tab");
        Check(SeatSpecMet(3, kKeepSpec, 1, false), "a seat that keeps the randomizer's spec is always met");

        // a Feral druid is a bear unless it knows Cat Form without Thick Hide, and at 20 and 21 gets its talents from a link
        Check(DruidBears(false, false) && DruidBears(false, true) && DruidBears(true, true) && !DruidBears(true, false),
              "a Feral druid plays the cat from level 20 unless it has Thick Hide");
        Check(BearTalentLink(19).empty() && BearTalentLink(22).empty() && BearTalentLink(80).empty(),
              "the premade build is the bear's below 20 and from 22");
        for (uint32_t level : {20u, 21u})
        {
            std::string const link = BearTalentLink(level);
            // "-" then the Feral tab's digits: Ferocity, Feral Aggression, Feral Instinct, Savage Fury, Thick Hide
            uint32_t points = 0;
            for (char c : link.substr(1))
                points += uint32_t(c - '0');
            Check(link.size() == 6 && link[0] == '-' && points == level - 9, "the link spends all the points of the level");
            Check(link[1] == '5' && link[5] == '3', "Ferocity 5 opens the row of Thick Hide 3/3");
        }
    }

    void TestBearPull()
    {
        // the best form a bear knows: Dire Bear Form from 40, else Bear Form (10), else none
        Check(BestBearForm(true, true) == BearForm::Dire && BestBearForm(true, false) == BearForm::Dire,
              "Dire Bear Form is the best form");
        Check(BestBearForm(false, true) == BearForm::Bear, "Bear Form where there is no Dire Bear Form");
        Check(BestBearForm(false, false) == BearForm::None, "no form learned");

        // a bear tank that is in neither form shifts first; in a form, or with none to shift into, it orders at once
        Check(DecidePullForm(true, false, true, 0, kPullFormWaitMs) == PullFormStep::Shift, "a bear out of form shifts");
        Check(DecidePullForm(true, true, true, 0, kPullFormWaitMs) == PullFormStep::Order, "a bear in its form orders");
        Check(DecidePullForm(true, false, false, 0, kPullFormWaitMs) == PullFormStep::Order, "no form to shift into: order");
        // the wait is bounded: a shift that does not happen is given up and the order goes out as before
        Check(DecidePullForm(true, false, true, kPullFormWaitMs - 1, kPullFormWaitMs) == PullFormStep::Shift,
              "still waiting just before the bound");
        Check(DecidePullForm(true, false, true, kPullFormWaitMs, kPullFormWaitMs) == PullFormStep::Order,
              "the order goes out at the bound");
        // no other class's pull changes: whatever else the facts say, a tank that is no bear tank orders at once
        for (bool inForm : {false, true})
            for (bool knows : {false, true})
                for (uint32_t waited : {0u, 1000u, kPullFormWaitMs})
                    Check(DecidePullForm(false, inForm, knows, waited, kPullFormWaitMs) == PullFormStep::Order,
                          "a tank that is not a bear orders at once");
        // the wait is shorter than the pull's own default timeout
        Check(kPullFormWaitMs < PullPolicy().initiateTimeoutMs, "the wait is shorter than the default timeout");

        // a bear without Faerie Fire (Feral) (level 18) has no ranged pull: it attacks, unless the row has a stand spot
        Check(BearPullsByAttack(true, false, false), "a bear of level 17 runs in");
        Check(!BearPullsByAttack(true, true, false), "a bear with Faerie Fire (Feral) pulls ranged");
        Check(!BearPullsByAttack(true, false, true), "a stand spot is never pulled by attack");
        Check(!BearPullsByAttack(false, false, false) && !BearPullsByAttack(false, true, true),
              "no other tank's pull is changed");
    }

    void TestWalkForm()
    {
        WalkFormFacts f;
        f.bearTank = f.knowsAForm = true;
        Check(WalkFormDue(f), "a bear tank out of its form shifts when it walks on");
        // each of these alone keeps it as it is
        auto with = [&](auto change)
        {
            WalkFormFacts g = f;
            change(g);
            return WalkFormDue(g);
        };
        Check(!with([](WalkFormFacts& g) { g.bearTank = false; }), "no other leader shifts");
        Check(!with([](WalkFormFacts& g) { g.inBearForm = true; }), "in its form already");
        Check(!with([](WalkFormFacts& g) { g.knowsAForm = false; }), "no form learned");
        Check(!with([](WalkFormFacts& g) { g.inCombat = true; }), "in combat the class AI shifts");
        Check(!with([](WalkFormFacts& g) { g.busy = true; }), "a cast or a drink is not cut off");
        Check(!with([](WalkFormFacts& g) { g.apart = true; }), "not in the water and not on a mount");
        // a heal on the walk and the shift after it do not take turns
        f.shifted = true;
        f.msSinceShift = kWalkFormEveryMs - 1;
        Check(!WalkFormDue(f), "one shift in the interval");
        f.msSinceShift = kWalkFormEveryMs;
        Check(WalkFormDue(f), "and the next one after it");
    }

    void TestDpsSpec()
    {
        constexpr uint8_t warrior = 1, paladin = 2, hunter = 3, rogue = 4, priest = 5, dk = 6, shaman = 7, mage = 8,
                          warlock = 9, druid = 11;
        // warrior: Protection (tab 2) becomes Arms (premade 0); Arms and Fury stay
        Check(DpsSpecNoFor(warrior, 2, true) == 0, "a Protection warrior in a dps slot gets Arms");
        Check(DpsSpecNoFor(warrior, 2, false) == 0, "a Protection warrior is forced even when the tank flag is unread");
        Check(DpsSpecNoFor(warrior, 0, false) == kKeepSpec, "an Arms warrior keeps its spec");
        Check(DpsSpecNoFor(warrior, 1, false) == kKeepSpec, "a Fury warrior keeps its spec");
        // paladin: Holy and Protection become Retribution (premade 2)
        Check(DpsSpecNoFor(paladin, 0, false) == 2, "a Holy paladin gets Retribution");
        Check(DpsSpecNoFor(paladin, 1, true) == 2, "a Protection paladin gets Retribution");
        Check(DpsSpecNoFor(paladin, 2, false) == kKeepSpec, "a Retribution paladin keeps its spec");
        // priest: Discipline and Holy become Shadow (premade 2)
        Check(DpsSpecNoFor(priest, 0, false) == 2, "a Discipline priest gets Shadow");
        Check(DpsSpecNoFor(priest, 1, false) == 2, "a Holy priest gets Shadow");
        Check(DpsSpecNoFor(priest, 2, false) == kKeepSpec, "a Shadow priest keeps its spec");
        // shaman: Restoration becomes Elemental (premade 0)
        Check(DpsSpecNoFor(shaman, 2, false) == 0, "a Restoration shaman gets Elemental");
        Check(DpsSpecNoFor(shaman, 0, false) == kKeepSpec, "an Elemental shaman keeps its spec");
        Check(DpsSpecNoFor(shaman, 1, false) == kKeepSpec, "an Enhancement shaman keeps its spec");
        // druid: Restoration becomes Balance (0), the bear becomes the cat (3), Balance and the cat stay
        Check(DpsSpecNoFor(druid, 2, false) == 0, "a Restoration druid gets Balance");
        Check(DpsSpecNoFor(druid, 1, true) == 3, "a bear druid gets the cat");
        Check(DpsSpecNoFor(druid, 1, false) == kKeepSpec, "a cat druid keeps its spec");
        Check(DpsSpecNoFor(druid, 0, false) == kKeepSpec, "a Balance druid keeps its spec");
        // death knight: Blood and a tanking Frost become Unholy (premade 2)
        Check(DpsSpecNoFor(dk, 0, true) == 2, "a Blood death knight gets Unholy");
        Check(DpsSpecNoFor(dk, 1, true) == 2, "a Frost death knight in the tank presence gets Unholy");
        Check(DpsSpecNoFor(dk, 1, false) == kKeepSpec, "a Frost death knight that does not tank keeps its spec");
        // the classes of the validation party's damage slots (warrior, mage, rogue) and the other pure damage classes
        for (int tab = 0; tab < 3; ++tab)
            for (uint8_t cls : {rogue, mage, hunter, warlock})
                Check(DpsSpecNoFor(cls, tab, false) == kKeepSpec, "a pure damage class keeps every spec");
        Check(DpsSpecNoFor(0, 0, false) == kKeepSpec, "an unknown class is left alone");
        // the check after the change
        Check(DpsSpecReady(false, false), "a damage spec is ready");
        Check(!DpsSpecReady(true, false), "a tank is not a ready damage dealer");
        Check(!DpsSpecReady(false, true), "a healer is not a ready damage dealer");
        Check(DpsTalentsApplied(73, 71) && DpsTalentsApplied(80, 1), "a bot with talent points spent is fine");
        Check(!DpsTalentsApplied(73, 0), "a level 73 bot with no points spent: the spec was not applied");
        Check(DpsTalentsApplied(9, 0) && !DpsTalentsApplied(10, 0), "below level 10 there are no points to spend");
    }

    void TestBossOutOfPackScan()
    {
        BossScanFacts f;
        f.boss = true;
        // the Gashra row with Krik'thir standing 18 yd from it: a boss, not the row's, not fighting
        Check(BossOutOfPackScan(f), "a boss near a pack row is left out of the row's scan");
        // the candidate that stays: Gashra himself is no boss, so he is in the scan
        BossScanFacts gashra;
        Check(!BossOutOfPackScan(gashra), "a creature that is no boss is in the scan");
        // boss rows are unchanged
        f.bossRow = true;
        Check(!BossOutOfPackScan(f), "a boss row's scan keeps its bosses");
        f.bossRow = false;
        // a row about the very creature (an event or stand-spot row on a boss's entry)
        f.ownEntry = true;
        Check(!BossOutOfPackScan(f), "a row's own creature is in its scan even when it is a boss");
        f.ownEntry = false;
        // a boss that already fights the party belongs to the fight
        f.engagedWithParty = true;
        Check(!BossOutOfPackScan(f), "a boss that fights the party stays in the scan");
        // the plan with the boss out: the pack's own members rank, not the boss
        std::vector<TargetCandidate> cs;
        TargetCandidate gash;
        gash.id = 1;
        gash.elite = true;
        gash.distToAnchor = 0.f;
        TargetCandidate krik;
        krik.id = 2;
        krik.boss = true;
        krik.elite = true;
        krik.distToAnchor = 18.f;
        cs = {gash, krik};
        Check(PickTargetPlan(cs, TargetPlan{}, false).primary == 2, "with the boss in the scan the boss is the primary (why it is left out)");
        BossScanFacts kf;
        kf.boss = true;
        cs.clear();
        if (!BossOutOfPackScan(kf))
            cs.push_back(krik);
        cs.insert(cs.begin(), gash);
        Check(cs.size() == 1 && PickTargetPlan(cs, TargetPlan{}, false).primary == 1, "with the boss out the row's own unit is the primary");
        // a row whose only creature in the scan is the boss: no plan, no pull of the boss
        cs.clear();
        Check(PickTargetPlan(cs, TargetPlan{}, false).primary == 0, "with nothing else in the scan there is no primary");
    }

    void TestPartyChat()
    {
        // ---- the words: whole message, exact, case-insensitive, trailing marks
        auto const kind = [](char const* msg) { return ParseChatWord(msg).kind; };
        for (char const* w : {"oom", "mana", "drinking"})
            Check(kind(w) == ChatWord::Rest, "oom, mana and drinking ask for time");
        Check(kind("ready") == ChatWord::Ready, "ready ends it");
        Check(kind("go") == ChatWord::None && kind("Go!") == ChatWord::None && kind("GO.") == ChatWord::None,
              "go is no word: mod-playerbots turns it into an order for every bot");
        Check(kind("OOM") == ChatWord::Rest && kind("Drinking") == ChatWord::Rest && kind("GO") == ChatWord::None &&
                  kind("rEaDy") == ChatWord::Ready,
              "any case");
        Check(kind("oom!") == ChatWord::Rest && kind("ready.") == ChatWord::Ready && kind("READY!!!") == ChatWord::Ready &&
                  kind("mana...") == ChatWord::Rest && kind("oom.!") == ChatWord::Rest,
              "a run of full stops and exclamation marks after the word");
        Check(kind("  oom  ") == ChatWord::Rest && kind("\tready\t") == ChatWord::Ready, "spaces around it");
        // a short message with the word in it
        Check(kind("oom pls") == ChatWord::Rest && kind("I am oom") == ChatWord::Rest && kind("oom piju") == ChatWord::Rest &&
                  kind("jsem oom") == ChatWord::Rest && kind("need mana") == ChatWord::Rest &&
                  kind("drinking now") == ChatWord::Rest && kind("Jsem OOM, piju!") == ChatWord::Rest &&
                  kind("sorry, oom, drinking a bit") == ChatWord::Rest,
              "the word anywhere in a short message, Czech and English");
        Check(kind("ready to go") == ChatWord::Ready && kind("ok ready") == ChatWord::Ready && kind("jsem ready") == ChatWord::Ready,
              "ready too");
        Check(std::string(ParseChatWord("jsem oom").word) == "oom" && std::string(ParseChatWord("need mana").word) == "mana",
              "the word that was found");
        Check(kind("one two three four five oom") == ChatWord::Rest && kind("one two three four five six oom") == ChatWord::None,
              "up to six words");
        Check(kind("oom and ready") == ChatWord::None, "words of both kinds say nothing");
        Check(kind("no oom") == ChatWord::None && kind("not ready") == ChatWord::None && kind("not drinking") == ChatWord::None &&
                  kind("I'm not oom") == ChatWord::None && kind("don't need mana") == ChatWord::None &&
                  kind("nejsem ready") == ChatWord::None && kind("oom ne") == ChatWord::None,
              "a denial is not the word");
        Check(kind("no mana") == ChatWord::Rest && kind("healer has no mana") == ChatWord::Rest && kind("No mana!") == ChatWord::Rest &&
                  kind("we have no more mana") == ChatWord::Rest && kind("nemam mana") == ChatWord::Rest &&
                  kind("nem\xc3\xa1m mana") == ChatWord::Rest,
              "no mana is the word, in English and in Czech");
        Check(std::string(ParseChatWord("healer has no mana").word) == "mana", "the word that was found");
        Check(kind("no mana not ready") == ChatWord::None && kind("not ready, no mana") == ChatWord::None &&
                  kind("no mana ready") == ChatWord::None && kind("no ready") == ChatWord::None && kind("don't have mana") == ChatWord::None,
              "a denial or both kinds in the same message are still nothing");
        Check(kind("no, mana is fine") == ChatWord::None && kind("no. mana ok") == ChatWord::None &&
                  kind("no mana, thanks") == ChatWord::Rest,
              "a punctuation mark between the no and the mana makes the no a denial");
        Check(kind("release") == ChatWord::Release && kind("Release!") == ChatWord::Release && kind("release pls") == ChatWord::Release &&
                  kind("jsem mrtvy, release") == ChatWord::Release,
              "release is a word");
        Check(kind("don't release") == ChatWord::None && kind("release?") == ChatWord::None && kind("release ready") == ChatWord::None &&
                  kind("no release") == ChatWord::None,
              "not in a question, a denial or with another word");
        Check(kind("am I ready?") == ChatWord::None && kind("oom? ") == ChatWord::None && kind("jsi ready ?") == ChatWord::None,
              "a question is not the word");
        Check(kind("boom") == ChatWord::None && kind("woom oom2") == ChatWord::None && kind("manager") == ChatWord::None &&
                  kind("drinks") == ChatWord::None,
              "only whole words");
        Check(kind("!oom now") == ChatWord::None && kind("/p oom") == ChatWord::None && kind(".oom") == ChatWord::None,
              "a command is not the word");
        Check(kind("ready?") == ChatWord::None && kind("mana?") == ChatWord::None, "a question is not a command");
        Check(kind("") == ChatWord::None && kind("!") == ChatWord::None && kind("   ") == ChatWord::None && kind(".") == ChatWord::None,
              "nothing, or marks alone");
        Check(kind("oomm") == ChatWord::None && kind("g") == ChatWord::None && kind("goo") == ChatWord::None &&
                  kind("drink") == ChatWord::None && kind("drinkin") == ChatWord::None && kind("rdy") == ChatWord::None &&
                  kind("o om") == ChatWord::None && kind("oo!m") == ChatWord::None && kind("o\xc3\xb6m") == ChatWord::None,
              "near misses are not words");
        Check(kind("oom\n") == ChatWord::None && kind("oom\n!") == ChatWord::None, "no control characters inside");
        Check(kind("!oom") == ChatWord::None && kind("/oom") == ChatWord::None && kind("#p oom") == ChatWord::None,
              "a prefix is not the word");
        Check(kind("oom\n") == ChatWord::None && kind("oom\tmana") == ChatWord::Rest, "a tab separates, a newline is none");
        Check(std::string(ParseChatWord("OOM!").word) == "oom" && std::string(ParseChatWord(" Ready. ").word) == "ready",
              "the word is reported in lower case, without the marks");
        Check(kind("\xc3\x96om") == ChatWord::None && kind("o\xc3\xb6m") == ChatWord::None, "ASCII only");
        Check(kind("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa") == ChatWord::None,
              "a long line is no word");

        // ---- which chat: party (and a party leader's), not raid, not addon traffic
        Check(IsPartyChatType(0x02, false) && IsPartyChatType(0x33, false), "party chat, and the party leader's");
        Check(!IsPartyChatType(0x03, false) && !IsPartyChatType(0x28, false) && !IsPartyChatType(0x00, false) &&
                  !IsPartyChatType(0x07, false),
              "raid, raid leader, say and whisper are not party chat");
        Check(!IsPartyChatType(0x02, true), "addon traffic is no one speaking");

        // "release" answers a dead bot that is held for a resurrection
        ChatWordFacts rel;
        rel.word = ChatWord::Release;
        rel.sessionHasPlayer = true;
        rel.senderIsSessionPlayer = true;
        Check(DecideChatWord(rel) == ChatWhy::NoHold, "release with nobody held: nothing to release");
        rel.rezHoldOn = true;
        Check(DecideChatWord(rel) == ChatWhy::Accepted, "release with a bot held: accepted");
        rel.senderAlive = false;
        Check(DecideChatWord(rel) == ChatWhy::PlayerDead, "a dead player's release is not heard");
        rel.senderAlive = true;
        rel.senderIsSessionPlayer = false;
        Check(DecideChatWord(rel) == ChatWhy::OtherPlayer, "another player's release is not heard");
        rel.senderIsSessionPlayer = true;
        rel.senderIsBot = true;
        Check(DecideChatWord(rel) == ChatWhy::Bot, "nor a bot's");

        // ---- who may command
        ChatWordFacts player;
        player.word = ChatWord::Rest;
        player.sessionHasPlayer = true;
        player.senderIsSessionPlayer = true;
        Check(DecideChatWord(player) == ChatWhy::Accepted, "the session's own player asking for time: accepted");
        ChatWordFacts bot = player;
        bot.senderIsBot = true;
        bot.senderIsSessionPlayer = false;
        Check(DecideChatWord(bot) == ChatWhy::Bot, "a bot is never heard");
        ChatWordFacts botReady = bot;
        botReady.word = ChatWord::Ready;
        botReady.holdOn = true;
        Check(DecideChatWord(botReady) == ChatWhy::Bot, "not even to end a hold");
        ChatWordFacts other = player;
        other.senderIsSessionPlayer = false;
        Check(DecideChatWord(other) == ChatWhy::OtherPlayer, "another real player of the group is not heard");
        ChatWordFacts otherReady = other;
        otherReady.word = ChatWord::Ready;
        otherReady.holdOn = true;
        Check(DecideChatWord(otherReady) == ChatWhy::OtherPlayer, "nor can they end a hold");
        ChatWordFacts nobody = player;
        nobody.sessionHasPlayer = false;
        nobody.senderIsSessionPlayer = false;
        Check(DecideChatWord(nobody) == ChatWhy::NoSessionPlayer, "a session nobody asked for listens to no one");
        ChatWordFacts off = player;
        off.featureOn = false;
        Check(DecideChatWord(off) == ChatWhy::FeatureOff, "switched off: nothing is heard");
        ChatWordFacts offReady = off;
        offReady.word = ChatWord::Ready;
        offReady.holdOn = true;
        Check(DecideChatWord(offReady) == ChatWhy::FeatureOff, "also not to end a hold");
        ChatWordFacts dead = player;
        dead.senderAlive = false;
        Check(DecideChatWord(dead) == ChatWhy::PlayerDead, "a dead player asks for nothing: the hold for the dead is its own");
        ChatWordFacts again = player;
        again.holdOn = true;
        Check(DecideChatWord(again) == ChatWhy::AlreadyHolding, "a second 'oom' does not start the bound over");
        ChatWordFacts back = player;
        back.alreadyRecovered = true;
        Check(DecideChatWord(back) == ChatWhy::Recovered && ChatAccepted(ChatWhy::Recovered),
              "'oom' from a player with their mana back who stands: heard, nothing to wait for");
        back.holdOn = true;
        Check(DecideChatWord(back) == ChatWhy::AlreadyHolding, "a hold that is on stays the first answer");
        ChatWordFacts backBot = back;
        backBot.holdOn = false;
        backBot.senderIsBot = true;
        backBot.senderIsSessionPlayer = false;
        Check(DecideChatWord(backBot) == ChatWhy::Bot, "who may speak comes before any of it");
        Check(ChatAccepted(ChatWhy::Accepted) && !ChatAccepted(ChatWhy::Bot) && !ChatAccepted(ChatWhy::NoHold) &&
                  !ChatAccepted(ChatWhy::AlreadyHolding),
              "only a word that changed or answered something is accepted");
        {
            PlayerRestFacts full;
            full.manaPct = 100.0f;
            Check(PlayerRestRecovered(full), "full mana and standing: recovered at once");
            full.sitting = true;
            Check(!PlayerRestRecovered(full), "sitting: not yet");
        }
        // refused words are recorded once a minute for each word and reason
        Check(ChatRejectDue(false, 0), "the first refused word is recorded");
        Check(!ChatRejectDue(true, kChatRejectGapMs - 1) && ChatRejectDue(true, kChatRejectGapMs),
              "the same refused word again within a minute is not");
        ChatWordFacts ready = player;
        ready.word = ChatWord::Ready;
        Check(DecideChatWord(ready) == ChatWhy::NoHold, "'ready' with nothing held has nothing to release");
        ready.holdOn = true;
        Check(DecideChatWord(ready) == ChatWhy::Accepted, "'ready' ends the hold");
        ChatWordFacts readyDead = ready;
        readyDead.senderAlive = false;
        Check(DecideChatWord(readyDead) == ChatWhy::Accepted, "and is heard from a player who fell over since");
        ChatWordFacts none;
        Check(DecideChatWord(none) == ChatWhy::NotAWord, "no word, no verdict");
        for (ChatWhy w : {ChatWhy::Accepted, ChatWhy::Recovered, ChatWhy::FeatureOff, ChatWhy::Bot, ChatWhy::OtherPlayer, ChatWhy::NoSessionPlayer,
                          ChatWhy::PlayerDead, ChatWhy::AlreadyHolding, ChatWhy::NoHold, ChatWhy::NotAWord})
            Check(std::string(ToString(w)) != "?", "every verdict has a name");

        // ---- the hold: start, recovery, release, bound
        PlayerRestFacts sitting;
        sitting.manaPct = 10.0f;
        sitting.sitting = true;
        PlayerRestHold h;
        Check(StepPlayerRest(h, sitting, 2000) == PlayerRestEnd::None && !h.on, "no hold, nothing to step");
        Check(ReleasePlayerRest(h) == PlayerRestEnd::None, "nothing to release");
        StartPlayerRest(h);
        Check(h.on && h.totalMs == 0 && h.heldMs == 0, "a fresh hold");
        Check(StepPlayerRest(h, sitting, 2000) == PlayerRestEnd::None && h.on, "drinking at 10%: held");
        PlayerRestFacts standingLow = sitting;
        standingLow.sitting = false;
        Check(StepPlayerRest(h, standingLow, 2000) == PlayerRestEnd::None && h.on,
              "standing at 10% (before sitting down, or after getting up too soon): still held");
        PlayerRestFacts sitHigh = sitting;
        sitHigh.manaPct = 100.0f;
        Check(StepPlayerRest(h, sitHigh, 2000) == PlayerRestEnd::None && h.on,
              "full mana but still sitting: held until standing");
        PlayerRestFacts atLine = standingLow;
        atLine.manaPct = kPlayerRestManaPct - 0.5f;
        Check(StepPlayerRest(h, atLine, 2000) == PlayerRestEnd::None && h.on, "just under the line: held");
        atLine.manaPct = kPlayerRestManaPct;
        Check(StepPlayerRest(h, atLine, 2000) == PlayerRestEnd::Recovered && !h.on, "at the line and standing: over");
        Check(h.totalMs == 10000 && h.heldMs == 10000, "the time it lasted is counted");
        Check(StepPlayerRest(h, atLine, 2000) == PlayerRestEnd::None && h.totalMs == 10000, "an ended hold counts nothing");

        // "ready" ends it at once, whatever the mana is
        StartPlayerRest(h);
        Check(StepPlayerRest(h, sitting, 2000) == PlayerRestEnd::None, "held");
        Check(ReleasePlayerRest(h) == PlayerRestEnd::Released && !h.on, "'ready' releases it");
        Check(ReleasePlayerRest(h) == PlayerRestEnd::None, "once");

        // a player without a mana pool waits only to stand
        PlayerRestFacts rogue;
        rogue.usesMana = false;
        rogue.manaPct = 0.0f;
        rogue.sitting = true;
        StartPlayerRest(h);
        Check(StepPlayerRest(h, rogue, 2000) == PlayerRestEnd::None, "no mana pool, sitting: held");
        rogue.sitting = false;
        Check(StepPlayerRest(h, rogue, 2000) == PlayerRestEnd::Recovered, "no mana pool, standing: nothing to wait for");

        // the bound: counted in the time the party stands out of a fight
        StartPlayerRest(h);
        PlayerRestEnd end = PlayerRestEnd::None;
        uint32_t passes = 0;
        for (; passes < 1000 && end == PlayerRestEnd::None; ++passes)
            end = StepPlayerRest(h, sitting, 2000);
        Check(end == PlayerRestEnd::Timeout && !h.on && passes * 2000 == kPlayerRestMaxMs, "90 s of waiting, then the party goes on");
        Check(kPlayerRestMaxMs == 90000, "the bound is 90 seconds");
        StartPlayerRest(h);
        for (uint32_t t = 0; t < kPlayerRestMaxMs - 2000; t += 2000)
            Check(StepPlayerRest(h, sitting, 2000) == PlayerRestEnd::None, "inside the bound: held");
        Check(StepPlayerRest(h, sitting, 2000) == PlayerRestEnd::Timeout, "the bound");

        // a fight that is running is not affected: it does not count toward the bound and does not end it
        StartPlayerRest(h);
        PlayerRestFacts fight = standingLow;
        fight.partyInCombat = true;
        fight.manaPct = 100.0f;  // even full mana does not end it in a fight: it is judged when the fight is over
        bool heldThrough = true;
        for (int i = 0; i < 200; ++i)  // 400 s of fighting
            heldThrough = heldThrough && StepPlayerRest(h, fight, 2000) == PlayerRestEnd::None && h.on;
        Check(heldThrough && h.heldMs == 0 && h.totalMs == 400000, "a long fight neither uses up the bound nor ends the hold");
        PlayerRestFacts over = sitting;
        for (uint32_t t = 0; t < kPlayerRestMaxMs - 2000; t += 2000)
            StepPlayerRest(h, over, 2000);
        Check(h.on, "the bound still has its 90 s once the fight is over");
        Check(StepPlayerRest(h, over, 2000) == PlayerRestEnd::Timeout, "and runs out then");
        StartPlayerRest(h);
        Check(StepPlayerRest(h, fight, 2000) == PlayerRestEnd::None, "a word said in a fight waits for it to end");
        fight.partyInCombat = false;
        Check(StepPlayerRest(h, fight, 2000) == PlayerRestEnd::Recovered, "mana is back when it is over: the hold ends at once");

        // the player is gone: the waits for an absent player take over
        StartPlayerRest(h);
        PlayerRestFacts gone = sitting;
        gone.playerPresent = false;
        Check(StepPlayerRest(h, gone, 2000) == PlayerRestEnd::PlayerGone && !h.on, "dead, offline or left: the hold ends");
        StartPlayerRest(h);
        gone.partyInCombat = true;
        Check(StepPlayerRest(h, gone, 2000) == PlayerRestEnd::PlayerGone, "also in a fight");

        // a new word after the end starts a fresh hold with a fresh bound
        StartPlayerRest(h);
        for (int i = 0; i < 10; ++i)
            StepPlayerRest(h, sitting, 2000);
        StartPlayerRest(h);
        Check(h.on && h.heldMs == 0 && h.totalMs == 0, "starting again starts the clock over");

        // ---- what the readiness says
        {
            ReadinessPolicy const p;
            PartyFacts f;
            f.hasGroup = true;
            f.master.assigned = true;
            f.master.online = true;
            f.master.alive = true;
            f.master.inGroup = true;
            f.master.sameMap = true;
            f.master.distance = 10.0f;
            auto member = [](bool self, bool master, bool bot, bool healer)
            {
                PartyMemberFacts m;
                m.isSelf = self;
                m.isMaster = master;
                m.isBot = bot;
                m.isHealerBySpec = healer;
                m.isHealerRole = healer;
                m.alive = true;
                m.online = true;
                m.sameMap = true;
                m.distance = 10.0f;
                return m;
            };
            f.members = {member(true, false, true, false), member(false, true, false, false), member(false, false, true, true),
                         member(false, false, true, false)};
            Check(EvaluateReadiness(f, p, ReadyPurpose::Walk).status == ReadyStatus::Ready &&
                      EvaluateReadiness(f, p, ReadyPurpose::Pull).status == ReadyStatus::Ready,
                  "a party that is ready");
            f.playerRest = true;
            Readiness const walk = EvaluateReadiness(f, p, ReadyPurpose::Walk);
            Readiness const pull = EvaluateReadiness(f, p, ReadyPurpose::Pull);
            Check(walk.status == ReadyStatus::PlayerResting && pull.status == ReadyStatus::PlayerResting,
                  "the player's hold stops the walk and the pull");
            Check(walk.offender == 1 && pull.offender == 1, "and names the player");
            Check(std::string(ToString(ReadyStatus::PlayerResting)).find("mana") != std::string::npos, "named");
            Check(RecoveryFor(ReadyStatus::PlayerResting, true) == RecoveryReason::None,
                  "a wait the player asked for is no recovery: no bound but its own");

            // a fight that is running is not affected: the walk's fight check comes first, and a pull
            // that is under way is the class AI's
            PartyFacts fighting = f;
            fighting.members[2].inCombat = true;
            Check(EvaluateReadiness(fighting, p, ReadyPurpose::Walk).status == ReadyStatus::PartyInCombat,
                  "in a fight the party is in combat, not waiting");
            // what comes before it keeps its place
            PartyFacts masterDead = f;
            masterDead.master.alive = false;
            Check(EvaluateReadiness(masterDead, p, ReadyPurpose::Walk).status == ReadyStatus::MasterUnavailable,
                  "a player who died meanwhile is the other wait's");
            PartyFacts healerDrinks = f;
            healerDrinks.members[2].sitting = true;
            Check(EvaluateReadiness(healerDrinks, p, ReadyPurpose::Walk).status == ReadyStatus::Drinking,
                  "a bot drinking is reported first");
            PartyFacts lowMana = f;
            lowMana.members[2].manaPct = 5.0f;
            Check(EvaluateReadiness(lowMana, p, ReadyPurpose::Pull).status == ReadyStatus::LowHealerMana,
                  "the healer's mana is reported first");
            // the player drinking themselves: the status that already exists
            PartyFacts playerDrinks = f;
            playerDrinks.playerRest = false;
            playerDrinks.members[1].sitting = true;
            Check(EvaluateReadiness(playerDrinks, p, ReadyPurpose::Walk).status == ReadyStatus::Drinking,
                  "a player sitting with a drink is waited for without a word as well");
            // without the hold nothing changes
            PartyFacts off = f;
            off.playerRest = false;
            Check(EvaluateReadiness(off, p, ReadyPurpose::Pull).status == ReadyStatus::Ready, "no hold, no wait");
        }
        Check(!LivenessCountsEvent("player_chat"), "what the player says and the hold's start and end are no progress of the leader");

        // ---- the healer that drinks
        {
            PartyFacts f;
            f.hasGroup = true;
            auto member = [](bool self, bool master, bool bot, bool healer, bool sitting)
            {
                PartyMemberFacts m;
                m.isSelf = self;
                m.isMaster = master;
                m.isBot = bot;
                m.isHealerRole = healer;
                m.isHealerBySpec = healer;
                m.alive = true;
                m.sameMap = true;
                m.sitting = sitting;
                return m;
            };
            f.members = {member(true, false, true, false, false), member(false, true, false, true, true),
                         member(false, false, true, false, true), member(false, false, true, true, true)};
            Check(HealerDrinkSpeaker(f, ReadyStatus::Drinking) == 3,
                  "the healer bot that is drinking speaks, not the player and not a damage dealer");
            Check(HealerDrinkSpeaker(f, ReadyStatus::LowHealerMana) == 3, "also while the wait is the healer's mana");
            Check(HealerDrinkSpeaker(f, ReadyStatus::LowHealth) == -1 && HealerDrinkSpeaker(f, ReadyStatus::PlayerResting) == -1 &&
                      HealerDrinkSpeaker(f, ReadyStatus::Ready) == -1,
                  "no other wait is the healer's");
            PartyFacts standing = f;
            standing.members[3].sitting = false;
            Check(HealerDrinkSpeaker(standing, ReadyStatus::LowHealerMana) == -1,
                  "a healer that does not drink does not say it does");
            PartyFacts dps = f;
            dps.members[3].isHealerRole = false;
            Check(HealerDrinkSpeaker(dps, ReadyStatus::Drinking) == -1, "a damage dealer drinking is not the healer's line");
            PartyFacts away = f;
            away.members[3].sameMap = false;
            Check(HealerDrinkSpeaker(away, ReadyStatus::Drinking) == -1, "a healer on another map says nothing");
            PartyFacts gm = f;
            gm.members[3].gameMaster = true;
            Check(HealerDrinkSpeaker(gm, ReadyStatus::Drinking) == -1, "nor does a game master");
            PartyFacts playerHealer = f;
            playerHealer.members[3].isBot = false;
            Check(HealerDrinkSpeaker(playerHealer, ReadyStatus::Drinking) == -1, "a real player is no bot to speak for");
            PartyFacts self = f;
            self.members[0].isHealerRole = true;
            self.members[0].sitting = true;
            Check(HealerDrinkSpeaker(self, ReadyStatus::Drinking) == 3, "the leader is not the healer that is waited for");
        }
        {
            HealerDrinkWait w;
            Check(!StepHealerDrink(w, true, 2000, true, false, 0), "a first look at a wait: too soon to say anything");
            Check(StepHealerDrink(w, true, 2000, true, false, 0), "after the blip time it says so");
            Check(!StepHealerDrink(w, true, 2000, true, true, 0), "once per wait");
            Check(!StepHealerDrink(w, true, 60000, true, true, 70000), "also in a long wait");
            Check(!StepHealerDrink(w, false, 2000, true, true, 70000) && w.waitedMs == 0 && !w.told, "a pass without it ends the wait");
            Check(!StepHealerDrink(w, true, 2000, true, true, 10000) && !StepHealerDrink(w, true, 2000, true, true, 12000),
                  "a new wait within a minute of the last words says nothing");
            Check(StepHealerDrink(w, true, 2000, true, true, kHealerDrinkTellMs), "a minute after the last time it may again");
            HealerDrinkWait quiet;
            Check(!StepHealerDrink(quiet, true, 2000, false, false, 0) && !StepHealerDrink(quiet, true, 2000, false, false, 0) &&
                      !StepHealerDrink(quiet, true, 30000, false, false, 0) && !quiet.told,
                  "with nobody to read it, nothing is said");
            Check(StepHealerDrink(quiet, true, 2000, true, false, 0), "and when somebody joins, the wait still gets its line");
            HealerDrinkWait blip;
            StepHealerDrink(blip, true, 2000, true, false, 0);
            Check(!StepHealerDrink(blip, false, 2000, true, false, 0) && !StepHealerDrink(blip, true, 2000, true, false, 0),
                  "a wait of one pass is a blip, and a gap starts the count over");
        }

        // ---- the simulated player's words go through the same reader
        for (uint32_t roll = 0; roll < 20; ++roll)
        {
            Check(ParseChatWord(SimRestSay(roll)).kind == ChatWord::Rest, "every way the simulated player asks for time is read");
            Check(ParseChatWord(SimReadySay(roll)).kind == ChatWord::Ready, "and every way it says it is ready");
            Check(SimRestManaPct(roll) >= 5 && SimRestManaPct(roll) <= 25 && float(SimRestManaPct(roll)) < kPlayerRestManaPct,
                  "it runs out of mana well under the line");
        }
        Check(std::string(ToString(SimAction::Rest)) == "rest", "the action is named");
        Check(std::string(ToString(PlayerRestEnd::Released)) == "ready_word" && std::string(ToString(PlayerRestEnd::Timeout)) == "timeout" &&
                  std::string(ToString(PlayerRestEnd::Recovered)) == "recovered" &&
                  std::string(ToString(PlayerRestEnd::PlayerGone)) == "player_gone",
              "the ends are named for the record");
    }

    void TestSimPlayer()
    {
        Check(ChooseSimAction(0, false) == SimAction::Lag, "lowest draws: lag");
        Check(ChooseSimAction(60, false) == SimAction::Still, "then stand still");
        Check(ChooseSimAction(110, false) == SimAction::Away, "then away");
        Check(ChooseSimAction(140, false) == SimAction::Die, "then die");
        Check(ChooseSimAction(160, false) == SimAction::Logout, "then log out");
        Check(ChooseSimAction(175, false) == SimAction::Leave, "then leave the group");
        Check(ChooseSimAction(178, false) == SimAction::Rest, "then run out of mana");
        Check(ChooseSimAction(227, false) == SimAction::Rest && ChooseSimAction(228, false) == SimAction::Follow,
              "most draws: play along");
        Check(ChooseSimAction(200, true) == SimAction::Follow, "no sitting down to drink in a fight");
        Check(ChooseSimAction(0, true) == SimAction::Follow, "no lagging off in a fight");
        Check(ChooseSimAction(160, true) == SimAction::Follow, "no logout in a fight");
        Check(ChooseSimAction(140, true) == SimAction::Die, "dying in a fight is fine");
        // at the default scale every absence stays under two minutes, below any session bound for a missing player
        for (SimAction a : {SimAction::Lag, SimAction::Still, SimAction::Away, SimAction::Die, SimAction::Logout,
                            SimAction::Rest})
            Check(SimActionMs(a, 999) < 120000 && SimActionMs(a, 999, 100) < 120000,
                  "at the default scale an absence stays under two minutes");
        // the default scale reproduces the unscaled durations exactly (earlier seeds replay as before)
        {
            struct Range { SimAction a; uint32_t lo, hi; };
            bool same = true;
            for (Range r : {Range{SimAction::Lag, 20000, 60000}, Range{SimAction::Still, 10000, 30000},
                            Range{SimAction::Away, 30000, 90000}, Range{SimAction::Die, 15000, 50000},
                            Range{SimAction::Logout, 30000, 90000}, Range{SimAction::Rest, 15000, 45000}})
                for (uint32_t roll = 0; roll < 1000; ++roll)
                    same = same && SimActionMs(r.a, roll) == r.lo + (r.hi - r.lo) * roll / 1000 &&
                           SimActionMs(r.a, roll, 100) == SimActionMs(r.a, roll);
            Check(same, "scale 100 gives the original durations for every draw");
        }
        Check(SimActionMs(SimAction::Logout, 0, 600) == 180000 && SimActionMs(SimAction::Away, 999, 600) < 540000,
              "scale 600: logouts of 3 to 9 minutes");
        Check(SimActionMs(SimAction::Logout, 999, 1200) > 15 * 60 * 1000, "scale 1200: an absence can pass 15 minutes");
        Check(SimActionMs(SimAction::Die, 0, 1200) == 180000, "the death wait scales too");
        Check(SimActionMs(SimAction::Lag, 0, 50) == 20000, "a scale below 100 plays as 100");
        Check(SimActionMs(SimAction::Lag, 0, 100000) == 20000 * 20, "a scale above the maximum plays as the maximum");
        Check(SimActionMs(SimAction::Follow, 500, 600) == 0, "playing along has no duration at any scale");
        Check(ClampSimAbsenceScale(0) == 100 && ClampSimAbsenceScale(600) == 600 && ClampSimAbsenceScale(5000) == 2000,
              "absence scale bounds");
        Check(SimActionMs(SimAction::Lag, 0) == 20000 && SimActionMs(SimAction::Follow, 500) == 0, "durations");
        Check(kSimDecideMs == 60000, "the script decides once a minute");
        Check(kSimChances[0] + kSimChances[1] + kSimChances[2] + kSimChances[3] + kSimChances[4] + kSimChances[5] == 178,
              "the script's chances (per mille) before the rest add up to what the draws above rely on");
        Check(kSimChances[6] == 50 && SimActionMs(SimAction::Rest, 0, 600) == 90000,
              "the rest is drawn at 50 per mille, and at scale 600 it can pass the hold's bound");
        Check(RouteSimEvent(true, true) == SimEventRoute::Write && RouteSimEvent(true, false) == SimEventRoute::Write,
              "an event whose session leader resolves is written");
        Check(RouteSimEvent(false, true) == SimEventRoute::Hold,
              "an event while the session exists but its leader does not resolve is held");
        Check(RouteSimEvent(false, false) == SimEventRoute::LogOnly, "an event outside any session is only logged");
        Check(!SimEventHoldExpired(kSimEventHoldMs - 1) && SimEventHoldExpired(kSimEventHoldMs),
              "a held event is dropped after its bound");
    }

    void TestQueueStart()
    {
        QueueStartFacts f;
        f.lfgGroup = f.inDungeon = f.routeKnown = f.playerPresent = f.tankBotReady = true;
        Check(DecideQueueStart(f) == QueueStart::Start, "a queue group with a player and a bot tank inside: start");
        QueueStartFacts g = f;
        g.lfgGroup = false;
        Check(DecideQueueStart(g) == QueueStart::Nothing, "not a dungeon-finder group: nothing");
        g = f;
        g.playerPresent = false;
        Check(DecideQueueStart(g) == QueueStart::Nothing, "bots only: nothing (the canary's business)");
        g = f;
        g.tankIsPlayer = true;
        Check(DecideQueueStart(g) == QueueStart::PlayerTanks, "the player tanks: the module does nothing");
        g = f;
        g.routeKnown = false;
        Check(DecideQueueStart(g) == QueueStart::NotSupported, "unsupported dungeon: a message");
        g = f;
        g.tankBotReady = false;
        Check(DecideQueueStart(g) == QueueStart::Wait, "the tank not in yet: wait");
        g = f;
        g.inCombat = true;
        Check(DecideQueueStart(g) == QueueStart::Wait, "a fight on: wait");
        g = f;
        g.sessionRunning = true;
        Check(DecideQueueStart(g) == QueueStart::SessionSeen, "a session of any origin runs: seen, never started over");
        g.inDungeon = false;
        Check(DecideQueueStart(g) == QueueStart::Nothing, "a session while the player is outside: nothing to remember");
        g = f;
        g.sessionRunning = true;
        g.tankIsPlayer = true;
        Check(DecideQueueStart(g) == QueueStart::SessionSeen, "a running session wins over the player tank");
        g = f;
        g.tankIsPlayer = true;
        g.routeKnown = false;
        Check(DecideQueueStart(g) == QueueStart::PlayerTanks,
              "the player tanks in a dungeon without a route: the player's business, no message");
        g.tankBotReady = false;
        g.inCombat = true;
        Check(DecideQueueStart(g) == QueueStart::PlayerTanks, "the player tanking wins over waiting too");
        g = f;
        g.routeKnown = false;
        g.tankBotReady = false;
        Check(DecideQueueStart(g) == QueueStart::NotSupported, "no route: said at once, whether or not the tank is in");
        g = f;
        g.inDungeon = false;
        Check(DecideQueueStart(g) == QueueStart::Nothing, "still outside: nothing");
        Check(SessionRequestedByPlayer(true, false), "a queue session is a player's session (waits for its player)");

        Check(SessionHoldsCanarySlot(true, true, false), "an auto-canary session holds a slot");
        Check(SessionHoldsCanarySlot(false, true, true), "a validation session with a simulated player holds a slot");
        Check(!SessionHoldsCanarySlot(false, true, false), "a real player's own test run holds no slot");
        Check(!SessionHoldsCanarySlot(false, false, true), "a simulated player's plain session holds no slot");
        Check(!SessionHoldsCanarySlot(false, false, false), "a real player's session holds no slot");
        Check(std::string(ToString(QueueRunEnd::Finished)) == "finished" &&
                  std::string(ToString(QueueRunEnd::RouteDone)) == "route_done" &&
                  std::string(ToString(QueueRunEnd::ModelDone)) == "model_done" &&
                  std::string(ToString(QueueRunEnd::RouteEnded)) == "route_ended",
              "queue run end names (telemetry)");
        Check(!QueuedPartyStale(true, 1000, 300000), "a queued party with a leased tank holds its slot");
        Check(QueuedPartyStale(false, 1000, 300000), "a queued party whose tank was released holds no slot");
        Check(kQueueBreakupDelayMs == 30000, "the bots leave 30 s after the dungeon is reported finished");
        Check(QueuedPartyStale(true, 300000, 300000), "a queued party past its bound holds no slot");
        Check(DecideQueueRunEnd(true, true, true) == QueueRunEnd::Finished, "finder finished, full route done: the dungeon is done");
        Check(DecideQueueRunEnd(true, true, false) == QueueRunEnd::Finished, "finder finished, partial model done: the finder decides");
        Check(DecideQueueRunEnd(true, false, true) == QueueRunEnd::Finished, "finder finished although the route fell short: done");
        Check(DecideQueueRunEnd(false, true, true) == QueueRunEnd::RouteDone, "full route done, finder not finished: stay");
        Check(DecideQueueRunEnd(false, true, false) == QueueRunEnd::ModelDone, "partial model done, finder not finished: stay, say what is not covered");
        Check(DecideQueueRunEnd(false, false, true) == QueueRunEnd::RouteEnded, "route ended short, finder not finished: stay");
        Check(DecideQueueRunEnd(false, false, false) == QueueRunEnd::RouteEnded, "partial route ended short: stay");
    }

    void TestLeaderOffGround()
    {
        Check(!LeaderOffGround(false, false), "height lookup finds the ground under the leader");
        Check(!LeaderOffGround(true, true), "no height in a tunnel, but on the navmesh: on the ground");
        Check(LeaderOffGround(true, false), "no height and off the navmesh: inside the rock");
    }

    void TestFallRescue()
    {
        // Looks at a bot every two seconds; the bot stands, then sinks.
        auto look = [](float x, float y, float z, bool grounded, bool exempt = false, bool combat = false) {
            FallLook o;
            o.mapId = 601;
            o.x = x;
            o.y = y;
            o.z = z;
            o.grounded = grounded;
            o.exempt = exempt;
            o.inCombat = combat;
            return o;
        };

        // The recorded fall: revived at the entrance (413, 796, 831), then z 831 -> 812 (+10 s) -> 747 (+44 s)
        // -> 258 (+164 s) at one x/y, with no ground and no navmesh under it.
        {
            FallWatch w;
            uint32_t t = 1000;
            Check(!ObserveFall(w, look(413.f, 796.f, 831.4f, true), t), "revived on the entrance platform: grounded");
            Check(w.refValid && w.refZ > 831.f, "the entrance is its last valid position");
            bool rescued = false;
            uint32_t at = 0;
            float z = 831.f;
            for (int i = 0; i < 90 && !rescued; ++i)
            {
                t += 2000;
                z -= 3.5f;
                rescued = ObserveFall(w, look(413.f, 796.f, z, false), t);
                at = t;
            }
            Check(rescued, "a bot that sinks through the world is put back");
            Check(at - 1000 <= 30000, "... within about 30 seconds, not after 160");
            Check(w.offGround && w.refZ > 831.f, "its last valid position is still the platform");
            FallRescued(w, at);
            Check(!w.seen && !w.refValid && w.rescues == 1, "a rescue starts the watch over at the new place");
        }

        // Not a fall: standing off the ground without descending (a hole in the height lookup), a short
        // fall that lands, water, a transport, a jump of its own, a fight, a dead bot.
        {
            FallWatch w;
            uint32_t t = 0;
            ObserveFall(w, look(10.f, 10.f, 100.f, true), t);
            bool any = false;
            for (int i = 0; i < 30; ++i)
                any = ObserveFall(w, look(10.f, 10.f, 100.f, false), t += 2000) || any;
            Check(!any, "off the ground for a minute but not descending: no rescue");
        }
        {
            FallWatch w;
            uint32_t t = 0;
            ObserveFall(w, look(10.f, 10.f, 100.f, true), t);
            bool any = false;
            for (float z = 100.f; z > 40.f; z -= 30.f)  // 2 s of free fall, then it lands
                any = ObserveFall(w, look(10.f, 10.f, z, false), t += 1000) || any;
            any = ObserveFall(w, look(10.f, 10.f, 40.f, true), t += 1000) || any;
            Check(!any, "a fall of a few seconds that lands: no rescue");
            Check(w.refZ == 40.f && !w.offGround, "... and the landing is the last valid position");
        }
        {
            FallWatch w;
            uint32_t t = 0;
            ObserveFall(w, look(10.f, 10.f, 100.f, true), t);
            bool any = false;
            float z = 100.f;
            for (int i = 0; i < 30; ++i)
                any = ObserveFall(w, look(10.f, 10.f, z -= 8.f, false, /*exempt*/ true), t += 2000) || any;
            Check(!any, "sinking in deep water, on an elevator or in the module's own jump: exempt");
        }
        {
            FallWatch w;
            uint32_t t = 0;
            ObserveFall(w, look(10.f, 10.f, 100.f, true), t);
            bool any = false;
            float z = 100.f;
            for (int i = 0; i < 12; ++i)
                any = ObserveFall(w, look(10.f, 10.f, z -= 8.f, false, false, /*combat*/ true), t += 2000) || any;
            Check(!any, "in a fight a fall of 90 yards is a knockback or a ledge: no rescue yet");
            for (int i = 0; i < 12; ++i)
                any = ObserveFall(w, look(10.f, 10.f, z -= 8.f, false, false, true), t += 2000) || any;
            Check(any, "... but 170 yards below the last valid position it is a fall through the world");
        }
        {
            FallWatch w;
            uint32_t t = 0;
            ObserveFall(w, look(10.f, 10.f, 100.f, true), t);
            FallLook dead = look(10.f, 10.f, -300.f, false);
            dead.alive = false;
            Check(!ObserveFall(w, dead, t += 20000) && !w.refValid, "a dead bot is not rescued and forgets its spot");
        }

        // A teleport is not a fall, and resets the reference: a bot brought to the leader far below a
        // spot it stood on earlier is grounded where it was put.
        {
            FallWatch w;
            uint32_t t = 0;
            ObserveFall(w, look(500.f, 600.f, 777.f, true), t);
            ObserveFall(w, look(540.f, 540.f, 290.f, true), t += 2000);
            Check(w.refValid && w.refZ == 290.f, "brought down by the leader: the new spot is its valid one");
            bool any = false;
            for (int i = 0; i < 10; ++i)
                any = ObserveFall(w, look(540.f, 540.f, 290.f, true), t += 2000) || any;
            Check(!any && !w.offGround, "... no fall measured against the old floor");
        }
        {
            FallWatch w;
            uint32_t t = 0;
            ObserveFall(w, look(500.f, 600.f, 777.f, true), t);
            // placed under the floor by a teleport: never grounded, 200 yards below where it stood
            Check(!ObserveFall(w, look(500.f, 700.f, 570.f, false), t += 2000), "placed off the ground: the clock starts");
            bool any = false;
            for (int i = 0; i < 6; ++i)
                any = ObserveFall(w, look(500.f, 700.f, 570.f, false), t += 2000) || any;
            Check(!any, "... nothing known of a floor: no rescue without a descent");
        }
        {
            FallWatch w;
            uint32_t t = 0;
            ObserveFall(w, look(500.f, 600.f, 777.f, true), t);
            bool any = false;
            for (int i = 0; i < 8; ++i)  // a gap of the guard pass (a paused session) in between
                any = ObserveFall(w, look(500.f, 600.f, 777.f - 40.f * (i + 1), false), t += (i == 3 ? 30000 : 1000)) || any;
            Check(!any, "looks far apart do not describe one fall");
        }
        {
            FallWatch w;
            uint32_t t = 0;
            ObserveFall(w, look(500.f, 600.f, 777.f, true), t);
            FallLook below = look(500.f, 600.f, 400.f, false);
            ObserveFall(w, below, t += 2000);
            below.z = 399.f;
            Check(!ObserveFall(w, below, t += 2000), "the clock must run its time first");
            bool due = false;
            for (int i = 0; i < 6; ++i)
                due = ObserveFall(w, below, t += 2000) || due;
            Check(due, "377 yards below the last valid position and off the ground long enough: rescue");
        }

        // Where it is put back.
        Check(DecideFallTarget(false, true, true, true, 0) == FallTarget::Leader, "a member next to the leader on the ground");
        Check(DecideFallTarget(false, false, true, true, 0) == FallTarget::LastValid, "the leader fell too: its own last spot");
        Check(DecideFallTarget(true, false, true, true, 0) == FallTarget::LastValid, "the leader to its last valid position");
        Check(DecideFallTarget(true, false, false, true, 0) == FallTarget::Entrance, "no spot known: the entrance");
        Check(DecideFallTarget(true, false, true, true, 1) == FallTarget::Entrance, "fell again after a rescue: the entrance");
        Check(DecideFallTarget(false, true, true, true, 2) == FallTarget::Leader, "a member is still brought to a leader that stands");
        Check(DecideFallTarget(true, false, true, true, kFallMaxRescues) == FallTarget::GiveUp, "bounded");
        Check(DecideFallTarget(true, false, false, false, 0) == FallTarget::GiveUp, "nowhere to go");
        {
            FallWatch w;
            FallRescued(w, 1000);
            FallRescued(w, 2000);
            FallLook o = look(1.f, 1.f, 1.f, true);
            ObserveFall(w, o, 2000 + kFallRetryWindowMs + 1);
            Check(w.rescues == 0, "the count of rescues ends with its window");
        }
    }

    void TestSpawnSpots()
    {
        Check(NextSpawnSpot(0, 0, 4), "nothing at the first of four points: go on");
        Check(!NextSpawnSpot(1, 0, 4), "found there (alive or a corpse): stay");
        Check(!NextSpawnSpot(0, 3, 4), "the last point: no further point, the normal timeout applies");
        Check(!NextSpawnSpot(0, 0, 0), "a single-spawn boss has no points to walk");
        Check(SkipAbsentOptional(true, true, false), "an optional rare that did not spawn is skipped at once");
        Check(!SkipAbsentOptional(true, true, true), "alive somewhere in the instance: go for it");
        Check(!SkipAbsentOptional(false, true, false), "a boss is never skipped this way");
        Check(!SkipAbsentOptional(true, false, false), "spawn points unknown (a trash entry): the normal walk");

        // The chosen spot is kept while it has a live unit.
        Check(ChooseSpawnSpot(0, {true, true, true}, {10.f, 62.f, 65.f}) == 0, "current live: stay");
        Check(ChooseSpawnSpot(2, {true, true, true}, {10.f, 62.f, 5.f}) == 2, "current live: stay even when another is nearer");
        {
            // Two live spots far apart: repeated choices never toggle, whatever the distances do.
            std::vector<bool> const live{true, false, true};
            size_t cur = 0;
            bool toggled = false;
            for (float d = 0.f; d < 100.f; d += 7.f)
            {
                size_t const next = ChooseSpawnSpot(cur, live, {60.f + d, 5.f, 62.f - d});
                toggled = toggled || next != cur;
                cur = next;
            }
            Check(!toggled && cur == 0, "two live spots: no toggling between them");
            cur = 2;
            for (float d = 0.f; d < 100.f; d += 7.f)
                cur = ChooseSpawnSpot(cur, live, {10.f, 5.f, 200.f - d});
            Check(cur == 2, "two live spots: starting on the second, it stays there");
        }
        Check(ChooseSpawnSpot(0, {false, true, true}, {5.f, 40.f, 30.f}) == 2, "current dead: the nearest live spot");
        Check(ChooseSpawnSpot(1, {true, false, true}, {20.f, 1.f, 20.f}) == 0, "current dead, tie: the lower index");
        Check(ChooseSpawnSpot(2, {true, false, false}, {70.f, 1.f, 1.f}) == 0, "the only live spot is taken");
        Check(ChooseSpawnSpot(1, {false, false, false}, {1.f, 2.f, 3.f}) == 1, "none live: unchanged");
        Check(ChooseSpawnSpot(0, {}, {}) == 0, "no spots: unchanged");
        Check(ChooseSpawnSpot(5, {false, true}, {1.f, 2.f}) == 1, "current out of range: the nearest live spot");
        Check(ChooseSpawnSpot(5, {false, false}, {1.f, 2.f}) == 5, "current out of range, none live: unchanged");
    }

    void TestRouteWaypointFallback()
    {
        Check(!RouteWaypointFallbackUsable(20.0f), "the stop the walk just came from is not a fallback");
        Check(RouteWaypointFallbackUsable(120.0f), "an earlier stop far away (after a wipe) is");
        Check(!PartialWaypointRepeats(true, false, 0.0f), "a first cut path to an earlier stop is walked");
        Check(PartialWaypointRepeats(true, true, 3.0f), "the same cut end again for the step is passed over");
        Check(!PartialWaypointRepeats(true, true, kPartialWaypointSameYd + 1.0f), "another cut end is walked");
        Check(!PartialWaypointRepeats(false, true, 0.0f), "a whole path to the stop is always walked");
    }

    // Step walk limit: consecutive walk ticks add up, a gap (fight, wait, pause) does not; an
    // oscillation of 16 s walks every 18 s reaches 600 s in ~11 minutes.
    // Only "on" strategies the class can create are owned (warriors have no "cc").
    void TestStepWalkAndAvailability()
    {
        uint32_t ms = 0;
        for (int i = 0; i < 8; ++i)
            ms = AdvanceStepWalkClock(ms, 2000);
        Check(ms == 16000, "consecutive 2 s ticks add up");
        Check(AdvanceStepWalkClock(ms, 20000) == 16000, "a 20 s gap is not walking");
        uint32_t cycle = 0;
        int cycles = 0;
        while (cycle < 600000)
        {
            for (int i = 0; i < 8; ++i)
                cycle = AdvanceStepWalkClock(cycle, 2000);
            cycle = AdvanceStepWalkClock(cycle, 2000);  // the 2 s WaitingReady blip is still a tick
            ++cycles;
        }
        Check(cycles * 18 < 12 * 60, "oscillation reaches the limit within 12 minutes");

        auto warrior = [](char const* n) { return std::string(n) != "cc"; };
        std::vector<OwnedStrategy> const own = AvailableStrategies(FollowerCombatStrategies(), warrior);
        Check(own.empty(), "warrior: no cc to own -> nothing to repair in combat");
        Check(StrategyDelta(AvailableStrategies(LeaderCombatStrategies(), warrior),
                            [](char const* n) { return std::string(n) == "dungeon lead" || std::string(n) == "mark rti"; })
                  .empty(),
              "warrior leader with dungeon lead + mark rti -> stable, no +cc every pass");
        std::vector<OwnedStrategy> const offStays = AvailableStrategies(FollowerNonCombatStrategies(), [](char const*) { return false; });
        Check(offStays.size() == FollowerNonCombatStrategies().size() - 2, "off entries always apply; only 'on' ones filtered");
    }

    void TestInteraction()
    {
        uint32_t const timeout = 120000;
        using S = InteractionState;
        Check(DecideInteraction(I(S::Resolving, 0, true, true), timeout) == S::Complete, "door already open -> complete");
        Check(DecideInteraction(I(S::Resolving, 0, true, false), timeout) == S::WaitingPrerequisite,
              "closed, nothing we can do -> wait for its event/key");
        Check(DecideInteraction(I(S::WaitingPrerequisite, 30000, true, false), timeout) == S::WaitingPrerequisite,
              "still closed inside the window -> keep waiting");
        Check(DecideInteraction(I(S::WaitingPrerequisite, 45000, true, true), timeout) == S::Complete,
              "door opens after the boss/event -> complete (world-confirmed)");
        Check(DecideInteraction(I(S::WaitingPrerequisite, timeout, true, false), timeout) == S::Failed,
              "never opens -> failed, bounded");
        // A late-arriving key/lever must be acted on in the same round, not left waiting
        // for the door to open externally or for the whole interaction to time out.
        Check(DecideInteraction(I(S::WaitingPrerequisite, 30000, true, false, /*canAct*/ true), timeout) ==
                  S::Interacting,
              "prerequisite becomes available while waiting -> act now, same deadline/round");
        Check(DecideInteraction(I(S::Resolving, 1000, false, false), timeout) == S::Resolving,
              "target not seen yet -> keep resolving");
        Check(DecideInteraction(I(S::WaitingPrerequisite, 1000, false, false), timeout) == S::Failed,
              "interaction target vanished -> failed");
        Check(DecideInteraction(I(S::Resolving, 0, true, false, true), timeout) == S::Interacting, "actionable -> interacting");
        Check(DecideInteraction(I(S::Interacting, 500, true, false, true), timeout) == S::WaitingConfirmation,
              "acted -> wait for confirmation, not done yet");
        Check(DecideInteraction(I(S::WaitingConfirmation, 2000, true, true, true), timeout) == S::Complete,
              "world confirms -> complete");
        Check(DecideInteraction(I(S::None, 0, false, false), timeout) == S::None && !InteractionActive(S::Complete),
              "no interaction -> nothing to do");

        // the party fragments while waiting at a door - recovery time is not door time
        uint32_t ms = 0;
        ms = AdvanceInteractionClock(ms, 60000, true);    // a minute at the door
        ms = AdvanceInteractionClock(ms, 300000, false);  // five minutes of recovery elsewhere
        Check(ms == 60000 && DecideInteraction(I(S::WaitingPrerequisite, ms, true, false), timeout) ==
                                 S::WaitingPrerequisite,
              "recovery during a door wait doesn't use up the door's budget");
        ms = AdvanceInteractionClock(ms, 60000, true);
        Check(DecideInteraction(I(S::WaitingPrerequisite, ms, true, false), timeout) == S::Failed,
              "back at the door, its own time still runs out");
    }
}

namespace
{
    void TestTelemetryV2()
    {
        std::string const line = JsonLine()
                                      .Num("schema_version", int32_t(kTelemetrySchemaVersion))
                                      .Str("event_type", "pull_started")
                                      .Open("leader").Str("name", "Ae\"var").Num("x", -112.404f).Close()
                                      .Raw("payload", JsonLine().Str("detail", "a\\b\nc").Done())
                                      .Done();
        Check(line == "{\"schema_version\":2,\"event_type\":\"pull_started\",\"leader\":{\"name\":\"Ae\\\"var\","
                      "\"x\":-112.40},\"payload\":{\"detail\":\"a\\\\b\\nc\"}}",
              "v2 line: nested object, escaping, 2-decimal coordinates");
        Check(JsonEscape(std::string(1, char(1))) == "\\u0001", "control characters are escaped");
        Check(JsonLine().Raw("p", "").Done() == "{\"p\":null}", "empty raw value is null");

        PositionSampleFacts f;
        Check(ShouldSamplePosition(f), "first sample of a run is always taken");
        f.haveLast = true;
        f.x = 0.3f;
        f.msSinceLast = 10000;
        Check(!ShouldSamplePosition(f), "standing still (< 0.5 yd) emits nothing, however long");
        f.x = 3.5f;
        f.msSinceLast = 100;
        Check(ShouldSamplePosition(f), "moved >= 3 yd -> sample");
        f.x = 1.5f;
        Check(!ShouldSamplePosition(f), "moved 1.5 yd just now -> wait");
        f.msSinceLast = 3000;
        Check(ShouldSamplePosition(f), "still moving after 3 s -> sample");
        f.x = 0.f;
        f.msSinceLast = 0;
        f.stateChanged = true;
        Check(ShouldSamplePosition(f), "state change -> sample even without movement");
    }
}

void TestDropDecision()
{
    Check(LeaderUnstuckHelps(true, false), "leader off the navmesh: back to the last good spot");
    Check(LeaderUnstuckHelps(false, true), "no floor under the leader: back to the last good spot");
    Check(!LeaderUnstuckHelps(false, false), "leader on the navmesh, objective out of reach: no teleport, the step fails");
    Check(LeaderOffMesh(true, false, false), "polygon near the leader but too far: off the mesh");
    Check(LeaderOffMesh(false, true, true), "no polygon at all, and the one-yard probe fails too: off the mesh");
    Check(!LeaderOffMesh(false, true, false), "no path to an objective off the mesh, leader's own spot fine: on the mesh");
    Check(!LeaderOffMesh(false, false, false), "path found: on the mesh");
    Check(NextDropProbeOffset(false, true, 5) == 5, "probe ran out at bearing 5: the next one starts there");
    Check(NextDropProbeOffset(false, true, 0) == 0, "ran out at the objective's own bearing: start there again");
    Check(NextDropProbeOffset(true, true, 5) == 0, "a drop found: back to the objective's bearing");
    Check(NextDropProbeOffset(false, false, 7) == 0, "all bearings judged: back to the objective's bearing");
    DropFacts f;
    f.pathEndsShort = true;
    f.endGap = 30.f;
    f.edgeAboveObjective = 8.f;
    f.landingFound = true;
    f.fallHeight = 7.f;
    f.horizontal = 3.f;
    f.landingInSight = true;
    f.landingOnMesh = true;
    f.gain = 25.f;
    f.belowComplete = true;
    Check(DecideDrop(f) == DropVerdict::Drop, "a short, clear drop toward the objective is taken");
    DropFacts g = f;
    g.pathEndsShort = false;
    Check(DecideDrop(g) == DropVerdict::NotNeeded, "a path that reaches the objective needs no drop");
    g = f;
    g.edgeAboveObjective = 1.f;
    Check(DecideDrop(g) == DropVerdict::NotNeeded, "an objective not below the edge needs no drop");
    g = f;
    g.endGap = 3.f;
    Check(DecideDrop(g) == DropVerdict::NotNeeded, "a path ending next to the objective needs no drop");
    g = f;
    g.attemptsOnStep = kDropMaxAttemptsPerStep;
    Check(DecideDrop(g) == DropVerdict::OutOfAttempts, "attempts per step are bounded");
    g = f;
    g.partyMinHealthPct = 30;
    Check(DecideDrop(g) == DropVerdict::PartyHurt, "a hurt party does not drop");
    g = f;
    g.landingFound = false;
    Check(DecideDrop(g) == DropVerdict::NoLanding, "no floor below, no drop");
    g = f;
    g.fallHeight = 13.f;
    Check(DecideDrop(g) == DropVerdict::TooHigh, "a fall that would hurt a player is not taken");
    g.landingInWater = true;
    g.fallHeight = 35.f;
    Check(DecideDrop(g) == DropVerdict::Drop, "deep water takes a long fall, also with a player");
    g.fallHeight = 41.f;
    Check(DecideDrop(g) == DropVerdict::TooHigh, "but not an arbitrary one");
    g = f;
    g.fallDamageInParty = false;
    g.fallHeight = 34.f;
    Check(DecideDrop(g) == DropVerdict::Drop, "a party of bots only takes no fall damage");
    g.fallHeight = 41.f;
    Check(DecideDrop(g) == DropVerdict::TooHigh, "bounded for bots too");
    Check(DropPathEndsShort(true, false, 100.f, 0), "no path at all: the navmesh ends here");
    Check(DropPathEndsShort(false, true, 3.f, 0), "a partial path that ends where the leader stands");
    Check(!DropPathEndsShort(false, true, 20.f, 0), "a partial path that still leads on is walked");
    Check(DropPathEndsShort(false, true, 20.f, kDropNoProgressMs), "unless the walk keeps making no progress on it");
    Check(!DropPathEndsShort(false, true, 20.f, kDropNoProgressMs - 1), "a short pause in progress is not that");
    Check(DropMaxHeight(false, true) == kDropMaxHeight && DropMaxHeight(true, true) == kDropMaxHeightNoFallDamage &&
              DropMaxHeight(false, false) == kDropMaxHeightNoFallDamage,
          "the height limit: ground with fall damage, or water / bots only");
    Check(DropWaterIsDeep(2.f, false) && !DropWaterIsDeep(3.f, true) && DropWaterIsDeep(4.f, true),
          "a player needs deeper water than a bot");
    Check(DropFloorsSeparate(true, false, 50.f, 0.f), "no path back up: the floors are separate");
    Check(DropFloorsSeparate(false, true, 3.f, 30.f), "a partial path that stops below the edge: separate");
    Check(!DropFloorsSeparate(false, true, 40.f, 30.f), "a partial path that stops elsewhere may be a long link");
    Check(!DropFloorsSeparate(false, true, 3.f, 0.5f), "a partial path that reaches the edge's level is a link");
    Check(!DropFloorsSeparate(false, false, 0.f, 0.f), "a complete path is a link");
    Check(PreferDropCandidate(DropVerdict::NoLanding, DropVerdict::TooHigh), "a refusal that got further is kept");
    Check(!PreferDropCandidate(DropVerdict::Connected, DropVerdict::TooHigh), "not one that stopped earlier");
    Check(PreferDropCandidate(DropVerdict::NoGain, DropVerdict::Drop), "a drop always wins");
    Check(!PreferDropCandidate(DropVerdict::Drop, DropVerdict::NoGain), "and is never replaced");
    g = f;
    g.fallDamageInParty = false;
    g.landingInWater = true;
    g.fallHeight = 39.f;
    Check(DecideDrop(g) == DropVerdict::Drop, "bots into water within the long limit");
    g.fallHeight = 45.f;
    Check(DecideDrop(g) == DropVerdict::TooHigh, "not beyond it");
    Check(!DropPathEndsShort(false, false, 0.f, 5), "a complete path never ends short");
    // The end of the mesh: a partial path that is only the start and the destination.
    Check(PathIsStraightToDest(true, 2, 0.5f, 500.f), "a partial path of two points that ends at the destination is that shape");
    Check(!PathIsStraightToDest(false, 2, 0.f, 500.f), "a complete path is not");
    Check(PathEndsThroughRock(true, 4, 1.4f, 10.0f), "a partial path whose last piece goes straight up ends through rock");
    Check(!PathEndsThroughRock(false, 4, 1.4f, 10.0f), "a whole path does not, however steep it ends");
    Check(!PathEndsThroughRock(true, 4, 1.4f, -10.0f) && !PathEndsThroughRock(true, 4, 1.0f, 4.9f) &&
              !PathEndsThroughRock(true, 4, 8.0f, 10.0f),
          "nor one that ends downwards, with a low step or on a slope");
    {
        PocketFacts p;
        p.endsThroughRock = p.refValid = true;
        p.refDist = 13.0f;
        p.wayBack = false;
        Check(PocketRescueDue(p), "no way on and none back to the last good spot: put back");
        PocketFacts q = p;
        q.wayBack = true;
        Check(!PocketRescueDue(q), "a leader that can walk back is in no pocket");
        q = p;
        q.jumpRoute = true;
        Check(!PocketRescueDue(q), "behind an authored jump there is no way back on purpose");
        q = p;
        q.refDist = kPocketRefMaxYd + 1.0f;
        Check(!PocketRescueDue(q), "a spot far off is not where it fell from");
        q = p;
        q.refValid = false;
        Check(!PocketRescueDue(q), "nor without such a spot");
        q = p;
        q.rescues = kPocketMaxRescues;
        Check(!PocketRescueDue(q), "twice in a run at most");
    }
    Check(!PathIsStraightToDest(true, 3, 0.f, 500.f), "a partial path with a middle point follows the mesh");
    Check(!PathIsStraightToDest(true, 2, 20.f, 500.f), "a partial path that ends short of the destination is a real end");
    Check(PathIsStraightToDest(true, 2, kAirPathEndYd, 60.f), "the end counts within a yard and a half of the destination");
    Check(!PathIsStraightToDest(true, 2, kAirPathEndYd + 0.5f, 60.f), "and not beyond");
    Check(!PathIsStraightToDest(true, 2, 0.f, kAirPathMinYd), "a hop of a few yards (a ledge, a gap) is left to the drop and stuck logic");
    Check(PathIsStraightToDest(true, 2, 0.f, kAirPathMinYd + 1.f), "a longer line is judged");
    Check(!LineHangsInAir(0) && !LineHangsInAir(kAirUnsupportedSamples - 1), "a line with a floor under most of it is walked as before");
    Check(LineHangsInAir(kAirUnsupportedSamples), "a run of points with no floor below hangs in the air");
    Check(kAirDeepYd > kDropMaxHeightNoFallDamage && kAirSearchYd > kAirDeepYd, "air is deeper than any staged drop, and the floor is looked for further down");
    // a sample is air only with a floor far below it; no floor is rock
    Check(!AirSample(false, 0.f) && !AirSample(false, 1000.f), "no floor below a point is rock, not air");
    Check(!AirSample(true, 3.f) && !AirSample(true, kAirDeepYd) && AirSample(true, kAirDeepYd + 1.f), "a floor within 150 yd is a floor");
    // the rule is made only where the route has the authored jump
    Check(!AirRuleApplies(false) && AirRuleApplies(true), "every dungeon without a jump walks its lines as before");
    {
        // the lines the routes rely on run through rock (the probe finds no floor at all): Wailing Caverns
        // (-44.3, 4.3, -25.5) -> (-38, -41, -65), Underbog (220.1, -147.8, -0.5) -> Musel'ek: 10 samples without a floor
        int run = 0, longest = 0;
        for (int i = 0; i < 10; ++i)
        {
            run = AirSample(false, 0.f) ? run + 1 : 0;
            longest = std::max(longest, run);
        }
        Check(!LineHangsInAir(longest), "a line through rock is not refused");
        // the two edges of Anub'arak (the take-off, and the web above it), measured on the dungeon's model:
        // the floor under each sample of the first 40 yd of the line to Anub'arak, and the height of the line over it
        struct S { bool floor; float down; };
        S const takeoff[] = {{true, 353.8f}, {true, 350.5f}, {true, 347.3f}, {true, 344.0f}, {true, 340.7f},
                             {true, 234.3f}, {true, 226.6f}, {true, 223.2f}, {true, 223.8f}, {true, 220.2f}};
        S const web[] = {{true, 24.3f}, {true, 20.5f}, {true, 16.6f}, {true, 12.2f}, {true, 7.4f}, {true, 2.6f},
                         {true, 258.2f}, {true, 254.7f}, {true, 251.4f}, {true, 247.4f}};
        for (auto const* line : {takeoff, web})
        {
            run = longest = 0;
            for (int i = 0; i < 10; ++i)
            {
                run = AirSample(line[i].floor, line[i].down) ? run + 1 : 0;
                longest = std::max(longest, run);
            }
            Check(LineHangsInAir(longest), "a line off an edge of Anub'arak's way hangs in the air");
        }
    }
    Check(kAirProbeLenYd / kAirProbeStepYd >= kAirUnsupportedSamples, "the probe is long enough to see a run");
    Check(DecideMeshEnd(0) == MeshEndVerdict::Hold, "standing at the end of the mesh holds first");
    Check(DecideMeshEnd(kMeshEndHoldMs - 1) == MeshEndVerdict::Hold, "for a bounded time");
    Check(DecideMeshEnd(kMeshEndHoldMs) == MeshEndVerdict::GiveUp, "then the objective ends");
    Check(kMeshEndHoldMs <= 15000u, "the hold is short - far below the walk's own stuck limit");
    g = f;
    g.horizontal = 7.f;
    Check(DecideDrop(g) == DropVerdict::TooFar, "a landing far from the edge is not taken");
    g = f;
    g.landingInSight = false;
    Check(DecideDrop(g) == DropVerdict::NotInSight, "nothing solid may lie between edge and landing");
    g = f;
    g.landingOnMesh = false;
    Check(DecideDrop(g) == DropVerdict::OffMesh, "the landing must be walkable");
    g = f;
    g.gain = 5.f;
    Check(DecideDrop(g) == DropVerdict::NoGain, "a drop that does not bring the objective closer is not taken");
    g = f;
    g.connectedBack = true;
    Check(DecideDrop(g) == DropVerdict::Connected, "linked floors are walked, not jumped");
    g = f;
    g.belowComplete = false;
    Check(DecideDrop(g) == DropVerdict::BelowIncomplete, "the floor below must lead to the objective");
    Check(MemberFollowsDrop(30000, 6.f, 4.f, 0.5f), "a member at the edge follows a recent drop");
    Check(!MemberFollowsDrop(30000, 1.f, 4.f, 0.f), "a member already below does not");
    Check(!MemberFollowsDrop(30000, 6.f, 15.f, 0.f), "a member far from the edge does not");
    Check(!MemberFollowsDrop(30000, 6.f, 4.f, 8.f), "a member on another floor does not");
    Check(!MemberFollowsDrop(kDropMemberWindowMs + 1, 6.f, 4.f, 0.f), "an old drop is not followed");
}

    void TestSessionHygiene()
    {
        // a leader strategy without a session is taken off; a session's own strategies stay
        Check(DecideOrphan(false, true) == OrphanStep::StripStrategies, "leader strategy, no session -> strip it");
        Check(DecideOrphan(true, true) == OrphanStep::Keep, "leader strategy of a live session stays");
        Check(DecideOrphan(false, false) == OrphanStep::Keep, "a bot without strategy or session is left alone");
        Check(DecideOrphan(true, false) == OrphanStep::Keep, "a session whose strategy is missing is the guard's to repair");

        // stopdungeon: nothing is written for a bot without a session
        Check(DecideStopRequest(false, false) == StopRequest::Nothing, "stop of an idle bot -> nothing");
        Check(DecideStopRequest(false, true) == StopRequest::CleanOrphan, "stop of a bot with only the strategy -> clean it");
        Check(DecideStopRequest(true, true) == StopRequest::StopSession, "stop with a session -> stop it");
        Check(DecideStopRequest(true, false) == StopRequest::StopSession,
              "stop with a session whose strategy was reset -> still stop it");

        // a leader that left the world
        Check(DecideGoneLeader(false, LeadState::Travelling) == GoneLeaderStep::Nothing, "no session -> nothing to close");
        Check(DecideGoneLeader(false, LeadState::Stopping) == GoneLeaderStep::Nothing, "no session, whatever the state");
        Check(DecideGoneLeader(true, LeadState::Stopping) == GoneLeaderStep::DropOnly,
              "a stopped session is only dropped (its result is written)");
        for (LeadState s : {LeadState::Starting, LeadState::WaitingReady, LeadState::Travelling, LeadState::PrePull,
                            LeadState::Pulling, LeadState::BossPrep, LeadState::Combat, LeadState::BossCombat,
                            LeadState::PostCombat, LeadState::WipeRecovery, LeadState::Recovery, LeadState::Completing})
            Check(DecideGoneLeader(true, s) == GoneLeaderStep::CloseOut, "every other state is closed out");

        // a deferred start: the first failing fact decides, in the order the player is told
        DeferredStartFacts f;
        f.botPresent = f.masterPresent = f.hasGroup = f.inFiveMan = f.requesterMayLead = true;
        Check(DecideDeferredStart(f) == DeferredStart::Start, "all facts hold -> start");
        DeferredStartFacts g = f;
        g.botPresent = false;
        Check(DecideDeferredStart(g) == DeferredStart::BotGone, "bot gone -> dropped");
        g = f;
        g.masterPresent = false;
        Check(DecideDeferredStart(g) == DeferredStart::MasterGone, "asker gone -> dropped");
        g = f;
        g.hasGroup = false;
        Check(DecideDeferredStart(g) == DeferredStart::NoGroup, "no group -> not in a group");
        g = f;
        g.inFiveMan = false;
        Check(DecideDeferredStart(g) == DeferredStart::NotInDungeon, "not in a 5-man -> refused");
        g = f;
        g.requesterMayLead = false;
        Check(DecideDeferredStart(g) == DeferredStart::NotLeader, "asker is not the leader -> refused");
        g = DeferredStartFacts();
        Check(DecideDeferredStart(g) == DeferredStart::BotGone, "no facts -> the bot is the first thing missing");
        g = f;
        g.hasGroup = false;
        g.inFiveMan = false;
        g.requesterMayLead = false;
        Check(DecideDeferredStart(g) == DeferredStart::NoGroup, "several missing -> the first in the player's order");

        // the list of waiting requests
        Check(DecideDeferredEnqueue(0, false) == DeferredEnqueue::Queue, "empty list -> queued");
        Check(DecideDeferredEnqueue(kMaxDeferredRequests - 1, false) == DeferredEnqueue::Queue, "one place left -> queued");
        Check(DecideDeferredEnqueue(kMaxDeferredRequests, false) == DeferredEnqueue::Full, "full list -> dropped");
        Check(DecideDeferredEnqueue(1, true) == DeferredEnqueue::Duplicate, "the same request again -> duplicate");
        Check(DecideDeferredEnqueue(kMaxDeferredRequests, true) == DeferredEnqueue::Duplicate,
              "a duplicate is a duplicate on a full list too");

        // duplicates: the last waiting request of the same bot decides
        std::vector<DeferredKey> waiting;
        DeferredKey const startA{0, 1}, stopA{1, 1}, startB{0, 2};
        Check(!IsDuplicateRequest(waiting, startA), "nothing waiting -> not a duplicate");
        waiting.push_back(startA);
        Check(IsDuplicateRequest(waiting, startA), "start after start of the same bot -> duplicate");
        Check(!IsDuplicateRequest(waiting, stopA), "stop after start -> a different request");
        Check(!IsDuplicateRequest(waiting, startB), "start of another bot -> not a duplicate");
        waiting.push_back(stopA);
        Check(!IsDuplicateRequest(waiting, startA), "start, stop, start -> the last start is not swallowed");
        Check(IsDuplicateRequest(waiting, stopA), "start, stop, stop -> the second stop is a duplicate");
        waiting.push_back(startA);
        Check(IsDuplicateRequest(waiting, startA), "start, stop, start, start -> the fourth is a duplicate");
        waiting.push_back(startB);
        Check(IsDuplicateRequest(waiting, startA), "another bot's request between does not matter");
        Check(!IsDuplicateRequest(waiting, stopA), "stop after start (with another bot between) -> new");

        // a request whose bot is out of the world waits, for a bounded time
        DeliveryFacts d;
        d.connected = d.inWorld = d.hasAi = true;
        Check(DecideDelivery(d) == Delivery::Run, "bot in the world -> run");
        d.inWorld = false;
        d.waitedMs = 0;
        Check(DecideDelivery(d) == Delivery::Retry, "bot mid-teleport -> try again");
        d.waitedMs = kDeferredWaitMs - 1;
        Check(DecideDelivery(d) == Delivery::Retry, "still inside the wait -> try again");
        d.waitedMs = kDeferredWaitMs;
        Check(DecideDelivery(d) == Delivery::GiveUp, "out of the world past the limit -> give up and tell");
        d.connected = false;
        Check(DecideDelivery(d) == Delivery::Gone, "logged out -> gone, whatever the wait");
        d.connected = true;
        d.inWorld = true;
        d.hasAi = false;
        Check(DecideDelivery(d) == Delivery::Gone, "not a bot -> gone");

        // the orphan strips name only what a session adds, and each of it is on the session's own lists
        auto onList = [](std::vector<OwnedStrategy> const& list, char const* name)
        {
            for (OwnedStrategy const& o : list)
                if (o.on && std::string(o.name) == name)
                    return true;
            return false;
        };
        for (OwnedStrategy const& o : OrphanNonCombatStrips())
            Check(!o.on && onList(WithPetHold(WithCcOpen(LeaderNonCombatStrategies(), true), true), o.name), "non-combat strip is something the leader session adds");
        for (OwnedStrategy const& o : OrphanCombatStrips())
            Check(!o.on && onList(WithPetHold(WithInterrupts(WithCcHold(WithCcOpen(LeaderCombatStrategies(), true), true), true), true), o.name), "combat strip is something the leader session adds");
        for (OwnedStrategy const& o : OrphanDeadStrips())
            Check(!o.on && onList(DeadStrategies(), o.name), "dead strip is something the session adds");
        auto hasOnly = [](std::vector<std::string> names)
        {
            return [names](char const* n) { return std::find(names.begin(), names.end(), n) != names.end(); };
        };
        Check(StrategyDelta(OrphanNonCombatStrips(), hasOnly({"dungeon lead", "dungeon lead pull", "loot"})) == "-dungeon lead,-dungeon lead pull",
              "orphan non-combat: the leader strategy and its pulls go, the owner's others stay");
        Check(StrategyDelta(OrphanCombatStrips(), hasOnly({"dungeon lead", "cc", "mark rti"})) == "-dungeon lead,-mark rti",
              "orphan combat: cc (stock) stays");
        Check(StrategyDelta(OrphanNonCombatStrips(), hasOnly({"follow"})).empty(), "nothing of the session -> nothing to remove");
        Check(StrategyDelta(OrphanCombatStrips(), hasOnly({"dungeon lead cc", "dungeon lead cc hold", "dungeon lead interrupt", "cc"})) ==
                  "-dungeon lead cc,-dungeon lead cc hold,-dungeon lead interrupt",
              "the crowd control, hold and interrupt strategies of a session are taken off a bot that has none");
        Check(StrategyDelta(OrphanNonCombatStrips(), hasOnly({"dungeon lead cc"})) == "-dungeon lead cc", "... and the non-combat one");

        // once per tick: the first answer of a tick is the answer of every later question in it
        TickMemo memo;
        Check(!MemoHolds(memo, 1000), "no answer yet -> evaluate");
        MemoRemember(memo, 1000, true);
        Check(MemoHolds(memo, 1000) && memo.verdict, "same tick -> the first (true) answer, no evaluation");
        Check(!MemoHolds(memo, 1050), "next tick -> evaluate again");
        MemoRemember(memo, 1050, false);
        Check(MemoHolds(memo, 1050) && !memo.verdict, "a false answer is kept as well");
        Check(!MemoHolds(memo, 1000), "an earlier tick is not the current one");
        Check(!MemoHolds(TickMemo(), 0), "a fresh memo holds nothing, tick 0 included");
    }

// ---- an enemy that holds a fight and cannot be hurt ----

namespace
{
    constexpr uint32_t kMs = 1000;

    StuckEnemySample Idle(bool unreachable)
    {
        StuckEnemySample s;
        s.health = s.maxHealth = 3000;
        s.unreachable = unreachable;
        s.nearestPartyYd = 4.0f;
        return s;
    }

    StuckUnitInput Unit(uint64_t id, StuckEnemySample const& s, bool required = false, bool belongs = false)
    {
        StuckUnitInput u;
        u.id = id;
        u.sample = s;
        u.required = required;
        u.belongsToStep = belongs;
        return u;
    }

    // The session's passes over one fight: the trackers, and every decision with the time it was made.
    struct StuckSim
    {
        std::vector<StuckEnemyTracker> trackers;
        std::vector<std::pair<uint32_t, StuckDecision>> log;
        std::vector<uint64_t> leftOut;  // units the session left out of its combat rule: no longer in the scan

        std::vector<StuckDecision> Pass(uint32_t now, std::vector<StuckUnitInput> units, uint32_t msSinceKill,
                                        uint32_t step = 0)
        {
            StuckPassInput in;
            in.now = now;
            in.fightWatched = true;
            in.msSinceKill = msSinceKill;
            in.stepIndex = step;
            for (StuckUnitInput const& u : units)
                if (std::find(leftOut.begin(), leftOut.end(), u.id) == leftOut.end())
                    in.units.push_back(u);
            std::vector<StuckDecision> d = StuckPass(trackers, in);
            for (StuckDecision const& x : d)
            {
                log.emplace_back(now, x);
                if (x.action == StuckAction::Quarantine)
                    leftOut.push_back(x.id);
            }
            return d;
        }
        size_t Count(StuckAction a) const
        {
            size_t n = 0;
            for (auto const& p : log)
                if (p.second.action == a)
                    ++n;
            return n;
        }
        bool Has(StuckAction a) const { return Count(a) > 0; }
        uint32_t When(StuckAction a, size_t nth = 0) const
        {
            for (auto const& p : log)
                if (p.second.action == a && nth-- == 0)
                    return p.first;
            return 0;
        }
    };
}

void TestPickupEvidence()
{
    std::printf("held pickups and death evidence\n");
    {
        // an unbounded chase: a mob beating a member or running for help is followed
        // anywhere, anything else only within the leash radius
        LeashFacts f;
        f.anchorSet = f.inCombat = f.hasTarget = true;
        f.targetDistFromAnchor = 70.0f;
        Check(!UnboundedChaseFollows(f, false, 30.0f), "a stand-off mob far out was not followed");
        Check(UnboundedChaseFollows(f, true, 30.0f), "a mob running for help was");
        f.targetAttackingParty = true;
        Check(UnboundedChaseFollows(f, false, 30.0f), "a mob beating a member was, wherever it stood");
        f.targetAttackingParty = false;
        f.targetDistFromAnchor = 25.0f;
        Check(UnboundedChaseFollows(f, false, 30.0f), "inside the leash radius it was");
        f.anchorSet = false;
        f.targetDistFromAnchor = 99.0f;
        Check(UnboundedChaseFollows(f, false, 30.0f), "without an anchor everything was");
    }
    {
        HoldLedger l;
        uint32_t const t0 = 1000;
        Check(l.Note(11, 100, "Enforcer", 5, "Healer", 3, t0), "the first refusal of a unit in a fight is announced");
        Check(!l.Note(11, 100, "Enforcer", 5, "Healer", 3, t0 + 50) && !l.Note(11, 100, "Enforcer", 5, "Healer", 3, t0 + 100),
              "its repeats are not");
        Check(l.Note(12, 100, "Enforcer", 5, "Healer", 3, t0 + 100), "another unit is");
        Check(l.Size() == 2, "two holds are kept");
        HoldLedger other;
        other.Note(11, 100, "Enforcer", 5, "Healer", 3, t0);
        Check(other.Note(11, 100, "Enforcer", 5, "Healer", 4, t0 + 10), "the same unit in another fight is announced again");

        // not due while it goes on, and not before the victim's fate was followed
        Check(l.TakeDue(t0 + 5000, 3, true).empty(), "a short hold in an open fight is not reported yet");
        l.Note(11, 100, "Enforcer", 5, "Healer", 3, t0 + 29000);
        l.NoteMemberDeath(5, t0 + 12000);
        l.NoteMemberDeath(5, t0 + 20000);
        auto first = l.TakeDue(t0 + 31000, 3, true);
        Check(first.size() == 1 && first[0].first.unitId == 12 && first[0].second == HoldReportWhy::Quiet,
              "the hold quiet for 4 s and 30 s old is reported, the one refused 2 s ago is not over");
        auto due = l.TakeDue(t0 + 36000, 3, true);
        Check(due.size() == 1 && due[0].first.unitId == 11 && due[0].second == HoldReportWhy::Quiet,
              "the other one 7 s later");
        Check(!due.empty() && due[0].first.victimDiedAfterMs == 12000,
              "the victim's death is kept from the hold's first refusal (12 s in), the later mention does not change it");
        Check(!due.empty() && due[0].first.refusals == 4 && due[0].first.lastMs == t0 + 29000,
              "refusals and the last one are kept");
        Check(l.TakeDue(t0 + 40000, 3, true).empty(), "each hold is reported once");
        Check(!l.Note(11, 100, "Enforcer", 5, "Healer", 3, t0 + 41000),
              "a hold that starts again after its report is not announced again");
        // the fight is over: what is left is reported, and the reported ones of earlier fights are dropped
        l.Note(13, 100, "Cultist", 0, "", 4, t0 + 50000);
        auto over = l.TakeDue(t0 + 51000, 4, false);
        Check(over.size() == 1 && over[0].second == HoldReportWhy::FightOver && over[0].first.fightId == 4,
              "a closed fight reports its holds whatever their age");
        Check(l.Size() == 1, "the reported holds of the earlier fight are gone");
    }
    {
        HoldLedger l;
        l.Note(1, 1, "a", 0, "", 1, 0);
        l.NoteMemberDeath(0, 1000);
        auto due = l.TakeDue(100000, 1, true);
        Check(due.size() == 1 && due[0].second == HoldReportWhy::MaxAge, "a hold refused to the end is reported at the maximum age");
        Check(!due.empty() && due[0].first.victimDiedAfterMs == -1, "a hold about no member has no victim fate");
        HeldPickup h;
        h.fightId = 2;
        h.firstMs = 0xFFFFFF00u;
        h.lastMs = 0xFFFFFF00u;
        Check(HoldDue(h, 0xFFFFFF00u + 31000u, 2, true) == HoldReportWhy::Quiet, "the clock wraps");
        h.reported = true;
        Check(HoldDue(h, 0xFFFFFF00u + 31000u, 3, false) == HoldReportWhy::None, "a reported hold is never due again");
        {
            // refusals booked under a fight number that is only a guess (one above the current, which is
            // closed): announced once over many passes, reported when the fight opens or at the maximum age
            HoldLedger g;
            uint32_t announced = 0, reports = 0;
            for (uint32_t pass = 0; pass < 5; ++pass)
            {
                uint32_t const t = 1000 + pass * 2000;
                announced += g.Note(7, 1, "u", 3, "m", 4, t) ? 1 : 0;
                reports += uint32_t(g.TakeDue(t + 100, 3, false).size());
            }
            Check(announced == 1 && reports == 0, "a guessed fight number: one announcement, no report while it waits");
            Check(g.Size() == 1, "the hold is kept");
            Check(g.TakeDue(20000, 4, true).empty(), "its fight opens: not due yet");
            auto fo = g.TakeDue(30000, 4, false);
            Check(fo.size() == 1 && fo[0].second == HoldReportWhy::FightOver, "and over: reported");

            HoldLedger m;
            m.Note(7, 1, "u", 0, "", 4, 0);
            Check(m.TakeDue(kHoldMaxAgeMs - 1, 3, false).empty(), "a guessed hold is not due before the maximum age");
            auto mx = m.TakeDue(kHoldMaxAgeMs, 3, false);
            Check(mx.size() == 1 && mx[0].second == HoldReportWhy::MaxAge, "at the maximum age it is");
            Check(!m.Note(7, 1, "u", 0, "", 4, kHoldMaxAgeMs + 10) && m.TakeDue(kHoldMaxAgeMs + 20, 3, false).empty(),
                  "reported, it is kept and not announced again");
            m.TakeDue(2 * kHoldMaxAgeMs + 1, 3, false);
            Check(m.Size() == 0, "after twice the maximum age a reported guess is dropped");
        }
        HoldLedger full;
        for (uint64_t i = 1; i <= kHoldLedgerCap; ++i)
            Check(full.Note(i, 1, "u", 0, "", 1, 0), "the ledger takes units up to its cap");
        Check(!full.Note(999, 1, "u", 0, "", 1, 0) && full.Size() == kHoldLedgerCap, "a unit beyond the cap is dropped");
        Check(!full.Note(1, 1, "u", 0, "", 1, 10), "a unit it knows is still counted, not announced");
    }
    {
        HealthRing r;
        Check(r.Recent(0, kHealthWindowMs).empty(), "nothing sampled: nothing to report");
        Check(r.Push(1000, 100.0f) && !r.Push(1500, 90.0f), "samples closer than the minimum are skipped");
        Check(r.Push(3000, 80.0f) && r.Push(5000, 55.4f) && r.Push(7000, 130.0f) && r.Push(9000, -4.0f),
              "a sample every pass is taken");
        auto s = r.Recent(10000, kHealthWindowMs);
        Check(s.size() == 5 && s[0].ts == 1000 && s[0].pct == 100 && s[2].pct == 55 && s[3].pct == 100 && s[4].pct == 0,
              "oldest first, truncated, held to 0-100");
        auto recent = r.Recent(10000, 4000);
        Check(recent.size() == 2 && recent[0].ts == 7000, "only the window");
        for (uint32_t t = 11000; t < 11000 + 12 * 2000; t += 2000)
            r.Push(t, 50.0f);
        s = r.Recent(40000, 60000);
        Check(s.size() == kHealthRingSize, "the ring holds its size and drops the oldest");
        Check(s.front().ts == 11000 + 4 * 2000 && s.back().ts == 11000 + 11 * 2000, "the newest samples stay");
        HealthRing w;
        w.Push(0xFFFFFFF0u, 70.0f);
        w.Push(0xFFFFFFF0u + 2000u, 60.0f);
        Check(w.Recent(0xFFFFFFF0u + 3000u, kHealthWindowMs).size() == 2, "the clock wraps here too");
        w.Clear();
        Check(w.Recent(5, kHealthWindowMs).empty(), "cleared");
    }
    {
        std::vector<DeathUnit> u;
        for (int i = 0; i < 5; ++i)
        {
            DeathUnit d;
            d.id = uint64_t(i + 1);
            d.beating = i >= 3;
            u.push_back(d);
        }
        auto c = CapDeathUnits(u, 4);
        Check(c.size() == 4 && c[0].id == 4 && c[1].id == 5 && c[2].id == 1 && c[3].id == 2,
              "units beating the member come first, the rest in order, capped");
        Check(CapDeathUnits(u).size() == 5 && CapDeathUnits({}).empty(), "under the cap all stay; none is none");
    }
}

void TestFightVitals()
{
    std::printf("fight vitals\n");
    {
        FightVitals v = SummarizeFightVitals({});
        Check(v.lowestHealthPct == -1 && v.healerManaPct == -1 && v.otherManaPct == -1, "nobody: all unknown");
    }
    {
        // warrior tank, priest healer, mage, rogue (no mana pool), dead warrior
        std::vector<VitalsFact> m = {{true, false, false, 100.0f, 0.0f},
                                     {true, true, true, 88.7f, 52.4f},
                                     {true, false, true, 64.0f, 13.9f},
                                     {true, false, false, 91.0f, 0.0f},
                                     {false, false, false, 0.0f, 0.0f}};
        FightVitals v = SummarizeFightVitals(m);
        Check(v.lowestHealthPct == 64, "lowest health of the living members (the dead do not count)");
        Check(v.healerManaPct == 52, "the healer's mana");
        Check(v.otherManaPct == 13, "the lowest mana among the other mana users, not the rogue's energy");
    }
    {
        std::vector<VitalsFact> m = {{true, true, true, 100.0f, 80.0f}, {true, true, true, 90.0f, 30.0f},
                                     {true, false, false, 100.0f, 0.0f}};
        FightVitals v = SummarizeFightVitals(m);
        Check(v.healerManaPct == 30, "two healers: the lower mana");
        Check(v.otherManaPct == -1, "no other mana user: unknown");
    }
    {
        std::vector<VitalsFact> m = {{true, false, true, 120.0f, -5.0f}};
        FightVitals v = SummarizeFightVitals(m);
        Check(v.lowestHealthPct == 100 && v.otherManaPct == 0 && v.healerManaPct == -1, "values are held to 0-100");
    }
    Check(SinceWipeMs(0, 0, 5000) == -1, "no wipe yet: -1");
    Check(SinceWipeMs(2, 1000, 61000) == 60000, "ms since the last wipe");
    Check(SinceWipeMs(1, 0xFFFFFF00u, 0x100u) == 0x200, "the clock wrapping does not turn it negative");
    Check(BossLowWater(-1.0f, 80.0f) == 80.0f, "first sight is the low water");
    Check(BossLowWater(80.0f, 55.0f) == 55.0f && BossLowWater(55.0f, 100.0f) == 55.0f, "the low water only goes down");
}

void TestStuckEnemy()
{
    constexpr uint32_t k = kMs;

    // a unit right over or under its victim, out of its reach, is cut off; one beside it, or one that reaches, is not
    Check(StandsOverVictim(0.3f, 8.6f, false), "over its victim, a floor between them -> cut off");
    Check(StandsOverVictim(1.0f, -6.0f, false), "under its victim -> cut off");
    Check(!StandsOverVictim(0.3f, 8.6f, true), "it reaches its victim -> not cut off");
    Check(!StandsOverVictim(kOverVictimFlatYd + 0.5f, 8.6f, false), "beside its victim -> the core's flag decides");
    Check(!StandsOverVictim(0.3f, kOverVictimHeightYd, false), "a small step in height -> not cut off");

    // the tracker: any drop in health is damage, an excuse holds the clock
    {
        StuckEnemyTracker t;
        StuckEnemySample s = Idle(false);
        ObserveStuckEnemy(t, 10 * k, s);
        Check(StuckNoDamageMs(t, 10 * k) == 0, "a unit just seen has no idle time");
        ObserveStuckEnemy(t, 40 * k, s);
        Check(StuckNoDamageMs(t, 40 * k) == 30 * k, "untouched: the clock runs");
        s.health = 2999;
        ObserveStuckEnemy(t, 50 * k, s);
        Check(StuckNoDamageMs(t, 50 * k) == 0, "a point of health is damage");
        s.health = 3000;
        ObserveStuckEnemy(t, 60 * k, s);
        Check(StuckNoDamageMs(t, 60 * k) == 10 * k, "healing is none");
        s.health = 2990;
        ObserveStuckEnemy(t, 70 * k, s);
        Check(StuckNoDamageMs(t, 70 * k) == 0, "a hit after a heal is damage, whatever its old low");
        for (uint32_t i = 0; i < 20; ++i)
        {
            s.health = i % 2 ? 3000 : 2990;
            ObserveStuckEnemy(t, 72 * k + i * 2 * k, s);
        }
        Check(StuckNoDamageMs(t, 72 * k + 38 * k) <= 2 * k, "health that goes up and down is damage on every pass it goes down");
        struct Case { void (*set)(StuckEnemySample&); StuckExcuse why; char const* what; };
        Case const cases[] = {
            {[](StuckEnemySample& x) { x.crowdControlled = true; }, StuckExcuse::CrowdControlled, "crowd controlled"},
            {[](StuckEnemySample& x) { x.fleeing = true; }, StuckExcuse::Fleeing, "running away"},
            {[](StuckEnemySample& x) { x.evading = true; }, StuckExcuse::Evading, "evading"},
            {[](StuckEnemySample& x) { x.immuneFlag = true; }, StuckExcuse::ImmuneFlag, "immune by flag"},
            {[](StuckEnemySample& x) { x.attackable = false; }, StuckExcuse::NotAttackable, "not attackable"},
            {[](StuckEnemySample& x) { x.damageImmune = true; }, StuckExcuse::DamageImmune, "immune to damage by aura"},
            {[](StuckEnemySample& x) { x.shielded = x.partyAttacking = true; }, StuckExcuse::Shielded, "shielded and swung at"},
            {[](StuckEnemySample& x) { x.partyAttacking = true; }, StuckExcuse::PartyAttacking, "swung at by the party"},
        };
        for (Case const& c : cases)
        {
            StuckEnemyTracker e;
            StuckEnemySample x = Idle(false);
            ObserveStuckEnemy(e, 0, x);
            c.set(x);
            ObserveStuckEnemy(e, 50 * k, x);
            Check(StuckNoDamageMs(e, 50 * k) == 0 && e.excuse == c.why, c.what);
            x = Idle(false);
            ObserveStuckEnemy(e, 62 * k, x);
            Check(StuckNoDamageMs(e, 62 * k) == 12 * k && e.excuse == StuckExcuse::None,
                  "excused time does not count, the clock starts over after it");
        }
        {
            // a caster that shields itself while nobody strikes it: its clock runs
            StuckEnemyTracker e;
            StuckEnemySample x = Idle(false);
            x.shielded = true;
            for (uint32_t i = 0; i <= 60; ++i)
                ObserveStuckEnemy(e, i * 2 * k, x);
            Check(StuckNoDamageMs(e, 120 * k) == 120 * k && e.excuse == StuckExcuse::None, "a shield that nobody strikes excuses nothing");
            x.partyAttacking = true;
            ObserveStuckEnemy(e, 122 * k, x);
            Check(StuckNoDamageMs(e, 122 * k) == 0 && e.excuse == StuckExcuse::Shielded, "struck, the shield is the reason");
            x.partyAttacking = false;
            ObserveStuckEnemy(e, 130 * k, x);
            Check(e.excuse == StuckExcuse::Shielded, "a gap between two casts is none");
            ObserveStuckEnemy(e, 140 * k, x);
            Check(StuckNoDamageMs(e, 140 * k) == 10 * k && e.excuse == StuckExcuse::None, "left alone again, the clock runs again");
        }
        StuckEnemySample swung = Idle(true);
        swung.partyAttacking = true;
        Check(!StuckExcused(swung), "swinging at a unit the core lets no hit through is no excuse");
    }

    // the unreachable flag: the core drops it for a tick whenever it retries
    {
        StuckEnemyTracker t;
        StuckEnemySample s = Idle(true);
        ObserveStuckEnemy(t, 0, s);
        ObserveStuckEnemy(t, 10 * k, s);
        Check(StuckUnreachableFor(t, 10 * k) == 10 * k, "unreachable for ten seconds");
        s.unreachable = false;
        ObserveStuckEnemy(t, 12 * k, s);
        Check(StuckUnreachableFor(t, 12 * k) == 12 * k, "a dropped flag for a tick does not end it");
        s.unreachable = true;
        ObserveStuckEnemy(t, 14 * k, s);
        Check(StuckUnreachableFor(t, 14 * k) == 14 * k, "and when it is back the time went on");
        s.unreachable = false;
        ObserveStuckEnemy(t, 20 * k, s);
        Check(StuckUnreachableFor(t, 20 * k) == 20 * k, "within the gap it still counts");
        ObserveStuckEnemy(t, 40 * k, s);
        Check(StuckUnreachableFor(t, 40 * k) == 0, "a flag gone for longer than the gap ends it");
        s.unreachable = true;
        ObserveStuckEnemy(t, 42 * k, s);
        Check(StuckUnreachableFor(t, 42 * k) == 0, "and a new episode starts at zero");
    }

    // the party closing in
    {
        StuckEnemyTracker t;
        StuckEnemySample s = Idle(false);
        s.nearestPartyYd = 30.0f;
        ObserveStuckEnemy(t, 0, s);
        Check(!StuckPartyClosing(t, 0), "not closing at the first sight");
        s.nearestPartyYd = 29.0f;
        ObserveStuckEnemy(t, 2 * k, s);
        Check(!StuckPartyClosing(t, 2 * k), "a yard is not closing in");
        s.nearestPartyYd = 20.0f;
        ObserveStuckEnemy(t, 4 * k, s);
        Check(StuckPartyClosing(t, 4 * k), "nine yards closer is");
        Check(StuckPartyClosing(t, 20 * k), "and it counts for a while");
        Check(!StuckPartyClosing(t, 4 * k + kStuckClosingMs), "then it does not");
    }

    // the verdict
    {
        StuckEnemyFacts f;
        f.fightWatched = f.partyInFight = true;
        f.msSinceKill = 30 * k;
        f.msNoDamage = 50 * k;
        f.msUnreachable = 50 * k;
        f.sample = Idle(true);
        Check(EvaluateStuckEnemy(f) == StuckVerdict::Detected, "unreachable and untouched for 45 s: stuck");
        f.msNoDamage = 44 * k;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::None, "a second short");
        f.msNoDamage = 50 * k;
        f.msUnreachable = 30 * k;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::None, "unreachable only for 30 s: not yet, and 50 s without damage alone is not enough");
        f.msNoDamage = kStuckNoDamageMs;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::Detected, "two minutes without damage: stuck, reachable or not");
        f.msNoDamage = kStuckNoDamageMs - 1;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::None, "a millisecond short");
        f.msNoDamage = kStuckNoDamageMs;
        f.fightWatched = false;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::None, "a fight that is not watched (pause, the player's wait) is none");
        f.fightWatched = true;
        f.partyInFight = false;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::None, "nobody of the party holds the fight");
        f.partyInFight = true;
        f.othersActive = 1;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::None, "another enemy is still being fought");
        f.othersActive = 0;
        f.msSinceKill = kStuckLoneMs - 1;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::None, "something died a moment ago");
        f.msSinceKill = kStuckLoneMs;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::Detected, "alone for 20 s");
        f.partyClosing = true;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::None, "the party is still on its way");
        f.partyClosing = false;
        f.sample.crowdControlled = true;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::None, "crowd controlled");
        f.sample.crowdControlled = false;
        f.sample.shielded = true;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::None, "shielded");
        f.sample.shielded = false;
        f.sample.damageImmune = true;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::None, "immune to damage by aura");
        f.sample.damageImmune = false;
        f.sample.partyAttacking = true;
        f.sample.unreachable = false;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::None, "a reachable unit the party swings at that loses nothing is healed or shielded, not stuck");
        f.sample.unreachable = true;
        f.msUnreachable = kStuckUnreachableMs;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::Detected, "one the core lets no hit through is, however the party swings");
        f.sample.partyAttacking = false;
        f.sample.unreachable = false;
        f.msUnreachable = 0;
        f.sample.fleeing = true;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::None, "running away");
        f.sample.fleeing = false;
        f.sample.evading = true;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::None, "evading");
        f.sample.evading = false;
        f.sample.immuneFlag = true;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::None, "immune by flag");
        f.sample.immuneFlag = false;
        f.sample.attackable = false;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::None, "not attackable");
        f.sample.attackable = true;

        // a unit the route needs: only the core's own answer counts
        f.required = true;
        f.msNoDamage = 3600 * k;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::None, "a unit the route needs is never judged on its health, however long");
        f.sample.unreachable = true;
        f.msUnreachable = kStuckRequiredMs - 1;
        f.msNoDamage = kStuckRequiredMs;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::None, "and not before three minutes of the core saying it cannot reach");
        f.msUnreachable = kStuckRequiredMs;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::Detected, "then it is");
        f.msNoDamage = kStuckRequiredMs - 1;
        Check(EvaluateStuckEnemy(f) == StuckVerdict::None, "if it also took no damage that long");
    }

    // the ladder
    {
        StuckLadderFacts f;
        f.verdict = StuckVerdict::Detected;
        Check(DecideStuckLadder(f) == StuckAction::Detect, "stuck: the ladder starts");
        f.rung = StuckRung::Detected;
        Check(DecideStuckLadder(f) == StuckAction::Retarget, "then a new target for a unit that can be hurt");
        f.attempts = 1;
        f.rung = StuckRung::Retarget;
        f.msInRung = kStuckRetargetWaitMs - 1;
        Check(DecideStuckLadder(f) == StuckAction::None, "a try gets its 20 s");
        f.msInRung = kStuckRetargetWaitMs;
        Check(DecideStuckLadder(f) == StuckAction::Retarget, "then the second try");
        f.attempts = kStuckRetargetAttempts;
        Check(DecideStuckLadder(f) == StuckAction::Quarantine, "then the unit is left out");
        f.victimIsRealPlayer = true;
        Check(DecideStuckLadder(f) == StuckAction::None, "unless a real player is whom it fights: that is for the fight watch");
        f.victimIsRealPlayer = false;
        f.budgetLeft = false;
        Check(DecideStuckLadder(f) == StuckAction::None, "or it has been left out and come back twice: that is for the fight watch too");
        f.budgetLeft = true;
        f.damagedSinceRung = true;
        Check(DecideStuckLadder(f) == StuckAction::Clear, "a try that did damage ends it");
        f.damagedSinceRung = false;
        f.verdict = StuckVerdict::None;
        Check(DecideStuckLadder(f) == StuckAction::Clear, "so does an excuse or another enemy");
        StuckLadderFacts u;
        u.verdict = StuckVerdict::Detected;
        u.rung = StuckRung::Detected;
        u.damageImmune = true;
        Check(DecideStuckLadder(u) == StuckAction::Quarantine, "a unit the core lets no hit through is not given a new target");
        StuckLadderFacts r;
        r.verdict = StuckVerdict::Detected;
        r.rung = StuckRung::Detected;
        r.required = true;
        r.damageImmune = true;
        Check(DecideStuckLadder(r) == StuckAction::Quarantine, "a unit the route needs, of another step, that the core lets no hit through: left out");
        r.victimIsRealPlayer = true;
        Check(DecideStuckLadder(r) == StuckAction::None, "unless a real player is whom it fights");
        r.victimIsRealPlayer = false;
        r.budgetLeft = false;
        Check(DecideStuckLadder(r) == StuckAction::None, "or it was left out twice already");
        r.budgetLeft = true;
        r.damageImmune = false;
        Check(DecideStuckLadder(r) == StuckAction::None, "one that can be hurt stays with the fight watch");
        r.damageImmune = true;
        r.actOnStep = true;
        Check(DecideStuckLadder(r) == StuckAction::FailObjective, "of this step: the objective policy at once");
        r.rung = StuckRung::Failed;
        r.msInRung = kStuckRequiredMs - 1;
        Check(DecideStuckLadder(r) == StuckAction::None, "after the policy gave it another round the unit is left to it for a while");
        r.msInRung = kStuckRequiredMs;
        Check(DecideStuckLadder(r) == StuckAction::Clear, "and judged afresh after that");
        r.msInRung = 0;
        r.actOnStep = false;
        Check(DecideStuckLadder(r) == StuckAction::Clear, "or at once when the step moved on");
        StuckLadderFacts i;
        i.rung = StuckRung::Ignored;
        i.verdict = StuckVerdict::Detected;
        Check(DecideStuckLadder(i) == StuckAction::None, "a unit that is left out stays out of the ladder");
    }

    // a unit left out: when it comes back
    {
        StuckIgnoreFacts f;
        Check(DecideStuckRestore(f) == StuckRestore::None, "nothing happened");
        f.msIgnored = 3 * k;
        f.victimIsParty = true;
        Check(DecideStuckRestore(f) == StuckRestore::None, "its victim is still the one it had while the bots are being taken out of the fight");
        f.msIgnored = kStuckRestoreGraceMs;
        Check(DecideStuckRestore(f) == StuckRestore::Victim, "after that a party member as its victim brings it back");
        f.victimIsParty = false;
        f.unitDamaged = true;
        f.msIgnored = 0;
        Check(DecideStuckRestore(f) == StuckRestore::Damaged, "the party hurting it brings it back at once");
        f.unitDamaged = false;
        f.victimHarmed = true;
        Check(DecideStuckRestore(f) == StuckRestore::Harmed, "so does harm to the one it fought");
        f.victimHarmed = false;
        f.movedYd = 30.0f;
        f.damageImmune = true;
        Check(DecideStuckRestore(f) == StuckRestore::None, "a unit that cannot reach anybody stays out, wherever it stands");
        f.damageImmune = false;
        Check(DecideStuckRestore(f) == StuckRestore::Moved, "one that moves away from where it was left is after somebody");
        f.movedYd = kStuckIgnoreChaseYd - 0.1f;
        Check(DecideStuckRestore(f) == StuckRestore::None, "a few yards of shuffling is not");
        f.msIgnored = kStuckIgnoreMaxMs;
        Check(DecideStuckRestore(f) == StuckRestore::Time, "ten minutes");

        std::vector<StuckIgnoreEntry> v;
        Check(!StuckIgnored(v, 5), "nobody is left out at first");
        v.emplace_back();
        v.back().id = 5;
        Check(!StuckIgnored(v, 5), "an entry that is not active does not count");
        v.back().active = true;
        Check(StuckIgnored(v, 5) && !StuckIgnored(v, 6), "only the unit itself");
        Check(FindStuckIgnore(v, 5) == &v.back() && !FindStuckIgnore(v, 6), "found by id");
        v.back().unreachableSeenTs = 100 * k;
        Check(StuckIgnoreUnreachable(v.back(), 110 * k) && !StuckIgnoreUnreachable(v.back(), 100 * k + kStuckUnreachableGapMs + 1),
              "the unreachable flag counts for the gap after it was seen");
        v.back().unreachableSeenTs = 0;
        Check(!StuckIgnoreUnreachable(v.back(), 5), "never seen is not seen");
    }

    // a lone unit at full health that nobody can hurt, after others were fought
    {
        // unreachable: two others are hurt until they die at 163 s, then nothing joins
        StuckSim a;
        for (uint32_t now = 113 * k; now < 600 * k; now += 2 * k)
        {
            std::vector<StuckUnitInput> units{Unit(1, Idle(true))};
            if (now < 163 * k)
            {
                StuckEnemySample hurt = Idle(false);
                hurt.health = 3000 - (now - 113 * k) / k * 20;
                units.push_back(Unit(2, hurt));
            }
            a.Pass(now, units, now < 163 * k ? 0 : now - 163 * k);
        }
        Check(a.Has(StuckAction::Detect) && a.When(StuckAction::Detect) >= 207 * k && a.When(StuckAction::Detect) <= 212 * k,
              "unreachable: found 45 s after the last other enemy stopped being fought");
        Check(a.When(StuckAction::Quarantine) == a.When(StuckAction::Detect) + 2 * k && !a.Has(StuckAction::Retarget),
              "it is left out at the next pass, without a new target (the core ignores every hit)");
        Check(a.log.size() == 2, "and nothing else happens");

        // the same, the core's flag dropping for one pass every ten seconds
        StuckSim b;
        for (uint32_t now = 113 * k; now < 600 * k; now += 2 * k)
        {
            std::vector<StuckUnitInput> units{Unit(1, Idle((now / k) % 10 != 0))};
            if (now < 163 * k)
            {
                StuckEnemySample hurt = Idle(false);
                hurt.health = 3000 - (now - 113 * k) / k * 20;
                units.push_back(Unit(2, hurt));
            }
            b.Pass(now, units, now < 163 * k ? 0 : now - 163 * k);
        }
        Check(b.Has(StuckAction::Detect) && b.When(StuckAction::Detect) <= 212 * k, "a flag that drops for a tick does not delay it");

        // reachable, polymorphed for a while, then nobody hurts it
        StuckSim z;
        for (uint32_t now = 810 * k; now < 1400 * k; now += 2 * k)
        {
            StuckEnemySample s = Idle(false);
            s.nearestPartyYd = 8.0f;
            s.crowdControlled = now >= 816 * k && now < 860 * k;
            std::vector<StuckUnitInput> units{Unit(1, s)};
            if (now < 887 * k)
            {
                StuckEnemySample hurt = Idle(false);
                hurt.health = 3000 - (now - 810 * k) / k * 10;
                units.push_back(Unit(2, hurt));
            }
            z.Pass(now, units, now < 887 * k ? 0 : now - 887 * k);
        }
        Check(z.Has(StuckAction::Detect) && z.When(StuckAction::Detect) >= 1006 * k && z.When(StuckAction::Detect) <= 1010 * k,
              "attackable and reachable: two minutes after the last other enemy stopped being fought");
        Check(z.Count(StuckAction::Retarget) == kStuckRetargetAttempts, "it gets its two new targets");
        Check(z.When(StuckAction::Retarget) == z.When(StuckAction::Detect) + 2 * k, "the first at the next pass");
        Check(z.Has(StuckAction::Quarantine) && z.When(StuckAction::Quarantine) >= z.When(StuckAction::Detect) + 2 * kStuckRetargetWaitMs &&
                  z.When(StuckAction::Quarantine) <= z.When(StuckAction::Detect) + 2 * kStuckRetargetWaitMs + 8 * k,
              "and is left out after the second 20 s");
        Check(z.log.size() == 4, "no other step");
    }

    // a unit of the step that is cut off, the party swinging at it all the while
    {
        auto run = [](bool canStep, uint32_t reachesAt) {
            StuckSim a;
            for (uint32_t now = 0; now < 400 * kMs; now += 2 * kMs)
            {
                // the flag drops for one pass every ten seconds
                StuckUnitInput u = Unit(1, Idle(now < reachesAt && (now / kMs) % 10 != 0), true, true);
                u.sample.partyAttacking = true;
                u.victimCanStep = canStep && u.sample.unreachable;
                if (now >= reachesAt)
                    u.sample.health = 3000 - (now - reachesAt) / kMs;
                a.Pass(now, {u}, now);
            }
            return a;
        };
        StuckSim const none = run(false, 0xFFFFFFFFu);
        Check(none.Has(StuckAction::FailObjective) && none.When(StuckAction::FailObjective) <= 190 * k,
              "a flag that drops for a pass does not let the swings restart the clock: the objective policy after three minutes");
        Check(!none.Has(StuckAction::StepTo), "a victim that cannot walk to it is not sent");
        StuckSim const step = run(true, 0xFFFFFFFFu);
        Check(step.Count(StuckAction::StepTo) == kStuckStepAttempts && step.When(StuckAction::StepTo) >= kStuckStepMs &&
                  step.When(StuckAction::StepTo) <= kStuckStepMs + 4 * k,
              "its victim walks to it after ten seconds, four times at most");
        Check(step.When(StuckAction::FailObjective) == none.When(StuckAction::FailObjective), "which delays nothing");
        StuckSim const cured = run(true, 16 * k);
        Check(cured.Count(StuckAction::StepTo) >= 1 && cured.log.size() == cured.Count(StuckAction::StepTo),
              "once it reaches its victim the fight goes on and nothing else happens");
    }
    {
        StuckEnemyTracker t;
        StuckEnemyFacts f;
        f.sample = Idle(true);
        f.msUnreachable = f.msNoDamage = kStuckStepMs;
        Check(StuckStepDue(t, f, true, 50 * k), "cut off and untouched for ten seconds: a step");
        f.othersActive = 1;
        Check(!StuckStepDue(t, f, true, 50 * k), "not while another enemy is being fought");
        f.othersActive = 0;
        f.msNoDamage = kStuckStepMs - 1;
        Check(!StuckStepDue(t, f, true, 50 * k), "not while it is being hurt");
        f.msNoDamage = kStuckStepMs;
        f.sample.crowdControlled = true;
        Check(!StuckStepDue(t, f, true, 50 * k), "not to a unit that is held");
        f.sample.crowdControlled = false;
        t.steps = 1;
        t.stepTs = 50 * k;
        Check(!StuckStepDue(t, f, true, 54 * k) && StuckStepDue(t, f, true, 55 * k), "the next one five seconds later");
        t.steps = kStuckStepAttempts;
        Check(!StuckStepDue(t, f, true, 900 * k), "and no more after the fourth");
    }

    // what must not be taken for stuck
    {
        // a unit that is hurt all the time
        StuckSim a;
        for (uint32_t now = 0; now < 900 * k; now += 2 * k)
        {
            StuckEnemySample s = Idle(false);
            s.health = 3000 - (now / k) * 3;
            a.Pass(now, {Unit(1, s)}, 40 * k);
        }
        Check(a.log.empty(), "an enemy that is being hurt is never stuck");

        // slow damage in steps (kiting, a caster at range)
        StuckSim kite;
        for (uint32_t now = 0; now < 1800 * k; now += 2 * k)
        {
            StuckEnemySample s = Idle(false);
            s.health = 3000 - (now / (30 * k)) * 5;
            kite.Pass(now, {Unit(1, s)}, 40 * k);
        }
        Check(kite.log.empty(), "slow damage in steps is damage");

        // health that goes up and down
        StuckSim osc;
        for (uint32_t now = 0; now < 900 * k; now += 2 * k)
        {
            StuckEnemySample s = Idle(false);
            s.health = (now / (2 * k)) % 2 ? 3000 : 2985;
            osc.Pass(now, {Unit(1, s)}, 40 * k);
        }
        Check(osc.log.empty(), "health that oscillates between a hit and a heal is a fight");

        // a heal and then a hit, over and over
        StuckSim healhit;
        for (uint32_t now = 0; now < 900 * k; now += 6 * k)
        {
            StuckEnemySample s = Idle(false);
            s.health = (now / (6 * k)) % 3 == 0 ? 2800 : (now / (6 * k)) % 3 == 1 ? 3000 : 2990;
            healhit.Pass(now, {Unit(1, s)}, 40 * k);
        }
        Check(healhit.log.empty(), "a heal followed by a hit is damage");

        // an enemy healer and its patient: the patient is swung at, healed back, and now and then seen a point down
        StuckSim pair;
        for (uint32_t now = 0; now < 900 * k; now += 2 * k)
        {
            StuckEnemySample patient = Idle(false);
            patient.partyAttacking = true;
            patient.health = (now / (2 * k)) % 40 == 39 ? 2990 : 3000;
            pair.Pass(now, {Unit(1, patient), Unit(2, Idle(false))}, 40 * k);
        }
        Check(pair.log.empty(), "an enemy healer and its patient hold each other: neither is stuck");

        // swings with gaps (a caster's instant spells are never a current spell) are one run of swings
        StuckSim gaps;
        for (uint32_t now = 0; now < 400 * k; now += 2 * k)
        {
            StuckEnemySample patient = Idle(false);
            patient.partyAttacking = (now / (2 * k)) % 3 == 0;  // a swing every sixth second
            gaps.Pass(now, {Unit(1, patient)}, 40 * k);
        }
        Check(gaps.Has(StuckAction::Detect) && gaps.When(StuckAction::Detect) >= kStuckSwingExcuseMs &&
                  gaps.When(StuckAction::Detect) <= kStuckSwingExcuseMs + 8 * k,
              "swings with gaps under ten seconds are one excuse of three minutes at most");
        // a pause longer than the grace starts a new one
        StuckSim pause;
        for (uint32_t now = 0; now < 500 * k; now += 2 * k)
        {
            StuckEnemySample patient = Idle(false);
            patient.partyAttacking = now < 170 * k || now >= 190 * k;
            pause.Pass(now, {Unit(1, patient)}, 40 * k);
        }
        Check(pause.When(StuckAction::Detect) >= 190 * k + kStuckSwingExcuseMs - 4 * k,
              "a pause in the swings longer than the grace starts the excuse over");

        // swung at for three minutes without losing a point: the swings excuse it no longer
        StuckSim swung;
        for (uint32_t now = 0; now < 600 * k; now += 2 * k)
        {
            StuckEnemySample patient = Idle(false);
            patient.partyAttacking = true;
            swung.Pass(now, {Unit(1, patient), Unit(2, Idle(false))}, 40 * k);
        }
        Check(swung.Has(StuckAction::Detect) && swung.When(StuckAction::Detect) >= kStuckSwingExcuseMs &&
                  swung.When(StuckAction::Detect) <= kStuckSwingExcuseMs + 2 * k,
              "a unit swung at for three minutes that loses nothing is judged then");
        uint32_t other = 0;
        for (auto const& p : swung.log)
            if (p.second.id == 2 && p.second.action == StuckAction::Detect)
                other = p.first;
        Check(other >= kStuckSwingExcuseMs && other <= kStuckSwingExcuseMs + kStuckNoDamageMs + 4 * k,
              "and the excused unit held the other one back no longer than that");

        // a shielded unit
        StuckSim shield;
        for (uint32_t now = 0; now < 900 * k; now += 2 * k)
        {
            StuckEnemySample s = Idle(false);
            s.shielded = s.partyAttacking = true;
            shield.Pass(now, {Unit(1, s)}, 40 * k);
        }
        Check(shield.log.empty(), "a unit struck behind an absorb shield is not stuck");
        StuckSim alone;
        for (uint32_t now = 0; now < 300 * k; now += 2 * k)
        {
            StuckEnemySample s = Idle(false);
            s.shielded = true;
            alone.Pass(now, {Unit(1, s)}, 40 * k);
        }
        Check(!alone.log.empty() && alone.log.front().second.action == StuckAction::Detect &&
                  alone.log.front().first >= kStuckNoDamageMs && alone.log.front().first <= kStuckNoDamageMs + kStuckLoneMs + 4 * k,
              "a shielded unit that nobody strikes is");

        // immune to damage by aura or by flag
        StuckSim imm;
        for (uint32_t now = 0; now < 900 * k; now += 2 * k)
        {
            StuckEnemySample s = Idle(false);
            s.damageImmune = (now / (100 * k)) % 2 == 0;
            s.immuneFlag = !s.damageImmune;
            imm.Pass(now, {Unit(1, s)}, 40 * k);
        }
        Check(imm.log.empty(), "an immune phase is left to the fight watch");

        // running away at low health, stopping now and then
        StuckSim run;
        for (uint32_t now = 0; now < 600 * k; now += 2 * k)
        {
            StuckEnemySample s = Idle(false);
            s.health = 300;
            s.fleeing = (now / (50 * k)) % 2 == 0;
            run.Pass(now, {Unit(1, s)}, 40 * k);
        }
        Check(run.log.empty(), "an enemy that runs away is not stuck");

        // held in crowd control for five minutes
        StuckSim cc;
        for (uint32_t now = 0; now < 300 * k; now += 2 * k)
        {
            StuckEnemySample s = Idle(false);
            s.crowdControlled = true;
            cc.Pass(now, {Unit(1, s)}, 40 * k);
        }
        Check(cc.log.empty(), "crowd controlled: no verdict");

        // the tank walks to it: thirty yards in forty seconds
        StuckSim walk;
        for (uint32_t now = 0; now < 40 * k; now += 2 * k)
        {
            StuckEnemySample s = Idle(false);
            s.nearestPartyYd = 30.0f - float(now) / k * 0.75f;
            walk.Pass(now, {Unit(1, s)}, 40 * k);
        }
        Check(walk.log.empty(), "a party on its way is not a party that cannot get there");

        // a unit that waits for its turn while others are fought for ten minutes does not start with a clock
        StuckSim turn;
        for (uint32_t now = 0; now < 1200 * k; now += 2 * k)
        {
            std::vector<StuckUnitInput> units{Unit(1, Idle(false))};
            if (now < 600 * k)
            {
                StuckEnemySample hurt = Idle(false);
                hurt.health = 3000 - now / k * 4;
                units.push_back(Unit(2, hurt));
            }
            turn.Pass(now, units, now < 600 * k ? 0 : now - 600 * k);
        }
        Check(turn.When(StuckAction::Detect) >= 600 * k + kStuckNoDamageMs - 2 * k,
              "a unit that waited its turn is judged from the moment it is the last one, not from its first sight");

        // a unit held by crowd control keeps the others from being judged
        StuckSim held;
        for (uint32_t now = 0; now < 600 * k; now += 2 * k)
        {
            StuckEnemySample sheep = Idle(false);
            sheep.crowdControlled = true;
            held.Pass(now, {Unit(1, Idle(true)), Unit(2, sheep)}, 40 * k);
        }
        Check(held.log.empty(), "while one enemy is held in crowd control nothing else of the fight is judged");

        // a unit that walks up to the party and is hurt
        StuckSim tail;
        for (uint32_t now = 0; now < 134 * k; now += 2 * k)
        {
            StuckEnemySample s = Idle(false);
            s.nearestPartyYd = now < 90 * k ? 5.0f : std::max(0.0f, 5.0f - float(now - 90 * k) / k * 0.5f);
            if (now >= 100 * k)
                s.health = 3000 - uint64_t(now - 100 * k) / k * 40;
            tail.Pass(now, {Unit(1, s)}, now);
        }
        Check(tail.log.empty(), "a unit that walks up to the party and is hurt inside the window is never taken for stuck");
        StuckSim idle;
        for (uint32_t now = 0; now < 134 * k; now += 2 * k)
            idle.Pass(now, {Unit(1, Idle(false))}, now);
        Check(idle.Has(StuckAction::Detect) && idle.When(StuckAction::Detect) == kStuckNoDamageMs,
              "a lone unit that stands unhurt for two minutes is found, however it would have ended");

        // nine enemies: the ninth is not tracked and counts as active, so nobody is judged
        StuckSim nine;
        for (uint32_t now = 0; now < 400 * k; now += 2 * k)
        {
            std::vector<StuckUnitInput> units;
            for (uint64_t id = 1; id <= kStuckMaxUnits + 1; ++id)
                units.push_back(Unit(id, Idle(true)));
            nine.Pass(now, units, 40 * k);
        }
        Check(nine.log.empty() && nine.trackers.size() == kStuckMaxUnits, "more units than the cap: none is judged");

        // a fight that is no longer watched forgets everything
        StuckSim gone;
        gone.Pass(0, {Unit(1, Idle(false))}, 40 * k);
        StuckPassInput off;
        off.now = 10 * k;
        off.fightWatched = false;
        StuckPass(gone.trackers, off);
        Check(gone.trackers.empty(), "a fight that is not watched has no trackers");

        // a unit out of the scan for a while is forgotten
        StuckSim away;
        away.Pass(0, {Unit(1, Idle(false))}, 40 * k);
        away.Pass(5 * k, {Unit(2, Idle(false))}, 40 * k);
        Check(away.trackers.size() == 2, "a unit that is out of the scan for a moment is kept");
        away.Pass(kStuckTrackerGraceMs + 6 * k, {Unit(2, Idle(false))}, 40 * k);
        Check(away.trackers.size() == 1 && away.trackers[0].id == 2, "and forgotten after the grace");
    }

    // a unit the route needs
    {
        // a reachable one: never, however long it idles
        StuckSim a;
        for (uint32_t now = 0; now < 3600 * k; now += 6 * k)
            a.Pass(now, {Unit(1, Idle(false), true, true)}, 100 * k);
        Check(a.log.empty(), "a unit the route needs that the core lets be hurt is the fight watch's, not the ladder's");

        // an unreachable one of the current step: the policy after three minutes
        StuckSim b;
        for (uint32_t now = 0; now < 400 * k; now += 2 * k)
            b.Pass(now, {Unit(1, Idle(true), true, true)}, 100 * k, 4);
        Check(b.Has(StuckAction::Detect) && b.When(StuckAction::Detect) >= kStuckRequiredMs && b.When(StuckAction::Detect) <= kStuckRequiredMs + 4 * k,
              "an unreachable unit of the current step is found after three minutes");
        Check(b.When(StuckAction::FailObjective) == b.When(StuckAction::Detect) + 2 * k && !b.Has(StuckAction::Retarget) &&
                  !b.Has(StuckAction::Quarantine),
              "and goes to the objective policy at the next pass, never left out");

        // the step reset takes away what made it required: the tracker remembers
        StuckSim c;
        for (uint32_t now = 0; now < 400 * k; now += 2 * k)
            c.Pass(now, {Unit(1, Idle(true), now < 50 * k, now < 50 * k)}, 100 * k, 4);
        Check(c.Has(StuckAction::FailObjective), "a unit that was required keeps being so after the step state is reset");

        // a boss of another step the core lets no hit through: left out, nobody's failure here
        StuckSim d;
        for (uint32_t now = 0; now < 400 * k; now += 2 * k)
            d.Pass(now, {Unit(1, Idle(true), true, false)}, 100 * k, 4);
        Check(d.Has(StuckAction::Detect) && !d.Has(StuckAction::FailObjective) && d.Has(StuckAction::Quarantine),
              "an unreachable boss that is not this step's is left out, not failed");

        // the policy skipped the step: the unit is no longer this step's and is left out
        StuckSim e;
        for (uint32_t now = 0; now < 1000 * k; now += 2 * k)
            e.Pass(now, {Unit(1, Idle(true), true, true)}, 100 * k, now < 250 * k ? 4 : 5);
        Check(e.Count(StuckAction::FailObjective) == 1 && e.Count(StuckAction::Quarantine) == 1 &&
                  e.When(StuckAction::Quarantine) > e.When(StuckAction::FailObjective),
              "after the step was skipped the unit is left out, and not failed again");

        // the policy gave it another round: the step stays, the step state is reset, the unit is failed again later
        StuckSim f;
        for (uint32_t now = 0; now < 1000 * k; now += 2 * k)
            f.Pass(now, {Unit(1, Idle(true), now < 250 * k, now < 250 * k)}, 100 * k, 4);
        Check(f.Count(StuckAction::FailObjective) >= 2 && !f.Has(StuckAction::Quarantine) &&
                  f.When(StuckAction::FailObjective, 1) >= f.When(StuckAction::FailObjective) + kStuckRequiredMs,
              "after a retry round the unit is still this step's and goes to the policy again, three minutes on");
    }

    // who is left out
    {
        // a real player is whom it fights
        StuckSim a;
        for (uint32_t now = 0; now < 300 * k; now += 2 * k)
        {
            StuckUnitInput u = Unit(1, Idle(true));
            u.victimIsRealPlayer = now < 200 * k;
            a.Pass(now, {u}, 100 * k);
        }
        Check(a.Has(StuckAction::Detect) && a.When(StuckAction::Quarantine) >= 200 * k,
              "a unit that fights a real player is not left out until it does not");

        // it was left out and came back twice
        StuckSim b;
        for (uint32_t now = 0; now < 300 * k; now += 2 * k)
        {
            StuckUnitInput u = Unit(1, Idle(true));
            u.restores = kStuckMaxRestores;
            b.Pass(now, {u}, 100 * k);
        }
        Check(b.Has(StuckAction::Detect) && !b.Has(StuckAction::Quarantine), "after the second time it is not left out again");
    }

    // one unit at a time gets the skull
    {
        StuckSim a;
        for (uint32_t now = 0; now < 400 * k; now += 2 * k)
            a.Pass(now, {Unit(1, Idle(false)), Unit(2, Idle(false))}, 100 * k);
        Check(a.Count(StuckAction::Retarget) == 2 * kStuckRetargetAttempts, "both units get their tries");
        bool oneAtATime = true;
        for (size_t i = 0; i < a.log.size(); ++i)
            for (size_t j = i + 1; j < a.log.size(); ++j)
                if (a.log[i].second.action == StuckAction::Retarget && a.log[j].second.action == StuckAction::Retarget &&
                    a.log[i].first == a.log[j].first)
                    oneAtATime = false;
        Check(oneAtATime, "but never in the same pass");
        Check(a.Count(StuckAction::Quarantine) == 2, "and both are left out in the end");
    }

    // the report is bounded, the ladder is not
    {
        StuckSim a;
        uint32_t snapshots = 0;
        for (uint32_t now = 0; now < 7200 * k; now += 2 * k)
            for (StuckDecision const& d : a.Pass(now, {Unit(1, Idle(true), true, true)}, 100 * k, 4))
                if (d.action == StuckAction::Detect && d.snapshot)
                    ++snapshots;
        Check(snapshots == kStuckMaxReports && a.Count(StuckAction::Detect) > kStuckMaxReports &&
                  a.Count(StuckAction::FailObjective) == a.Count(StuckAction::Detect),
              "a unit that comes round again is reported at most five times, and the ladder goes on past that");
    }

    // a unit that cannot reach its target is hit between two retries of its path search and healed back
    // to full: its health goes down and up for as long as the fight lasts, and that is no damage
    {
        StuckSim a;
        uint32_t const k = 1000;
        for (uint32_t now = 0; now < 120 * k && !a.Has(StuckAction::Detect); now += 2 * k)
        {
            StuckEnemySample s = Idle(true);
            s.health = (now / (6 * k)) % 2 ? 2990 : 3000;  // a hit, then the core's regeneration
            if (now % (10 * k) == 0)
                s.unreachable = false;  // the flag drops for a tick
            a.Pass(now, {Unit(1, s)}, 100 * k, 4);
        }
        Check(a.Has(StuckAction::Detect), "a unit that is hit and healed back while it cannot reach its target is detected");
        Check(a.When(StuckAction::Detect) >= kStuckUnreachableMs && a.When(StuckAction::Detect) <= kStuckUnreachableMs + 20 * k,
              "after the unreachable bound, counted from its first hit and not from its last");
    }
    {
        // the same unit, hurt for real: every hit goes lower than the last, and the clock starts over each time
        StuckSim a;
        uint32_t const k = 1000;
        uint64_t health = 3000;
        for (uint32_t now = 0; now < 200 * k; now += 2 * k)
        {
            StuckEnemySample s = Idle(true);
            health -= 20;
            s.health = health;
            a.Pass(now, {Unit(1, s)}, 100 * k, 4);
        }
        Check(!a.Has(StuckAction::Detect), "a unit that keeps losing health is a fight, not a stall");
    }
    {
        // a unit that can reach its target keeps the plain rule: any drop is damage
        StuckSim a;
        uint32_t const k = 1000;
        for (uint32_t now = 0; now < 200 * k; now += 2 * k)
        {
            StuckEnemySample s = Idle(false);
            s.health = (now / (6 * k)) % 2 ? 2990 : 3000;
            a.Pass(now, {Unit(1, s)}, 100 * k, 4);
        }
        Check(!a.Has(StuckAction::Detect), "a unit that can reach its target and is hit again and again is not stuck");
    }

    Check(!LivenessCountsEvent("stuck_enemy"), "what the ladder writes is no progress of the session");
}

void TestOwnPull()
{
    OwnPullFacts f;
    f.reachYd = 30.0f;
    Check(DecideOwnPull(f) == OwnPull::Allowed, "no target chosen: nothing to hold");
    f.targetYd = 12.0f;
    Check(DecideOwnPull(f) == OwnPull::Allowed, "a target within the pull range is pulled");
    f.targetYd = 30.0f;
    Check(DecideOwnPull(f) == OwnPull::Allowed, "up to the pull range itself");
    f.targetYd = 30.5f;
    Check(DecideOwnPull(f) == OwnPull::TooFar, "beyond the pull range it is not walked to");
    f.targetYd = 95.0f;
    Check(DecideOwnPull(f) == OwnPull::TooFar, "a target across the cove stays where it is");
    f.targetYd = 8.0f;
    f.talkNpcNear = true;
    Check(DecideOwnPull(f) == OwnPull::TalkNpc, "at the NPC of a talk step even a near straggler is not pulled");
    f.targetYd = 60.0f;
    Check(DecideOwnPull(f) == OwnPull::TalkNpc, "and the reason is the NPC when the target is far as well");
    f.targetYd = -1.0f;
    Check(DecideOwnPull(f) == OwnPull::Allowed, "no target, nothing to hold, whatever the step is");
    // a creature that beats the party is engaged wherever it stands, at the NPC or far away
    f.talkNpcNear = false;
    f.targetYd = 70.0f;
    f.attacksParty = true;
    Check(DecideOwnPull(f) == OwnPull::Allowed, "a mob beating a member 70 yd from the leader is not held back");
    f.talkNpcNear = true;
    f.targetYd = 12.0f;
    Check(DecideOwnPull(f) == OwnPull::Allowed, "nor is one that attacks while the party waits at a talk NPC");
    f.attacksParty = false;
    Check(DecideOwnPull(f) == OwnPull::TalkNpc, "the same mob not attacking anyone is held");
    Check(std::string(ToString(OwnPull::TooFar)) == "too_far" && std::string(ToString(OwnPull::TalkNpc)) == "talk_npc",
          "the reasons have names for the event");
    Check(kTalkNpcHoldYd > 30.0f && kTalkNpcHoldYd < 100.0f, "the NPC's neighbourhood is wider than a pull and is no region");

    // a step with a stand spot: its fight is opened from the spot (Drak'Tharon Keep, Novos)
    {
        OwnPullFacts s;
        s.reachYd = 30.0f;
        s.standStep = true;
        s.targetYd = 8.0f;
        Check(DecideOwnPull(s) == OwnPull::StandSpot, "Novos 8 yd from the leader on the way to the spot is not pulled by the leader");
        s.targetYd = 29.0f;
        Check(DecideOwnPull(s) == OwnPull::StandSpot, "nor within the pull range from the spot's side of the room");
        s.targetYd = 55.0f;
        Check(DecideOwnPull(s) == OwnPull::StandSpot, "and a far target is held for the step, not for the distance");
        s.attacksParty = true;
        Check(DecideOwnPull(s) == OwnPull::Allowed, "a creature that already attacks the party is engaged, spot or not");
        s.attacksParty = false;
        s.targetYd = -1.0f;
        Check(DecideOwnPull(s) == OwnPull::Allowed, "no target, nothing to hold");
        s.targetYd = 8.0f;
        s.evade = EvadeVerdict::Evading;
        Check(DecideOwnPull(s) == OwnPull::Evading, "an evading target keeps the reason it had");
        s.evade = EvadeVerdict::Fine;
        s.standStep = false;
        Check(DecideOwnPull(s) == OwnPull::Allowed, "the same target on a step without a spot is pulled as before");
        s.targetYd = 45.0f;
        Check(DecideOwnPull(s) == OwnPull::TooFar, "and the range still applies there");
        Check(std::string(ToString(OwnPull::StandSpot)) == "stand_spot", "the reason has a name for the event");
    }
}

void TestFightOpener()
{
    auto const fact = [](bool alive, bool inCombat, bool attacks, bool victim, float dist) {
        OpenerFact f;
        f.alive = alive;
        f.inCombatWithUnit = inCombat;
        f.attacksUnit = attacks;
        f.unitAttacksIt = victim;
        f.distToUnit = dist;
        return f;
    };
    // Novos opened from afar: the healer is its victim and in combat with it, the others are not
    {
        std::vector<OpenerFact> const m = {fact(true, false, false, false, 50.0f),  // leader, 50 yd
                                           fact(true, true, false, true, 44.0f),    // healer: engaged, the victim
                                           fact(true, false, false, false, 47.0f)};
        Check(PickFightOpener(m) == 1, "the one engaged with the unit opened it, not the leader who stands 50 yd away");
        Check(OpenerCandidates(m) == 1, "a single candidate");
    }
    // a ranged opener beats a healer that is only in combat with the unit
    {
        std::vector<OpenerFact> const m = {fact(true, true, false, false, 12.0f), fact(true, true, true, false, 35.0f)};
        Check(PickFightOpener(m) == 1, "a member that attacks the unit ranks above one that is only in combat with it");
        Check(OpenerCandidates(m) == 2, "two candidates are said to be two");
    }
    // equals: the nearest to the unit, then the first in the group's order
    {
        std::vector<OpenerFact> const m = {fact(true, true, true, false, 30.0f), fact(true, true, true, false, 8.0f),
                                           fact(true, true, true, false, 8.0f)};
        Check(PickFightOpener(m) == 1, "among equals the nearest to the unit, the first of two at the same distance");
    }
    // the victim of the unit with no combat ref is the last resort; the dead never open
    {
        std::vector<OpenerFact> const m = {fact(false, true, true, true, 2.0f), fact(true, false, false, true, 20.0f)};
        Check(PickFightOpener(m) == 1, "a dead member does not open a fight; the unit's victim is the last resort");
        Check(OpenerCandidates(m) == 1, "and counts as the one candidate");
        Check(PickFightOpener({fact(true, false, false, false, 5.0f)}) == -1, "nobody engaged: no opener");
        Check(PickFightOpener({}) == -1 && OpenerCandidates({}) == 0, "no members: no opener");
    }
    // the leader and the stand spot
    Check(!LeaderOnStandSpot(false, -1.0f, 8.0f), "a step without a spot has no leader on it");
    Check(LeaderOnStandSpot(true, 2.9f, 8.0f) && LeaderOnStandSpot(true, 3.0f, 8.0f), "the leader at the spot (the spot's arrival distance)");
    Check(!LeaderOnStandSpot(true, 3.5f, 8.0f), "a leader 3.5 yd from the spot has not reached it");
    Check(!LeaderOnStandSpot(true, 36.0f, 8.0f), "a leader on its way to the spot is not on it");
    Check(LivenessRepeatEvent("fight_opener") && !LivenessCountsEvent("fight_opener"), "the record is no progress of the session");
}

void TestFirstHit()
{
    // the record: a stand row's own unit, engaged by a member of the group, once per step
    FirstHitFacts f;
    f.standStep = f.rowUnit = f.byMember = true;
    Check(ReportFirstHit(f), "the first engagement of a stand row's unit by a member is written");
    f.told = true;
    Check(!ReportFirstHit(f), "and once per step: the second is not");
    f.told = false;
    f.standStep = false;
    Check(!ReportFirstHit(f), "a step without a stand spot has no record");
    f.standStep = true;
    f.rowUnit = false;
    Check(!ReportFirstHit(f), "a creature that is not the step's unit (an add, a pack on the way) has none");
    f.rowUnit = true;
    f.byMember = false;
    Check(!ReportFirstHit(f), "nor one engaged by somebody who is not in the group");
    Check(!ReportFirstHit(FirstHitFacts()), "an empty fact is no record");
    Check(LivenessRepeatEvent("first_hit") && !LivenessCountsEvent("first_hit"), "the record is no progress of the session");
}

void TestStandMarkHold()
{
    // a step without a spot marks as ever
    Check(!StandHoldsMarks(false, false, 125.0f, 8.0f, false), "no stand spot: the plan's marks are placed as before");
    // Novos: the plan names him at 68 yd while the leader walks to the spot 27 yd from him
    Check(StandHoldsMarks(true, false, 68.0f, 8.0f, false), "on the way to the spot nothing is marked");
    Check(StandHoldsMarks(true, false, 31.0f, 8.0f, false), "also within the pull range of the unit, when the spot is still far");
    Check(StandHoldsMarks(true, false, 3.5f, 8.0f, false), "a leader 3.5 yd from the spot has not reached it");
    // at the spot the marks are placed, with the spot's own arrival distance
    Check(!StandHoldsMarks(true, false, 3.0f, 8.0f, false) && !StandHoldsMarks(true, false, 0.5f, 8.0f, false),
          "at the spot the marks follow");
    Check(StandHoldsMarks(true, false, 2.5f, 2.0f, false) && !StandHoldsMarks(true, false, 1.9f, 2.0f, false),
          "a smaller configured arrival distance applies");
    // a fight that is running keeps its marks wherever the leader is
    Check(!StandHoldsMarks(true, true, 68.0f, 8.0f, false), "in a fight the marks are the fight's");
    // the hold at the spot has begun: a leader pushed off the spot keeps the mark of the pull under way
    Check(!StandHoldsMarks(true, false, 6.0f, 8.0f, true), "once the hold has begun the marks stay");
    Check(LivenessRepeatEvent("mark_hold") && !LivenessCountsEvent("mark_hold"), "the record is no progress of the session");
}

void TestTankOpensBoss()
{
    BossOpenFacts f;
    f.enabled = true;
    f.row = true;
    f.leaderAlive = true;
    f.pull = PullState::Marking;
    Check(DecideBossOpen(f) == BossOpen::Hold, "a boss row's pull before the order: the party is held");
    for (PullState s : {PullState::Approaching, PullState::WaitingParty, PullState::WaitingPatrol, PullState::Initiating,
                        PullState::Establishing})
    {
        f.pull = s;
        Check(DecideBossOpen(f) == BossOpen::Hold, "held in every state of a pull that is under way");
    }
    for (PullState s : {PullState::None, PullState::Established, PullState::Failed})
    {
        f.pull = s;
        Check(DecideBossOpen(f) == BossOpen::Off, "no hold without a pull, once the fight is made, or after a failed try");
    }

    // switched off, trash, a dead leader
    f.pull = PullState::Initiating;
    f.enabled = false;
    Check(DecideBossOpen(f) == BossOpen::Off, "TankOpensBoss 0: nobody is held");
    f.enabled = true;
    f.row = false;
    Check(DecideBossOpen(f) == BossOpen::Off, "a pack that is no boss row: nobody is held");
    f.row = true;
    f.leaderAlive = false;
    Check(DecideBossOpen(f) == BossOpen::Off, "a dead leader opens nothing: the party is not held for it");
    f.leaderAlive = true;

    // the leader engages
    f.leaderIsVictim = true;
    Check(DecideBossOpen(f) == BossOpen::LeaderIsVictim, "the unit attacks the leader: released at once");
    f.leaderIsVictim = false;
    f.msLeaderEngaged = kBossOpenLeaderMs - 1;
    Check(DecideBossOpen(f) == BossOpen::Hold, "the leader in combat with it for less than 2 s: still held");
    f.msLeaderEngaged = kBossOpenLeaderMs;
    Check(DecideBossOpen(f) == BossOpen::LeaderEngaged, "for 2 s: released");
    f.msLeaderEngaged = 0;

    // somebody else is beaten already
    f.memberIsVictim = true;
    Check(DecideBossOpen(f) == BossOpen::MemberBeaten, "a unit that beats another member is not waited for");
    f.leaderIsVictim = true;
    Check(DecideBossOpen(f) == BossOpen::LeaderIsVictim, "the leader as its victim is the better reason");
    f.leaderIsVictim = f.memberIsVictim = false;

    // what counts as the leader's fight with a unit of the row
    Check(LeaderFightsUnit(true, false, true) && LeaderFightsUnit(true, true, true), "in combat with each other: engaged");
    Check(!LeaderFightsUnit(false, true, false), "a target picked from afar that fights nobody is not engaged: the hold stays");
    Check(LeaderFightsUnit(false, true, true), "a target that is in a fight counts");
    Check(!LeaderFightsUnit(false, false, true) && !LeaderFightsUnit(false, false, false), "somebody else's fight is not the leader's");

    // the bound after the order
    f.orderGiven = true;
    f.msSinceOrder = kBossOpenMaxAfterOrderMs - 1;
    Check(DecideBossOpen(f) == BossOpen::Hold, "just under 6 s after the order: still held");
    f.msSinceOrder = kBossOpenMaxAfterOrderMs;
    Check(DecideBossOpen(f) == BossOpen::TimedOut, "6 s after the order: released, a fight never waits longer");
    f.pull = PullState::Establishing;
    Check(DecideBossOpen(f) == BossOpen::TimedOut, "the same while the pull is being established");
    f.orderGiven = false;
    f.msSinceOrder = 100000;
    f.pull = PullState::WaitingParty;
    Check(DecideBossOpen(f) == BossOpen::Hold, "before the order the time counts for nothing: the party wait is the pull's own bound");

    // what a member's AI asks
    Check(BossOpenBlocksAttack(true, false), "held and nobody has the unit: the attack is not made");
    Check(!BossOpenBlocksAttack(true, true), "the unit has a victim by now: the attack goes ahead");
    Check(!BossOpenBlocksAttack(false, false), "a unit that is not held is attacked as always");
    Check(std::string(ToString(BossOpen::LeaderIsVictim)) == "leader_victim" && std::string(ToString(BossOpen::TimedOut)) == "timeout" &&
              std::string(ToString(BossOpen::MemberBeaten)) == "member_beaten" && std::string(ToString(BossOpen::LeaderEngaged)) == "leader_engaged",
          "the reasons of a release are named");
    Check(LivenessRepeatEvent("boss_open") && !LivenessCountsEvent("boss_open"), "the record is no progress of the session");
    {
        // a pull that is made ends the hold, named by what made it
        BossOpenFacts e;
        e.enabled = e.row = e.leaderAlive = true;
        e.pull = PullState::Established;
        e.leaderIsVictim = true;
        Check(DecideBossOpen(e) == BossOpen::LeaderIsVictim, "established with the boss on the leader: leader_victim");
        e.leaderIsVictim = false;
        e.msLeaderEngaged = 500;
        Check(DecideBossOpen(e) == BossOpen::LeaderEngaged, "established with the leader engaged: leader_engaged");
        e.msLeaderEngaged = 0;
        e.memberIsVictim = true;
        Check(DecideBossOpen(e) == BossOpen::MemberBeaten, "established with a member beaten: member_beaten");
        e.memberIsVictim = false;
        Check(DecideBossOpen(e) == BossOpen::Off, "established otherwise: pull_ended");
        Check(DecideBossOpen(e) != BossOpen::Hold, "an established pull never holds");
    }
}

void TestLeaderHold()
{
    // which rows
    Check(!LeaderHoldCovers(kTankWaitsOff, true, false, true, true) && !LeaderHoldCovers(kTankWaitsOff, false, false, true, true),
          "0: never, a stand row included");
    Check(LeaderHoldCovers(kTankWaitsHeroic, false, false, true, true), "1: a pack row of a heroic dungeon");
    Check(!LeaderHoldCovers(kTankWaitsHeroic, false, false, true, false),
          "1: a normal dungeon without a stand row is decided as before");
    Check(LeaderHoldCovers(kTankWaitsHeroic, true, false, true, false) && LeaderHoldCovers(kTankWaitsHeroic, true, true, false, false),
          "a row with a stand spot is held in any mode but 0, boss row, normal dungeon and RangedPull off included");
    Check(LeaderHoldCovers(kTankWaitsAll, false, false, true, false), "2: every dungeon");
    Check(!LeaderHoldCovers(kTankWaitsAll, false, true, true, true) && !LeaderHoldCovers(kTankWaitsHeroic, false, true, true, true),
          "a boss row with no stand spot is pulled by an attack order: not held");
    Check(!LeaderHoldCovers(kTankWaitsAll, false, false, false, true),
          "no ranged pull, nothing to wait for (a row with no stand spot)");

    // the verdict
    LeaderHoldFacts f;
    f.enabled = f.row = f.leaderAlive = true;
    f.pull = PullState::Approaching;
    Check(DecideLeaderHold(f) == LeaderHold::Hold, "approaching: held");
    f.pull = PullState::WaitingParty;
    Check(DecideLeaderHold(f) == LeaderHold::Hold, "waiting for the party: held");
    f.pull = PullState::WaitingPatrol;
    Check(DecideLeaderHold(f) == LeaderHold::Hold, "waiting for a patrol: held");
    f.pull = PullState::Marking;
    Check(DecideLeaderHold(f) == LeaderHold::Hold, "marking: held");
    f.pull = PullState::Initiating;
    Check(DecideLeaderHold(f) == LeaderHold::Ordered, "the order is given: released (the pull's own multiplier owns the tank)");
    f.orderRefused = true;
    Check(DecideLeaderHold(f) == LeaderHold::Refused, "the order was refused: released");
    f.orderRefused = false;
    f.pull = PullState::Establishing;
    Check(DecideLeaderHold(f) == LeaderHold::Ordered, "establishing: still the order's");
    f.pull = PullState::Established;
    Check(DecideLeaderHold(f) == LeaderHold::Fight, "the fight is made: released");
    f.pull = PullState::Failed;
    Check(DecideLeaderHold(f) == LeaderHold::PullFailed, "a failed try ends the hold");
    Check(DecideLeaderHold(LeaderHoldFacts()) == LeaderHold::Off, "no pull is no hold");
    f.pull = PullState::Marking;
    f.leaderInCombat = true;
    Check(DecideLeaderHold(f) == LeaderHold::Fight, "a fight that has begun is nobody's to hold");
    f.leaderInCombat = false;
    f.packEngaged = true;
    Check(DecideLeaderHold(f) == LeaderHold::Fight, "nor a pack that is engaged");
    f.packEngaged = false;
    Check(DecideLeaderHold(f) == LeaderHold::Hold, "back to the plain hold");

    // the bound: a row with no stand spot only
    f.msReadyInRange = kLeaderHoldMaxMs - 1;
    Check(DecideLeaderHold(f) == LeaderHold::Hold, "just under the bound: held");
    f.msReadyInRange = kLeaderHoldMaxMs;
    Check(DecideLeaderHold(f) == LeaderHold::TimedOut, "party ready and target in range for the bound with no order: released");
    f.standRow = true;
    f.msReadyInRange = 10 * kLeaderHoldMaxMs;
    Check(DecideLeaderHold(f) == LeaderHold::Hold, "a stand row has no such bound: the walk's own 4 minutes");
    f.standRow = false;
    f.msReadyInRange = 0;
    Check(LeaderHoldFinal(LeaderHold::TimedOut, false) && LeaderHoldFinal(LeaderHold::Refused, false),
          "a timeout and a refusal end the hold for that pull");
    Check(!LeaderHoldFinal(LeaderHold::TimedOut, true) && !LeaderHoldFinal(LeaderHold::Refused, true),
          "a stand row keeps its no-melee rule: the retry is held again");
    Check(!LeaderHoldFinal(LeaderHold::Ordered, false) && !LeaderHoldFinal(LeaderHold::Fight, false) &&
              !LeaderHoldFinal(LeaderHold::Hold, false),
          "the other releases are not final");
    // an accepted order that starts no fight: order, timeout, then the retry is not held
    {
        LeaderHoldFacts r;
        r.enabled = r.row = r.leaderAlive = true;
        r.pull = PullState::Marking;
        Check(DecideLeaderHold(r) == LeaderHold::Hold, "marking: held");
        r.pull = PullState::Initiating;
        Check(DecideLeaderHold(r) == LeaderHold::Ordered, "the order is accepted: released");
        r.pull = PullState::Failed;  // no fight within the initiate timeout
        LeaderHold const v = DecideLeaderHold(r);
        Check(v == LeaderHold::PullFailed && LeaderHoldFinal(v, false),
              "the timeout ends the hold for good on a row with no stand spot");
        r.released = true;  // what the controller records for the pull
        r.pull = PullState::Approaching;
        Check(DecideLeaderHold(r) == LeaderHold::Off, "the retry is not held");
        r.standRow = true;
        Check(DecideLeaderHold(r) == LeaderHold::Hold, "a stand row ignores a release: it has no melee fallback");
        // the same on the failure of an approach in range without sight, and of a marking that times out
        LeaderHoldFacts a;
        a.enabled = a.row = a.leaderAlive = true;
        a.pull = PullState::Failed;
        Check(DecideLeaderHold(a) == LeaderHold::PullFailed && LeaderHoldFinal(DecideLeaderHold(a), false),
              "any change to Failed on a row with no stand spot");
        a.standRow = true;
        Check(DecideLeaderHold(a) == LeaderHold::PullFailed && !LeaderHoldFinal(DecideLeaderHold(a), true),
              "a stand row has no melee fallback: its retry is held again");
    }

    // a member fights: the tank is free to engage it, and the hold is back after
    {
        LeaderHoldFacts m;
        m.enabled = m.row = m.leaderAlive = true;
        m.pull = PullState::WaitingParty;
        m.memberFights = true;
        Check(DecideLeaderHold(m) == LeaderHold::MemberFight, "a member in combat releases the hold");
        Check(!LeaderHoldFinal(LeaderHold::MemberFight, false), "but not for good");
        m.standRow = true;
        Check(DecideLeaderHold(m) == LeaderHold::Hold, "a stand row keeps its units held: the tank must not charge the den");
        m.standRow = false;
        m.memberFights = false;
        Check(DecideLeaderHold(m) == LeaderHold::Hold, "the fight is over: held again");
        m.pull = PullState::Initiating;
        m.memberFights = true;
        Check(DecideLeaderHold(m) == LeaderHold::Ordered, "an order that is given is the order's");
    }
    Check(MemberFightsLive(true, true) && !MemberFightsLive(true, false) && !MemberFightsLive(false, true) &&
              !MemberFightsLive(false, false),
          "a member fights with a combat flag and a victim or an attacker; a flag nothing keeps up is stale");
    {
        // a pull of a row with a member in a fight outside it gives no order and goes back to approaching
        PullFacts p;
        PullPolicy pol;
        p.pullablePack = p.packAlive = p.inPullRange = p.partyReady = true;
        p.current = PullState::Approaching;
        Check(DecidePull(p, pol) == PullState::Marking, "ready: marking");
        p.memberFights = true;
        Check(DecidePull(p, pol) == PullState::Approaching, "a member fights: no pull");
        p.current = PullState::Marking;
        Check(DecidePull(p, pol) == PullState::Approaching, "a marking is taken back as well");
        p.current = PullState::Initiating;
        p.msInState = 0;
        Check(DecidePull(p, pol) == PullState::Initiating, "an order that is given runs on");
    }

    // the bound for a wait at the pack
    {
        LeaderHoldFacts w;
        w.enabled = w.row = w.leaderAlive = true;
        w.pull = PullState::WaitingParty;
        w.msWaitingParty = kLeaderHoldPartyWaitMs - 1;
        Check(DecideLeaderHold(w) == LeaderHold::Hold, "waiting for the party, under the bound: held");
        w.msWaitingParty = kLeaderHoldPartyWaitMs;
        LeaderHold const v = DecideLeaderHold(w);
        Check(v == LeaderHold::PartyWait && LeaderHoldFinal(v, false), "about 30 s of waiting: released for good");
        w.standRow = true;
        w.msWaitingParty = 10 * kLeaderHoldPartyWaitMs;
        Check(DecideLeaderHold(w) == LeaderHold::Hold && !LeaderHoldFinal(LeaderHold::PartyWait, true),
              "a stand row keeps waiting");
        w.standRow = false;
        w.pull = PullState::Approaching;
        Check(DecideLeaderHold(w) == LeaderHold::Hold, "only the wait for the party counts");
    }

    // the followers' hold covers every row where the leader is held
    for (bool heroic : {false, true})
    {
        Check(FollowerHoldCovers(false, false, kTankOpensPackOff, kTankWaitsHeroic, true, true, heroic) &&
                  FollowerHoldCovers(false, false, kTankOpensPackOff, kTankWaitsHeroic, true, false, heroic),
              "a stand row is held for the followers too, heroic or not");
        Check(!FollowerHoldCovers(false, false, kTankOpensPackOff, kTankWaitsOff, true, true, heroic),
              "TankWaitsForPull 0 holds nothing of its own");
        Check(FollowerHoldCovers(false, false, kTankOpensPackOff, kTankWaitsAll, false, true, heroic),
              "mode 2 holds the followers of every pack row, normal dungeons included");
        Check(FollowerHoldCovers(true, true, kTankOpensPackOff, kTankWaitsOff, false, false, heroic),
              "a boss row keeps TankOpensBoss");
    }
    Check(!FollowerHoldCovers(false, false, kTankOpensPackOff, kTankWaitsHeroic, false, true, false) &&
              FollowerHoldCovers(false, false, kTankOpensPackOff, kTankWaitsHeroic, false, true, true),
          "mode 1: a pack row of a heroic dungeon only");

    // a published hold is a hold for 5 s
    Check(kHoldStaleMs == 5000 && HoldIsLive(0) && HoldIsLive(4999) && HoldIsLive(5000) && !HoldIsLive(5001),
          "a hold that is not refreshed for 5 s is none");

    f.released = true;
    Check(DecideLeaderHold(f) == LeaderHold::Off, "once released for the pull: the old behaviour");
    f.released = false;
    f.enabled = false;
    Check(DecideLeaderHold(f) == LeaderHold::Off, "switched off");
    f.enabled = true;
    f.row = false;
    Check(DecideLeaderHold(f) == LeaderHold::Off, "no unit of the row");
    f.row = true;
    f.leaderAlive = false;
    Check(DecideLeaderHold(f) == LeaderHold::Off, "the leader is dead");

    // what counts toward the bound
    Check(LeaderHoldReadyInRange(true, true, true, false, false, false, false), "ready and in range");
    Check(!LeaderHoldReadyInRange(false, true, true, false, false, false, false) &&
              !LeaderHoldReadyInRange(true, false, true, false, false, false, false) &&
              !LeaderHoldReadyInRange(true, true, false, false, false, false, false),
          "not ready, not in range, nothing left of the pack");
    Check(!LeaderHoldReadyInRange(true, true, true, true, false, false, false) &&
              !LeaderHoldReadyInRange(true, true, true, false, true, false, false) &&
              !LeaderHoldReadyInRange(true, true, true, false, false, true, false) &&
              !LeaderHoldReadyInRange(true, true, true, false, false, false, true),
          "a rest, an unattackable unit, a patrol and a fight are the controller's own waits");

    // the leader's own AI
    for (char const* a : {"tank assist", "dps assist", "dps aoe", "attack anything", "attack rti target",
                          "attack least hp target", "aggressive target"})
        Check(IsLeaderOpeningAction(a), "an action that opens an attack");
    for (char const* a : {"melee", "pull rti target", "pull my target", "follow", "reach melee", "dungeon lead next", ""})
        Check(!IsLeaderOpeningAction(a), "any other action is left to the engine");
    Check(LeaderHoldBlocksAttack(true, false, false, false, false), "a held unit that beats nobody of the party, no fight: blocked");
    Check(!LeaderHoldBlocksAttack(false, false, false, false, false), "a unit that is not held");
    Check(!LeaderHoldBlocksAttack(true, true, false, false, false), "nothing changes in a running fight");
    Check(!LeaderHoldBlocksAttack(true, false, true, false, false), "a creature that attacks the party is always engaged");
    Check(!LeaderHoldBlocksAttack(true, false, false, true, false), "a member in a fight of its own: the skull's unit is not the tank's first");
    Check(LeaderHoldBlocksAttack(true, false, false, true, true), "a stand row's unit stays held whatever a member fights");

    // the party's rest: no fight is opened, a boss row included
    Check(RestHoldCovers(kTankWaitsAll) && RestHoldCovers(kTankWaitsHeroic) && !RestHoldCovers(kTankWaitsOff),
          "the rest is kept in every dungeon unless the tank's wait is off");
    Check(StateRestsParty(LeadState::Recovery) && StateRestsParty(LeadState::PostCombat) && StateRestsParty(LeadState::WaitingReady),
          "the brain's waits are rests");
    Check(!StateRestsParty(LeadState::Travelling) && !StateRestsParty(LeadState::BossPrep) && !StateRestsParty(LeadState::Pulling) &&
              !StateRestsParty(LeadState::Combat) && !StateRestsParty(LeadState::WipeRecovery),
          "working the route or fighting is none");
    Check(RestHoldBlocksAttack(true, LeadState::Recovery, false, false, false), "the party drinks, nobody fights: the tank opens nothing");
    Check(!RestHoldBlocksAttack(true, LeadState::BossPrep, false, false, false), "the party is ready: decided as before");
    Check(!RestHoldBlocksAttack(false, LeadState::Recovery, false, false, false), "not covered");
    Check(!RestHoldBlocksAttack(true, LeadState::Recovery, true, false, false) && !RestHoldBlocksAttack(true, LeadState::Recovery, false, true, false) &&
              !RestHoldBlocksAttack(true, LeadState::Recovery, false, false, true),
          "a fight that has begun, a creature after the party or a member in a fight ends the wait at once");

    // the look at the position
    Check(!LeaderLeftPullSpot(0.0f) && !LeaderLeftPullSpot(kPullStayYd) && LeaderLeftPullSpot(kPullStayYd + 0.1f),
          "within 4 yd of the pull position is staying");
    Check(LivenessRepeatEvent("leader_hold") && !LivenessCountsEvent("leader_hold") && LivenessRepeatEvent("pull_stay") &&
              !LivenessCountsEvent("pull_stay"),
          "the records are no progress of the session");
}

void TestOwnRangedPull()
{
    // which maps
    Check(!OwnRangedPullCovers(kOwnRangedPullOff, true) && !OwnRangedPullCovers(kOwnRangedPullOff, false), "0: never");
    Check(OwnRangedPullCovers(kOwnRangedPullHeroic, true) && !OwnRangedPullCovers(kOwnRangedPullHeroic, false),
          "1: heroic maps only - a normal run is unchanged");
    Check(OwnRangedPullCovers(kOwnRangedPullAll, true) && OwnRangedPullCovers(kOwnRangedPullAll, false), "2: everywhere");

    // the verdict
    OwnPullHowFacts f;
    f.mode = kOwnRangedPullHeroic;
    f.heroicMap = true;
    f.isTank = f.canPull = f.inSight = true;
    Check(DecideOwnPullHow(f) == OwnPullHow::Ranged, "trash without a row, a tank, a weapon, in sight: the ranged pull");
    f.heroicMap = false;
    Check(DecideOwnPullHow(f) == OwnPullHow::Off && !OwnPullRecorded(DecideOwnPullHow(f)),
          "mode 1 in a normal dungeon: the stock attack, nothing recorded");
    f.mode = kOwnRangedPullAll;
    Check(DecideOwnPullHow(f) == OwnPullHow::Ranged, "mode 2 in a normal dungeon");
    f.mode = kOwnRangedPullOff;
    f.heroicMap = true;
    Check(DecideOwnPullHow(f) == OwnPullHow::Off, "mode 0 in a heroic dungeon");
    f.mode = kOwnRangedPullHeroic;

    f.rowUnit = true;
    Check(DecideOwnPullHow(f) == OwnPullHow::RowUnit && !OwnPullRecorded(OwnPullHow::RowUnit),
          "a creature of a row is the controller's, not recorded");
    f.rowUnit = false;
    f.engaged = true;
    Check(DecideOwnPullHow(f) == OwnPullHow::Engaged && !OwnPullRecorded(OwnPullHow::Engaged),
          "a creature that beats the party, a fight, a member in a fight: the stock attack");
    f.engaged = false;
    f.busy = true;
    Check(DecideOwnPullHow(f) == OwnPullHow::Busy && !OwnPullRecorded(OwnPullHow::Busy), "a pull is under way");
    f.busy = false;
    f.isTank = false;
    Check(DecideOwnPullHow(f) == OwnPullHow::NotTank && OwnPullRecorded(OwnPullHow::NotTank), "no tank, no pull");
    f.isTank = true;

    // cannot be made: the attack follows at once (the verdict names why)
    f.canPull = false;
    Check(DecideOwnPullHow(f) == OwnPullHow::NoRanged && OwnPullRecorded(OwnPullHow::NoRanged), "no ranged weapon");
    f.canPull = true;
    f.inSight = false;
    Check(DecideOwnPullHow(f) == OwnPullHow::NoSight && OwnPullRecorded(OwnPullHow::NoSight), "out of sight");
    f.inSight = true;

    // no retry loop: the same unit is pulled at range once a minute
    f.msSinceFailed = 0;
    Check(DecideOwnPullHow(f) == OwnPullHow::AfterFailure, "the last ranged pull led to no fight: the attack, for any unit");
    f.msSinceFailed = kOwnPullFailedMs - 1;
    Check(DecideOwnPullHow(f) == OwnPullHow::AfterFailure, "a minute is not over");
    f.msSinceFailed = kOwnPullFailedMs;
    Check(DecideOwnPullHow(f) == OwnPullHow::Ranged, "a minute later it may be pulled again");
    f.msSinceFailed = UINT32_MAX;
    Check(DecideOwnPullHow(f) == OwnPullHow::Ranged, "no failure");

    // the outcome of an order
    Check(JudgeOwnPull(true, false, 0) == OwnPullOutcome::Fight && JudgeOwnPull(true, true, 99999) == OwnPullOutcome::Fight,
          "in combat: a fight came of it");
    Check(JudgeOwnPull(false, false, 1000) == OwnPullOutcome::Waiting, "the pull is under way and no fight yet: wait");
    Check(JudgeOwnPull(false, true, 1000) == OwnPullOutcome::NoFight, "the pull is over and no fight: it failed");
    Check(JudgeOwnPull(false, false, kOwnPullJudgeMaxMs) == OwnPullOutcome::NoFight, "the judgment has a bound");

    // order, the pull over without a fight, the next attack before any pass: closed as failed, the stock attack
    Check(OwnPullLapsed(false, false, true), "the pull is over, no fight, the creature stands untouched: it led to nothing");
    Check(!OwnPullLapsed(true, false, true), "a pull that is running is not over");
    Check(!OwnPullLapsed(false, true, true), "a fight that has begun is not a failure");
    Check(!OwnPullLapsed(false, false, false), "a creature that is dead or in combat has fought");
    {
        OwnPullHowFacts a;
        a.mode = kOwnRangedPullHeroic;
        a.heroicMap = true;
        a.isTank = a.canPull = a.inSight = true;
        Check(DecideOwnPullHow(a) == OwnPullHow::Ranged, "before the order");
        // the order is given; the pull ends after 15 s and the next attack comes before the 2 s pass has judged it
        bool const closed = OwnPullLapsed(false, false, true);
        a.msSinceFailed = closed ? 0 : UINT32_MAX;
        Check(DecideOwnPullHow(a) == OwnPullHow::AfterFailure, "that attack is the stock attack, not a second ranged pull");
    }

    // the pull is ended early
    {
        PullEndFacts e;
        Check(DecidePullEnd(e) == PullEnd::None, "no order of ours");
        e.armed = true;
        Check(DecidePullEnd(e) == PullEnd::None, "the pull runs");
        e.msLeaderCombat = kPullEndNoMeleeMs - 1;
        Check(DecidePullEnd(e) == PullEnd::None, "in combat for under 4 s");
        e.msLeaderCombat = kPullEndNoMeleeMs;
        Check(DecidePullEnd(e) == PullEnd::NoMelee, "in combat for 4 s, the target still not in melee reach: ended");
        e.targetInMelee = true;
        Check(DecidePullEnd(e) == PullEnd::None, "in melee reach: the pull's own end");
        e.targetInMelee = false;
        e.memberAttacked = true;
        Check(DecidePullEnd(e) == PullEnd::MemberAttacked, "a member is attacked: the tank has its taunt");
        e.msLeaderCombat = 0;
        Check(DecidePullEnd(e) == PullEnd::MemberAttacked, "whether the leader is in combat or not");
        e.standRow = true;
        Check(DecidePullEnd(e) == PullEnd::None, "never at a stand spot: the tank would walk into the den");
        e.standRow = false;
        e.armed = false;
        Check(DecidePullEnd(e) == PullEnd::None, "an order that is not ours is not ended");
        Check(std::string(ToString(PullEnd::NoMelee)) == "no_melee" && std::string(ToString(PullEnd::MemberAttacked)) == "member_attacked",
              "the reasons are named");
    }
    Check(LivenessRepeatEvent("pull_end_early") && !LivenessCountsEvent("pull_end_early"), "the record is no progress");

    // the skull comes off while a member fights and the leader does not
    Check(MemberFightHoldsMarks(true, true, false) && !MemberFightHoldsMarks(false, true, false) &&
              !MemberFightHoldsMarks(true, false, false) && !MemberFightHoldsMarks(true, true, true),
          "marks of ours are held back only where the leader waits, while a member fights and the leader does not");

    // the controller's pull gives no order over the leader's own
    {
        PullFacts p;
        PullPolicy pol;
        p.pullablePack = p.packAlive = p.inPullRange = p.partyReady = true;
        p.current = PullState::Approaching;
        p.pullBusy = true;
        Check(DecidePull(p, pol) == PullState::Approaching, "an own pull is under way: no order");
        p.current = PullState::Marking;
        Check(DecidePull(p, pol) == PullState::Approaching, "a marking is taken back as well");
        p.pullBusy = false;
        p.current = PullState::Approaching;
        Check(DecidePull(p, pol) == PullState::Marking, "over: the pull goes on");
    }

    // the record: once per unit and gap
    Check(OwnPullIsNewRecord(false, 0) && !OwnPullIsNewRecord(true, 0) && !OwnPullIsNewRecord(true, kOwnPullRecordGapMs - 1) &&
              OwnPullIsNewRecord(true, kOwnPullRecordGapMs),
          "a refused attack that is made every tick is one record");
    Check(kOwnPullHoldMs <= kHoldStaleMs && kOwnPullHoldMs >= 2000, "the party's hold is a few seconds and within the published limit");
    Check(LivenessRepeatEvent("own_pull") && !LivenessCountsEvent("own_pull"), "the record is no progress of the session");
}

void TestArrivalHold()
{
    Check(!ArrivalHoldCovers(kArrivalHoldOff, true) && ArrivalHoldCovers(kArrivalHoldHeroic, true) &&
              !ArrivalHoldCovers(kArrivalHoldHeroic, false) && ArrivalHoldCovers(kArrivalHoldAll, false),
          "the arrival hold follows its setting: heroic by default, a normal dungeon only with 2");
    ArrivalFacts f;
    f.held = f.arrival = true;
    Check(DecideArrival(f) == ArrivalVerdict::NoVictim && ArrivalBlocksAttack(DecideArrival(f)), "nothing has the unit yet: held");
    f.hasVictim = f.victimIsLeader = true;
    Check(DecideArrival(f) == ArrivalVerdict::Approaching && ArrivalBlocksAttack(DecideArrival(f)),
          "the unit has the tank as victim and is on its way: still held (the hold used to end here)");
    f.msSinceLeaderVictim = 2000;
    f.msArrived = 600;
    Check(DecideArrival(f) == ArrivalVerdict::Settling && ArrivalPending(DecideArrival(f)), "arrived, the settle time is not over: held");
    f.msArrived = kArrivalSettleMs;
    Check(DecideArrival(f) == ArrivalVerdict::Settled && !ArrivalBlocksAttack(DecideArrival(f)), "settled at the tank: the party fights");
    f.msArrived = 0;
    f.msSinceLeaderVictim = kArrivalMaxMs - 1;
    Check(ArrivalBlocksAttack(DecideArrival(f)), "a unit that does not come is waited for up to the bound");
    f.msSinceLeaderVictim = kArrivalMaxMs;
    Check(DecideArrival(f) == ArrivalVerdict::TimedOut && !ArrivalBlocksAttack(DecideArrival(f)), "and no longer");
    f.msSinceLeaderVictim = 100;
    f.victimIsMember = true;
    Check(DecideArrival(f) == ArrivalVerdict::MemberBeaten && !ArrivalBlocksAttack(DecideArrival(f)),
          "the unit attacks a member: normal fighting at once");
    f.victimIsMember = false;
    f.packBeatsMember = true;
    Check(DecideArrival(f) == ArrivalVerdict::MemberBeaten, "a unit of the pack attacks a member: the whole pack is released");
    f.packBeatsMember = false;
    f.victimIsLeader = false;
    Check(DecideArrival(f) == ArrivalVerdict::Other && !ArrivalBlocksAttack(DecideArrival(f)),
          "a victim that is neither the tank nor a member does not hold");
    f.arrival = false;
    f.hasVictim = true;
    Check(!ArrivalBlocksAttack(DecideArrival(f)), "without the arrival mode the hold ends with any victim, as before");
    f.hasVictim = false;
    Check(ArrivalBlocksAttack(DecideArrival(f)) == BossOpenBlocksAttack(true, false), "and holds without one, as before");
    f = ArrivalFacts();
    Check(DecideArrival(f) == ArrivalVerdict::Free && !ArrivalBlocksAttack(DecideArrival(f)), "a unit that is not held is the class AI's");
    Check(ArrivedAtLeader(kArrivalReachYd, true) && !ArrivedAtLeader(kArrivalReachYd + 1.0f, true) && ArrivedAtLeader(25.0f, false),
          "arrived: next to the tank, or standing still where it is");
    Check(kOwnPullArrivalHoldMs >= kArrivalMaxMs && kOwnPullArrivalHoldMs <= 10000, "the own pull's hold outlasts the wait and stays bounded");

    // the controller's verdict goes on while the pack has not arrived, unless a member is beaten
    BossOpenFacts b;
    b.enabled = b.row = b.leaderAlive = true;
    b.pull = PullState::Established;
    b.leaderIsVictim = true;
    Check(DecideBossOpen(b) == BossOpen::LeaderIsVictim, "no arrival wait: the pull made ends the hold, as before");
    b.arrivalPending = true;
    Check(DecideBossOpen(b) == BossOpen::Hold, "arrival pending: the hold goes on after the pull is made");
    b.pull = PullState::Initiating;
    b.msLeaderEngaged = kBossOpenLeaderMs;
    Check(DecideBossOpen(b) == BossOpen::Hold, "and while the pull is under way, whatever the engaged time");
    b.memberIsVictim = true;
    Check(DecideBossOpen(b) == BossOpen::LeaderIsVictim, "a member beaten ends it at once");
    Check(LivenessRepeatEvent("arrival_hold") && !LivenessCountsEvent("arrival_hold"), "the record is no progress of the session");
}

void TestTankOpensPack()
{
    // which rows the hold covers: a boss row follows TankOpensBoss alone, any other row TankOpensPack
    for (uint32_t pack : {kTankOpensPackOff, kTankOpensPackHeroic, kTankOpensPackAll})
        for (bool heroic : {false, true})
        {
            Check(OpenHoldCovers(true, true, pack, heroic), "a boss row is held with TankOpensBoss, whatever TankOpensPack says");
            Check(!OpenHoldCovers(true, false, pack, heroic), "TankOpensBoss 0: no boss row is held, whatever TankOpensPack says");
        }
    Check(!OpenHoldCovers(false, true, kTankOpensPackOff, true) && !OpenHoldCovers(false, true, kTankOpensPackOff, false),
          "TankOpensPack 0: no pack row is held, heroic or not");
    Check(OpenHoldCovers(false, false, kTankOpensPackHeroic, true), "TankOpensPack 1: a pack row of a heroic dungeon is held");
    Check(!OpenHoldCovers(false, true, kTankOpensPackHeroic, false),
          "TankOpensPack 1: a pack row of a normal dungeon is not held (as before), whatever TankOpensBoss says");
    Check(OpenHoldCovers(false, false, kTankOpensPackAll, false) && OpenHoldCovers(false, false, kTankOpensPackAll, true),
          "TankOpensPack 2: a pack row is held in every dungeon");

    // the verdict for a held pack row is the boss row's: the same releases, the same bound
    BossOpenFacts f;
    f.enabled = OpenHoldCovers(false, false, kTankOpensPackHeroic, true);
    f.row = true;
    f.leaderAlive = true;
    f.pull = PullState::Approaching;
    Check(DecideBossOpen(f) == BossOpen::Hold, "a heroic pack row's pull under way: the party is held");
    f.leaderIsVictim = true;
    Check(DecideBossOpen(f) == BossOpen::LeaderIsVictim, "the pack attacks the leader: released at once");
    f.leaderIsVictim = false;
    f.orderGiven = true;
    f.msSinceOrder = kBossOpenMaxAfterOrderMs;
    f.pull = PullState::Establishing;
    Check(DecideBossOpen(f) == BossOpen::TimedOut, "6 s after the order: released, a fight never waits longer");
    f.enabled = OpenHoldCovers(false, true, kTankOpensPackHeroic, false);
    Check(DecideBossOpen(f) == BossOpen::Off, "the same row in a normal dungeon: nobody is held, as before");
}

void TestHeroicRest()
{
    PartyFacts f = Party();
    Check(LowestRestHealthPct(f) == 100.0f && !NeedsRest(f, 85.0f), "a rested party needs no rest");
    f.members[3].healthPct = 70.0f;
    Check(LowestRestHealthPct(f) == 70.0f && NeedsRest(f, 85.0f), "a member at 70% needs rest below 85%");
    Check(!NeedsRest(f, 70.0f) && !NeedsRest(f, 50.0f), "not at or below the limit itself");
    Check(!NeedsRest(f, 0.0f), "a limit of 0 asks for no rest");

    // who is not waited for
    f.members[3].alive = false;
    Check(!NeedsRest(f, 85.0f), "a dead member is the run back's, not the rest's");
    f.members[3].alive = true;
    f.members[3].sameMap = false;
    Check(!NeedsRest(f, 85.0f), "a member on another map is not waited for");
    f.members[3].sameMap = true;
    f.members[3].returningFar = true;
    Check(!NeedsRest(f, 85.0f), "a bot walking back from far away is judged by its distance alone");
    f.members[3].returningFar = false;
    f.members[3].inCombat = true;
    Check(!NeedsRest(f, 85.0f), "a member in a fight is no rest");
    f.members[3].inCombat = false;
    f.members[0].healthPct = 60.0f;  // the leader itself counts
    Check(LowestRestHealthPct(f) == 60.0f && NeedsRest(f, 85.0f), "the leader's own health counts");

    // the pause: as always in a normal dungeon, longer only in a heroic one that has a member to wait for
    constexpr uint32_t kBase = 3000, kRest = 20000;
    Check(PostCombatPauseMs(kBase, false, true, kRest) == kBase, "a normal dungeon: the pause is the one every fight gets");
    Check(PostCombatPauseMs(kBase, true, false, kRest) == kBase, "a heroic dungeon with a rested party: the same");
    Check(PostCombatPauseMs(kBase, true, true, kRest) == kRest, "a heroic dungeon with a hurt member: the rest bound");
    Check(PostCombatPauseMs(kBase, true, true, 0) == kBase, "HeroicRestSeconds 0 asks for no rest");
    Check(PostCombatPauseMs(kBase, true, true, kBase) == kBase && PostCombatPauseMs(30000, true, true, 10000) == 30000,
          "the rest never shortens the pause");

    // in the state machine: the party stays in PostCombat for the rest bound, then the readiness decides
    ActiveFacts a;
    a.current = LeadState::PostCombat;
    a.walkReady = true;
    a.postCombatMinMs = PostCombatPauseMs(kBase, true, true, kRest);
    a.msInState = kBase + 1000;
    Check(DecideActive(a).next == LeadState::PostCombat, "a hurt heroic party is still held after the ordinary pause");
    a.msInState = kRest - 1;
    Check(DecideActive(a).next == LeadState::PostCombat, "... until the bound");
    a.msInState = kRest;
    Check(DecideActive(a).next == LeadState::Travelling, "... and walks on at the bound, hurt or not");
    a.postCombatMinMs = PostCombatPauseMs(kBase, true, false, kRest);
    a.msInState = kBase + 1000;
    Check(DecideActive(a).next == LeadState::Travelling, "the pass that finds the party rested ends the pause");
    a.postCombatMinMs = PostCombatPauseMs(kBase, false, true, kRest);
    Check(DecideActive(a).next == LeadState::Travelling, "a normal dungeon walks on after the ordinary pause as before");
    // the pull controller's side: no new pull while the party rests, and no clock of the pull runs
    Check(PartyRests(true, 0, kBase, kRest) && PartyRests(true, kRest - 1, kBase, kRest) && !PartyRests(true, kRest, kBase, kRest),
          "the rest lasts from the end of the fight to the bound");
    Check(!PartyRests(true, 1000, kBase, kBase), "the ordinary pause is no rest: a normal dungeon pulls as before");
    Check(!PartyRests(false, 1000, kBase, kRest), "only the pause after a fight is a rest");
    PullFacts p;
    p.pullablePack = p.packAlive = p.inPullRange = p.partyReady = p.targetMarked = true;
    p.resting = true;
    PullPolicy const policy;
    for (PullState s : {PullState::None, PullState::Approaching, PullState::WaitingParty, PullState::WaitingPatrol, PullState::Marking})
    {
        p.current = s;
        Check(DecidePull(p, policy) == PullState::Approaching, "a resting party does not mark or pull a pack in range");
    }
    p.partyReady = false;
    p.current = PullState::WaitingParty;
    p.msInState = policy.partyWaitMaxMs;
    Check(DecidePull(p, policy) == PullState::Approaching, "the rest is no failed party wait");
    p.partyReady = true;
    p.msInState = 0;
    p.current = PullState::Initiating;
    Check(DecidePull(p, policy) == PullState::Initiating, "a pull already ordered goes on");
    p.current = PullState::Approaching;
    p.leaderInCombat = p.packEngaged = true;
    Check(DecidePull(p, policy) == PullState::Established, "a pack that attacks the resting party is fought");
    p.leaderInCombat = p.packEngaged = p.resting = false;
    Check(DecidePull(p, policy) == PullState::Marking, "rested: the pull goes ahead");
    Check(std::string(RestEndReason(LeadState::Combat, false, true)) == "fight" &&
              std::string(RestEndReason(LeadState::BossCombat, false, false)) == "fight" &&
              std::string(RestEndReason(LeadState::WipeRecovery, false, false)) == "other" &&
              std::string(RestEndReason(LeadState::WaitingReady, true, true)) == "other" &&
              std::string(RestEndReason(LeadState::PostCombat, false, false)) == "rested" &&
              std::string(RestEndReason(LeadState::Travelling, false, true)) == "limit",
          "the record names how the rest ended");
    f = Party();
    f.members[3].healthPct = 70.0f;
    f.members[3].online = false;
    Check(!NeedsRest(f, 85.0f), "an offline member is not waited for");
    Check(LivenessRepeatEvent("rest_hold") && !LivenessCountsEvent("rest_hold"), "the record is no progress of the session");
}

void TestBleedRest()
{
    // A tank that bleeds out below half health, out of combat, with a healer that can act
    auto bleeder = []()
    {
        PartyFacts f = Party();
        f.members[0].healthPct = 40.0f;
        f.members[0].dotPctPerSec = 2.2f;
        return f;
    };
    PartyFacts f = bleeder();
    Check(IsBleeding(f.members[0]) && !IsBleeding(f.members[1]), "a member that loses 2 % of its health per second bleeds");
    Check(BleedRestHold(f), "a bleeding member under half health with a healer at hand: the rest is held");
    f = Party();
    f.members[0].healthPct = 40.0f;
    Check(!BleedRestHold(f), "no aura: decided as before");
    f.members[0].dotPctPerSec = 0.4f;
    Check(!IsBleeding(f.members[0]) && !BleedRestHold(f), "a weak poison or disease (0.4 % per second) is no bleed");
    f.members[0].dotPctPerSec = kBleedMinPctPerSec;
    Check(BleedRestHold(f), "the line itself counts");
    f = bleeder();
    f.members[0].healthPct = 50.0f;
    Check(!BleedRestHold(f), "at half health the rest is not held for it (a healer's own reach)");
    f.members[0].healthPct = 55.0f;
    Check(!BleedRestHold(f) && BleedRestHold(f, true), "once held it goes on past half health");
    f.members[0].healthPct = 90.0f;
    Check(!BleedRestHold(f) && BleedRestHold(f, true), "... past the healer's own 85 %: the bite ends only at full health");
    f.members[0].healthPct = 100.0f;
    Check(!BleedRestHold(f, true), "... and ends at full health");
    f.members[0].healthPct = 90.0f;
    f.members[0].dotPctPerSec = 0.0f;
    Check(!BleedRestHold(f, true), "the aura gone (the bite ended): nothing to hold for");

    // no healer that can act: the hold would wait for a death only
    f = bleeder();
    f.members[2].alive = false;
    Check(!BleedRestHold(f), "the healer is dead");
    f = bleeder();
    f.members[2].manaPct = 10.0f;
    Check(!BleedRestHold(f), "the healer has no mana");
    f.members[2].usesMana = false;
    Check(BleedRestHold(f), "a healer with no mana pool is not out of mana");
    f = bleeder();
    f.members[2].distance = kBleedHealerReachYd + 1.0f;
    Check(!BleedRestHold(f), "the healer is out of reach");
    f = bleeder();
    f.members[2].sameMap = false;
    Check(!BleedRestHold(f), "the healer is on another map");
    f = bleeder();
    f.members[2].online = false;
    Check(!BleedRestHold(f), "the healer is offline");
    f = bleeder();
    f.members[2].isHealerRole = false;
    Check(!BleedRestHold(f), "nobody has the healer's role");
    f = bleeder();
    f.members[0].inCombat = true;
    Check(!BleedRestHold(f), "in a fight there is no rest");
    f = bleeder();
    f.members[0].alive = false;
    Check(!BleedRestHold(f), "a dead member is the run back's");
    f = bleeder();
    f.members[0].returningFar = true;
    Check(!BleedRestHold(f), "a bot walking back from far away is judged by its distance alone");
    f = bleeder();
    f.members[2].dotPctPerSec = 3.0f;
    f.members[2].healthPct = 30.0f;
    f.members[0].dotPctPerSec = 0.0f;
    f.members[0].healthPct = 100.0f;
    Check(BleedRestHold(f), "a bleeding healer is held for as well: it heals itself");

    // the pause: its own, longer bound while the hold is on; the ordinary bounds otherwise
    constexpr uint32_t kBase = 3000, kRest = 20000, kBleed = 60000;
    Check(PostCombatPauseMs(kBase, true, true, kRest, true, kBleed) == kBleed, "bleeding: the bleed bound");
    Check(PostCombatPauseMs(kBase, true, true, kRest, false, kBleed) == kRest, "no bleed: the rest bound as before");
    Check(PostCombatPauseMs(kBase, true, true, kRest) == kRest, "the old call decides as before");
    Check(PostCombatPauseMs(kBase, true, true, kRest, true, 0) == kRest, "HeroicRestBleedSeconds 0: no extension");
    Check(PostCombatPauseMs(kBase, true, true, kRest, true, kRest) == kRest && PostCombatPauseMs(kBase, true, true, kRest, true, 10000) == kRest,
          "a bound not above the rest bound has no effect");
    Check(PostCombatPauseMs(kBase, false, true, kRest, true, kBleed) == kBase, "a normal dungeon is left as it was");
    Check(PostCombatPauseMs(kBase, true, false, kRest, false, kBleed) == kBase, "nobody needs rest and nobody bleeds: the ordinary pause");
    Check(PostCombatPauseMs(kBase, true, true, 0, true, kBleed) == kBase, "HeroicRestSeconds 0 asks for no rest: no bleed hold either");
    Check(PostCombatPauseMs(kBase, true, false, kRest, true, kBleed) == kBleed,
          "a bleeder above the rest health (the bite is on up to full health) is still held for");

    // the settings that switch the rest off switch the bleed hold off too, and a bound that is no longer is no hold
    Check(BleedHoldEnabled(kRest, kBleed, 85.0f), "the defaults: the bleed hold exists");
    Check(!BleedHoldEnabled(0, kBleed, 85.0f), "HeroicRestSeconds 0: no rest, no bleed hold");
    Check(!BleedHoldEnabled(kRest, kBleed, 0.0f), "HeroicRestHealthPct 0: no rest, no bleed hold");
    Check(!BleedHoldEnabled(kRest, 0, 85.0f), "HeroicRestBleedSeconds 0: no extension");
    Check(!BleedHoldEnabled(kRest, kRest, 85.0f) && !BleedHoldEnabled(kRest, kRest - 1, 85.0f),
          "a bleed bound not above the rest bound is no hold (and holds nothing up to full health)");

    // in the state machine: the party stays in PostCombat to the bleed bound, then it walks on, saved or not
    ActiveFacts a;
    a.current = LeadState::PostCombat;
    a.walkReady = true;
    a.postCombatMinMs = PostCombatPauseMs(kBase, true, true, kRest, true, kBleed);
    a.msInState = kRest + 5000;
    Check(DecideActive(a).next == LeadState::PostCombat, "held past the rest bound while the member bleeds");
    a.msInState = kBleed - 1;
    Check(DecideActive(a).next == LeadState::PostCombat, "... until its own bound");
    a.msInState = kBleed;
    Check(DecideActive(a).next == LeadState::Travelling, "... and walks on at it");
    a.postCombatMinMs = PostCombatPauseMs(kBase, true, true, kRest, false, kBleed);
    a.msInState = kRest + 5000;
    Check(DecideActive(a).next == LeadState::Travelling, "no bleeder: the rest bound as before");
    Check(PartyRests(true, kBleed - 1, kBase, PostCombatPauseMs(kBase, true, true, kRest, true, kBleed)) &&
              !PartyRests(true, kBleed, kBase, PostCombatPauseMs(kBase, true, true, kRest, true, kBleed)),
          "no new pull while the bleed hold lasts, and none of its clocks beyond it");
}

void TestHealProbe()
{
    PartyFacts f = Party();
    Check(HealProbeSubject(f) == -1, "nobody is hurt: no probe");
    f.members[3].healthPct = 40.0f;
    Check(HealProbeSubject(f) == 3, "a member under half health with a healer near");
    f.members[4].healthPct = 30.0f;
    Check(HealProbeSubject(f) == 4, "the lowest member is the subject");
    f.members[4].dotPctPerSec = 2.2f;
    f.members[4].healthPct = 45.0f;
    Check(HealProbeSubject(f) == 4, "a member that bleeds is the subject over a lower one that does not");
    f.members[3].dotPctPerSec = 3.0f;
    Check(HealProbeSubject(f) == 3, "of two that bleed, the lower one");
    f.members[3].dotPctPerSec = 0.0f;
    f.members[4].dotPctPerSec = 0.0f;
    f.members[4].healthPct = 50.0f;
    f.members[3].healthPct = 50.0f;
    Check(HealProbeSubject(f) == -1, "half health itself is no case");
    f = Party();
    f.members[3].healthPct = 40.0f;
    f.members[2].alive = false;
    Check(HealProbeSubject(f) == -1, "no living healer: the probe has nothing to ask");
    f = Party();
    f.members[3].healthPct = 40.0f;
    f.members[2].distance = kBleedHealerReachYd + 1.0f;
    Check(HealProbeSubject(f) == -1, "the healer is out of reach");
    f = Party();
    f.members[3].healthPct = 40.0f;
    f.members[1].inCombat = true;
    Check(HealProbeSubject(f) == -1, "a fight is on: no probe");
    f = Party();
    f.members[3].healthPct = 40.0f;
    f.members[3].alive = false;
    Check(HealProbeSubject(f) == -1, "a dead member is not healed");
    f.members[3].alive = true;
    f.members[3].returningFar = true;
    Check(HealProbeSubject(f) == -1, "a bot on its way back is not the healer's case");
    f.members[3].returningFar = false;
    f.members[3].sameMap = false;
    Check(HealProbeSubject(f) == -1, "a member on another map is not");
    f = Party();
    f.members[2].healthPct = 20.0f;
    Check(HealProbeSubject(f) == 2, "the healer itself may be the subject");

    // when a probe is written: after the member has stood low for 5 s, then every 3 s, 20 in a run
    Check(!HealProbeDue(0, 0, 0, 0, true), "no low spell: no probe");
    Check(!HealProbeDue(kHealProbeAfterMs - 1, 0, 0, 0, true), "an ordinary heal is not asked about");
    Check(HealProbeDue(kHealProbeAfterMs, 0, 0, 0, true), "the first probe after 5 s");
    Check(!HealProbeDue(kHealProbeAfterMs + 1000, kHealProbeEveryMs - 1, 1, 1, true), "the next one waits 2 s");
    Check(HealProbeDue(kHealProbeAfterMs + 4000, kHealProbeEveryMs, 1, 1, true), "... and comes at 2 s");
    Check(HealProbeDue(kHealProbeAfterMs, 100, 3, 0, true), "a new low spell starts its own series, whatever the last one was");
    // two budgets: the wipes of an earlier fight (a member that does not bleed) must not use up the bleed's
    Check(HealProbeDue(60000, kHealProbeEveryMs, kHealProbeCapBleed - 1, 5, true), "the 20th probe of a bleeding member is written");
    Check(!HealProbeDue(60000, 60000, kHealProbeCapBleed, 5, true) && !HealProbeDue(60000, 60000, kHealProbeCapBleed, 0, true),
          "none beyond the 20 of a bleeding member");
    Check(HealProbeDue(60000, kHealProbeEveryMs, kHealProbeCapPlain - 1, 2, false), "the 5th probe of another member is written");
    Check(!HealProbeDue(60000, 60000, kHealProbeCapPlain, 0, false), "none beyond the 5 for a member that does not bleed");
    Check(HealProbeDue(60000, 60000, kHealProbeCapPlain, 0, true), "... and the 5 used by them do not take the bleed's 20");
    Check(HealProbeCap(true) == 20 && HealProbeCap(false) == 5, "the budgets are 20 and 5");
    Check(kHealProbeEveryMs < 2000, "the interval is below the guard pass's own, which a delayed pass would skip every other time");
    Check(LivenessRepeatEvent("heal_probe") && !LivenessCountsEvent("heal_probe"), "the record is no progress of the session");
}

void TestThreatTable()
{
    using namespace DungeonThreat;
    // the vocabulary
    Check(ParseCc("polymorph") == Cc::Polymorph && ParseCc("turn_evil") == Cc::TurnEvil && ParseCc("sap") == Cc::Sap,
          "crowd control kinds by name");
    Check(ParseCc("") == Cc::Count && ParseCc("none") == Cc::Count && ParseCc("Polymorph") == Cc::Count, "a name that is no kind");
    Check(std::string(CcName(Cc::Hibernate)) == "hibernate" && std::string(CcName(Cc::Count)).empty(), "kind names");
    Check(static_cast<int>(Cc::Count) == 16 && static_cast<int>(Cc::Roots) == 6 && static_cast<int>(Cc::SapLow) == 15 &&
              ParseCc("sap_low") == Cc::SapLow && std::string(CcName(Cc::SapLow)) == "sap_low", "the bit order of the kinds is part of the data format");
    Check(HealsOthers == 1u && Boss == (1u << 11) && Weak == (1u << 14) && Ranged == (1u << 17) && CcWorthLow == (1u << 18) &&
              static_cast<int>(Prio::RangedCaster) == 4 && static_cast<int>(Prio::Melee) == 5,
          "the flag bits are part of the data format");

    // lists
    std::vector<uint32_t> const ids = ParseIdList("17309,17306,x,,5");
    Check(ids.size() == 3 && ids[0] == 17309 && ids[1] == 17306 && ids[2] == 5, "an id list skips what is no number");
    Check(ParseIdList("").empty() && ParseIdList(",,").empty(), "an empty list");
    std::vector<uint32_t> const longIds = ParseIdList("99999999999999999999999,4294967295,4294967296,7");
    Check(longIds.size() == 2 && longIds[0] == 4294967295u && longIds[1] == 7, "a number too long for 32 bits is skipped, never thrown");
    auto const plan = ParseCcPlan("17309:polymorph,17306:trap,5:none,x:sap,9");
    Check(plan.size() == 2 && plan[0].first == 17309 && plan[0].second == Cc::Polymorph && plan[1].second == Cc::Trap,
          "a crowd control plan skips what does not parse");

    // one row
    Row r;
    r.entry = 18331;
    r.normalEntry = 18331;
    r.ccMask = (1u << static_cast<unsigned>(Cc::Polymorph)) | (1u << static_cast<unsigned>(Cc::Fear));
    r.ccMaskRaw = r.ccMask | (1u << static_cast<unsigned>(Cc::Sap));
    r.flags = ManaBurn | Caster;
    r.immuneMechanics = (1ull << 26) | (1ull << 30);
    r.spells = "34930:MI,34931:MI,12:C,7:D";
    r.planCc = {Cc::Fear, Cc::Banish, Cc::Fear};
    Check(HasFlag(r, ManaBurn) && HasFlag(r, Caster) && !HasFlag(r, Boss), "flags");
    Check(CcAllowed(r, Cc::Polymorph) && !CcAllowed(r, Cc::Sap) && !CcAllowed(r, Cc::Count), "only the allowed mask counts");
    Check(CcWorks(r, Cc::Sap) && !CcWorks(r, Cc::Hex), "the raw mask says what works on the type");
    Check(ImmuneToMechanic(r, 26) && ImmuneToMechanic(r, 30) && !ImmuneToMechanic(r, 12) && !ImmuneToMechanic(r, 64), "mechanic immunity bits");
    std::vector<Cc> const choices = CcChoices(r);
    Check(choices.size() == 2 && choices[0] == Cc::Fear && choices[1] == Cc::Polymorph,
          "the preferred kind first, a kind that is not allowed never offered, no repeats");
    auto const mana = SpellsWithLetter(r, 'M');
    Check(mana.size() == 2 && mana[0] == 34930 && mana[1] == 34931, "spells with a letter");
    Check(SpellsWithLetter(r, 'C').size() == 1 && SpellsWithLetter(r, 'C')[0] == 12 && SpellsWithLetter(r, 'H').empty(),
          "the letters are looked for after the colon only");
    Row weak;
    weak.flags = Weak | CcNever;
    Check(CcChoices(weak).empty(), "a unit with no allowed kind has no choices");

    // the table
    Table table;
    Check(table.Find(5) == nullptr && table.Size() == 0, "an empty table finds nothing");
    Row heal;
    heal.entry = 17309;
    heal.normalEntry = 17309;
    heal.prio = Prio::Healer;
    heal.orderKey = 10;
    Row heroicHeal = heal;
    heroicHeal.entry = 18058;
    heroicHeal.difficulty = 1;
    Row dog;
    dog.entry = 17280;
    dog.normalEntry = 17280;
    dog.weak = true;
    dog.orderKey = 0;
    Row melee;
    melee.entry = 17455;
    melee.normalEntry = 17455;
    melee.prio = Prio::Melee;
    melee.orderKey = 50;
    table.Add(heal);
    table.Add(heroicHeal);
    table.Add(dog);
    table.Add(melee);
    Check(table.Size() == 4 && table.Find(18058) && table.Find(18058)->difficulty == 1 && table.Find(18058)->normalEntry == 17309,
          "a heroic entry has its own row and names the normal entry");
    Check(table.Find(17309)->prio == Prio::Healer && table.Find(1) == nullptr, "lookup by entry");
    table.Add(heal);
    Check(table.Size() == 4, "a row of the same entry replaces the old one");

    // plans
    PlanTable plans;
    Plan pack;
    pack.mapId = 543;
    pack.entries = {17306, 17309};
    pack.kill = {17309, 17306};
    Plan small;
    small.mapId = 543;
    small.entries = {17309};
    small.kill = {17309};
    Plan other;
    other.mapId = 542;
    other.entries = {17306, 17309};
    Plan boss;
    boss.boss = true;
    boss.mapId = 543;
    boss.entries = {17308};
    boss.kill = {17540};
    boss.interrupt = {30686};
    plans.Add(small);
    plans.Add(pack);
    plans.Add(other);
    plans.Add(boss);
    Check(plans.Size() == 4, "plans");
    Plan const* hit = plans.FindPack(543, {17455, 17309, 17306});
    Check(hit && hit->entries.size() == 2 && hit->kill[0] == 17309, "the pack plan with the most entries that fit wins");
    Plan const* partial = plans.FindPack(543, {17309, 17455});
    Check(partial && partial->entries.size() == 1, "a plan fits only when all its entries are there");
    Check(plans.FindPack(543, {17455}) == nullptr && plans.FindPack(999, {17306, 17309}) == nullptr, "no plan: none; another map: none");
    Check(plans.FindPack(542, {17306, 17309}) && plans.FindPack(542, {17306, 17309})->mapId == 542, "plans are per map");
    Plan const* b = plans.FindBoss(17308);
    Check(b && b->boss && b->kill.size() == 1 && b->interrupt.size() == 1 && b->interrupt[0] == 30686, "a boss plan by boss entry");
    Check(plans.FindBoss(17306) == nullptr && plans.FindBoss(17540) == nullptr, "a pack member is no boss");

    // the kill order
    std::vector<uint32_t> const group = {17455, 17280, 17309, 17306};
    std::vector<uint32_t> const byRow = KillOrder(table, nullptr, group, false);
    Check(byRow.size() == 4 && byRow[0] == 17280 && byRow[1] == 17309 && byRow[2] == 17455 && byRow[3] == 17306,
          "without a plan: weak first, then the class, units the table does not know last");
    std::vector<uint32_t> const byPlan = KillOrder(table, &pack, group, false);
    Check(byPlan[0] == 17309 && byPlan[1] == 17306 && byPlan[2] == 17280 && byPlan[3] == 17455,
          "a plan's kill list decides the units it names, the others follow by class");
    Check(KillOrder(table, nullptr, {}, false).empty(), "no units, no order");
    Row same1 = melee, same2 = melee;
    same1.entry = 1;
    same2.entry = 2;
    table.Add(same1);
    table.Add(same2);
    std::vector<uint32_t> const tie = KillOrder(table, nullptr, {2, 1}, false);
    Check(tie[0] == 2 && tie[1] == 1, "equal keys keep the given order");

    // the heroic row decides in a heroic fight
    Row hMelee = melee;
    hMelee.entry = 17456;
    hMelee.difficulty = 1;
    hMelee.prio = Prio::Healer;
    hMelee.orderKey = 10;
    table.Add(hMelee);
    Check(table.FindMode(17455, true) && table.FindMode(17455, true)->entry == 17456 &&
              table.FindMode(17455, false)->entry == 17455 && table.FindMode(17280, true)->entry == 17280 &&
              table.FindMode(5, true) == nullptr,
          "a mode finds its row, a unit with no heroic row falls back to the normal one");
    std::vector<uint32_t> const normalFight = KillOrder(table, nullptr, {17455, 17309}, false);
    std::vector<uint32_t> const heroicFight = KillOrder(table, nullptr, {17455, 17309}, true);
    Check(normalFight[0] == 17309 && heroicFight[0] == 17455 && heroicFight[1] == 17309,
          "the kill order of a heroic fight reads the heroic rows");
}

void TestKickList()
{
    using namespace DungeonThreat;
    // the setting: 0 never, 1 heroic dungeons, 2 every dungeon
    Check(!KickListCovers(0, true) && KickListCovers(1, true) && !KickListCovers(1, false) && KickListCovers(2, false),
          "the kick list is for heroic dungeons by default, every dungeon with 2, never with 0");

    // the table column: ids, none, or no list
    Row row;
    ParseKick("34945,22883", row);
    Check(row.kick.size() == 2 && !row.kickNone && HasKickList(row) && KickListed(row, 22883) && !KickListed(row, 1),
          "a kick column of ids is a list");
    ParseKick("none", row);
    Check(row.kick.empty() && row.kickNone && HasKickList(row) && !KickListed(row, 22883), "none is a list that holds nothing");
    ParseKick("", row);
    Check(!row.kickNone && !HasKickList(row), "an empty column is a unit with no list");
    ParseKick("12,x,34", row);
    Check(row.kick.size() == 2 && !row.kickNone, "an item that is no number is skipped, never thrown on");

    Row healer;
    healer.entry = 18317;
    healer.kick = {34945};
    Row mute;
    mute.entry = 17653;
    mute.kickNone = true;
    Row plain;
    plain.entry = 17280;
    Row weakRow;
    weakRow.weak = true;
    Plan bossPlan;
    bossPlan.boss = true;
    bossPlan.entries = {24201};
    bossPlan.interrupt = {777};

    auto verdict = [&](Row const* r, Plan const* plan, uint32_t spell, IntDanger danger, bool kickable, uint32_t castMs, bool covered = true)
    {
        KickFacts f = KickFactsOf(r, plan, spell);
        f.covered = covered;
        f.danger = danger;
        f.kickable = kickable;
        f.castMs = castMs;
        return JudgeKick(f);
    };
    // list hit: a must-stop, whatever the runtime judgement says (a big hit that is only damage, a heal)
    Check(verdict(&healer, nullptr, 34945, IntDanger::Damage, true, 3500) == KickVerdict::Listed &&
              verdict(&healer, nullptr, 34945, IntDanger::Minor, true, 3500) == KickVerdict::Listed,
          "a cast on the unit's list is ordered");
    Check(KickDanger(KickVerdict::Listed, IntDanger::Minor) == IntDanger::Dangerous && IntMustStop(KickDanger(KickVerdict::Listed, IntDanger::Damage)) &&
              KickDanger(KickVerdict::Fallback, IntDanger::Dangerous) == IntDanger::Dangerous &&
              KickDanger(KickVerdict::Off, IntDanger::Damage) == IntDanger::Damage,
          "a listed cast is a must-stop; the others keep their judgement");
    // a stun-only cast on the list stays ordered (the stun is the answer)
    Check(verdict(&healer, nullptr, 34945, IntDanger::Dangerous, false, 3500) == KickVerdict::Listed,
          "a listed cast that only a stun can stop is still ordered");
    // list miss: a unit with a list gets no order for another cast, even a heal
    Check(verdict(&healer, nullptr, 99, IntDanger::Dangerous, true, 3500) == KickVerdict::NotListed &&
              !KickOrders(KickVerdict::NotListed),
          "a unit with a list gets no order for another cast, a dangerous one too");
    // kick=none
    Check(verdict(&mute, nullptr, 12739, IntDanger::Dangerous, true, 3000) == KickVerdict::None && !KickOrders(KickVerdict::None),
          "kick=none: nothing of the unit is ordered");
    // a boss plan's interrupt list is the boss's list
    Check(verdict(nullptr, &bossPlan, 777, IntDanger::Minor, true, 2000) == KickVerdict::Listed &&
              verdict(nullptr, &bossPlan, 778, IntDanger::Dangerous, true, 2000) == KickVerdict::NotListed &&
              verdict(&plain, &bossPlan, 777, IntDanger::Minor, true, 2000) == KickVerdict::Listed,
          "a boss plan's list orders its spells and closes the boss to the others");
    Check(verdict(&healer, &bossPlan, 777, IntDanger::Minor, true, 2000) == KickVerdict::Listed &&
              verdict(&healer, &bossPlan, 34945, IntDanger::Minor, true, 2000) == KickVerdict::Listed,
          "the row's list and the boss plan's list add");
    // fallback: no list (no row, a row with no fact)
    Check(verdict(&plain, nullptr, 5, IntDanger::Dangerous, true, 2000) == KickVerdict::Fallback &&
              verdict(nullptr, nullptr, 5, IntDanger::Dangerous, true, 2000) == KickVerdict::Fallback && KickOrders(KickVerdict::Fallback),
          "a unit with no list is ordered for a dangerous cast a kick can answer");
    Check(verdict(&plain, nullptr, 5, IntDanger::Damage, true, 2000) == KickVerdict::Skipped &&
              verdict(&plain, nullptr, 5, IntDanger::Minor, true, 2000) == KickVerdict::Skipped && !KickOrders(KickVerdict::Skipped),
          "the fallback is the danger 3 rule: a hit is no order without a list");
    Check(verdict(&plain, nullptr, 5, IntDanger::Dangerous, false, 2000) == KickVerdict::Skipped,
          "the fallback orders no cast that only a stun can stop");
    Check(verdict(&plain, nullptr, 5, IntDanger::Dangerous, true, kKickFallbackMinCastMs - 1) == KickVerdict::Skipped &&
              verdict(&plain, nullptr, 5, IntDanger::Dangerous, true, kKickFallbackMinCastMs) == KickVerdict::Fallback,
          "the fallback orders no cast shorter than a second");
    Check(verdict(&weakRow, nullptr, 5, IntDanger::Dangerous, true, 2000) == KickVerdict::Skipped, "the fallback orders no cast of a weak unit");
    Row weakBoss = weakRow;
    weakBoss.flags = Boss;
    Check(verdict(&weakBoss, nullptr, 5, IntDanger::Dangerous, true, 2000) == KickVerdict::Fallback, "a boss is never weak");
    // off: every cast is judged as before
    Check(verdict(&healer, nullptr, 99, IntDanger::Minor, false, 100, false) == KickVerdict::Off && KickOrders(KickVerdict::Off) &&
              verdict(&mute, nullptr, 12739, IntDanger::Dangerous, true, 3000, false) == KickVerdict::Off,
          "with the setting off the list is ignored");
    // a unit whose analysed casts were dropped (kick=none) gets no order for a dangerous, kickable cast that the fallback would
    // order on a unit with no list; a boss plan with one spell orders that spell and closes the boss to the others
    Row dropped;
    ParseKick("none", dropped);
    Check(verdict(&dropped, nullptr, 15785, IntDanger::Dangerous, true, 2000) == KickVerdict::None &&
              verdict(&plain, nullptr, 15785, IntDanger::Dangerous, true, 2000) == KickVerdict::Fallback,
          "a dropped cast is no order on kick=none and the same cast is one on a unit with no list");
    Plan roarPlan;
    roarPlan.boss = true;
    roarPlan.entries = {24201};
    roarPlan.interrupt = {39427};
    Check(verdict(&plain, &roarPlan, 39427, IntDanger::Minor, true, 1500) == KickVerdict::Listed &&
              verdict(&plain, &roarPlan, 36921, IntDanger::Dangerous, true, 3000) == KickVerdict::NotListed,
          "a boss plan that names one spell orders only that spell");
    Check(std::string(ToString(KickVerdict::Listed)) == "listed" && std::string(ToString(KickVerdict::Fallback)) == "fallback" &&
              std::string(ToString(KickVerdict::Off)) == "off",
          "the telemetry's words");
}

void TestCcNeed()
{
    using namespace DungeonThreat;
    Check(!CcNeedCovers(0, true) && CcNeedCovers(1, true) && !CcNeedCovers(1, false) && CcNeedCovers(2, false),
          "the crowd control need is for heroic dungeons by default, every dungeon with 2, never with 0");

    auto facts = [](uint32_t units, uint32_t strong)
    {
        CcNeedFacts f;
        f.covered = true;
        f.units = units;
        f.strong = strong;
        return f;
    };
    // the size rule
    Check(CcNeedHolds(facts(2, 2)) == 0 && CcNeedHolds(facts(1, 1)) == 0, "one or two units never need a hold");
    Check(CcNeedHolds(facts(3, 3)) == 0 && CcNeedHolds(facts(4, 4)) == 0, "three or four units need a hold only when a plan names the group");
    Check(CcNeedHolds(facts(5, 5)) == 2 && CcNeedHolds(facts(8, 7)) == 2 && CcNeedHolds(facts(12, 12)) == kCcNeedMaxHolds,
          "five or more strong units get two holds");
    Check(CcNeedHolds(facts(8, 4)) == 0 && CcNeedHolds(facts(6, 0)) == 0, "weak units and bosses do not make a large group: strong units count");
    // the boss and the setting
    CcNeedFacts boss = facts(6, 6);
    boss.boss = true;
    Check(CcNeedHolds(boss) == kCcNoCap, "a group with a boss keeps the boss plan: no cap");
    CcNeedFacts off = facts(6, 6);
    off.covered = false;
    Check(CcNeedHolds(off) == kCcNoCap, "with the setting off the plan holds what it can");
    // the data: a plan's holds, or the length of its hold list, at most two
    CcNeedFacts named = facts(4, 4);
    named.plan = true;
    named.planHolds = 1;
    named.planCc = 1;
    Check(CcNeedHolds(named) == 1, "a named group of four with a plan that says one hold gets one");
    named.planHolds = 0;
    CcNeedFacts big = facts(7, 7);
    big.plan = true;
    big.planHolds = 0;
    Check(CcNeedHolds(big) == 0, "a plan that says no hold keeps a large group from any");
    big.planHolds = -1;
    big.planCc = 3;
    Check(CcNeedHolds(big) == 2, "without holds the length of the plan's hold list counts, at most two");
    big.planCc = 1;
    Check(CcNeedHolds(big) == 1, "a hold list of one is one hold");
    big.planCc = 0;
    Check(CcNeedHolds(big) == 2, "a plan that names no hold and no count leaves the size rule");
    named.planHolds = 5;
    Check(CcNeedHolds(named) == kCcNeedMaxHolds, "a count above two is cut to two");

    // from the candidates: elite, not a boss, not weak
    auto unit = [](uint32_t id, bool elite, bool boss, uint32_t health)
    {
        CcCandidate c;
        c.id = id;
        c.facts.elite = elite;
        c.facts.boss = boss;
        c.facts.maxHealth = health;
        c.facts.packMaxHealth = 100000;
        return c;
    };
    std::vector<CcCandidate> pack;
    for (uint32_t i = 1; i <= 4; ++i)
        pack.push_back(unit(i, true, false, 100000));
    pack.push_back(unit(5, false, false, 100000));    // not elite: not strong
    pack.push_back(unit(6, true, false, 20000));      // a unit without a row far below the pack: not strong
    CcNeedFacts f = CcNeedOf(pack, nullptr, true);
    Check(f.units == 6 && f.strong == 4 && !f.boss && !f.plan && CcNeedHolds(f) == 0, "four strong units of six: no hold");
    pack.push_back(unit(7, true, false, 90000));
    Check(CcNeedHolds(CcNeedOf(pack, nullptr, true)) == 2, "five strong units: two holds");
    pack[0].threat.known = true;
    pack[0].threat.weak = true;
    Check(CcNeedOf(pack, nullptr, true).strong == 4, "a unit the table calls weak is not strong");
    pack.push_back(unit(8, true, true, 100000));
    f = CcNeedOf(pack, nullptr, true);
    Check(f.boss && f.strong == 4 && CcNeedHolds(f) == kCcNoCap, "a boss in the group is no strong unit and lifts the cap");
    pack.pop_back();
    Plan plan;
    plan.entries = {1, 2};
    plan.holds = 1;
    f = CcNeedOf(pack, &plan, true);
    Check(f.plan && f.planHolds == 1 && CcNeedHolds(f) == 1, "the pack plan's count is the need");
    Plan bossPlan;
    bossPlan.boss = true;
    f = CcNeedOf(pack, &bossPlan, true);
    Check(f.boss && !f.plan && CcNeedHolds(f) == kCcNoCap, "a boss plan is a boss group");

    // the plan fits a group only with its units: min units
    PlanTable plans;
    Plan small;
    small.mapId = 1;
    small.entries = {10, 11};
    small.holds = 0;
    Plan large;
    large.mapId = 1;
    large.entries = {10, 11};
    large.minUnits = 5;
    large.holds = 2;
    large.cc = {{10, Cc::Polymorph}, {10, Cc::Polymorph}};
    plans.Add(large);
    plans.Add(small);
    Plan const* three = plans.FindPack(1, {10, 11, 10}, 3);
    Plan const* five = plans.FindPack(1, {10, 11, 10, 10, 11}, 5);
    Check(three && three->minUnits == 0 && three->holds == 0 && five && five->minUnits == 5 && five->holds == 2 && five->cc.size() == 2,
          "a plan with a minimum of units fits only a group of that size; of two plans with the same entries the first that fits wins");
    Check(plans.FindPack(1, {10, 11}) && plans.FindPack(1, {10, 11})->minUnits == 5, "a caller that does not know the count has no minimum applied (the first plan fits)");
    Check(ThreatPlanFor(plans, 1, {10, 11}, 6) && ThreatPlanFor(plans, 1, {10, 11}, 6)->holds == 2 &&
              ThreatPlanFor(plans, 1, {10, 11}, 3) && ThreatPlanFor(plans, 1, {10, 11}, 3)->holds == 0 &&
              ThreatPlanFor(plans, 1, {10, 11}, 6) == plans.FindPack(1, {10, 11}, 6),
          "the plan lookup of the module passes the unit count");
}

void TestCcNeedGate()
{
    // the pull plan: a group that needs nothing is not planned, a cap cuts the holds, units a player's marker holds count toward it
    CcMarkerTable const table;
    auto unit = [](uint32_t id, bool caster)
    {
        CcCandidate c;
        c.id = id;
        c.facts = {true, false, caster, 100000, 100000};
        return c;
    };
    std::vector<CcCandidate> five;
    for (uint32_t i = 1; i <= 5; ++i)
        five.push_back(unit(i, true));
    five[0].pullTarget = true;
    std::vector<CcOffer> const offers{{0, 2, uint32_t(CcKind::Polymorph)}, {1, 3, uint32_t(CcKind::Shackle)}, {2, 4, uint32_t(CcKind::Hibernate)}};
    CcPlan p = PlanCcOrders(five, offers, 5, table);
    Check(p.why == CcPlanWhy::Planned && p.orders.size() == 3, "without a cap the plan holds all but two of the pack");
    p = PlanCcOrders(five, offers, 5, table, 0, {}, kCcNoCap);
    Check(p.orders.size() == 3, "no cap is the same");
    p = PlanCcOrders(five, offers, 5, table, 0, {}, 2);
    Check(p.why == CcPlanWhy::Planned && p.orders.size() == 2, "a cap of two holds two");
    p = PlanCcOrders(five, offers, 5, table, 0, {}, 1);
    Check(p.orders.size() == 1, "a cap of one holds one");
    p = PlanCcOrders(five, offers, 5, table, 1, {}, 2);
    Check(p.orders.size() == 1, "a unit that is held already counts toward the cap");
    p = PlanCcOrders(five, offers, 5, table, 2, {}, 2);
    Check(p.why == CcPlanWhy::NoNeed && p.orders.empty(), "a cap that is used up leaves nothing to plan");
    p = PlanCcOrders(five, offers, 5, table, 0, {}, 0);
    Check(p.why == CcPlanWhy::NoNeed && p.orders.empty() && std::string(ToString(p.why)) == "no_need", "a cap of none is no plan, and says why");
    // a backup is no second hold
    p = PlanCcOrders(five, {{0, 2, uint32_t(CcKind::Polymorph)}, {1, 2, uint32_t(CcKind::Polymorph)}}, 5, table, 0, {}, 1);
    Check(p.orders.size() == 2 && p.orders[1].backup, "the backup of the one hold is still named");
    // the older single moon: a new one only when the group needs a hold
    auto cand = [](uint64_t id, bool elite)
    {
        TargetCandidate c;
        c.id = id;
        c.elite = elite;
        c.healthPct = 100;
        c.distToAnchor = float(id);
        return c;
    };
    std::vector<TargetCandidate> cs{cand(1, true), cand(2, true), cand(3, true), cand(4, true)};
    TargetPlan const none;
    TargetPlan with = PickTargetPlan(cs, none, true, true);
    TargetPlan without = PickTargetPlan(cs, none, true, false);
    Check(with.cc != 0 && without.cc == 0 && without.primary != 0, "no new moon where the group needs no hold, the kill targets as before");
    TargetPlan prev;
    prev.cc = with.cc;
    Check(PickTargetPlan(cs, prev, true, false).cc == with.cc, "a moon that is on a unit stays when the need ends");
    // the units of another group and the weak unit of the table are no strong units; a plan is read the same way as for the opening
    TargetCandidate other = cand(5, true);
    other.otherGroup = true;
    TargetCandidate weakUnit = cand(6, true);
    weakUnit.threatKey = 0;
    TargetCandidate rowless = cand(7, true);
    rowless.threatKey = -1;
    TargetCandidate keyed = cand(8, true);
    keyed.threatKey = 40;
    Check(!CcStrongTarget(other) && !CcStrongTarget(weakUnit) && !CcStrongTarget(cand(9, false)) && CcStrongTarget(keyed) && CcStrongTarget(rowless),
          "a strong target is an elite of the group that the table does not call weak");
    CcNeedFacts needFacts;
    needFacts.covered = true;
    needFacts.strong = 6;
    DungeonThreat::Plan harmless;
    harmless.holds = 0;
    CcNeedUsePlan(needFacts, &harmless);
    Check(needFacts.plan && CcNeedHolds(needFacts) == 0, "a plan that says no hold wins over the size of the group");
    DungeonThreat::Plan bossOf;
    bossOf.boss = true;
    CcNeedFacts bossFacts;
    bossFacts.covered = true;
    CcNeedUsePlan(bossFacts, &bossOf);
    Check(bossFacts.boss && !bossFacts.plan && CcNeedHolds(bossFacts) == kCcNoCap, "a boss plan counts as a boss");
    TargetPlan ko = PickKillOrder(cs, none, true, true, false);
    Check(ko.cc == 0 && ko.primary != 0 && PickKillOrder(cs, none, true, true).cc != 0, "the kill order's plan takes the same switch");
}

void TestConeDodge()
{
    // which casts
    uint32_t const off = kConeDodgeOff, named = kConeDodgeNamed;
    Check(kConeDodgeModeMax == 1, "the modes are off and the named spells");
    Check(ConeCastApplies(named, 574, 42669) && ConeCastApplies(named, 574, 59706) && ConeCastApplies(named, 574, 42723) &&
              ConeCastApplies(named, 574, 59709),
          "Smash and Dark Smash, normal and heroic, in Utgarde Keep");
    Check(ConeCastApplies(named, 601, 53472) && ConeCastApplies(named, 601, 59433) && !ConeCastApplies(named, 574, 59433) &&
              ConeMapHasNamedCast(601),
          "Pound, normal and heroic, in Azjol-Nerub");
    Check(!ConeCastApplies(off, 574, 42669), "mode 0: nobody moves");
    Check(!ConeCastApplies(named, 575, 42669) && !ConeCastApplies(named, 33, 59709), "the same spell id on another map is no concern");
    Check(!ConeCastApplies(named, 574, 12345), "another cast is left to the class AI, as before");
    Check(ConeMapHasNamedCast(574) && !ConeMapHasNamedCast(0) && !ConeMapHasNamedCast(540) && !ConeMapHasNamedCast(575),
          "only the map of a named cast looks for one");
    Check(IsNamedConeSpell(42669) && !IsNamedConeSpell(1), "the named list");
    Check(ConeDegreesFor(24, 0) == 24.0f && ConeDegreesFor(54, 0) == 54.0f && ConeDegreesFor(104, 0) == 104.0f &&
              ConeDegreesFor(7, 0) == 60.0f,
          "the core's angle per cone target type");
    Check(ConeDegreesFor(24, 90) == 90.0f && ConeDegreesFor(24, -45) == 45.0f, "a spell_cone row wins");

    // the zone: a 24 degree cone of 10 yd, the boss at the origin facing +x
    ConeZone const z = MakeConeZone(0.0f, 0.0f, 0.0f, 10.0f, 24.0f);
    Check(z.radius == 10.0f + kConeLeewayYd && z.halfDeg == kConeMinHalfDeg, "the margin widens a narrow cone to the front sector");
    Check(ConeZone(MakeConeZone(0, 0, 0, 10.0f, 104.0f)).halfDeg == 52.0f + kConeMarginDeg, "a wide cone keeps its own angle plus the margin");
    Check(MakeConeZone(0, 0, 0, 10.0f, 360.0f).halfDeg == 180.0f, "the half angle never passes 180");
    Check(InConeZone(z, 6.0f, 0.0f), "straight ahead at 6 yd: in");
    Check(InConeZone(z, 5.0f, 5.0f * 1.5f) && !InConeZone(z, 5.0f, 5.0f * 2.0f), "within 60 degrees: in; beyond: out");
    Check(InConeZone(z, 5.0f, -5.0f * 1.5f) && !InConeZone(z, 5.0f, -5.0f * 2.0f), "the same to the right");
    Check(InConeZone(z, 12.9f, 0.0f) && !InConeZone(z, 13.1f, 0.0f), "ahead: in up to the radius and the leeway, out beyond");
    Check(!InConeZone(z, -6.0f, 0.0f), "behind at 6 yd: out");
    Check(!InConeZone(z, 0.0f, 6.0f), "to the side at 6 yd: out");
    Check(InConeZone(z, -1.0f, 0.0f) && InConeZone(z, 0.0f, 2.5f) && InConeZone(z, -2.9f, 0.0f),
          "within the ring of the caster: in at any angle");
    Check(!InConeZone(z, -3.2f, 0.0f), "just outside the ring behind it: out");
    ConeZone const turned = MakeConeZone(10.0f, 10.0f, 1.5707963f, 10.0f, 24.0f);  // facing +y
    Check(InConeZone(turned, 10.0f, 18.0f) && !InConeZone(turned, 18.0f, 10.0f) && !InConeZone(turned, 10.0f, 2.0f),
          "the zone turns and moves with the caster");
    Check(std::fabs(ConeAngleDeg(z, 0.0f, 5.0f) - 90.0f) < 0.01f && std::fabs(ConeAngleDeg(z, 0.0f, -5.0f) + 90.0f) < 0.01f &&
              std::fabs(std::fabs(ConeAngleDeg(z, -5.0f, 0.0f)) - 180.0f) < 0.01f,
          "angles are signed degrees from the facing");

    // where to wait the cast out
    std::vector<ConePoint> c = ConeDodgeCandidates(z, 6.0f, 1.0f);  // a ranged member ahead of the boss
    Check(!c.empty() && c.size() <= 7, "candidates are offered");
    bool allOut = true;
    for (ConePoint const& p : c)
        allOut = allOut && !InConeZone(z, p.x, p.y);
    Check(allOut, "every candidate is outside the zone");
    Check(std::fabs(ConeDistance(z, c[0].x, c[0].y) - ConeDistance(z, 6.0f, 1.0f)) < 0.01f,
          "it keeps its own distance from the boss");
    float const dFirst = std::hypot(c[0].x - 6.0f, c[0].y - 1.0f);
    bool nearestFirst = true;
    for (ConePoint const& p : c)
        nearestFirst = nearestFirst && dFirst <= std::hypot(p.x - 6.0f, p.y - 1.0f) + 0.001f;
    Check(nearestFirst && c[0].y > 0.0f, "the nearest first: to the side it stands on (left of the boss's facing)");
    c = ConeDodgeCandidates(z, 6.0f, -1.0f);
    Check(!c.empty() && c[0].y < 0.0f, "and to the right for a member on the right");
    c = ConeDodgeCandidates(z, -1.0f, 0.5f);  // a melee member that stands inside the ring
    Check(!c.empty() && ConeDistance(z, c[0].x, c[0].y) >= kConeMinStandYd - 0.01f,
          "a member in the ring ends outside it, still within reach of a large boss");
    c = ConeDodgeCandidates(z, 11.5f, 2.0f);
    Check(!c.empty() && std::fabs(ConeDistance(z, c[0].x, c[0].y) - (z.radius + kConeStepBackYd)) < 0.01f &&
              std::fabs(ConeAngleDeg(z, c[0].x, c[0].y) - ConeAngleDeg(z, 11.5f, 2.0f)) < 0.01f,
          "a member near the edge of the reach steps straight back");
    // Pound: 15 yd, 120 degrees
    ConeZone const pound = MakeConeZone(0.0f, 0.0f, 0.0f, 15.0f, 120.0f);
    Check(pound.radius == 18.0f && pound.halfDeg == 90.0f, "Pound's zone: the front half, 18 yd");
    c = ConeDodgeCandidates(pound, 14.0f, 1.0f);
    Check(!c.empty() && std::hypot(c[0].x - 14.0f, c[0].y - 1.0f) < 6.0f && !InConeZone(pound, c[0].x, c[0].y),
          "a healer 14 yd in front of it has five yards to go, not the way around");
    c = ConeDodgeCandidates(pound, 5.0f, 0.5f);
    Check(!c.empty() && ConeDistance(pound, c[0].x, c[0].y) < 6.0f, "a tank in front of it goes around at its own distance");
    Check(ConeDodgeCandidates(MakeConeZone(0, 0, 0, 10.0f, 360.0f), 5.0f, 0.0f).empty(),
          "a zone that is all round has no spot: the member is left as it is");

    // the decision
    ConeFacts f;
    f.applies = true;
    f.alive = true;
    f.canMove = true;
    f.inZone = true;
    f.distToCaster = 5.0f;
    f.radius = z.radius;
    f.leftMs = 3000;
    Check(DecideConeStep(f) == ConeStep::Leave, "in the zone, able, time left: leave");
    f.leftMs = kConeMinLeftMs - 1;
    Check(DecideConeStep(f) == ConeStep::Nothing, "too little time left: walking cannot help");
    f.leftMs = 0;
    Check(DecideConeStep(f) == ConeStep::Nothing, "the cast is over");
    f.leftMs = 3000;
    f.canMove = false;
    Check(DecideConeStep(f) == ConeStep::Nothing, "a rooted member is left as it is");
    f.canMove = true;
    f.alive = false;
    Check(DecideConeStep(f) == ConeStep::Nothing, "a dead one too");
    f.alive = true;
    f.applies = false;
    Check(DecideConeStep(f) == ConeStep::Nothing, "a cast the dodge does not apply to: decided as before");
    f.applies = true;
    f.inZone = false;
    Check(DecideConeStep(f) == ConeStep::Hold, "out of the zone near the caster: keep the place for the cast");
    f.distToCaster = f.radius + kConeHoldNearYd + 1.0f;
    Check(DecideConeStep(f) == ConeStep::Nothing, "far from the caster: nothing of it is the dodge's");

    // a member given up on is the class AI's again
    Check(!ConeGivenUp(0, 0, 0, false) && !ConeGivenUp(1, 100, 1, false) && !ConeGivenUp(2, 5000, 1, false),
          "a member is not given up on while it has orders or searches left");
    Check(ConeGivenUp(0, 0, kConeMaxSearches, false), "no open spot found twice: given up");
    Check(!ConeGivenUp(kConeMaxMoves, kConeMoveRepeatMs - 1, 0, false) && ConeGivenUp(kConeMaxMoves, kConeMoveRepeatMs, 0, false),
          "the walk orders used up: given up once the last one has had its time");
    Check(!ConeGivenUp(kConeMaxMoves, 5000, 0, true), "... but not while it is still walking out");
    Check(ConeGivenUp(0, 0, kConeMaxSearches, true), "no open spot: given up, moving or not");
    ConeFacts g;
    g.applies = g.alive = g.canMove = g.inZone = true;
    g.distToCaster = 5.0f;
    g.radius = z.radius;
    g.leftMs = 3000;
    Check(DecideConeStep(g) == ConeStep::Leave, "in the zone: leave");
    g.givenUp = true;
    Check(DecideConeStep(g) == ConeStep::Nothing, "given up: neither moved nor held");
    g.inZone = false;
    Check(DecideConeStep(g) == ConeStep::Hold, "out of the zone after all: held as any member out of it");
    g.inZone = true;
    g.givenUp = false;

    // what the member's own tick does
    Check(DecideConeAct(g, false) == ConeAct::Walk && DecideConeAct(g, true) == ConeAct::InterruptAndWalk,
          "a channel is ended before the walk");
    g.canMove = false;
    Check(DecideConeAct(g, true) == ConeAct::None, "a member that cannot walk keeps its channel");
    g.canMove = true;
    g.inZone = false;
    Check(DecideConeAct(g, true) == ConeAct::None, "a member out of the zone keeps its channel");
    g.inZone = true;
    Check(ConeInterruptsAtPrepare(g, true) && !ConeInterruptsAtPrepare(g, false),
          "at the boss's cast, a member in the zone that is mid-cast has it stopped");
    g.inZone = false;
    Check(!ConeInterruptsAtPrepare(g, true), "one outside the zone does not");
    g.inZone = true;
    g.canMove = false;
    Check(!ConeInterruptsAtPrepare(g, true), "nor one that could not walk anyway");
    g.canMove = true;

    // what is kept from a member
    ConeActionKind other, walk, jump, timed, upstream;
    walk.movement = true;
    jump.gapCloser = true;
    timed.timedCast = true;
    upstream.upstreamDodge = true;
    Check(DecideLeaderCharge(true, false, false) == ChargeVerdict::Leash && DecideLeaderCharge(true, false, true) == ChargeVerdict::Leash,
          "a target the leash keeps the tank from is not charged either");
    Check(DecideLeaderCharge(true, true, true) == ChargeVerdict::IdleNear, "no charge into the sight of an idle enemy");
    Check(DecideLeaderCharge(true, true, false) == ChargeVerdict::Charge, "a target by itself is charged");
    Check(DecideLeaderCharge(false, false, true) == ChargeVerdict::Charge, "out of a fight the pull controller decides");
    Check(IsGapCloserAction("charge") && IsGapCloserAction("intercept") && IsGapCloserAction("shadowstep") &&
              IsGapCloserAction("feral charge - cat") && !IsGapCloserAction("heroic strike") && !IsGapCloserAction(""),
          "the jumps and charges are known by name");
    Check(IsUpstreamSkullOpener("krik'thir priority") && !IsUpstreamSkullOpener("dps assist") && !IsUpstreamSkullOpener(""),
          "the dungeon strategy's attack on the marked unit is known by name");
    Check(IsActionBeforeHit(5000, 5000) && IsActionBeforeHit(2000, 5000) && !IsActionBeforeHit(1999, 5000),
          "an action at most 3 s before the hit belongs to it");
    Check(IsActionBeforeHit(5100, 5000) && !IsActionBeforeHit(5101, 5000), "noted a moment after the hit it still does");
    Check(IsActionBeforeHit(0xFFFFFF00u, 100) && !IsActionBeforeHit(100, 0xFFFFFF00u), "the clock may wrap in between");
    Check(IsUpstreamConeDodge("ingvar dodge smash") && IsUpstreamConeDodge("ingvar smash return") && IsUpstreamConeDodge("dodge pound") && !IsUpstreamConeDodge("flee"),
          "the upstream tank dodge is known by name");
    Check(ConeBlocksAction(g, walk, false) && ConeBlocksAction(g, jump, false) && ConeBlocksAction(g, upstream, false),
          "a member in the zone: no other walking, no jump to the target, no upstream dodge");
    Check(ConeBlocksAction(g, timed, false) && !ConeBlocksAction(g, other, false),
          "a cast with a cast time waits while it leaves; any other action runs");
    g.inZone = false;
    Check(ConeBlocksAction(g, walk, false) && ConeBlocksAction(g, jump, false),
          "a member holding its place is not walked back, nor put back at the boss by a charge");
    Check(!ConeBlocksAction(g, timed, false) && ConeBlocksAction(g, timed, true),
          "it casts while it stands, not while it still walks");
    g.distToCaster = g.radius + kConeHoldNearYd + 1.0f;
    Check(!ConeBlocksAction(g, walk, false) && !ConeBlocksAction(g, jump, false) && ConeBlocksAction(g, upstream, false),
          "far from the caster: nothing kept but the upstream dodge");
    g.distToCaster = 5.0f;
    g.inZone = true;
    g.givenUp = true;
    Check(!ConeBlocksAction(g, walk, false) && !ConeBlocksAction(g, jump, false) && !ConeBlocksAction(g, timed, true) &&
              !ConeBlocksAction(g, upstream, false),
          "a member given up on: nothing is kept from it any more");
    g.givenUp = false;
    g.applies = false;
    Check(!ConeBlocksAction(g, walk, false) && !ConeBlocksAction(g, upstream, false), "no cast of the dodge's: nothing is kept");

    // the strategy that does it
    Check(WithConeDodge(FollowerCombatStrategies(), 0).size() == FollowerCombatStrategies().size() &&
              WithConeDodge(LeaderCombatStrategies(), 0).size() == LeaderCombatStrategies().size(),
          "mode 0: the bots' strategy sets are what they were");
    Check(StrategyAll(WithFightHolds(FollowerCombatStrategies(), 0, 0)) == "+cc" &&
              StrategyAll(WithFightHolds(FollowerCombatStrategies(), 2, 0)) == "+cc,+dungeon lead fight" &&
              StrategyAll(WithFightHolds(FollowerCombatStrategies(), 0, 1)) == "+cc,+dungeon lead fight",
          "the holds of the damage dealers are asked in the fight, by the combat strategy of the followers");
    Check(StrategyAll(WithConeDodge(FollowerCombatStrategies(), 1)) == "+cc,+dungeon lead dodge" &&
              StrategyAll(WithConeDodge(LeaderCombatStrategies(), 1)) == "+dungeon lead,+cc,+mark rti,+dungeon lead dodge",
          "mode 1: followers and the leader own it in combat");
    Check(StrategyAll(WithConeDodge(WithAvoidAoe(FollowerCombatStrategies(), true), 1)) == "+cc,+avoid aoe,+dungeon lead dodge",
          "next to avoid aoe");

    // the record
    Check(std::string(ConeOutcome(false, false, true, false)) == "clear" && std::string(ConeOutcome(false, true, true, false)) == "entered",
          "outside at the first sight: clear, or entered when inside at the last");
    Check(std::string(ConeOutcome(true, false, true, true)) == "out", "in it at the start, out at the end: out");
    Check(std::string(ConeOutcome(true, true, true, true)) == "in_zone", "tried and still in it: in_zone");
    Check(std::string(ConeOutcome(true, true, true, false)) == "no_spot", "never tried: no_spot");
    Check(std::string(ConeOutcome(true, false, false, true)) == "died" && std::string(ConeOutcome(false, false, false, false)) == "died",
          "not alive at the end: died");
    Check(LivenessRepeatEvent("cone_dodge") && !LivenessCountsEvent("cone_dodge"), "the record is no progress of the session");
}

// A pulled unit that casts while it is idle does not end the pull before the shot.
void TestPullEndHeld()
{
    Check(PullEndHeld(true, 500, true, false, true), "the unit channels and is not in combat: the pull goes on");
    Check(!PullEndHeld(true, 500, true, true, true), "it fights and casts: the pull is over as ever");
    Check(!PullEndHeld(true, 500, true, false, false), "it does not cast: nothing to hold");
    Check(!PullEndHeld(true, kPullShotMs, true, false, true) && !PullEndHeld(true, 500, false, false, true) &&
              !PullEndHeld(false, 500, true, false, true),
          "bounded in time, not for a dead unit, only after a ranged order");
}

// The ground hazard: a circle around a creature that hurts whoever stands in it (Ingvar's thrown axe).
void TestGroundHazard()
{
    Check(FindHazardCreature(574, 23997) && FindHazardCreature(574, 23997)->radiusYd == 5.0f, "the axe dummy is a hazard of 5 yd on Utgarde Keep");
    Check(!FindHazardCreature(575, 23997) && !FindHazardCreature(574, 23954), "another map, or another creature, is none");
    HazardCreature const* const nova = FindHazardCreature(547, 18179);
    Check(nova && nova->radiusYd == 15.0f && nova->bursts && !FindHazardCreature(574, 23997)->bursts && HazardMapHas(547),
          "Mennu's nova totem is a hazard of 15 yd that bursts when it is killed; the axe does not");
    Check(nova->RadiusYd(false) == 15.0f && nova->RadiusYd(true) == 20.0f && FindHazardCreature(574, 23997)->RadiusYd(true) == 5.0f,
          "its heroic blast reaches 20 yd; the axe's circle is the same on both");
    Check(BurstHoldsTarget(nova, 3.0f, false) && BurstHoldsTarget(nova, 15.5f, false) && !BurstHoldsTarget(nova, 18.0f, false) &&
              BurstHoldsTarget(nova, 18.0f, true) && BurstHoldsTarget(nova, 20.5f, true) && !BurstHoldsTarget(nova, 21.5f, true) &&
              !BurstHoldsTarget(nova, -1.0f, true) && !BurstHoldsTarget(FindHazardCreature(574, 23997), 3.0f, true) &&
              !BurstHoldsTarget(nullptr, 3.0f, true),
          "it is no target while a member other than the tank is in its reach");
    Check(HazardMapHas(574) && !HazardMapHas(0) && !HazardMapHas(575), "the map question that comes first");

    HazardField f;
    AddHazardCircle(f, MakeHazardCircle(0.0f, 0.0f, 5.0f));
    Check(f.count == 1 && f.circles[0].r == 5.0f + kHazardMarginYd, "the zone is the damage radius and the margin");
    Check(InHazardField(f, 6.9f, 0.0f) && !InHazardField(f, 7.1f, 0.0f), "inside up to the radius and the margin");
    Check(HazardEdgeDistance(f, 10.0f, 0.0f) > 2.99f && HazardEdgeDistance(f, 10.0f, 0.0f) < 3.01f && HazardEdgeDistance(f, 0.0f, 0.0f) < 0.0f,
          "the distance beyond the edge: positive outside, negative inside");
    Check(HazardEdgeDistance(HazardField(), 1.0f, 1.0f) > 1.0e8f && !InHazardField(HazardField(), 0.0f, 0.0f), "no zone: nobody is in one");
    Check(InHazardDamage(0.0f, 0.0f, 5.0f, 4.9f, 0.0f) && !InHazardDamage(0.0f, 0.0f, 5.0f, 5.1f, 0.0f),
          "the record counts inside the damage radius, without the margin");
    Check(HazardExposureMs(100) == 100 && HazardExposureMs(60000) == kHazardMaxGapMs, "one sight counts for at most a bounded time");
    for (int i = 0; i < 10; ++i)
        AddHazardCircle(f, MakeHazardCircle(50.0f, 50.0f, 5.0f));
    Check(f.count == kHazardMaxCircles, "the zones are bounded");

    // the spots
    HazardField h;
    AddHazardCircle(h, MakeHazardCircle(0.0f, 0.0f, 5.0f));
    std::vector<ConePoint> c = HazardDodgeCandidates(h, nullptr, 1.0f, 0.0f, 0.0f);
    Check(!c.empty() && c.size() <= kHazardMaxSpots, "a member inside has spots, a bounded number");
    bool allOut = true, sorted = true;
    for (size_t i = 0; i < c.size(); ++i)
    {
        allOut = allOut && !InHazardField(h, c[i].x, c[i].y);
        if (i)
            sorted = sorted && std::hypot(c[i].x - 1.0f, c[i].y) >= std::hypot(c[i - 1].x - 1.0f, c[i - 1].y) - 0.001f;
    }
    Check(allOut && sorted, "every spot is outside the zone, nearest first");
    Check(std::hypot(c[0].x, c[0].y) >= h.circles[0].r + kHazardSpotGapYd - 0.01f && std::hypot(c[0].x, c[0].y) <= h.circles[0].r + kHazardSpotGapYd + 0.01f,
          "the nearest spots lie just beyond the edge");
    Check(c[0].x > 0.0f, "the spot nearest to a member east of the centre is east of it");

    // a cast's cone is kept clear of: a cone to the east leaves the spots to the west
    ConeZone const cone = MakeConeZone(0.0f, 0.0f, 0.0f, 10.0f, 24.0f);   // facing +x, radius 13 with the leeway
    c = HazardDodgeCandidates(h, &cone, 1.0f, 0.0f, 0.0f);
    allOut = !c.empty();
    for (ConePoint const& p : c)
        allOut = allOut && !InConeZone(cone, p.x, p.y) && !InHazardField(h, p.x, p.y);
    Check(allOut, "with a cone cast, no spot is inside the cone zone either");

    // the boss's ring is kept clear of: the boss stands on the edge, the spot there is left out
    HazardField withBoss = h;
    withBoss.bossKnown = true;
    withBoss.bossX = h.circles[0].r + kHazardSpotGapYd;
    withBoss.bossY = 0.0f;
    c = HazardDodgeCandidates(withBoss, nullptr, 1.0f, 0.0f, 0.0f);
    allOut = !c.empty();
    for (ConePoint const& p : c)
        allOut = allOut && !InBossRing(withBoss, p.x, p.y);
    Check(allOut, "no spot is inside the boss's ring");
    Check(InBossRing(withBoss, withBoss.bossX + 1.0f, 0.0f) && !InBossRing(withBoss, withBoss.bossX + kConeRingYd + 0.1f, 0.0f) &&
              !InBossRing(h, 0.0f, 0.0f),
          "the boss's ring: none for an unknown boss");

    // a tank: only the spots the boss reaches, none when it is not known
    Check(HazardDodgeCandidates(h, nullptr, 1.0f, 0.0f, 6.0f).empty(), "a tank with no known boss stays where it is");
    c = HazardDodgeCandidates(withBoss, nullptr, 1.0f, 0.0f, 6.0f);
    allOut = !c.empty();
    for (ConePoint const& p : c)
        allOut = allOut && std::hypot(p.x - withBoss.bossX, p.y - withBoss.bossY) <= 6.0f;
    Check(allOut, "a tank only gets spots within the boss's reach");
    HazardField farBoss = h;
    farBoss.bossKnown = true;
    farBoss.bossX = -30.0f;
    farBoss.bossY = 0.0f;
    Check(HazardDodgeCandidates(farBoss, nullptr, 1.0f, 0.0f, 6.0f).empty(), "a boss out of reach of every spot: the tank stays");
    Check(HazardTankReachYd(5.0f) == 5.0f + kHazardTankStepYd, "the tank's reach is the boss's melee range and its steps");

    // both kinds: the spots that are out of the cone zone and out of the hazard zone, each way
    c = DodgeCandidates(&cone, true, h, true, 3.0f, 0.0f, 0.0f);
    allOut = !c.empty();
    for (ConePoint const& p : c)
        allOut = allOut && !InConeZone(cone, p.x, p.y) && !InHazardField(h, p.x, p.y);
    Check(allOut, "a member in both: every spot is outside both zones");
    c = DodgeCandidates(&cone, true, HazardField(), false, 6.0f, 1.0f, 0.0f);
    std::vector<ConePoint> const plain = ConeDodgeCandidates(cone, 6.0f, 1.0f);
    bool same = c.size() == plain.size();
    for (size_t i = 0; same && i < c.size(); ++i)
        same = c[i].x == plain[i].x && c[i].y == plain[i].y;
    Check(same, "with no hazard the cone's spots are exactly the cone dodge's own");
    c = DodgeCandidates(&cone, true, h, false, 6.0f, 1.0f, 0.0f);
    allOut = true;
    for (ConePoint const& p : c)
        allOut = allOut && !InHazardField(h, p.x, p.y);
    Check(allOut, "a cone spot is never one inside a hazard zone");
    Check(DodgeCandidates(nullptr, false, h, true, 1.0f, 0.0f, 0.0f).size() == HazardDodgeCandidates(h, nullptr, 1.0f, 0.0f, 0.0f).size(),
          "a hazard alone: the hazard's spots");
    Check(DodgeCandidates(nullptr, false, h, false, 1.0f, 0.0f, 0.0f).empty(), "nothing to leave: no spots");

    // the creature's way out: spots on it come last, and only then
    Check(std::fabs(SegmentDistance(0, 0, 10, 0, 5, 3) - 3.0f) < 0.001f && std::fabs(SegmentDistance(0, 0, 10, 0, -4, 3) - 5.0f) < 0.001f &&
              std::fabs(SegmentDistance(0, 0, 10, 0, 13, 4) - 5.0f) < 0.001f && std::fabs(SegmentDistance(2, 2, 2, 2, 5, 6) - 5.0f) < 0.001f,
          "the distance to a segment: to the line, to either end, to a point");
    HazardField pathed;
    AddHazardCircle(pathed, MakeHazardCircle(30.0f, 0.0f, 5.0f));
    pathed.hasPath = true;
    pathed.pathX0 = 0.0f;
    pathed.pathY0 = 0.0f;
    pathed.pathX1 = 30.0f;
    pathed.pathY1 = 0.0f;
    pathed.pathR = pathed.circles[0].r;
    Check(OnHazardPath(pathed, 15.0f, 6.0f) && !OnHazardPath(pathed, 15.0f, 8.0f) && !OnHazardPath(h, 0.0f, 0.0f),
          "the way out is the zone's radius around the line; no way out when none is set");
    c = HazardDodgeCandidates(pathed, nullptr, 31.0f, 0.0f, 0.0f);
    bool onPathSeen = false, offAfterOn = true;
    for (ConePoint const& p : c)
    {
        bool const on = OnHazardPath(pathed, p.x, p.y);
        if (onPathSeen && !on)
            offAfterOn = false;
        onPathSeen = onPathSeen || on;
    }
    Check(!c.empty() && !OnHazardPath(pathed, c[0].x, c[0].y) && offAfterOn, "the spots off the way out come first, those on it last");
    Check(c[0].x > 30.0f, "the nearest spot off the way out is beyond the place it runs to");
    pathed.pathR = 100.0f;   // every spot is on the way out: they are still offered, not dropped
    Check(HazardDodgeCandidates(pathed, nullptr, 31.0f, 0.0f, 0.0f).size() == c.size(), "spots on the way out are kept for a member that has no other");
    // the first spots lie within the hold band, so a member that stands on one keeps its place
    HazardField band = h;
    HazardFacts bf;
    bf.applies = true;
    bf.alive = true;
    bf.canMove = true;
    c = HazardDodgeCandidates(band, nullptr, 1.0f, 0.0f, 0.0f);
    bf.edgeDist = HazardEdgeDistance(band, c[0].x, c[0].y);
    bf.inside = InHazardField(band, c[0].x, c[0].y);
    Check(!bf.inside && DecideHazardStep(bf) == HazardStep::Hold, "a member on the nearest spot is outside the zone and holds its place");

    // the decision
    HazardFacts hf;
    hf.applies = true;
    hf.alive = true;
    hf.canMove = true;
    hf.inside = true;
    hf.edgeDist = -3.0f;
    Check(DecideHazardStep(hf) == HazardStep::Leave, "inside, able: leave");
    hf.canMove = false;
    Check(DecideHazardStep(hf) == HazardStep::Nothing, "a rooted member is left as it is");
    hf.canMove = true;
    hf.givenUp = true;
    Check(DecideHazardStep(hf) == HazardStep::Nothing, "a member given up on is the class AI's again");
    hf.givenUp = false;
    hf.alive = false;
    Check(DecideHazardStep(hf) == HazardStep::Nothing, "a dead one too");
    hf.alive = true;
    hf.applies = false;
    Check(DecideHazardStep(hf) == HazardStep::Nothing, "no hazard on the ground");
    hf.applies = true;
    hf.inside = false;
    hf.edgeDist = kHazardHoldYd;
    Check(DecideHazardStep(hf) == HazardStep::Hold, "just outside: keep the place");
    hf.edgeDist = kHazardHoldYd + 0.1f;
    Check(DecideHazardStep(hf) == HazardStep::Nothing, "farther out: nothing to do");

    // what the multiplier keeps
    ConeActionKind walk, cast, jump;
    walk.movement = true;
    cast.timedCast = true;
    jump.gapCloser = true;
    hf.inside = true;
    hf.edgeDist = -1.0f;
    Check(HazardBlocksAction(hf, walk) && HazardBlocksAction(hf, jump) && !HazardBlocksAction(hf, cast),
          "inside: movement and charges are kept, a cast is not");
    hf.inside = false;
    hf.edgeDist = 1.0f;
    Check(HazardBlocksAction(hf, walk) && !HazardBlocksAction(hf, cast), "just outside: the same");
    hf.edgeDist = 20.0f;
    Check(!HazardBlocksAction(hf, walk), "far from it: nothing is kept");
    hf.inside = true;
    hf.edgeDist = -1.0f;
    hf.givenUp = true;
    Check(!HazardBlocksAction(hf, walk), "a member given up on while inside: nothing is kept");
    Check(LivenessRepeatEvent("ground_hazard") && !LivenessCountsEvent("ground_hazard"), "the record is no progress of the session");
}

// The threat table in the crowd control choice, the kill order and the interrupt judgement.
void TestThreatWiring()
{
    using namespace DungeonThreat;
    auto const bit = [](Cc c) { return 1u << static_cast<unsigned>(c); };

    Check(!ThreatTableCovers(kCcOpenOff, true) && ThreatTableCovers(kCcOpenHeroic, true) && !ThreatTableCovers(kCcOpenHeroic, false) &&
              ThreatTableCovers(kCcOpenAll, false),
          "the setting: off, heroic only, every dungeon");
    Check(ThreatKindBits(uint32_t(CcKind::Polymorph)) == bit(Cc::Polymorph) && ThreatKindBits(uint32_t(CcKind::Sap)) == (bit(Cc::Sap) | bit(Cc::SapLow)) &&
              CcKindOfThreat(Cc::SapLow) == uint32_t(CcKind::Sap) && CcKindOfThreat(Cc::Hex) == uint32_t(CcKind::Hex) && CcKindOfThreat(Cc::Cyclone) == kCcKinds && CcKindOfThreat(Cc::Banish) == uint32_t(CcKind::Banish),
          "the module's kinds and the table's");

    auto row = [&](Prio prio, uint32_t flags, uint32_t mask) {
        Row r;
        r.entry = r.normalEntry = 100 + uint32_t(prio);
        r.prio = prio;
        r.flags = flags;
        r.ccMask = mask;
        r.ccMaskRaw = mask;
        return r;
    };
    Row const healer = row(Prio::Healer, CcWorth | HealsOthers, bit(Cc::Polymorph) | bit(Cc::Shackle));
    Row const controller = row(Prio::Controller, CcWorth | Caster, bit(Cc::Polymorph));
    Row const hunter = row(Prio::HealerHunter, CcWorth, bit(Cc::Polymorph));
    Row const melee = row(Prio::Melee, CcWorthLow, bit(Cc::Polymorph));
    Row const weakRow = row(Prio::None, Weak, 0);
    Row const bossRow = row(Prio::Controller, Boss | CcNever, 0);
    Row const noKind = row(Prio::Controller, CcWorth, 0);

    // what the row says
    ThreatInfo t = ThreatInfoOf(healer, nullptr, 101);
    Check(t.known && t.prio == 1 && t.worth && !t.worthLow && !t.weak && !t.never && t.planRank < 0 && ThreatWorthHolding(t),
          "a healer row is worth a hold");
    Check(!ThreatWorthHolding(ThreatInfoOf(weakRow, nullptr, 1)) && !ThreatWorthHolding(ThreatInfoOf(bossRow, nullptr, 1)) &&
              !ThreatWorthHolding(ThreatInfoOf(noKind, nullptr, 1)),
          "a weak unit, a boss and a unit no kind works on are never worth a hold");
    Check(ThreatWorthHolding(ThreatInfoOf(melee, nullptr, 1)) && ThreatInfoOf(melee, nullptr, 1).worthLow, "a strong melee unit is worth a hold, second grade");
    Plan pack;
    pack.cc = {{103, Cc::Polymorph}, {102, Cc::Banish}};
    t = ThreatInfoOf(controller, &pack, 102);
    Check(t.planRank == 1 && t.planKind == uint32_t(CcKind::Banish), "the pack plan's hold list gives rank and kind");
    Check(ThreatKindAllowed(ThreatInfo(), uint32_t(CcKind::Banish)) && !ThreatKindAllowed(ThreatInfoOf(controller, nullptr, 1), uint32_t(CcKind::Shackle)) &&
              ThreatKindAllowed(ThreatInfoOf(controller, nullptr, 1), uint32_t(CcKind::Polymorph)),
          "a unit without a row allows every kind, a unit with one only the kinds of its mask");

    // who is held
    auto unit = [](uint32_t id, uint32_t health, bool caster, bool elite) {
        CcCandidate c;
        c.id = id;
        c.facts = {elite, false, caster, health, 100000};
        return c;
    };
    auto withRow = [&](CcCandidate c, Row const& r, Plan const* pl = nullptr) {
        c.threat = ThreatInfoOf(r, pl, r.entry);
        return c;
    };
    CcCandidate rule = unit(1, 100000, false, true);
    Check(CcMayHold(rule) && !CcMayHold(withRow(rule, weakRow)) && !CcMayHold(withRow(rule, noKind)),
          "a unit the rule would hold is not held when its row says it is weak or has no kind");
    CcCandidate normalCreature = unit(2, 50000, false, false);
    Check(!CcMayHold(normalCreature) && CcMayHold(withRow(normalCreature, healer)),
          "the row decides: a healer is held although the rule would not hold it, whatever its health");
    CcCandidate bossUnit = withRow(unit(3, 100000, false, true), healer);
    bossUnit.facts.boss = true;
    Check(!CcMayHold(bossUnit), "a boss is never held, row or not");

    // the order: healer, controller, hunter, strong melee last; the pack plan before all of it
    CcCandidate a = withRow(unit(1, 100000, false, true), melee);
    CcCandidate b = withRow(unit(2, 80000, true, true), controller);
    CcCandidate c = withRow(unit(3, 60000, false, true), healer);
    CcCandidate d = withRow(unit(4, 90000, false, true), hunter);
    CcCandidate e = unit(5, 100000, true, true);  // no row: the rule's order, between the grades
    std::vector<CcCandidate> mix{a, b, c, d, e};
    std::vector<CcCandidate const*> ordered = CcOrdered(mix);
    Check(ordered.size() == 5 && ordered[0]->id == 3 && ordered[1]->id == 2 && ordered[2]->id == 4 && ordered[3]->id == 5 && ordered[4]->id == 1,
          "healer, controller, healer hunter, the unit without a row, the second grade last");
    Plan hold;
    hold.cc = {{uint32_t(melee.entry), Cc::Polymorph}};
    mix[0] = withRow(unit(1, 100000, false, true), melee, &hold);
    ordered = CcOrdered(mix);
    Check(ordered[0]->id == 1 && ordered[1]->id == 3, "a pack plan wins over the general order");
    // a pack where the two highest classes are the kill targets: Scale-Healer, Observer and two Tempests
    {
        Row const observer = row(Prio::Controller, CcWorth | Caster, bit(Cc::Polymorph));
        Row const tempest = row(Prio::Melee, CcWorthLow, bit(Cc::Polymorph));
        CcCandidate skull = withRow(unit(1, 100000, true, true), healer);   // the skull
        skull.pullTarget = true;
        CcCandidate cross = withRow(unit(2, 100000, true, true), observer);  // the cross is a unit the table calls worth a hold
        CcCandidate t1 = withRow(unit(3, 100000, false, true), tempest);
        CcCandidate t2 = withRow(unit(4, 100000, false, true), tempest);
        std::vector<CcCandidate> slave{skull, cross, t1, t2};
        std::vector<CcCandidate const*> held = CcOrdered(slave);
        Check(held.size() == 3 && held[0]->id == 2 && held[1]->id == 3, "with the skull alone excluded the cross is held first, the melee units after it");
        slave[1].pullTarget = true;
        held = CcOrdered(slave);
        Check(held.size() == 2 && held[0]->id == 3, "with the cross excluded too only the second grade is left");
        // nothing in the pack is worth a hold by the table: the rule decides, never a weak unit, never a unit no kind works on
        Row const plainRow = row(Prio::None, 0, bit(Cc::Polymorph));
        CcCandidate pull = withRow(unit(1, 100000, false, true), plainRow);
        pull.pullTarget = true;
        std::vector<CcCandidate> dull{pull, withRow(unit(2, 100000, false, true), plainRow), withRow(unit(3, 90000, false, true), weakRow),
                                      withRow(unit(4, 100000, false, true), noKind), withRow(unit(5, 100000, false, true), bossRow),
                                      withRow(unit(6, 20000, false, true), plainRow)};
        Check(CcTableFallback(dull) && !CcTableFallback(slave) && !CcTableFallback({unit(9, 100000, false, true)}), "the fallback applies to a pack whose units have rows and none is worth a hold");
        held = CcOrdered(dull);
        Check(held.size() == 1 && held[0]->id == 2,
              "the rule holds the elite of the pack's strength; not the weak unit, the unit without a kind, the boss or the unit far below the pack");
        dull[1].threat.ccMask = 0;
        Check(CcOrdered(dull).empty(), "a unit no kind works on is never held, the fallback or not");
    }
    // the same class: the unit with the ranged flag first, however strong the other is
    Row const rangedRow = row(Prio::Controller, CcWorth | Ranged, bit(Cc::Polymorph));
    CcCandidate strongMelee = withRow(unit(7, 120000, false, true), controller);
    CcCandidate realCaster = withRow(unit(8, 80000, false, true), rangedRow);
    std::vector<CcCandidate> sameClass{strongMelee, realCaster};
    ordered = CcOrdered(sameClass);
    Check(ordered.size() == 2 && ordered[0]->id == 8 && ordered[1]->id == 7, "in one class the unit with the ranged flag is held first");
    sameClass[1] = withRow(unit(8, 80000, false, true), controller);
    Check(CcOrdered(sameClass)[0]->id == 7, "without the flag the stronger unit is first, as before");
    std::vector<CcCandidate> plain{unit(1, 100000, false, true), unit(2, 100000, true, true), unit(3, 90000, false, true)};
    ordered = CcOrdered(plain);
    Check(ordered[0]->id == 2 && ordered[1]->id == 1 && ordered[2]->id == 3, "without a row the order is the rule's (a caster, then the strongest)");

    // the plan: kinds the table does not allow are no offer, the plan's kind comes first, the choice says where it came from
    CcMarkerTable const table;
    std::vector<CcCandidate> group{unit(1, 100000, false, true), withRow(unit(2, 90000, true, true), healer),
                                   withRow(unit(3, 80000, false, true), weakRow), withRow(unit(4, 90000, false, true), controller),
                                   unit(5, 100000, false, true)};
    group[0].pullTarget = true;
    CcPlan p = PlanCcOrders(group, {{0, 3, uint32_t(CcKind::Polymorph)}, {0, 2, uint32_t(CcKind::Hibernate)},
                                    {1, 2, uint32_t(CcKind::Shackle)}, {0, 4, uint32_t(CcKind::Polymorph)}, {2, 4, uint32_t(CcKind::Shackle)}}, 5, table);
    Check(p.why == CcPlanWhy::Planned && p.orders.size() == 2 && p.orders[0].unit == 2 && p.orders[0].kind == uint32_t(CcKind::Shackle) &&
              p.orders[0].table && p.orders[0].prio == uint8_t(Prio::Healer) && p.orders[1].unit == 4 && p.orders[1].kind == uint32_t(CcKind::Polymorph) &&
              p.orders[1].prio == uint8_t(Prio::Controller),
          "the healer first with a kind its row allows (a hibernate on it is no offer), the weak unit never, the order says table and class");
    Check(PlanCcOrders(group, {{0, 3, uint32_t(CcKind::Polymorph)}}, 5, table).orders.empty(),
          "a weak unit is not held even when it is the only one a member can hold");
    CcPlan q = PlanCcOrders(group, {{0, 3, uint32_t(CcKind::Hibernate)}}, 5, table);
    Check(q.why == CcPlanWhy::NoCaster && q.orders.empty(), "a kind that works on no unit of the pack plans nothing");
    // the pack plan's kind is preferred when the member can use it
    Row both = row(Prio::Controller, CcWorth, bit(Cc::Polymorph) | bit(Cc::Banish));
    both.entry = both.normalEntry = 400;
    Plan kindPlan;
    kindPlan.cc = {{400, Cc::Banish}};
    std::vector<CcCandidate> one{unit(1, 100000, false, true), withRow(unit(2, 90000, true, true), both, &kindPlan), unit(3, 100000, false, true), unit(4, 100000, false, true)};
    one[0].pullTarget = true;
    p = PlanCcOrders(one, {{0, 2, uint32_t(CcKind::Polymorph)}, {1, 2, uint32_t(CcKind::Banish)}}, 4, table);
    Check(p.orders.size() >= 1 && p.orders[0].caster == 1 && p.orders[0].kind == uint32_t(CcKind::Banish),
          "the member that has the kind the pack plan names holds the unit");
    // a unit without a row is judged as before and says rule
    p = PlanCcOrders(plain, {{0, 2, uint32_t(CcKind::Polymorph)}}, 3, table);
    Check(p.orders.size() == 1 && !p.orders[0].table && p.orders[0].prio == 0, "a unit without a row: the rule's choice, src rule");

    // the kill order
    TargetCandidate k1, k2, k3, k4;
    k1.id = 1; k1.distToAnchor = 5.f; k1.elite = true; k1.caster = true;     // no row: a caster elite, rank 1
    k2.id = 2; k2.distToAnchor = 9.f; k2.threatKey = kThreatKeyOrder + 30;     // row, a later class
    k3.id = 3; k3.distToAnchor = 7.f; k3.threatKey = kThreatKeyOrder + 10;     // row, an earlier class
    k4.id = 4; k4.distToAnchor = 20.f; k4.threatKey = 0;                       // a weak unit
    Check(TargetRank(k4) == 0 && TargetRank(k2) == 1 && TargetRank(k3) == 1, "a weak unit ranks before everything, a unit with a row is one band");
    Check(TargetBefore(k4, k3) && TargetBefore(k3, k2) && TargetBefore(k3, k1) && !TargetBefore(k1, k3),
          "weak first, then the table's order, a unit without a row after the units with one");
    {
        // a weak unit that stands off beside an idle group comes after what has come to the tank
        TargetCandidate off = k4;
        off.apart = true;
        Check(TargetBefore(k2, off) && TargetBefore(k1, off), "a unit that stands apart is killed after those at the tank");
        TargetPlan prevOff;
        prevOff.primary = 4;
        Check(PickTargetPlan({k2, k3, off}, prevOff, false).primary == 3, "a kept skull on it gives way");
        Check(PickTargetPlan({off}, prevOff, false).primary == 4, "alone it is the skull");
        prevOff.primary = 3;
        prevOff.secondary = 4;
        TargetPlan const two = PickTargetPlan({k2, k3, off}, prevOff, false);
        Check(two.primary == 3 && two.secondary == 2, "a kept cross on it gives way too");
        Check(PickTargetPlan({k3, off}, prevOff, false).secondary == 4, "with nobody else left it keeps the cross");
        off.controlled = true;
        Check(TargetBefore(k4, off) && TargetRank(off) == 6, "a held unit is still last");
        Check(UnitStandsApart(true, false, false, kMeleeStandTankYd + 1.f, true) && !UnitStandsApart(false, false, false, 30.f, true) &&
                  !UnitStandsApart(true, true, false, 30.f, true) && !UnitStandsApart(true, false, true, 30.f, true) &&
                  !UnitStandsApart(true, false, false, kMeleeStandTankYd, true) && !UnitStandsApart(true, false, false, 30.f, false),
              "apart: the setting covers it, no boss, standing still, away from the tank, an idle enemy beside it");
    }
    TargetCandidate heldRow = k4;
    heldRow.controlled = true;
    Check(TargetRank(heldRow) == 6 && TargetBefore(k2, heldRow), "a held unit is last, weak or not");
    TargetCandidate flee = k2;
    flee.fleeing = true;
    Check(TargetBefore(flee, k4), "a unit that runs for help still comes before the weak units");
    std::vector<TargetCandidate> cands{k2, k3, k4};
    TargetPlan const plan = PickTargetPlan(cands, TargetPlan(), false);
    Check(plan.primary == 4 && plan.secondary == 3, "the skull goes to the weak unit, the cross to the first of the table's order");
    TargetCandidate u1, u2;
    u1.id = 1; u1.elite = true; u1.distToAnchor = 8.f;
    u2.id = 2; u2.distToAnchor = 3.f;
    Check(TargetBefore(u1, u2) && TargetRank(u1) == 3 && TargetRank(u2) == 4, "units without a row keep the module's own rank");
    // two units of one class: the distance decides, whatever their place in a list
    TargetCandidate near, far;
    near.id = 5; near.distToAnchor = 2.f; near.threatKey = kThreatKeyOrder + 20;
    far.id = 6; far.distToAnchor = 15.f; far.threatKey = kThreatKeyOrder + 20;
    Check(TargetBefore(near, far) && !TargetBefore(far, near), "two units of the same class: the nearer one first");
    // before a pull: a neighbouring group's unit of a higher class does not take the skull from the row's own pack
    TargetCandidate lead, neighbour;
    lead.id = 7; lead.distToAnchor = 0.f; lead.threatKey = kThreatKeyOrder + 50;   // the row's strong melee unit
    neighbour.id = 8; neighbour.distToAnchor = 15.f; neighbour.otherGroup = true;  // another group's caster
    neighbour.elite = true; neighbour.caster = true;
    Check(TargetBefore(lead, neighbour) && !TargetBefore(neighbour, lead) && PickTargetPlan({neighbour, lead}, TargetPlan(), false).primary == 7,
          "a unit of another group comes after the row's own pack, whatever its class");

    // the key of a unit
    Table tbl;
    Row r1 = row(Prio::Healer, 0, 0);
    r1.entry = r1.normalEntry = 11; r1.orderKey = 10;
    Row r2 = row(Prio::Melee, 0, 0);
    r2.entry = r2.normalEntry = 12; r2.orderKey = 50;
    Row r3 = row(Prio::None, Weak, 0);
    r3.entry = r3.normalEntry = 13; r3.weak = true; r3.orderKey = 0;
    Row r4 = row(Prio::Controller, 0, 0);
    r4.entry = r4.normalEntry = 14; r4.orderKey = 20;
    Row r5 = row(Prio::Controller, 0, 0);
    r5.entry = r5.normalEntry = 15; r5.orderKey = 20;
    for (Row const& r : {r1, r2, r3, r4, r5})
        tbl.Add(r);
    Check(ThreatKillKey(tbl, nullptr, 13, false) == 0 && ThreatKillKey(tbl, nullptr, 11, false) == kThreatKeyOrder + 10 &&
              ThreatKillKey(tbl, nullptr, 99, false) == -1,
          "the key: weak 0, the class otherwise, none without a row");
    Check(ThreatKillKey(tbl, nullptr, 14, false) == ThreatKillKey(tbl, nullptr, 15, false),
          "two entries of one class have one key: the order of the grid never decides");
    Plan kill;
    kill.kill = {12, 14};
    Check(ThreatKillKey(tbl, &kill, 12, false) == 1 && ThreatKillKey(tbl, &kill, 14, false) == 2 && ThreatKillKey(tbl, &kill, 13, false) == 0 &&
              ThreatKillKey(tbl, &kill, 11, false) == kThreatKeyOrder + 10,
          "the plan's list gives the place, the weak unit is still first, the rest keeps its class");
    Row heroicRow = r1;
    heroicRow.entry = 111; heroicRow.normalEntry = 11; heroicRow.difficulty = 1; heroicRow.orderKey = 60;
    tbl.Add(heroicRow);
    Check(ThreatKillKey(tbl, nullptr, 11, true) == kThreatKeyOrder + 60 && ThreatKillKey(tbl, nullptr, 11, false) == kThreatKeyOrder + 10,
          "a heroic fight looks up the heroic row");
    // a plan that names units ranks them before the rest, a boss after its adds
    TargetCandidate add, bossUnit2;
    add.id = 1; add.distToAnchor = 30.f; add.threatKey = 1;
    bossUnit2.id = 2; bossUnit2.boss = true; bossUnit2.distToAnchor = 5.f; bossUnit2.threatKey = kThreatKeyOrder + 60;
    Check(TargetRank(add) == 0 && TargetBefore(add, bossUnit2) && !TargetBefore(bossUnit2, add), "the adds a boss plan names die before the boss");
    // which plan fits
    PlanTable plans;
    Plan packPlan;
    packPlan.mapId = 5;
    packPlan.entries = {12, 14};
    packPlan.kill = {14};
    Plan bossPlan;
    bossPlan.boss = true;
    bossPlan.entries = {17306};
    bossPlan.kill = {17309, 17308};
    plans.Add(packPlan);
    plans.Add(bossPlan);
    Check(ThreatPlanFor(plans, 5, {12, 14, 99}) == plans.FindPack(5, {12, 14}) && ThreatPlanFor(plans, 5, {12, 99}) == nullptr &&
              ThreatPlanFor(plans, 5, {17309, 17306}) != nullptr && ThreatPlanFor(plans, 5, {17309, 17306})->boss &&
              ThreatPlanFor(plans, 6, {12, 14}) == nullptr,
          "a pack plan fits when all its entries are present on its map, a boss plan when its boss is");

    // the interrupt judgement
    IntDanger danger = IntDanger::Minor;
    Row caster = row(Prio::Controller, 0, 0);
    caster.spells = "100:HI,101:CDI,102:D,103:AI,104:I,105:SI,106:h,107:KI,108:NI";
    caster.interrupt = {999};
    Check(ThreatSpellDanger(&caster, nullptr, 100, danger) && danger == IntDanger::Dangerous, "a heal is dangerous");
    Check(ThreatSpellDanger(&caster, nullptr, 101, danger) && danger == IntDanger::Dangerous, "a control of the party is dangerous");
    Check(ThreatSpellDanger(&caster, nullptr, 105, danger) && danger == IntDanger::Dangerous, "a silence is dangerous");
    Check(ThreatSpellDanger(&caster, nullptr, 102, danger) && danger == IntDanger::Damage, "a big hit is damage");
    Check(ThreatSpellDanger(&caster, nullptr, 103, danger) && danger == IntDanger::Damage &&
              ThreatSpellDanger(&caster, nullptr, 107, danger) && danger == IntDanger::Damage &&
              ThreatSpellDanger(&caster, nullptr, 108, danger) && danger == IntDanger::Damage,
          "an area, a knockback and a summon are damage");
    Check(!ThreatSpellDanger(&caster, nullptr, 104, danger) && !ThreatSpellDanger(&caster, nullptr, 106, danger),
          "a listed spell with no dangerous letter (interruptible or a self heal only) is left to the runtime judgement");
    bool fromTable = false;
    Check(CombineDanger(true, IntDanger::Damage, IntDanger::Dangerous, fromTable) == IntDanger::Dangerous && !fromTable,
          "the table never lowers a cast the runtime calls dangerous (a root that the table lists as damage)");
    Check(CombineDanger(true, IntDanger::Dangerous, IntDanger::Damage, fromTable) == IntDanger::Dangerous && fromTable,
          "the table raises a cast the runtime calls damage");
    Check(CombineDanger(true, IntDanger::Damage, IntDanger::Damage, fromTable) == IntDanger::Damage && fromTable &&
              CombineDanger(false, IntDanger::Minor, IntDanger::Minor, fromTable) == IntDanger::Minor && !fromTable,
          "equal verdicts say table, no verdict says rule");
    Check(!ThreatSpellDanger(&caster, nullptr, 555, danger) && !ThreatSpellDanger(nullptr, nullptr, 100, danger),
          "a spell the table does not list, or a unit without a row, is left to the runtime judgement");
    Check(ThreatSpellDanger(&caster, nullptr, 999, danger) && danger == IntDanger::Dangerous, "a spell the override facts name for an interrupt is dangerous");
    Plan boss;
    boss.boss = true;
    boss.interrupt = {777};
    Check(ThreatSpellDanger(nullptr, &boss, 777, danger) && danger == IntDanger::Dangerous && !ThreatSpellDanger(nullptr, &boss, 778, danger),
          "a spell the boss plan names is dangerous");
    Check(ThreatIsHealer(r1) && !ThreatIsHealer(r2) && ThreatIsHealer(row(Prio::Controller, HealsOthers, 0)), "an enemy healer, by class or by flag");
    std::string letters;
    Check(SpellLetters(caster, 101, letters) && letters == "CDI" && !SpellLetters(caster, 5, letters), "the letters of a listed spell");

    // one interrupt stays ready for an enemy healer
    auto cand = [](uint32_t id, IntKind kind, bool ranged, uint32_t idle) {
        IntCandidate ic;
        ic.id = id;
        ic.kind = kind;
        ic.ranged = ranged;
        ic.idleMs = idle;
        return ic;
    };
    std::vector<IntCandidate> two{cand(1, IntKind::Interrupt, true, 5000), cand(2, IntKind::Interrupt, true, 3000)};
    IntPick pick = PickInterrupters(two, IntDanger::Minor, false, true);
    Check(pick.primary == 0 && pick.backup < 0, "with an enemy healer in the fight a minor cast gets no backup: the second interrupt stays ready");
    pick = PickInterrupters(two, IntDanger::Minor, false, false);
    Check(pick.primary == 0 && pick.backup == 1, "without one the backup is named as before");
    pick = PickInterrupters(two, IntDanger::Damage, false, true);
    Check(pick.primary == 0 && pick.backup == 1, "a cast that is not minor keeps its backup");
    std::vector<IntCandidate> alone{cand(1, IntKind::Interrupt, true, 5000)};
    Check(PickInterrupters(alone, IntDanger::Minor, false, true).primary < 0, "one interrupt ready and a minor cast: nobody is named");

    // a spell the data marks as a big hit is not a minor cast: it is answered with one interrupt ready
    {
        Row scorch = row(Prio::RangedCaster, 0, 0);
        scorch.spells = "36807:DI,36808:AI,15232:I";
        IntDanger d = IntDanger::Minor;
        bool fromT = false;
        Check(ThreatSpellDanger(&scorch, nullptr, 36807, d) && d == IntDanger::Damage, "a listed spell with the big hit letter is damage");
        Check(CombineDanger(true, d, IntDanger::Minor, fromT) == IntDanger::Damage && fromT,
              "the table raises a cast the runtime calls minor (a small known hit that kills in numbers)");
        Check(!ThreatSpellDanger(&scorch, nullptr, 15232, d), "the same unit's spell with no such letter is judged by its effects");
        IntDanger const raised = CombineDanger(true, IntDanger::Damage, IntDanger::Minor, fromT);
        Check(PickInterrupters(alone, raised, false).primary == 0, "with one interrupt ready the raised cast is answered");
        Check(PickInterrupters(alone, IntDanger::Minor, false).primary < 0, "and its minor twin is left to the class AI");
    }

    // a tank is chosen last
    {
        auto withTank = [&](uint32_t id, IntKind kind, bool ranged, uint32_t idle, bool tank) {
            IntCandidate ic = cand(id, kind, ranged, idle);
            ic.tank = tank;
            return ic;
        };
        // the tank has waited longest and is ranged-equal: it is still last
        std::vector<IntCandidate> mixed{withTank(1, IntKind::Interrupt, false, 99999, true), withTank(2, IntKind::Interrupt, false, 10, false)};
        IntPick t = PickInterrupters(mixed, IntDanger::Damage, false);
        Check(t.primary == 1 && t.backup == 0, "a tank is the backup, never the first, while another member can act");
        t = PickInterrupters(mixed, IntDanger::Dangerous, true);
        Check(t.primary == 1 && t.backup == 0, "also for a cast away from the tank's target");
        std::vector<IntCandidate> melee{withTank(1, IntKind::Interrupt, false, 5, false), withTank(2, IntKind::Interrupt, true, 5, true)};
        t = PickInterrupters(melee, IntDanger::Dangerous, true);
        Check(t.primary == 0, "a tank that is ranged is no better for it than a melee member that is none");
        std::vector<IntCandidate> onlyTank{withTank(7, IntKind::Interrupt, false, 5, true)};
        Check(PickInterrupters(onlyTank, IntDanger::Damage, false).primary == 0 && PickInterrupters(onlyTank, IntDanger::Dangerous, false).primary == 0,
              "the tank is named when no other member can act");
        Check(PickInterrupters(onlyTank, IntDanger::Minor, false).primary < 0, "but a minor cast is still left alone with one interrupt ready");
        std::vector<IntCandidate> stunNotTank{withTank(1, IntKind::Interrupt, false, 5, true), withTank(2, IntKind::Stun, false, 5, false)};
        t = PickInterrupters(stunNotTank, IntDanger::Dangerous, false);
        Check(t.primary == 1 && t.backup == 0, "another member's stun comes before the tank's interrupt for a dangerous cast");
        std::vector<IntCandidate> two2{withTank(1, IntKind::Interrupt, false, 5, true), withTank(2, IntKind::Interrupt, false, 5, true),
                                       withTank(3, IntKind::Interrupt, false, 1, false)};
        t = PickInterrupters(two2, IntDanger::Damage, false);
        Check(t.primary == 2 && t.backup == 0, "of several tanks the rotation decides among themselves, after the others");
        // a tank that was passed over is the last resort twice over
        std::vector<IntCandidate> lateTank{withTank(1, IntKind::Interrupt, false, 5, true), withTank(2, IntKind::Interrupt, false, 5, false)};
        lateTank[1].late = true;
        t = PickInterrupters(lateTank, IntDanger::Damage, false);
        Check(t.primary == 0, "a member that was passed over is not named while a fresh candidate is left, tank or not");
    }

    // why a member cannot answer
    {
        Check(std::string(ToString(IntRefusal::Cooldown)) == "cooldown" && std::string(ToString(IntRefusal::Casting)) == "casting" &&
                  std::string(ToString(IntRefusal::OutOfRange)) == "out_of_range" && std::string(ToString(IntRefusal::NoLos)) == "no_los" &&
                  std::string(ToString(IntRefusal::Gcd)) == "gcd" && std::string(ToString(IntRefusal::Dead)) == "dead" &&
                  std::string(ToString(IntRefusal::Cc)) == "cc" && std::string(ToString(IntRefusal::NoSpell)) == "no_spell",
              "the short reasons of the telemetry");
        std::vector<std::string> names;
        for (uint8_t i = 0; i <= uint8_t(IntRefusal::Other); ++i)
            names.push_back(ToString(IntRefusal(i)));
        std::sort(names.begin(), names.end());
        Check(std::adjacent_find(names.begin(), names.end()) == names.end(), "every refusal has a name of its own");
        Check(IntRefusalCloser(IntRefusal::NoSpell, IntRefusal::Cooldown) == IntRefusal::Cooldown &&
                  IntRefusalCloser(IntRefusal::OutOfRange, IntRefusal::Cooldown) == IntRefusal::OutOfRange &&
                  IntRefusalCloser(IntRefusal::Cooldown, IntRefusal::NoSpell) == IntRefusal::Cooldown,
              "of two spells of a member, the refusal of the one that got the farthest is told");
    }

    // a cast only a stun can stop
    {
        IntCastFacts both{true, true}, silenceOnly{true, false}, neither{false, false}, flagOnly{false, true};
        Check(CastKickable(both) && CastKickable(silenceOnly) && !CastKickable(neither) && !CastKickable(flagOnly),
              "an interrupt or a silence stops a cast of the silence prevention type; nothing but a stun stops the others");
        Check(CastWorthJudging(neither, IntDanger::Dangerous) && !CastWorthJudging(neither, IntDanger::Damage) &&
                  CastWorthJudging(both, IntDanger::Minor),
              "a cast nothing but a stun stops is judged only when dangerous");
    }
}

void TestBossFightTelemetry()
{
    // the sample cadence: the first pass that sees the boss, then every 10 s
    Check(BossSampleDue(0, 123456), "no sample yet: the first one is due");
    Check(!BossSampleDue(1000, 1000 + kBossSampleMs - 1), "9.999 s after the last sample: not due");
    Check(BossSampleDue(1000, 1000 + kBossSampleMs), "10 s after it: due");
    Check(BossSampleDue(4294967000u, 9704u), "the clock wraps: 10 s over the wrap is due");
    Check(!BossSampleDue(4294967000u, 5000u), "and 5 s over the wrap is not");

    // the angle and the sector from the boss's facing
    constexpr float kPi = 3.14159265358979f;
    Check(std::fabs(RelativeAngleDeg(0.0f)) < 0.01f, "straight ahead is 0");
    Check(std::fabs(RelativeAngleDeg(kPi / 2) - 90.0f) < 0.01f, "a quarter turn is 90 (to the left)");
    Check(std::fabs(RelativeAngleDeg(3 * kPi / 2) + 90.0f) < 0.01f, "three quarters of a turn is -90 (to the right)");
    Check(std::fabs(std::fabs(RelativeAngleDeg(kPi)) - 180.0f) < 0.01f, "behind is 180 (either sign at the seam)");
    Check(std::fabs(RelativeAngleDeg(2 * kPi - 0.1f) + 0.1f * 180.0f / kPi) < 0.01f, "just short of a full turn is just right of the front");
    Check(std::fabs(RelativeAngleDeg(-kPi / 2) + 90.0f) < 0.01f, "negative angles are taken as they are");
    Check(FacingSectorOf(0.0f) == FacingSector::Front && FacingSectorOf(-59.0f) == FacingSector::Front &&
              FacingSectorOf(60.0f) == FacingSector::Front,
          "within 60 degrees of the facing is the front, either side");
    Check(FacingSectorOf(61.0f) == FacingSector::Side && FacingSectorOf(-90.0f) == FacingSector::Side &&
              FacingSectorOf(120.0f) == FacingSector::Side,
          "between 60 and 120 is the side");
    Check(FacingSectorOf(121.0f) == FacingSector::Back && FacingSectorOf(180.0f) == FacingSector::Back &&
              FacingSectorOf(-150.0f) == FacingSector::Back,
          "beyond 120 is the back");
    Check(std::string(ToString(FacingSector::Front)) == "front" && std::string(ToString(FacingSector::Side)) == "side" &&
              std::string(ToString(FacingSector::Back)) == "back",
          "the sectors are named");

    // phases: nothing changed, then the changes in the order of the report
    BossPhaseView a;
    a.entry = 23954;
    a.displayId = 21953;
    a.attackable = true;
    Check(DetectBossPhase(a, a) == BossPhaseChange::None, "a unit that looks as before has no phase change");
    BossPhaseView b = a;
    b.attackable = false;
    Check(DetectBossPhase(a, b) == BossPhaseChange::Unattackable, "a unit that cannot be attacked now (feigned death) changes phase");
    Check(DetectBossPhase(b, a) == BossPhaseChange::Attackable, "and one that can be again");
    BossPhaseView c = b;
    c.displayId = 26351;
    Check(DetectBossPhase(b, c) == BossPhaseChange::Display, "a new model with the same entry and attackability: a transformation");
    BossPhaseView d = a;
    d.entry = 23980;
    Check(DetectBossPhase(a, d) == BossPhaseChange::Entry, "a new entry is reported first");
    d.attackable = false;
    d.displayId = 26351;
    Check(DetectBossPhase(a, d) == BossPhaseChange::Entry, "also when the rest changed with it");
    BossPhaseView e = a;
    e.attackable = false;
    e.displayId = 26351;
    Check(DetectBossPhase(a, e) == BossPhaseChange::Unattackable, "attackability before the model");
    // the sequence of an Ingvar-like boss: feigns death, is brought back and morphs, can be attacked again
    BossPhaseView seq = a;
    int events = 0;
    for (BossPhaseView const& next : {BossPhaseView{23954, 21953, false}, BossPhaseView{23954, 21953, false},
                                      BossPhaseView{23954, 26351, false}, BossPhaseView{23954, 26351, true}})
    {
        if (DetectBossPhase(seq, next) != BossPhaseChange::None)
            ++events;
        seq = next;
    }
    Check(events == 3, "feign death, the model change and the return are three events; a pass with no change is none");
    Check(std::string(ToString(BossPhaseChange::Entry)) == "entry_changed" &&
              std::string(ToString(BossPhaseChange::Unattackable)) == "became_unattackable" &&
              std::string(ToString(BossPhaseChange::Attackable)) == "became_attackable" &&
              std::string(ToString(BossPhaseChange::Display)) == "display_changed",
          "the changes are named");
    Check(BossPhaseReportable(0) && BossPhaseReportable(kBossPhaseMaxEvents - 1) && !BossPhaseReportable(kBossPhaseMaxEvents),
          "a unit that flickers is reported kBossPhaseMaxEvents times at most");
    Check(LivenessRepeatEvent("boss_fight_sample") && !LivenessCountsEvent("boss_fight_sample") &&
              LivenessRepeatEvent("boss_phase") && !LivenessCountsEvent("boss_phase"),
          "neither record is progress of the session");
}

void TestScriptStall()
{
    // the one case: the Cathedral's Mograine and Whitemane
    ScriptStallCase const* sc = FindScriptStallCase(189, 3976);
    Check(sc && sc->helperEntry == 3977 && sc->helperField == 1 && sc->helperValue == 1 && sc->bossPoint == 1,
          "Mograine on the Cathedral's map has Whitemane, her data message 1/1 and his point 1");
    Check(!FindScriptStallCase(189, 3977) && !FindScriptStallCase(188, 3976) && !FindScriptStallCase(0, 0),
          "no other boss or map has a case");

    Check(FindScriptStallCaseOnMap(189) == sc && !FindScriptStallCaseOnMap(188) && !FindScriptStallCaseOnMap(0),
          "the case of a map is found without the boss entry");
    // outside a fight record: only while the party is in combat, the watch is on and no fight holds the boss
    Check(ScriptPairWatchedOutsideFight(true, true, false), "in combat with no fight record of the boss: watched on its own");
    Check(!ScriptPairWatchedOutsideFight(true, false, false), "no combat: not watched");
    Check(!ScriptPairWatchedOutsideFight(true, true, true), "a fight record holds the boss: that one watches");
    Check(!ScriptPairWatchedOutsideFight(false, true, false), "switched off: not watched");
    // the state seen after a wipe: the boss feigning death for the whole wait, the helper at her floor,
    // no victim, nothing cast; after the waits the decision is the helper's step, with fresh counters
    {
        ScriptStallFacts w;
        w.bossAttackable = false;
        w.bossHealthPct = 0.02f;
        w.bossUnattackableMs = kScriptStallUnattackableMs;
        w.helperAlive = true;
        w.helperInCombat = true;
        w.helperHealthPct = 0.02f;
        w.helperIdleMs = kScriptStallHelperIdleMs;
        Check(DecideScriptStall(w) == ScriptStallKind::HelperAsleep,
              "feigning boss, helper at her floor in combat with nobody to hit: her step is sent");
    }

    // the state of a normal fight is no stall: a boss attackable with plenty of health
    ScriptStallFacts f;
    Check(DecideScriptStall(f) == ScriptStallKind::None, "an ordinary fight: nothing to do");

    // HelperAsleep: the boss unattackable, the helper hurt and idle
    ScriptStallFacts a;
    a.bossAttackable = false;
    a.bossHealthPct = 0.02f;
    a.bossUnattackableMs = kScriptStallUnattackableMs;
    a.helperAlive = true;
    a.helperInCombat = true;
    a.helperHealthPct = 0.5f;
    a.helperIdleMs = kScriptStallHelperIdleMs;
    Check(DecideScriptStall(a) == ScriptStallKind::HelperAsleep, "unattackable boss, a helper asleep at 0.5 %: the helper's step is sent again");
    ScriptStallFacts a1 = a;
    a1.bossUnattackableMs = kScriptStallUnattackableMs - 1;
    Check(DecideScriptStall(a1) == ScriptStallKind::None, "99.999 s unattackable is not yet: the longest normal stretch is 95 s");
    a1 = a;
    a1.helperIdleMs = kScriptStallHelperIdleMs - 1;
    Check(DecideScriptStall(a1) == ScriptStallKind::None, "a helper idle for less than 30 s is not asleep for good (the script's own sleep is about 10 s)");
    a1 = a;
    a1.helperHasVictim = true;
    Check(DecideScriptStall(a1) == ScriptStallKind::None, "a helper with a victim is fighting");
    a1 = a;
    a1.helperCasting = true;
    Check(DecideScriptStall(a1) == ScriptStallKind::None, "a helper that casts is at her step");
    a1 = a;
    a1.helperHealthPct = 51.0f;
    Check(DecideScriptStall(a1) == ScriptStallKind::None, "a helper above half health has not reached her step");
    a1.helperHealthPct = 50.0f;
    Check(DecideScriptStall(a1) == ScriptStallKind::HelperAsleep, "at exactly half it has");
    a1 = a;
    a1.helperAlive = false;
    Check(DecideScriptStall(a1) == ScriptStallKind::None, "a dead helper is another state (nothing to resend to)");
    a1 = a;
    a1.bossAttackable = true;
    a1.bossHealthPct = 60.0f;
    Check(DecideScriptStall(a1) == ScriptStallKind::None, "an attackable boss with health is no stall of this kind");

    // BossInvincible: the boss attackable at its floor, nobody to lift it
    ScriptStallFacts b;
    b.bossAttackable = true;
    b.bossHealthPct = 0.02f;
    b.bossAtFloorMs = kScriptStallFloorMs;
    Check(DecideScriptStall(b) == ScriptStallKind::BossInvincible, "attackable at 1 health for 45 s, no helper: his floor is lifted");
    ScriptStallFacts b1 = b;
    b1.bossAtFloorMs = kScriptStallFloorMs - 1;
    Check(DecideScriptStall(b1) == ScriptStallKind::None, "44.999 s is not yet");
    b1 = b;
    b1.bossHealthPct = kScriptStallFloorPct;
    Check(DecideScriptStall(b1) == ScriptStallKind::BossInvincible, "at the floor line it is the floor");
    b1.bossHealthPct = kScriptStallFloorPct + 0.01f;
    Check(DecideScriptStall(b1) == ScriptStallKind::None, "a boss with health above the line is not held by the floor");
    b1 = b;
    b1.helperAlive = true;
    b1.helperInCombat = true;
    Check(DecideScriptStall(b1) == ScriptStallKind::None, "a helper that fights on may still lift it herself: wait");
    b1.bossAtFloorMs = kScriptStallFloorAnywayMs - 1;
    Check(DecideScriptStall(b1) == ScriptStallKind::None, "also at 179.999 s");
    b1.bossAtFloorMs = kScriptStallFloorAnywayMs;
    Check(DecideScriptStall(b1) == ScriptStallKind::BossInvincible, "but not for ever: at 180 s it is lifted anyway");
    b1 = b;
    b1.helperAlive = true;
    b1.helperInCombat = false;
    Check(DecideScriptStall(b1) == ScriptStallKind::BossInvincible, "a helper that is alive but not in the fight does not help him");
    b1 = b;
    b1.bossAttackable = false;
    Check(DecideScriptStall(b1) == ScriptStallKind::None, "an unattackable boss is not at a floor that the party hits");

    // bounds: twice a fight, six times a run, 30 s apart
    ScriptStallFacts c = b;
    c.actsThisFight = 1;
    c.msSinceAct = kScriptStallActGapMs - 1;
    Check(DecideScriptStall(c) == ScriptStallKind::None, "a second act waits for the gap");
    c.msSinceAct = kScriptStallActGapMs;
    Check(DecideScriptStall(c) == ScriptStallKind::BossInvincible, "30 s after the first it may come");
    c.actsThisFight = kScriptStallMaxActs;
    Check(DecideScriptStall(c) == ScriptStallKind::None, "never a third in a fight");
    c = b;
    c.actsThisRun = kScriptStallMaxPerRun - 1;
    Check(DecideScriptStall(c) == ScriptStallKind::BossInvincible, "the sixth act of a run is the last");
    c.actsThisRun = kScriptStallMaxPerRun;
    Check(DecideScriptStall(c) == ScriptStallKind::None, "no seventh in a run");
    c = a;
    c.actsThisFight = 1;
    c.msSinceAct = 5000;
    Check(DecideScriptStall(c) == ScriptStallKind::None, "the same gap holds for the helper's step");

    // the normal sequence never reaches either bound: unattackable at most 95 s, a helper's sleep about
    // 10 s, the floor for a moment
    ScriptStallFacts n;
    n.bossAttackable = false;
    n.bossUnattackableMs = 95400;
    n.helperAlive = true;
    n.helperInCombat = true;
    n.helperHealthPct = 30.0f;
    n.helperIdleMs = 10000;
    Check(DecideScriptStall(n) == ScriptStallKind::None, "the longest normal fake death with a sleeping helper is left alone");
    n = ScriptStallFacts();
    n.bossHealthPct = 0.02f;
    n.bossAtFloorMs = 2000;
    Check(DecideScriptStall(n) == ScriptStallKind::None, "a boss at its floor for 2 s (the moment before he feigns death) is left alone");

    // the idle test of the helper
    Check(ScriptHelperIdle(true, 0.5f, false, false), "alive, hurt, no victim, not casting: idle");
    Check(!ScriptHelperIdle(false, 0.5f, false, false) && !ScriptHelperIdle(true, 80.0f, false, false) &&
              !ScriptHelperIdle(true, 0.5f, true, false) && !ScriptHelperIdle(true, 0.5f, false, true),
          "dead, healthy, with a victim or casting: not idle");

    // the clock: 0 is "not running", and the tick may wrap
    Check(ElapsedMs(0, 123456) == 0, "a clock that is not running has run for 0");
    Check(ElapsedMs(1000, 46000) == 45000, "45 s after the start");
    Check(ElapsedMs(4294967000u, 45000u) == 45296u, "over the wrap");

    // the result of an act
    Check(ScriptStallResolved(ScriptStallKind::HelperAsleep, true, true, 0.02f), "the boss can be attacked again: resolved");
    Check(!ScriptStallResolved(ScriptStallKind::HelperAsleep, true, false, 0.02f), "still unattackable: not");
    Check(ScriptStallResolved(ScriptStallKind::HelperAsleep, false, false, 0.0f), "dead: yes");
    Check(ScriptStallResolved(ScriptStallKind::BossInvincible, false, true, 0.0f), "his floor lifted and the party killed him: resolved");
    Check(ScriptStallResolved(ScriptStallKind::BossInvincible, true, true, 3.0f), "above the floor line: resolved");
    Check(!ScriptStallResolved(ScriptStallKind::BossInvincible, true, true, 0.02f), "still at the floor: not");
    Check(!ScriptStallResolved(ScriptStallKind::None, true, true, 50.0f), "no kind: nothing to resolve");

    Check(std::string(ToString(ScriptStallKind::HelperAsleep)) == "helper_asleep" &&
              std::string(ToString(ScriptStallKind::BossInvincible)) == "boss_invincible" &&
              std::string(ToString(ScriptStallKind::None)) == "none",
          "the kinds are named");
    Check(LivenessRepeatEvent("encounter_nudge") && !LivenessCountsEvent("encounter_nudge") &&
              LivenessRepeatEvent("encounter_nudge_result") && !LivenessCountsEvent("encounter_nudge_result"),
          "neither record is progress of the session");
}

void TestEnemyCasts()
{
    auto note = [](CastKind k, uint32_t ts, uint32_t entry, uint32_t spell, uint64_t target = 0, CastEnd end = CastEnd::None,
                   char const* by = "", bool timed = true) {
        CastNote n;
        n.kind = k;
        n.ts = ts;
        n.casterEntry = entry;
        n.casterGuid = entry * 100;
        n.spellId = spell;
        n.aim = target ? CastAim::Unit : CastAim::Area;
        n.targetGuid = target;
        n.end = end;
        n.timed = timed;
        if (*by)
        {
            n.by.name = by;
            n.by.role = "dps";
            n.by.cls = "rogue";
            n.by.spell = "Kick";
            n.by.how = "interrupt";
        }
        return n;
    };
    Check(CastIsTimed(1500, false) && CastIsTimed(0, true) && !CastIsTimed(0, false), "casts with a cast time and channels are timed, instants are not");

    // a death marks the casts that could have killed the member
    std::vector<CastNote> notes;
    notes.push_back(note(CastKind::Start, 1000, 7, 11));
    notes.push_back(note(CastKind::Done, 2500, 7, 11, 55));
    notes.push_back(note(CastKind::Done, 20000, 8, 22, 0));
    MarkCastsBeforeDeath(notes, 55, 9000);
    Check(!notes[1].preDeath, "a cast at the member that is older than the window is not before the death");
    MarkCastsBeforeDeath(notes, 55, 5500);
    Check(notes[1].preDeath && !notes[0].preDeath, "a completed cast at the member within the window is before its death, a start never");
    MarkCastsBeforeDeath(notes, 66, 22000);
    Check(notes[2].preDeath, "an area cast counts for any member's death");
    CastNote cone = note(CastKind::Done, 1000, 9, 33, 77);  // a cone aimed at the tank, killing another member
    cone.aim = CastAim::Area;
    std::vector<CastNote> coneNotes{cone};
    MarkCastsBeforeDeath(coneNotes, 88, 2000);
    Check(coneNotes[0].preDeath, "a cone aimed at the tank that kills another member is not missed");
    CastNote heal = note(CastKind::Done, 1000, 9, 34, 0);
    heal.harmful = false;
    CastNote self = note(CastKind::Done, 1000, 9, 35, 0);
    self.aim = CastAim::Self;
    std::vector<CastNote> harmless{heal, self};
    MarkCastsBeforeDeath(harmless, 88, 2000);
    Check(!harmless[0].preDeath && !harmless[1].preDeath, "a positive spell and a cast at the caster itself are not before a death");

    // a channel that kills late is still marked, and a cut one only for as long as it worked
    CastNote channel = note(CastKind::Done, 1000, 5, 50, 0);
    channel.spanMs = 12000;
    std::vector<CastNote> channels{channel};
    MarkCastsBeforeDeath(channels, 1, 15000);
    Check(channels[0].preDeath, "a channel is marked for a death while it works and shortly after");
    CastBook cutBook;
    CastPush(cutBook, channel);
    CastNote cut = note(CastKind::Cut, 3000, 5, 50, 0, CastEnd::Other);
    CastPushCut(cutBook, cut);
    Check(cutBook.notes[1].spanMs == 2000 && cutBook.notes.size() == 3 && cutBook.notes[0].kind == CastKind::Start, "a cut channel learns how long it worked");
    MarkCastsBeforeDeath(cutBook.notes, 1, 8000);
    Check(!cutBook.notes[1].preDeath, "a death long after a cut channel is not marked");
    MarkCastsBeforeDeath(cutBook.notes, 1, 7000);
    Check(cutBook.notes[1].preDeath, "a death shortly after a cut channel is");
    Check(CastCancelRoleFor(true, kSpellStateCasting) == CastCancelRole::Cut &&
              CastCancelRoleFor(false, kSpellStatePreparing) == CastCancelRole::Abort &&
              CastCancelRoleFor(true, kSpellStatePreparing) == CastCancelRole::Abort &&
              CastCancelRoleFor(false, kSpellStateDelayed) == CastCancelRole::Ignore &&
              CastCancelRoleFor(false, kSpellStateCasting) == CastCancelRole::Ignore,
          "a channel in progress is cut, a cast bar is aborted, a projectile in flight is not a cancel");

    // an interrupt is credited only to the cast it hit, inside its own window
    CastBook one, two;  // two instances; the same unit guid in both
    CastBy kick;
    kick.name = "Rogue";
    kick.cls = "rogue";
    kick.spell = "Kick";
    kick.how = "interrupt";
    CastNoteKick(one, 1000, 4242, kick);
    CastBy got;
    Check(!CastClaimKick(two, 1010, 4242, got), "an interrupt in one instance does not credit a cancel of the same guid in another");
    Check(CastClaimKick(one, 1050, 4242, got) && got == kick, "the cancel inside the window takes the interrupt");
    Check(!CastClaimKick(one, 1060, 4242, got), "an interrupt is credited once");
    CastNoteKick(one, 2000, 4242, kick);  // a kick that failed its check, missed or came late
    Check(!CastClaimKick(one, 2400, 4242, got), "a stale interrupt does not take a later cancel");
    CastNoteKick(one, 3000, 4242, kick);
    CastNoteKick(one, 3050, 4243, kick);
    CastNoteKick(one, 3090, 4244, kick);
    Check(CastClaimKick(one, 3100, 4242, got), "the records of other units stay");
    CastNoteKick(one, 3500, 1, kick);
    Check(one.kicks.size() == 1 && one.kicks[0].targetGuid == 1, "only expired records are dropped when a new one comes");
    for (uint64_t i = 0; i < 40; ++i)
        CastNoteKick(one, 3500, 100 + i, kick);
    Check(one.kicks.size() == kCastKicksMax && one.droppedKicks > 0, "the records are bounded and the loss is counted");
    CastNoteKick(two, 5000, 9, kick);
    CastSpendKick(two, 9, kick);
    Check(two.kicks.empty(), "an interrupt that went off has spent its record");

    // the cause of a cancel: the death first
    CastCancelFacts f;
    f.casterDead = true;
    f.kicked = true;
    f.controlled = true;
    Check(ClassifyCastCancel(f) == CastEnd::CasterDied, "a caster that died did not get interrupted");
    f.casterDead = false;
    Check(ClassifyCastCancel(f) == CastEnd::Interrupted, "an interrupt before a hold");
    f.kicked = false;
    Check(ClassifyCastCancel(f) == CastEnd::Controlled, "a member's hold");
    f.controlled = false;
    Check(ClassifyCastCancel(f) == CastEnd::Other && (f.bySelf = true, ClassifyCastCancel(f) == CastEnd::Self), "other, self");

    // the rows: counts, no outcome, instants, the telling rows first
    std::vector<CastNote> day;
    day.push_back(note(CastKind::Start, 1000, 7, 11));
    day.push_back(note(CastKind::Done, 2500, 7, 11, 55));
    day.push_back(note(CastKind::Start, 3000, 7, 11));
    day.push_back(note(CastKind::Cancel, 3050, 7, 11, 0, CastEnd::Interrupted, "Rogue"));
    day.push_back(note(CastKind::Start, 4000, 7, 11));
    day.push_back(note(CastKind::Cancel, 4050, 7, 11, 0, CastEnd::Interrupted, "Rogue"));
    day.push_back(note(CastKind::Start, 5000, 7, 11));  // failed its last check: no hook
    day.push_back(note(CastKind::Start, 6000, 50, 5));  // a channel
    day.push_back(note(CastKind::Done, 6000, 50, 5));
    day.push_back(note(CastKind::Cut, 7000, 50, 5, 0, CastEnd::Interrupted, "Mage"));
    for (int i = 0; i < 6; ++i)
        day.push_back(note(CastKind::Done, 8000 + i, 60, 6, 0, CastEnd::None, "", false));
    day[1].preDeath = true;
    CastSummary const sum = AggregateCasts(day);
    Check(sum.total.started == 5 && sum.total.completed == 2 && sum.total.instant == 6 && sum.total.interrupted == 2 &&
              sum.total.cut == 1 && sum.total.cutInterrupted == 1 && sum.total.noOutcome == 1 && sum.total.preDeath == 1,
          "the totals add up: started = completed + interrupted + no outcome (a cut channel counts apart)");
    Check(sum.rows.size() == 3 && sum.rows[0].casterEntry == 7 && sum.rows[0].started == 4 && sum.rows[0].noOutcome == 1 &&
              sum.rows[0].by.size() == 1 && sum.rows[0].by[0].n == 2 && sum.rows[0].by[0].by.name == "Rogue",
          "interrupts are counted by who made them and with what");
    Check(sum.rows[1].casterEntry == 50 && sum.rows[1].cut == 1 && sum.rows[1].cutInterrupted == 1 && sum.rows[1].completed == 1 &&
              sum.rows[1].noOutcome == 0,
          "a cut channel is its own count and does not count twice");
    Check(sum.rows[2].casterEntry == 60 && sum.rows[2].instant == 6 && sum.rows[2].started == 0, "instant casts are counted without a start");
    std::vector<CastNote> many;
    for (uint32_t i = 0; i < 40; ++i)
        many.push_back(note(CastKind::Start, i, 100 + i, 1));
    many.push_back(note(CastKind::Done, 50, 999, 1, 0));
    many.back().preDeath = true;
    CastSummary const big = AggregateCasts(many);
    Check(big.rows.size() == kCastRowsMax && big.omitted == 41 - kCastRowsMax && big.rows[0].casterEntry == 999,
          "the record is bounded, the row before a death comes first, the rest is counted");
    CastBook full;
    for (uint32_t i = 0; i < kCastNotesMax + 5; ++i)
        CastPush(full, note(CastKind::Start, i, 1, 1));
    Check(full.notes.size() == kCastNotesMax && full.dropped == 5 && CastInstanceKey(1, 2) != CastInstanceKey(2, 1),
          "a book is bounded and tells how much it dropped; instance keys differ");

    // every end has a start: a cast that began before the fight, and a failed cast of the same spell beside it
    CastBook paired;
    CastPush(paired, note(CastKind::Done, 1000, 7, 11));
    CastPush(paired, note(CastKind::Start, 3000, 7, 11));
    CastPush(paired, note(CastKind::Start, 6000, 7, 11));
    Check(CastUnderWay(paired, paired.notes[0].casterGuid, 11), "the last start is under way");
    CastPush(paired, note(CastKind::Done, 7500, 7, 11));
    CastRow const pairedTotal = AggregateCasts(CastTakeFight(paired, 8000, 0)).total;
    Check(pairedTotal.started == 3 && pairedTotal.completed == 2 && pairedTotal.noOutcome == 1 && paired.notes.empty(),
          "a completion without a start brings its own and hides no failed cast");

    // the cast that killed the last member: its caster is out of combat when the hook runs
    CastBook wiped;
    CastNote nova = note(CastKind::Done, 20000, 7, 33);
    nova.timed = false;
    Check(!CastEndsFight(wiped, nova, false) && CastEndsFight(wiped, nova, true), "a harmful cast at a player belongs to the fight, an idle one not");
    CastPush(wiped, note(CastKind::Start, 10000, 7, 11));
    Check(CastEndsFight(wiped, nova, false), "so does an area cast of a creature that fought a moment ago");
    nova.harmful = false;
    Check(!CastEndsFight(wiped, nova, false), "a buff after the fight does not");
    CastNote begun = note(CastKind::Done, 12000, 7, 11);
    begun.harmful = false;
    Check(CastEndsFight(wiped, begun, false), "a cast whose start was noted does, whatever it is");

    // taking a fight leaves the notes of an earlier one and drops the ones too old for any
    CastBook twoFights;
    CastPush(twoFights, note(CastKind::Start, 1000, 1, 1));
    CastPush(twoFights, note(CastKind::Start, 400000, 1, 1));
    CastPush(twoFights, note(CastKind::Start, 650000, 1, 1));
    Check(CastTakeFight(twoFights, 651000, 640000).size() == 1 && twoFights.notes.size() == 1 && twoFights.notes[0].ts == 400000,
          "a fight takes its own notes");
    Check(LivenessRepeatEvent("enemy_casts") && !LivenessCountsEvent("enemy_casts"), "the record is no progress of the session");
}

// What a member can hold is judged by what it has, the crowd control of a fight that no pull plan covers, the pack's merge
void TestCcReach()
{
    // an offer: the first thing against it names the refusal
    CcOfferFacts f;
    Check(JudgeCcOffer(f) == CcRefusal::None, "a member that knows the spell, has the mana and meets a unit it hits makes an offer");
    f.spellKnown = false;
    f.typeHit = false;
    Check(JudgeCcOffer(f) == CcRefusal::NoSpell, "no spell: no_spell, whatever else is against it");
    f = CcOfferFacts();
    f.tableAllows = false;
    f.typeHit = false;
    Check(JudgeCcOffer(f) == CcRefusal::Table, "the table's refusal comes before the creature type");
    f = CcOfferFacts();
    f.typeHit = false;
    f.immune = true;
    Check(JudgeCcOffer(f) == CcRefusal::Type, "a creature type the spell does not hit (Hibernate on a humanoid) is refused");
    f = CcOfferFacts();
    f.immune = true;
    f.onCooldown = true;
    Check(JudgeCcOffer(f) == CcRefusal::Immune, "a unit that is immune to the spell is refused");
    f = CcOfferFacts();
    f.kindFits = false;
    f.onCooldown = true;
    Check(JudgeCcOffer(f) == CcRefusal::Trap, "a trap on a unit it does not hold (or switched off) is refused");
    f = CcOfferFacts();
    f.onCooldown = true;
    f.manaEnough = false;
    Check(JudgeCcOffer(f) == CcRefusal::Cooldown, "a spell on cooldown is refused");
    f = CcOfferFacts();
    f.manaEnough = false;
    Check(JudgeCcOffer(f) == CcRefusal::Mana, "no mana for the spell is refused");
    // where the member stands is no fact of an offer: the facts have no distance
    for (uint32_t k = 0; k < kCcKinds; ++k)
        Check(CcKindHitsType(k, 7) == (k == uint32_t(CcKind::Polymorph) || k == uint32_t(CcKind::Repentance) || k == uint32_t(CcKind::Sap) ||
                                       k == uint32_t(CcKind::Trap) || k == uint32_t(CcKind::Hex) || k == uint32_t(CcKind::Roots)),
              "the creature types of a humanoid: polymorph, repentance, sap, hex, roots and the trap hit it, shackle, hibernate and banish do not");
    // Hex: a shaman's hold of humanoids and beasts, held by the table's hex bit, marked as polymorph is
    {
        uint32_t kind = kCcKinds;
        Check(CcOpenKindForClass(7, kind) && kind == uint32_t(CcKind::Hex), "a shaman's kind is Hex");
        Check(CcKindHitsType(kind, 1) && CcKindHitsType(kind, 7) && !CcKindHitsType(kind, 6) && !CcKindHitsType(kind, 3) &&
                  !CcKindHitsType(kind, 2) && !CcKindHitsType(kind, 8),
              "Hex hits humanoids and beasts, not undead, demons, dragonkin or critters");
        Check(!std::strcmp(CcKindSpell(kind), "hex") && !std::strcmp(CcKindKey(kind), "hex") && !CcKindIsOpening(kind) && !CcKindIsTrap(kind) &&
                  CcHoldBreaksOnDamage(kind),
              "Hex is a hold that damage breaks");
        CcMarkerTable const marks;
        Check(marks.icon[kind] == kIconStar && marks.icon[kind] != marks.icon[uint32_t(CcKind::Polymorph)],
              "the default marker of Hex is the star, not the moon every bot's own \"rti cc\" starts as");
        CcMarkerTable custom;
        Check(ParseCcMarkers("hex=circle", custom) == 1 && custom.icon[kind] == kIconCircle, "the markers setting names hex");
        DungeonThreat::Row hexRow;
        hexRow.ccMask = 1u << unsigned(DungeonThreat::Cc::Hex);
        ThreatInfo const t = ThreatInfoOf(hexRow, nullptr, 1);
        Check(ThreatKindAllowed(t, kind) && !ThreatKindAllowed(t, uint32_t(CcKind::Polymorph)) && CcKindOfThreat(DungeonThreat::Cc::Hex) == kind,
              "the table's hex bit lets Hex be used, and only it");
    }

    // the reason a member is told by is the nearest of its tries
    Check(CcNearerRefusal(CcRefusal::NoSpell, CcRefusal::Type) == CcRefusal::Type &&
              CcNearerRefusal(CcRefusal::Mana, CcRefusal::Cooldown) == CcRefusal::Mana &&
              CcNearerRefusal(CcRefusal::NoUnit, CcRefusal::NoSpell) == CcRefusal::NoSpell &&
              CcNearerRefusal(CcRefusal::Immune, CcRefusal::Immune) == CcRefusal::Immune,
          "a member is told by the refusal that came nearest to an offer");
    Check(!std::strcmp(ToString(CcRefusal::NoSpell), "no_spell") && !std::strcmp(ToString(CcRefusal::LowMana), "low_mana") &&
              !std::strcmp(ToString(CcRefusal::Tank), "tank") && !std::strcmp(ToString(CcRefusal::NoUnit), "no_unit") &&
              !std::strcmp(ToString(CcRefusal::Table), "table") && !std::strcmp(ToString(CcRefusal::Type), "type") &&
              !std::strcmp(ToString(CcRefusal::Immune), "immune") && !std::strcmp(ToString(CcRefusal::Trap), "trap") &&
              !std::strcmp(ToString(CcRefusal::Cooldown), "cooldown") && !std::strcmp(ToString(CcRefusal::Mana), "mana"),
          "the refusal names of the plan record");

    // a plan of a pack the offers of members out of range would have lost: with offers it holds a unit
    {
        CcMarkerTable const table;
        auto const unit = [](uint32_t id, bool pull)
        {
            CcCandidate c;
            c.id = id;
            c.facts = {true, false, id == 2, 100000, 100000};
            c.pullTarget = pull;
            return c;
        };
        std::vector<CcCandidate> const pack{unit(1, true), unit(2, false), unit(3, false), unit(4, false)};
        CcPlan p = PlanCcOrders(pack, {{0, 2, uint32_t(CcKind::Polymorph)}}, uint32_t(pack.size()), table);
        Check(p.why == CcPlanWhy::Planned && p.orders.size() == 1, "an offer of a member that stands far back plans the hold as any other");
        p = PlanCcOrders(pack, {}, uint32_t(pack.size()), table);
        Check(p.why == CcPlanWhy::NoCaster, "no offer at all is no_caster");
        // who is the primary: of two members that can hold the unit, the one in reach casts, the far one stands by
        p = PlanCcOrders(pack, {{0, 2, uint32_t(CcKind::Polymorph), false}, {1, 2, uint32_t(CcKind::Polymorph), true}},
                         uint32_t(pack.size()), table);
        Check(p.orders.size() == 2 && !p.orders[0].backup && p.orders[0].caster == 1 && p.orders[1].backup && p.orders[1].caster == 0,
              "a member in range is the primary even when a far one is first in the group order; the far one is the backup");
        p = PlanCcOrders(pack, {{0, 2, uint32_t(CcKind::Polymorph), true}, {1, 2, uint32_t(CcKind::Polymorph), false}},
                         uint32_t(pack.size()), table);
        Check(p.orders.size() == 2 && p.orders[0].caster == 0 && p.orders[1].caster == 1, "the primary in reach stays");
        p = PlanCcOrders(pack, {{0, 2, uint32_t(CcKind::Polymorph), true}, {1, 2, uint32_t(CcKind::Polymorph), true}},
                         uint32_t(pack.size()), table);
        Check(p.orders.size() == 2 && p.orders[0].caster == 0 && p.orders[1].caster == 1, "two members in range: the group order stands");
        p = PlanCcOrders(pack, {{0, 2, uint32_t(CcKind::Polymorph), false}, {1, 2, uint32_t(CcKind::Polymorph), false}},
                         uint32_t(pack.size()), table);
        Check(p.orders.size() == 2 && p.orders[0].caster == 0, "two members out of range: the group order stands");
        // the fewest offers still decides between members that are both in range
        p = PlanCcOrders(pack, {{0, 2, uint32_t(CcKind::Polymorph), true}, {0, 3, uint32_t(CcKind::Polymorph), true},
                                {1, 2, uint32_t(CcKind::Polymorph), true}},
                         uint32_t(pack.size()), table);
        Check(!p.orders.empty() && p.orders[0].unit == 2 && p.orders[0].caster == 1,
              "of two members in range the one that can hold the fewest units is asked first");
        // the crossing case: a far druid can hold the first unit only, a near mage both; reach must not take the mage from the
        // second unit, so two units are held (the druid walks into range, the mage holds the second)
        {
            std::vector<CcCandidate> four{pack[0], pack[1], pack[2], pack[3]};
            four[2].facts.caster = true;
            four[2].facts.maxHealth = 99000;
            p = PlanCcOrders(four, {{0, 2, uint32_t(CcKind::Hibernate), false}, {1, 2, uint32_t(CcKind::Polymorph), true},
                                    {1, 3, uint32_t(CcKind::Polymorph), true}},
                             uint32_t(four.size()), table);
            Check(p.orders.size() == 2 && p.orders[0].unit == 2 && p.orders[0].caster == 0 && !p.orders[0].backup &&
                      p.orders[1].unit == 3 && p.orders[1].caster == 1 && !p.orders[1].backup,
                  "a far member that can hold only one unit keeps it: the near member that can hold two is not taken from the second");
        }
        // the kind the pack plan names is shared out first; a primary out of reach still hands the hold to a backup in reach
        {
            std::vector<CcCandidate> named = pack;
            ThreatInfo& t = named[1].threat;
            t.known = true;
            t.worth = true;
            t.prio = uint8_t(DungeonThreat::Prio::Controller);
            t.ccMask = ThreatKindBits(uint32_t(CcKind::Polymorph)) | ThreatKindBits(uint32_t(CcKind::Banish));
            t.planRank = 0;
            t.planKind = uint32_t(CcKind::Banish);
            p = PlanCcOrders(named, {{0, 2, uint32_t(CcKind::Polymorph), true}, {1, 2, uint32_t(CcKind::Banish), true}},
                             uint32_t(named.size()), table);
            Check(!p.orders.empty() && p.orders[0].caster == 1 && p.orders[0].kind == uint32_t(CcKind::Banish) && p.orders[1].caster == 0,
                  "the kind the pack plan names is the primary when both are in reach");
            p = PlanCcOrders(named, {{0, 2, uint32_t(CcKind::Polymorph), true}, {1, 2, uint32_t(CcKind::Banish), false}},
                             uint32_t(named.size()), table);
            Check(p.orders.size() == 2 && p.orders[0].caster == 0 && p.orders[0].kind == uint32_t(CcKind::Polymorph) && !p.orders[0].backup &&
                      p.orders[1].caster == 1 && p.orders[1].backup,
                  "the planned kind from a member out of reach hands the hold to the backup in reach");
        }
    }

    // the pack of a pull: the row's units and the target's chain, each once, the row's first
    Check(CcMergePack({1, 2}, {2, 3, 4}) == std::vector<uint64_t>({1, 2, 3, 4}) &&
              CcMergePack({}, {5, 5, 6}) == std::vector<uint64_t>({5, 6}) && CcMergePack({7}, {}) == std::vector<uint64_t>({7}) &&
              CcMergePack({}, {}).empty(),
          "the pack is the row's units and the chain, once each, the row's first");
    Check(CcMergePack({1}, {1, 2, 3}).size() >= kCcOpenMinPack && CcMergePack({1}, {1}).size() < kCcOpenMinPack,
          "a row that names one unit has a pack of three with its chain");

    // a unit the party has hit is no candidate in a fight; one it has not is
    Check(CcUnitHit(90, 100) && !CcUnitHit(100, 100) && !CcUnitHit(0, 0), "a unit that lost health has been hit");
    {
        CcCandidate c;
        c.facts = {true, false, true, 100000, 100000};
        c.fighting = CcUnitHit(100000, 100000);
        Check(CcMayHold(c), "in a fight a unit the party has not hit may be held");
        c.fighting = CcUnitHit(99000, 100000);
        Check(!CcMayHold(c), "in a fight a unit the party has hit is not held");
        c.fighting = false;
        c.pullTarget = true;
        Check(!CcMayHold(c), "the tank's victim, the skull and the cross are not held in a fight either");
        c.pullTarget = false;
        c.controlled = true;
        Check(!CcMayHold(c), "a unit that a hold is on (the class AI's own) is left alone");
        c.controlled = false;
        c.facts.boss = true;
        Check(!CcMayHold(c), "a boss is never held");
    }

    // the decision to plan in a fight
    CcInFightFacts fight;
    fight.covered = true;
    fight.units = 3;
    fight.fightAgeMs = 1000;
    Check(DecideCcInFight(fight) == CcInFightVerdict::Plan, "a fight of three units with no plan is planned for");
    fight.units = 5;
    fight.fightAgeMs = kCcInFightWindowMs;
    Check(DecideCcInFight(fight) == CcInFightVerdict::Plan, "... up to the end of the window");
    fight.fightAgeMs = kCcInFightWindowMs + 1;
    Check(DecideCcInFight(fight) == CcInFightVerdict::TooLate, "... not after it");
    fight.fightAgeMs = 0;
    fight.units = 2;
    Check(DecideCcInFight(fight) == CcInFightVerdict::SmallPack, "two units: looked at again at the next pass");
    fight.units = 4;
    fight.covered = false;
    Check(DecideCcInFight(fight) == CcInFightVerdict::NotCovered, "the setting off (the default) plans nothing");
    fight.covered = true;
    fight.tried = true;
    Check(DecideCcInFight(fight) == CcInFightVerdict::Tried, "a fight is planned for once");
    fight.tried = false;
    fight.planExists = true;
    Check(DecideCcInFight(fight) == CcInFightVerdict::PlanExists, "a fight that has a plan (a pull's, or live orders) gets none");
    fight.planExists = false;
    fight.bossAmong = true;
    Check(DecideCcInFight(fight) == CcInFightVerdict::Boss, "a boss fight is not planned here");
    Check(!std::strcmp(ToString(CcInFightVerdict::PlanExists), "plan_exists") && !std::strcmp(ToString(CcInFightVerdict::SmallPack), "small_pack"),
          "the verdict names");
    // the pull plan of the fight: made not longer before the fight than the look-back, or after it began
    uint32_t const start = 100000;
    Check(CcPlanCoversFight(start - 5000, start) && CcPlanCoversFight(start - kCcInFightPlanLookbackMs, start) &&
              !CcPlanCoversFight(start - kCcInFightPlanLookbackMs - 1, start) && CcPlanCoversFight(start + 3000, start) &&
              !CcPlanCoversFight(0, start),
          "a pull plan covers the fight it leads to, an old one or none does not");
    Check(CcPlanCoversFight(0xFFFFFF00u, 100u) && !CcPlanCoversFight(0xFFFF0000u, 100u), "the look-back holds over the clock's wrap");
    // while the plan of a fight is awaited the target plan puts up no moon of its own
    {
        CcInFightFacts w;
        w.covered = true;
        w.fightAgeMs = 500;
        Check(CcInFightPending(w), "a fresh fight that CcInFight covers waits for its plan: no moon meanwhile (also below three units)");
        w.units = 4;
        Check(CcInFightPending(w), "... and with its units seen");
        w.fightAgeMs = kCcInFightWindowMs + 1;
        Check(!CcInFightPending(w), "after the window the old moon may follow");
        w.fightAgeMs = 500;
        w.tried = true;
        Check(!CcInFightPending(w), "once the plan was made (it may have held nothing) the old moon may follow");
        w.tried = false;
        w.planExists = true;
        Check(!CcInFightPending(w), "a pull plan or live orders cover the fight: nothing is awaited");
        w.planExists = false;
        w.bossAmong = true;
        Check(!CcInFightPending(w), "a boss fight is not planned, so nothing is awaited");
        w.bossAmong = false;
        w.covered = false;
        Check(!CcInFightPending(w), "with CcInFight off (the default) the moon is the old one's at once");
    }
    // the plan of a fight: the units the party has not hit, never the kill targets
    {
        CcMarkerTable const table;
        auto const unit = [](uint32_t id, bool kill, bool hit)
        {
            CcCandidate c;
            c.id = id;
            c.facts = {true, false, id == 2 || id == 3, 100000, 100000};
            c.pullTarget = kill;
            c.fighting = hit;
            return c;
        };
        std::vector<CcCandidate> pack{unit(1, true, true), unit(2, false, false), unit(3, false, true), unit(4, false, false)};
        CcPlan p = PlanCcOrders(pack, {{0, 2, uint32_t(CcKind::Polymorph)}, {0, 3, uint32_t(CcKind::Polymorph)},
                                       {1, 4, uint32_t(CcKind::Polymorph)}}, uint32_t(pack.size()), table);
        Check(p.orders.size() == 2 && p.orders[0].unit == 2 && p.orders[0].caster == 0 && p.orders[1].unit == 4 && p.orders[1].caster == 1,
              "in a fight the units not hit are held (the hit one and the kill target are not), at most two of four");
    }
}

void TestFleeGuard()
{
    // the guard: the setting, the unit, the party, running for help and the end of its health
    FleeGuardFacts g;
    g.enabled = true;
    g.alive = true;
    g.unitInCombat = true;
    g.partyInCombat = true;
    g.runningForHelp = true;
    g.healthPct = 11;
    Check(FleeGuardActive(g), "a unit that runs for help at 11 percent is guarded");
    g.healthPct = kFleeGuardHealthPct;
    Check(FleeGuardActive(g), "... at the limit itself");
    g.healthPct = kFleeGuardHealthPct + 1;
    Check(!FleeGuardActive(g), "... not above it");
    g.healthPct = 11;
    {
        FleeGuardFacts off = g;
        off.enabled = false;
        Check(!FleeGuardActive(off), "the setting off: nothing is guarded");
        FleeGuardFacts calm = g;
        calm.runningForHelp = false;
        Check(!FleeGuardActive(calm), "a unit that stands and fights is no flee target");
        FleeGuardFacts out = g;
        out.partyInCombat = false;
        Check(!FleeGuardActive(out), "no fight of the party: no guard (a pull is not yet one)");
        FleeGuardFacts idle = g;
        idle.unitInCombat = false;
        Check(!FleeGuardActive(idle), "a unit that is not in combat is not guarded");
        FleeGuardFacts dead = g;
        dead.alive = false;
        Check(!FleeGuardActive(dead), "a dead unit is not guarded");
    }

    // the kill target: as far as the fight reaches, not only within the leash
    Check(FleeGuardIsTarget(true, 36.0f, 40.0f) && !FleeGuardIsTarget(true, 41.0f, 40.0f), "a guarded unit is a target within the fight radius");
    Check(!FleeGuardIsTarget(false, 5.0f, 40.0f), "an unguarded unit is none by this rule");
    Check(FleeingIsTarget(true, 25.0f, 30.0f) && !FleeingIsTarget(true, 35.0f, 30.0f),
          "the older rule (the leash) is as it was for a unit that is not guarded");

    // the tank
    Check(FleeGuardHoldsTank(true, true) && !FleeGuardHoldsTank(true, false) && !FleeGuardHoldsTank(false, true),
          "the tank holds its place against a guarded unit while another enemy is on the party, and walks when it is the last");
    {
        float const leash = 30.0f, pickup = 40.0f;
        LeashFacts follow = MakeLeashFacts(true, true, true, 22.0f, false, false, 0.0f, false);
        Check(ChaseAllowed(follow, leash, pickup), "a fleeing unit 22 yards from the anchor is followed without the guard (within the leash)");
        LeashFacts hold = MakeLeashFacts(true, true, true, 22.0f, false, false, 0.0f, true);
        Check(!ChaseAllowed(hold, leash, pickup), "... and not with it");
        LeashFacts near = MakeLeashFacts(true, true, true, 3.0f, false, false, 0.0f, true);
        Check(!ChaseAllowed(near, leash, pickup), "the hold is for the unit, wherever it is");
        LeashFacts onTank = MakeLeashFacts(true, true, true, 3.0f, true, true, 0.0f, true);
        Check(ChaseAllowed(onTank, leash, pickup), "... but never for a unit that is on the tank");
        LeashFacts none = MakeLeashFacts(true, true, false, 22.0f, false, false, 0.0f, true);
        Check(ChaseAllowed(none, leash, pickup), "no target: nothing to hold");
        Check(MakeLeashFacts(true, true, true, 1.0f, false, false, 0.0f).holdPosition == false, "the hold is off unless asked for");
    }

    // the member that stops it
    FleeHoldFacts h;
    h.guarded = true;
    h.spellKnown = true;
    h.manaEnough = true;
    h.inReach = true;
    Check(JudgeFleeHold(h) == FleeHoldVerdict::Cast, "a free member with a root in reach casts it");
    {
        FleeHoldFacts x = h;
        x.guarded = false;
        Check(JudgeFleeHold(x) == FleeHoldVerdict::NotGuarded, "no guarded unit: no cast");
        x = h;
        x.tankOrHealer = true;
        Check(JudgeFleeHold(x) == FleeHoldVerdict::Role, "a tank or a healer holds its place");
        x = h;
        x.slowed = true;
        Check(JudgeFleeHold(x) == FleeHoldVerdict::Slowed, "a unit that is rooted or slowed is not cast at again");
        x = h;
        x.throttled = true;
        Check(JudgeFleeHold(x) == FleeHoldVerdict::Throttled, "one cast at the unit from the whole party in a short time");
        x = h;
        x.busy = true;
        Check(JudgeFleeHold(x) == FleeHoldVerdict::Busy, "a member that casts does not start another");
        x = h;
        x.spellKnown = false;
        Check(JudgeFleeHold(x) == FleeHoldVerdict::NoSpell, "no root or snare known");
        x = h;
        x.immune = true;
        Check(JudgeFleeHold(x) == FleeHoldVerdict::Immune, "a unit that is immune to all of them");
        x = h;
        x.onCooldown = true;
        Check(JudgeFleeHold(x) == FleeHoldVerdict::Cooldown, "a spell on cooldown");
        x = h;
        x.manaEnough = false;
        Check(JudgeFleeHold(x) == FleeHoldVerdict::Mana, "not enough mana");
        x = h;
        x.inReach = false;
        Check(JudgeFleeHold(x) == FleeHoldVerdict::Reach, "out of range or sight");
    }
    // an area root (Frost Nova) or snare (Piercing Howl): inside the radius with a margin, and no held unit in it for a spell with damage
    Check(FleeAreaHoldOk(true, 8.0f, 10.0f, 0) && !FleeAreaHoldOk(true, 9.0f, 10.0f, 0) && !FleeAreaHoldOk(true, 12.0f, 10.0f, 0),
          "an area spell is cast with the unit inside the radius by a margin");
    Check(!FleeAreaHoldOk(true, 5.0f, 10.0f, 1) && FleeAreaHoldOk(false, 5.0f, 10.0f, 1) && !FleeAreaHoldOk(true, 1.0f, 0.0f, 0),
          "a spell with damage waits for a held unit to be out of the area (it would break a Polymorph), one without does not; no radius, no area");
    Check(!FleeAreaHoldOk(false, 5.0f, 10.0f, 0, 1) && FleeAreaHoldOk(false, 5.0f, 10.0f, 0, 0) && !FleeAreaHoldOk(true, 5.0f, 10.0f, 0, 2),
          "an area spell is not cast with a creature near that has not noticed the party, whatever the spell does");
    // why an area spell is held back: the reasons are read in this order
    Check(JudgeFleeArea(true, 8.0f, 10.0f, 0) == FleeAreaVerdict::Ok && JudgeFleeArea(true, 9.0f, 10.0f, 0) == FleeAreaVerdict::OutOfRadius &&
              JudgeFleeArea(true, 1.0f, 0.0f, 0) == FleeAreaVerdict::OutOfRadius,
          "an area spell: the unit outside the radius less the margin, or no radius, is out of radius");
    Check(JudgeFleeArea(true, 5.0f, 10.0f, 1) == FleeAreaVerdict::Held && JudgeFleeArea(false, 5.0f, 10.0f, 1) == FleeAreaVerdict::Ok &&
              JudgeFleeArea(false, 5.0f, 10.0f, 0, 1) == FleeAreaVerdict::Idle && JudgeFleeArea(true, 5.0f, 10.0f, 1, 1) == FleeAreaVerdict::Held,
          "an area spell: a held unit stops a damage spell, an idle creature stops any");
    // the result of a recorded hold: written once the unit is looked at, never for a unit that is gone or an entry of an earlier fight
    Check(JudgeFleeResult(true, true, false, false, 500) == FleeResultVerdict::Wait, "the window is open: no result yet");
    Check(JudgeFleeResult(true, true, true, false, 500) == FleeResultVerdict::Landed, "the stop aura is on the unit: landed at once");
    Check(JudgeFleeResult(true, false, false, false, 1200) == FleeResultVerdict::UnitDied,
          "the unit died before the window passed: unit_died, not a miss");
    Check(JudgeFleeResult(true, false, true, false, 1200) == FleeResultVerdict::Landed, "a landed cast stays landed");
    Check(JudgeFleeResult(true, true, false, false, kFleeResultWaitMs) == FleeResultVerdict::Resisted &&
              JudgeFleeResult(true, true, false, true, kFleeResultWaitMs) == FleeResultVerdict::Immune,
          "the window passed with nothing on the unit: resisted or missed, or immune");
    Check(JudgeFleeResult(false, false, false, false, 800) == FleeResultVerdict::Drop &&
              JudgeFleeResult(true, true, false, false, kFleeResultStaleMs + 1) == FleeResultVerdict::Drop,
          "a unit that is gone, or an entry too old to be this fight's: dropped without a result");
    Check(std::string(ToString(FleeResultVerdict::UnitDied)) == "unit_died" &&
              std::string(ToString(FleeResultVerdict::Resisted)) == "resisted_or_missed",
          "the result words of the schema");
    // the walk of an extras caster into reach: nobody woken on the way, the fight kept, the spot dry
    {
        std::vector<TrapWatcher> none;
        std::vector<TrapWatcher> sleeper = {{20.f, 5.f, 10.f}};
        Check(CcApproachWayClear(0.f, 0.f, 20.f, 0.f, none), "no idle enemy: the way is clear");
        Check(!CcApproachWayClear(0.f, 0.f, 20.f, 0.f, sleeper), "the way passes an idle enemy's aggro range and the slack: no walk");
        std::vector<TrapWatcher> far = {{20.f, 40.f, 10.f}};
        Check(CcApproachWayClear(0.f, 0.f, 20.f, 0.f, far), "an idle enemy farther than its range and the slack from the way is no hindrance");
        std::vector<TrapWatcher> aside = {{10.f, 22.f, 10.f}};
        Check(CcApproachWayClear(0.f, 0.f, 20.f, 0.f, aside),
              "an enemy 22 yards off the way with a range of 10 and a slack of 5 is clear of it");
        std::vector<TrapWatcher> near = {{3.f, 4.f, 10.f}};
        Check(CcApproachWayClear(0.f, 0.f, -10.f, -10.f, near) && !CcApproachWayClear(0.f, 0.f, 6.f, 8.f, near),
              "the caster already inside an idle enemy's range may walk away, not nearer");
        Check(CcApproachNearAnchor(false, 100.f, 0.f) && CcApproachNearAnchor(true, 20.f, 10.f) && CcApproachNearAnchor(true, 22.f, 10.f) &&
                  !CcApproachNearAnchor(true, 22.5f, 10.f) && CcApproachNearAnchor(true, 5.f, 30.f),
              "the spot is no more than 12 yards farther from the combat anchor than the caster is; with no anchor, no rule");
    }
    // Entangling Roots as a hold of the units that joined a fight
    {
        uint32_t const roots = uint32_t(CcKind::Roots);
        Check(!std::strcmp(CcKindSpell(roots), "entangling roots") && !std::strcmp(CcKindKey(roots), "roots") && !CcKindIsOpening(roots) &&
                  !CcKindIsTrap(roots) && CcHoldBreaksOnDamage(roots) && CcKindHitsType(roots, 7) && CcKindHitsType(roots, 1) &&
                  CcKindHitsType(roots, 9),
              "Entangling Roots is a hold that damage breaks and hits every creature type");
        CcMarkerTable named;
        Check(named.icon[roots] == kIconCircle && ParseCcMarkers("roots=star", named) == 1 && named.icon[roots] == kIconStar,
              "the marker of a root: the circle by default, named by the markers setting");
        ThreatInfo none;
        ThreatInfo caged;
        caged.known = true;
        ThreatInfo hexOnly;
        hexOnly.known = true;
        hexOnly.ccMask = 1u << unsigned(DungeonThreat::Cc::Hex);
        Check(ThreatKindAllowed(none, roots) && !ThreatKindAllowed(caged, roots) && ThreatKindAllowed(hexOnly, roots),
              "a root is used where the table lets any hold be used, and on a unit the table does not know");
        CcCandidate c;
        Check(!c.facts.caster, "a candidate is no caster until the pack says so");
    }
    Check(!std::strcmp(ToString(FleeHoldVerdict::Cast), "cast") && !std::strcmp(ToString(FleeHoldVerdict::Reach), "reach") &&
              !std::strcmp(ToString(FleeHoldVerdict::NoSpell), "no_spell"),
          "the verdicts have names");
    Check(LivenessRepeatEvent("flee_guard") && !LivenessCountsEvent("flee_guard"), "the guard's records are no progress of a route");
}

void TestCcExtras()
{
    // which unit of a fight is an extra that may be held
    CcExtraFacts e;
    Check(CcExtraEligible(e), "a living unit in combat that joined, untouched, is eligible");
    {
        CcExtraFacts x = e;
        x.summoned = true;
        Check(!CcExtraEligible(x), "a summoned unit is never held");
        x = e;
        x.boss = true;
        Check(!CcExtraEligible(x), "a boss is never held");
        x = e;
        x.hit = true;
        Check(!CcExtraEligible(x), "a unit the party has hit is being killed");
        x = e;
        x.seenBefore = true;
        Check(!CcExtraEligible(x), "a unit that was planned for at an earlier pass is not planned for again");
        x = e;
        x.ownPack = true;
        Check(!CcExtraEligible(x), "a unit of the pulled pack (or one the tracker has no verdict on) is no extra");
        x = e;
        x.inCombat = false;
        Check(!CcExtraEligible(x), "a unit that does not fight is none");
        x = e;
        x.alive = false;
        Check(!CcExtraEligible(x), "a dead unit is none");
        x = e;
        x.pet = true;
        Check(!CcExtraEligible(x), "a pet or a totem is none");
    }

    // the decision to plan
    CcExtrasFacts f;
    f.covered = true;
    f.units = 4;
    f.extras = 1;
    Check(DecideCcExtras(f) == CcExtrasVerdict::Plan, "an extra in a fight of four is planned for");
    {
        CcExtrasFacts x = f;
        x.covered = false;
        Check(DecideCcExtras(x) == CcExtrasVerdict::NotCovered, "the setting off: no plan");
        x = f;
        x.extras = 0;
        Check(DecideCcExtras(x) == CcExtrasVerdict::NoExtras, "no extra: no plan");
        x = f;
        x.bossAmong = true;
        Check(DecideCcExtras(x) == CcExtrasVerdict::Boss, "a boss fight is not planned here");
        x = f;
        x.units = kCcOpenMinPack - 1;
        Check(DecideCcExtras(x) == CcExtrasVerdict::SmallFight, "two units are left to be killed");
    }
    Check(!std::strcmp(ToString(CcExtrasVerdict::Plan), "plan") && !std::strcmp(ToString(CcExtrasVerdict::SmallFight), "small_fight"),
          "the verdicts have names");

    // the units: only the ones that joined may be held, a summoner first, what is excluded never
    {
        auto const unit = [](uint32_t id)
        {
            CcCandidate c;
            c.id = id;
            c.facts.elite = true;
            c.facts.maxHealth = 1347;
            c.facts.packMaxHealth = 1347;
            return c;
        };
        std::vector<CcCandidate> units = {unit(1), unit(2), unit(3), unit(4)};
        units[0].excluded = true;      // a unit of the fight's start
        units[1].excluded = false;     // joined
        units[2].excluded = false;     // joined, summons
        units[2].summoner = true;
        units[3].excluded = true;      // a summoned unit (never held)
        std::vector<CcCandidate const*> const order = CcOrdered(units);
        Check(order.size() == 2 && order[0]->id == 3 && order[1]->id == 2, "the unit that summons is held first, the excluded ones never");
        std::vector<CcCandidate> same = {unit(1), unit(2)};
        std::vector<CcCandidate const*> const plain = CcOrdered(same);
        Check(plain.size() == 2 && plain[0]->id == 1, "without a summoner the order is the rule's as it was");
    }

    // the plan for the joined units: the member that holds nothing yet, a unit its kind hits
    {
        CcCandidate eng;
        eng.id = 1;
        eng.facts.elite = true;
        eng.facts.maxHealth = 1347;
        eng.facts.packMaxHealth = 1347;
        eng.summoner = true;
        CcCandidate craft = eng;
        craft.id = 2;
        craft.summoner = false;
        CcCandidate lead = eng;
        lead.id = 3;
        lead.summoner = false;
        lead.excluded = true;
        std::vector<CcCandidate> const units = {eng, craft, lead};
        std::vector<CcOffer> const offers = {{0, 1, uint32_t(CcKind::Polymorph), true}, {0, 2, uint32_t(CcKind::Polymorph), true}};
        CcPlan const plan = PlanCcOrders(units, offers, 5, CcMarkerTable(), 0, {}, kCcNoCap);
        Check(!plan.orders.empty() && plan.orders[0].unit == 1, "one mage, two units that joined: the one that summons is held");
        Check(plan.orders.size() == 1, "one member holds one unit");
    }

    // a pack whose units begin to attack a second or two apart, on a map no pull plan covers: the tracker calls them one pack, so
    // nobody is an extra and no order is made; a unit from another pack is the extra
    {
        using namespace DungeonExtraPack;
        auto const node = [](uint64_t id, float x, float y) { Node n; n.id = id; n.x = x; n.y = y; return n; };
        std::vector<Node> const nodes = {node(1, 0, 0), node(2, 8, 0), node(3, 16, 0), node(4, 24, 0), node(9, 70, 0)};
        auto const join = [&](uint64_t id, Node home, uint32_t ms)
        {
            JoinFacts j;
            j.id = id;
            j.hasSpawn = true;
            j.home = home;
            j.ms = ms;
            return j;
        };
        Tracker t;
        t.Open(nodes, 1, 0, -15);
        t.Join(join(1, nodes[0], 0));
        t.Join(join(2, nodes[1], 1200));
        t.Join(join(3, nodes[2], 2000));
        t.Join(join(4, nodes[3], 6000));  // late, but of the chain
        t.Join(join(9, nodes[4], 9000));
        auto const extraFacts = [&](uint64_t id)
        {
            CcExtraFacts e;
            Role role = Role::OwnPack;
            e.ownPack = !t.IsOpen() || !t.RoleOf(id, role) || role != Role::Extra;
            return e;
        };
        uint32_t extras = 0;
        for (uint64_t id : {1, 2, 3, 4})
            extras += CcExtraEligible(extraFacts(id)) ? 1 : 0;
        CcExtrasFacts f;
        f.covered = true;
        f.units = 4;
        f.extras = extras;
        Check(extras == 0 && DecideCcExtras(f) == CcExtrasVerdict::NoExtras, "own pack, staggered aggro: no extra orders");
        Check(CcExtraEligible(extraFacts(9)), "a unit of another pack that joins is an extra");
        Check(!CcExtraEligible(extraFacts(77)), "a unit the tracker never judged is none");
        Tracker closed;
        Role r = Role::OwnPack;
        Check(!closed.RoleOf(1, r), "a tracker that was not opened knows no unit");
        Check(t.RoleOf(9, r) && r == Role::Extra && t.RoleOf(2, r) && r == Role::OwnPack, "the tracker keeps the role a unit got");
    }

    // the moon's spells and the kinds
    Check(CcKindOfSpellName("polymorph") == uint32_t(CcKind::Polymorph) && CcKindOfSpellName("banish") == uint32_t(CcKind::Banish) &&
              CcKindOfSpellName("hibernate") == uint32_t(CcKind::Hibernate),
          "a spell of the moon's list maps to its kind");
    Check(CcKindOfSpellName("fear") == kCcKinds && CcKindOfSpellName("entangling roots") == kCcKinds, "a spell that works on any type has no kind");
    Check(CcKindHitsType(uint32_t(CcKind::Polymorph), 7) && !CcKindHitsType(uint32_t(CcKind::Polymorph), 9),
          "a humanoid can be polymorphed, a mechanical unit cannot");
    Check(!std::strcmp(ToString(CcRefusal::Busy), "busy") && CcNearerRefusal(CcRefusal::Tank, CcRefusal::Busy) == CcRefusal::Busy &&
              CcNearerRefusal(CcRefusal::Busy, CcRefusal::LowMana) == CcRefusal::LowMana,
          "a member that holds a unit already is named in the plan record");
}

void TestCcOpen()
{
    // the settings
    Check(!CcOpenCovers(kCcOpenOff, true) && CcOpenCovers(kCcOpenHeroic, true) && !CcOpenCovers(kCcOpenHeroic, false) &&
              CcOpenCovers(kCcOpenAll, false) && CcHoldCovers(kCcOpenHeroic, true) && !CcHoldCovers(kCcOpenHeroic, false),
          "crowd control is for heroic maps by default, every map with 2, never with 0");

    // markers: the defaults, what the setting changes, what it cannot name
    CcMarkerTable table;
    Check(table.icon[uint32_t(CcKind::Polymorph)] == kIconMoon && table.icon[uint32_t(CcKind::Hibernate)] == kIconCircle &&
              table.icon[uint32_t(CcKind::Banish)] == kIconDiamond && table.icon[uint32_t(CcKind::Sap)] == kIconStar &&
              table.icon[uint32_t(CcKind::Trap)] == kIconTriangle,
          "the default marker of each kind");
    CcMarkerTable custom;
    Check(ParseCcMarkers("polymorph = star, hibernate=skull, nonsense=moon, banish=cross, sap=nothing, trap=square", custom) == 2 &&
              custom.icon[uint32_t(CcKind::Polymorph)] == kIconStar && custom.icon[uint32_t(CcKind::Trap)] == kIconSquare &&
              custom.icon[uint32_t(CcKind::Hibernate)] == kIconCircle && custom.icon[uint32_t(CcKind::Banish)] == kIconDiamond &&
              custom.icon[uint32_t(CcKind::Sap)] == kIconStar,
          "the setting changes the kinds it names; skull, cross, unknown kinds and markers are left out");
    Check(ParseCcMarkers("", custom) == 0 && ParseCcMarkers("garbage", custom) == 0, "an empty or broken setting changes nothing");
    Check(CcIconFor(table, uint32_t(CcKind::Polymorph), {}) == kIconMoon &&
              CcIconFor(table, uint32_t(CcKind::Polymorph), {kIconMoon}) == kIconSquare &&
              CcIconFor(table, uint32_t(CcKind::Polymorph), {kIconMoon, kIconSquare}) == -1,
          "the second unit of a kind gets the square, then no marker");

    // classes and creature types
    uint32_t kind = 0;
    Check(CcOpenKindForClass(8, kind) && kind == uint32_t(CcKind::Polymorph) && CcOpenKindForClass(5, kind) &&
              kind == uint32_t(CcKind::Shackle) && CcOpenKindForClass(11, kind) && kind == uint32_t(CcKind::Hibernate) &&
              CcOpenKindForClass(9, kind) && kind == uint32_t(CcKind::Banish) && CcOpenKindForClass(2, kind) &&
              kind == uint32_t(CcKind::Repentance) && CcOpenKindForClass(4, kind) && kind == uint32_t(CcKind::Sap) &&
              CcOpenKindForClass(3, kind) && kind == uint32_t(CcKind::Trap) && !CcOpenKindForClass(1, kind) &&
              !CcOpenKindForClass(6, kind) && CcOpenKindForClass(7, kind) && kind == uint32_t(CcKind::Hex),
          "every class that holds has its kind, the others none");
    Check(CcKindHitsType(uint32_t(CcKind::Shackle), 6) && !CcKindHitsType(uint32_t(CcKind::Shackle), 7) &&
              CcKindHitsType(uint32_t(CcKind::Polymorph), 7) && !CcKindHitsType(uint32_t(CcKind::Polymorph), 6) &&
              CcKindHitsType(uint32_t(CcKind::Hibernate), 2) && CcKindHitsType(uint32_t(CcKind::Banish), 4),
          "a hold works on the creature types it works on");

    // what may be held
    CcCandidate base;
    base.facts = {true, false, false, 100000, 100000};
    Check(CcMayHold(base), "an elite of the pack's strength may be held");
    CcCandidate weak = base;
    weak.facts.maxHealth = 40000;
    CcCandidate boss = base;
    boss.facts.boss = true;
    CcCandidate normal = base;
    normal.facts.elite = false;
    CcCandidate pulled = base;
    pulled.pullTarget = true;
    CcCandidate held = base;
    held.controlled = true;
    CcCandidate busy = base;
    busy.fighting = true;
    CcCandidate evading = base;
    evading.evading = true;
    Check(!CcMayHold(weak) && !CcMayHold(boss) && !CcMayHold(normal) && !CcMayHold(pulled) && !CcMayHold(held) &&
              !CcMayHold(busy) && !CcMayHold(evading),
          "a weak unit, a boss, a non-elite, the pulled unit, a held one, one already fighting or evading is never held");
    CcCreatureFacts caster = base.facts, melee = base.facts;
    caster.caster = true;
    melee.maxHealth = 120000;
    Check(CcPriority(caster) > CcPriority(melee), "a caster is held before a stronger melee unit");

    // the plan
    auto unit = [&](uint32_t id, uint32_t health, bool isCaster, bool elite, bool pull) {
        CcCandidate c;
        c.id = id;
        c.facts = {elite, false, isCaster, health, 100000};
        c.pullTarget = pull;
        return c;
    };
    std::vector<CcCandidate> pack{unit(1, 100000, false, true, true), unit(2, 100000, true, true, false), unit(3, 90000, false, true, false),
                                  unit(4, 30000, false, true, false), unit(5, 100000, false, false, false)};
    CcPlan p = PlanCcOrders(pack, {{0, 2, uint32_t(CcKind::Polymorph)}, {0, 3, uint32_t(CcKind::Polymorph)},
                                   {1, 3, uint32_t(CcKind::Shackle)}}, 5, table);
    Check(p.why == CcPlanWhy::Planned && p.orders.size() == 2 && p.orders[0].unit == 2 && p.orders[0].caster == 0 &&
              p.orders[0].icon == kIconMoon && !p.orders[0].backup && p.orders[1].unit == 3 && p.orders[1].caster == 1 &&
              p.orders[1].kind == uint32_t(CcKind::Shackle) && p.orders[1].icon == kIconSquare,
          "the caster first, the member that can hold the unit holds it, the second unit of a marker gets the square");
    p = PlanCcOrders(pack, {{0, 2, uint32_t(CcKind::Polymorph)}, {1, 2, uint32_t(CcKind::Polymorph)}}, 5, table);
    Check(p.orders.size() == 2 && !p.orders[0].backup && p.orders[1].backup && p.orders[1].unit == 2 && p.orders[1].caster == 1 &&
              p.orders[1].icon == p.orders[0].icon,
          "a second member that can hold the unit is its backup and shares its marker");
    p = PlanCcOrders(pack, {{0, 2, uint32_t(CcKind::Polymorph)}, {0, 3, uint32_t(CcKind::Polymorph)}}, 5, table);
    Check(p.orders.size() == 1 && p.orders[0].unit == 2, "one unit per member");
    std::vector<CcCandidate> four{pack[0], pack[1], pack[2], pack[4]};
    p = PlanCcOrders(four, {{0, 2, uint32_t(CcKind::Polymorph)}, {1, 3, uint32_t(CcKind::Shackle)}}, 4, table);
    Check(p.orders.size() == 2, "a pack of four may have two held");
    p = PlanCcOrders(four, {{0, 2, uint32_t(CcKind::Polymorph)}, {1, 3, uint32_t(CcKind::Shackle)}}, 4, table, 1);
    Check(p.orders.size() == 1, "a unit a player's marker holds is one less to hold");
    p = PlanCcOrders(pack, {}, 5, table);
    Check(p.why == CcPlanWhy::NoCaster && p.orders.empty(), "no member that can hold: no order, so no marker");
    p = PlanCcOrders({pack[0], pack[3], pack[4]}, {{0, 4, uint32_t(CcKind::Polymorph)}}, 3, table);
    Check(p.why == CcPlanWhy::NoTarget && p.orders.empty(), "nothing worth holding: no order");
    p = PlanCcOrders({pack[0], pack[1]}, {{0, 2, uint32_t(CcKind::Polymorph)}}, 2, table);
    Check(p.why == CcPlanWhy::SmallPack && p.orders.empty(), "a pack of two is not planned");
    p = PlanCcOrders(pack, {{0, 2, uint32_t(CcKind::Polymorph)}}, 5, table, 0, {kIconMoon});
    Check(p.orders.size() == 1 && p.orders[0].icon == kIconSquare, "a marker that is taken by someone's makes the unit take the square");
    p = PlanCcOrders(pack, {{0, 2, uint32_t(CcKind::Polymorph)}}, 5, table, 0, {kIconMoon, kIconSquare});
    Check(p.orders.empty(), "no free marker: no order, so nothing waits for a hold that cannot be marked");

    // the trap holds a unit only when no other kind is offered for it by a member that is free: a second unit, or the backup
    p = PlanCcOrders(pack, {{0, 2, uint32_t(CcKind::Polymorph)}, {1, 2, uint32_t(CcKind::Trap)}}, 5, table);
    Check(p.orders.size() >= 1 && p.orders[0].unit == 2 && p.orders[0].kind == uint32_t(CcKind::Polymorph) && !p.orders[0].backup,
          "a unit that a polymorph is offered for is not given the trap");
    bool trapBackup = false;
    for (CcAssignment const& a : p.orders)
        trapBackup = trapBackup || (a.backup && a.kind == uint32_t(CcKind::Trap) && a.unit == 2);
    Check(trapBackup, "... the trap is its backup");
    p = PlanCcOrders(pack, {{1, 2, uint32_t(CcKind::Trap)}, {0, 2, uint32_t(CcKind::Polymorph)}, {0, 3, uint32_t(CcKind::Polymorph)},
                            {1, 3, uint32_t(CcKind::Trap)}}, 5, table);
    bool polyOn2 = false, trapOn3 = false;
    for (CcAssignment const& a : p.orders)
    {
        polyOn2 = polyOn2 || (!a.backup && a.unit == 2 && a.kind == uint32_t(CcKind::Polymorph));
        trapOn3 = trapOn3 || (!a.backup && a.unit == 3 && a.kind == uint32_t(CcKind::Trap));
    }
    Check(polyOn2 && trapOn3, "the polymorph is used on the first unit and the trap holds the second");
    p = PlanCcOrders(pack, {{1, 2, uint32_t(CcKind::Trap)}}, 5, table);
    Check(p.orders.size() == 1 && p.orders[0].kind == uint32_t(CcKind::Trap), "a unit nothing else is offered for gets the trap");
    {
        CcCandidate row = unit(9, 100000, false, true, false);
        row.threat.known = true;
        row.threat.worth = true;
        row.threat.ccMask = 0xFFFF;
        Check(CcTrapMayHold(row), "the trap is offered for a melee unit the table calls worth a hold");
        row.threat.ranged = true;
        Check(!CcTrapMayHold(row), "the trap is not offered for a unit the table calls ranged");
    }

    // the caster's tick
    CcStepFacts f;
    f.targetAlive = true;
    f.pullTaken = true;
    Check(DecideCcStep(f) == CcStep::Cast, "an order with nothing in the way is cast once the pull has taken effect");
    {
        CcStepFacts early = f;
        early.pullTaken = false;
        Check(DecideCcStep(early) == CcStep::Wait, "no cast before the tank's pull has taken effect");
        early.msSinceIssue = kCcOrderMaxMs * 3;
        Check(DecideCcStep(early) == CcStep::Wait, "... and the wait is no timeout");
        early.opening = true;
        early.msSinceIssue = 0;
        Check(DecideCcStep(early) == CcStep::Cast, "the opening of a pull (sap, trap) is cast before it");
        early.pullTaken = false;
        early.auraOn = true;
        Check(DecideCcStep(early) == CcStep::Landed, "a hold that is on is judged as before");
        CcStepFacts gone = f;
        gone.pullTaken = false;
        gone.targetAlive = false;
        Check(DecideCcStep(gone) == CcStep::EndTargetDead, "a dead unit ends the order whatever the pull");
        CcStepFacts renew = f;
        renew.reapplies = 1;
        renew.dotsTicking = true;
        Check(DecideCcStep(renew) == CcStep::Wait, "a renewal waits while a damage over time is on the unit");
        renew.msSinceIssue = kCcOrderMaxMs;
        Check(DecideCcStep(renew) == CcStep::EndTimeout, "... for the order's time at most");
        Check(!CcHoldBreaksOnDamage(uint32_t(CcKind::Banish)) && CcHoldBreaksOnDamage(uint32_t(CcKind::Polymorph)) &&
                  CcHoldBreaksOnDamage(uint32_t(CcKind::Shackle)) && CcHoldBreaksOnDamage(uint32_t(CcKind::Trap)),
              "a banish is not broken by damage, so its renewal does not wait for a damage over time");
        renew.msSinceIssue = 0;
        renew.dotsTicking = false;
        Check(DecideCcStep(renew) == CcStep::Cast, "and casts when it is gone");
        // the pull has taken effect when a unit of the pack is in combat with the leader
        {
            CcPackUnitFacts patrol;  // the pack's unit, not in combat with the leader: a patrol is on the tank
            patrol.alive = true;
            Check(!CcPullTaken({patrol, patrol}), "a patrol on the tank is no pull of the pack: the hold waits");
            Check(!CcPullTaken({}), "a pack nothing is known of is not pulled");
            CcPackUnitFacts pulled = patrol;
            pulled.inCombatWithLeader = true;
            Check(CcPullTaken({patrol, pulled}), "a unit of the pack that is in combat with the leader is the pull");
            Check(CcPullTaken({pulled}), "also when it has gone for the healer (the combat reference stays)");
            pulled.alive = false;
            Check(!CcPullTaken({pulled}), "a dead unit is not");
            // the pack was pulled, the others died, the held unit broke free and runs; a patrol is on the tank now
            CcPackUnitFacts runner = patrol;
            runner.inCombatWithLeader = false;
            Check(!CcPullTaken({runner}, false, true) && CcPullTaken({runner}, true, true),
                  "once the pull has been seen it stays taken: the step does not wait for a pull again (the unit is killed, not held back)");
            Check(!CcPullTaken({runner}, true, false),
                  "a pack that went home is not pulled any more, whatever the tank fights: the hold waits for the next pull");
            // the pack goes for the healer before the first cast while the tank is on a patrol
            CcPackUnitFacts onHealer = patrol;
            onHealer.inCombatWithLeader = true;
            Check(CcPullTaken({onHealer, patrol}), "a pack that went for the healer is pulled whatever the tank is doing");
        }
        // a free unit that is only ordered is not kept away from by anyone
        Check(!CcUnitKeptAwayFrom(false, false, false), "an ordered, free unit is no held unit");
        Check(CcUnitKeptAwayFrom(true, false, false) && CcUnitKeptAwayFrom(true, false, true), "a unit with a hold on it is");
        Check(CcUnitKeptAwayFrom(false, true, false), "a unit a hold is being cast at is, for the cast");
        Check(!CcUnitKeptAwayFrom(false, true, true), "... unless it is attacking a member that frees it");
        Check(CcVictimFreesUnit(true, false) && !CcVictimFreesUnit(true, true) && !CcVictimFreesUnit(false, false),
              "a unit beating a member that is no tank is loose; one on the tank is where the pull put it (the window applies), one on nobody too");
        Check(CcUnitKeptAwayFrom(false, true, CcVictimFreesUnit(true, true)) && !CcUnitKeptAwayFrom(false, true, CcVictimFreesUnit(true, false)),
              "the cast window of a hold applies to the unit that attacks the tank (the area veto, the damage dealers) and not to a loose one");

        Check(CcCastUnderway(true, false, 500) && !CcCastUnderway(true, false, kCcCastWindowMs) && !CcCastUnderway(false, false, 0) &&
                  !CcCastUnderway(true, true, 100),
              "a cast is under way for two seconds from the cast, until the hold lands");
        Check(!CcVetoLifted(true, true, kCcTankVetoMaxMs - 1) && CcVetoLifted(true, true, kCcTankVetoMaxMs) &&
                  !CcVetoLifted(false, true, 99999) && !CcVetoLifted(true, false, 99999),
              "the tank's area veto is lifted when it has lasted and a loose enemy beats a member");
    }
    CcStepFacts g = f;
    g.targetAlive = false;
    Check(DecideCcStep(g) == CcStep::EndTargetDead, "a dead unit ends the order");
    g = f;
    g.othersGone = true;
    Check(DecideCcStep(g) == CcStep::EndKilledLast, "only held units left: the order ends, they are killed");
    g = f;
    g.targetOnly = true;
    Check(DecideCcStep(g) == CcStep::EndKilledLast, "the unit is the last enemy: no hold is cast on it, the party kills it");
    g.wasLanded = true;
    g.auraOn = false;
    g.partyFighting = true;
    Check(DecideCcStep(g) == CcStep::EndKilledLast, "... and a hold that broke is not renewed (the banished last enemy is not banished again)");
    g.auraOn = true;
    Check(DecideCcStep(g) == CcStep::EndKilledLast, "... nor is it left held while it is the last enemy");
    g.targetOnly = false;
    Check(DecideCcStep(g) == CcStep::Held, "with another enemy about the hold goes on");
    g.standby = true;
    g.targetOnly = true;
    Check(DecideCcStep(g) == CcStep::EndKilledLast, "a backup has nothing to stand by for either");
    g = f;
    g.auraOn = true;
    Check(DecideCcStep(g) == CcStep::Landed, "the hold is on");
    g.wasLanded = true;
    Check(DecideCcStep(g) == CcStep::Held, "and stays on");
    g = f;
    g.wasLanded = true;
    g.partyFighting = true;
    Check(DecideCcStep(g) == CcStep::Lost, "a hold that broke in a fight is renewed");
    g.reapplies = kCcReapplyMax;
    Check(DecideCcStep(g) == CcStep::EndLostFinal, "renewed only so often");
    g.partyFighting = false;
    Check(DecideCcStep(g) == CcStep::EndFightOver, "a hold that broke when the fight is over is not renewed");
    g = f;
    g.msSinceIssue = kCcOrderMaxMs;
    Check(DecideCcStep(g) == CcStep::EndTimeout, "nothing landed in time");
    g = f;
    g.casting = true;
    Check(DecideCcStep(g) == CcStep::Wait, "a caster that casts something waits");
    g = f;
    g.healFirst = true;
    Check(DecideCcStep(g) == CcStep::Wait, "the only healer heals first");
    g = f;
    g.everCast = true;
    g.msSinceCast = 100;
    Check(DecideCcStep(g) == CcStep::Wait, "after a cast the caster waits for it to land");
    g.msSinceCast = kCcCastGapMs;
    Check(DecideCcStep(g) == CcStep::Cast, "and casts again after the wait");
    g.tries = kCcCastTries;
    Check(DecideCcStep(g) == CcStep::EndNoLanding, "a few casts that do not land end the order");
    g = f;
    g.inRange = false;
    Check(DecideCcStep(g) == CcStep::Wait, "out of range: wait");
    g.msSinceIssue = kCcOutOfRangeGiveUpMs;
    Check(DecideCcStep(g) == CcStep::EndOutOfRange, "out of range for good: the order ends");
    g = f;
    g.canCast = false;
    g.msSinceIssue = kCcOutOfRangeGiveUpMs;
    Check(DecideCcStep(g) == CcStep::EndCannotCast, "a spell that cannot be cast ends the order");
    // an order for the units that joined a fight counts the time the free caster was blocked, and waits longer
    g = f;
    g.inRange = false;
    g.msSinceIssue = kCcOutOfRangeGiveUpMs + 500;
    g.msBlocked = 4000;
    g.giveUpMs = kCcExtraGiveUpMs;
    g.orderMaxMs = kCcExtraOrderMaxMs;
    Check(DecideCcStep(g) == CcStep::Wait, "blocked for a few seconds only: the caster is still on its way");
    g.msBlocked = kCcExtraGiveUpMs;
    Check(DecideCcStep(g) == CcStep::EndOutOfRange, "blocked for the whole wait: out of range");
    g.inRange = true;
    g.canCast = false;
    Check(DecideCcStep(g) == CcStep::EndCannotCast, "... or unable to cast");
    g.msBlocked = 0;
    Check(DecideCcStep(g) == CcStep::Wait, "a caster that was free only a moment ago is not given up on");
    g.msSinceIssue = kCcOrderMaxMs + 1000;
    Check(DecideCcStep(g) == CcStep::Wait, "an order for the units that joined a fight has more time than the others' nine seconds");
    g.msSinceIssue = kCcExtraOrderMaxMs;
    Check(DecideCcStep(g) == CcStep::EndTimeout, "... but not all the time there is");
    g = f;
    g.inRange = false;
    g.msSinceIssue = kCcOutOfRangeGiveUpMs;
    Check(DecideCcStep(g) == CcStep::EndOutOfRange && f.msBlocked == kCcBlockedUnset && f.giveUpMs == kCcOutOfRangeGiveUpMs,
          "an order that counts no blocked time ends as before");
    Check(CcApproachWanted(true, false, true) && CcApproachWanted(true, true, false) && !CcApproachWanted(true, true, true) &&
              !CcApproachWanted(false, false, false),
          "a free caster walks when the unit is out of range or sight, a busy one does not");
    Check(CcApproachStandOffYd(40.f, 30.f, true) == 25.f && CcApproachStandOffYd(20.f, 30.f, true) == 20.f &&
              CcApproachStandOffYd(20.f, 30.f, false) == 14.f && CcApproachStandOffYd(10.f, 30.f, false) == kCcApproachMinYd,
          "the caster stands inside the range, no farther than it is, closer without sight, never closer than the minimum");
    g = f;
    g.standby = true;
    Check(DecideCcStep(g) == CcStep::Wait, "a backup that is not called waits");
    g.called = true;
    Check(DecideCcStep(g) == CcStep::Call, "a backup that is called takes the order on");
    g.heldByOther = true;
    Check(DecideCcStep(g) == CcStep::EndHeldByOther, "a unit that somebody holds needs no backup");
    Check(CcStepEnds(CcStep::EndKilledLast) && !CcStepEnds(CcStep::Call) && !CcStepEnds(CcStep::Lost), "which steps end an order");

    // the backup
    Check(CcBackupCalled(true, false, false, false, 1000, 5000, false) && !CcBackupCalled(true, true, false, false, 1000, 5000, false) &&
              CcBackupCalled(false, false, true, false, 1000, 5000, false) && !CcBackupCalled(false, false, false, false, 1000, 5000, false),
          "a backup is called when the first order ended without landing, or its caster is gone");
    Check(!CcBackupCalled(false, false, false, true, 4999, 5000, false) && CcBackupCalled(false, false, false, true, 5000, 5000, false) &&
              !CcBackupCalled(false, false, false, true, 9000, 5000, true),
          "the backup of a player's marker is called after the delay when nobody holds the unit");

    // the rest
    Check(std::string(ClassifyCcLoss(5000, 8000, true)) == "damage" && std::string(ClassifyCcLoss(7000, 8000, false)) == "expired" &&
              std::string(ClassifyCcLoss(2000, 8000, false)) == "unknown",
          "why a hold broke");
    Check(CcMarkerStays(1, true) && !CcMarkerStays(0, true) && !CcMarkerStays(1, false),
          "a marker waits only for an order that lives, on a unit that lives");
    // the icons: the skull always goes to the primary, the cross not to a unit a crowd control order is for
    Check(!MarkRefused(true, false) && !MarkRefused(true, true),
          "the skull goes to the primary whatever icon it carries: a player's star on the pull target or a boss, the moon of the last enemy");
    Check(MarkRefused(false, true) && !MarkRefused(false, false),
          "the cross is not put on a unit a crowd control order or marker is for, and on any other unit as it always was");
    Check(MarkRefused(false, false, true) && !MarkRefused(true, false, true) && !MarkRefused(true, true, true) && !MarkRefused(false, false, false),
          "a player's own icon on a unit stays for the cross and the square; the skull is never refused");
    {
        // with the crowd control plan off nothing is ordered: no icon is refused for a crowd control marker
        std::vector<uint64_t> const ordered;
        bool anyRefused = false;
        for (bool primaryIcon : {true, false})
            anyRefused = anyRefused || MarkRefused(primaryIcon, std::find(ordered.begin(), ordered.end(), uint64_t(77)) != ordered.end());
        Check(!anyRefused, "with the crowd control plan off no icon is refused for the icon the unit carries");
    }
    Check(CcPlayerMarkerStays(true, 1000, true, false, false, false) && !CcPlayerMarkerStays(false, 1000, true, true, true, false),
          "a player's marker stays on a living unit while the plan is young");
    Check(!CcPlayerMarkerStays(true, 1000, true, true, true, true) && !CcPlayerMarkerStays(true, 20000, true, true, true, true),
          "a player's marker comes down when only held units are left");
    Check(!CcPlayerMarkerStays(true, kCcOrderMaxMs, true, false, false, false) && CcPlayerMarkerStays(true, kCcOrderMaxMs, true, true, false, false),
          "after the order's time a backup's live order keeps the marker, and without one it comes down");
    Check(CcPlayerMarkerStays(true, kCcOrderMaxMs, true, false, true, false), "a unit somebody holds keeps the marker");
    Check(!CcPlayerMarkerStays(true, 20000, false, true, true, false) && !CcPlayerMarkerStays(true, kCcOrderLifeMs, true, true, true, false),
          "the fight over, or the longest life, ends the marker");
    // Sap as the opening of a pull
    {
        // the pull's wait: in Marking with the skull up it goes on to Initiating at once, except while a Sap is on its way
        PullFacts f;
        f.current = PullState::Marking;
        f.pullablePack = f.packAlive = f.inPullRange = f.partyReady = f.targetMarked = true;
        PullPolicy pol;
        Check(DecidePull(f, pol) == PullState::Initiating, "sap opener: without a Sap on its way the pull goes on");
        f.openerWaiting = true;
        f.msInState = 1000;
        Check(DecidePull(f, pol) == PullState::Marking, "sap opener: the pull waits for the Sap");
        f.msInState = kSapOpenerWaitMs - 1;
        Check(DecidePull(f, pol) == PullState::Marking, "sap opener: ... until the bound");
        f.msInState = kSapOpenerWaitMs;
        Check(DecidePull(f, pol) == PullState::Initiating, "sap opener: the bound ends the wait, whatever the Sap does");
        f.msInState = 1000;
        f.memberFights = true;
        Check(DecidePull(f, pol) == PullState::Approaching, "sap opener: a member that fights (a discovery) ends the wait");
        f.memberFights = false;
        f.partyReady = false;
        Check(DecidePull(f, pol) == PullState::WaitingParty, "sap opener: a party that is not ready still holds the pull");
        f = PullFacts();
        f.current = PullState::Marking;
        f.pullablePack = f.packAlive = f.inPullRange = f.partyReady = true;
        f.openerWaiting = true;
        f.msInState = 1000;
        Check(DecidePull(f, pol) == PullState::Marking, "sap opener: the skull that is not up yet is the old wait");

        // the way
        SapSpot const spot = SapBackSpot(30.f, 0.f, 0.f);  // the unit faces +x: the back is at x < 30
        Check(std::fabs(spot.x - (30.f - kSapBackYd)) < 0.01f && std::fabs(spot.y) < 0.01f, "sap opener: the place is behind the unit");
        Check(JudgeSapWay(0.f, 0.f, spot, {}, {}) == SapWay::Clear, "sap opener: an empty way is clear");
        Check(JudgeSapWay(0.f, 0.f, spot, {{15.f, 5.f}}, {}) == SapWay::PackNear, "sap opener: another unit of the pack near the way");
        Check(JudgeSapWay(0.f, 0.f, spot, {{29.f, 8.f}}, {}) == SapWay::PackNear, "sap opener: ... or near the place behind the unit");
        Check(JudgeSapWay(0.f, 0.f, spot, {{15.f, 30.f}}, {}) == SapWay::Clear, "sap opener: a unit of the pack far from the way is no matter");
        Check(JudgeSapWay(0.f, 0.f, spot, {}, {{15.f, 15.f}}) == SapWay::StrangerNear, "sap opener: an enemy that is not of the pack near the way");
        Check(JudgeSapWay(0.f, 0.f, spot, {}, {{15.f, 25.f}}) == SapWay::Clear, "sap opener: ... and the same one 25 yards off is far enough");

        // the decision, in the order of its checks
        SapOpenFacts o;
        o.covered = true;
        o.packSize = 4;
        o.rogue = true;
        o.unit = true;
        Check(DecideSapOpen(o) == SapOpen::Go, "sap opener: a pack row with a rogue and a unit, a clear way");
        SapOpenFacts x = o; x.covered = false;
        Check(DecideSapOpen(x) == SapOpen::NotCovered, "sap opener: not covered");
        x = o; x.packSize = 2;
        Check(DecideSapOpen(x) == SapOpen::SmallPack, "sap opener: a small pack is not opened");
        x = o; x.anyFight = true;
        Check(DecideSapOpen(x) == SapOpen::InCombat, "sap opener: nobody may fight");
        x = o; x.patrolNear = true;
        Check(DecideSapOpen(x) == SapOpen::PatrolNear, "sap opener: no patrol near the pack");
        x = o; x.rogue = false;
        Check(DecideSapOpen(x) == SapOpen::NoRogue, "sap opener: no rogue");
        x = o; x.unit = false;
        Check(DecideSapOpen(x) == SapOpen::NoUnit, "sap opener: no unit to hold");
        x = o; x.verdict = SapVerdict::TypeNotHit;
        Check(DecideSapOpen(x) == SapOpen::Verdict, "sap opener: a unit the Sap does not hold");
        x = o; x.way = SapWay::PackNear;
        Check(DecideSapOpen(x) == SapOpen::Way, "sap opener: the way is not clear");
        x = o; x.unitMoves = true;
        Check(DecideSapOpen(x) == SapOpen::UnitMoves, "sap opener: a unit that walks");
        Check(std::string(ToString(SapOpen::Way)) == "way" && std::string(ToString(SapWay::StrangerNear)) == "stranger_near",
              "sap opener: the record names");

        // the rogue's tick
        SapTickFacts t;
        t.distToUnit = 20.f;
        Check(DecideSapPhase(t) == SapPhase::Stealth, "sap opener: stealth first");
        t.canStealth = false;
        Check(DecideSapPhase(t) == SapPhase::EndNoStealth, "sap opener: no stealth, no opening");
        t = SapTickFacts(); t.stealthOn = true; t.everStealthed = true; t.distToUnit = 20.f;
        Check(DecideSapPhase(t) == SapPhase::Approach, "sap opener: in stealth the rogue walks up");
        t.distToUnit = kSapCastYd;
        Check(DecideSapPhase(t) == SapPhase::Cast, "sap opener: near enough the Sap is cast");
        t.rogueFights = true;
        Check(DecideSapPhase(t) == SapPhase::EndDiscovered, "sap opener: a fight ends the opening");
        t.rogueFights = false; t.stealthOn = false;
        Check(DecideSapPhase(t) == SapPhase::EndDiscovered, "sap opener: stealth that is gone is a discovery");
        t = SapTickFacts(); t.stealthOn = true; t.unitMovedYd = kSapMovedYd; t.distToUnit = 9.f;
        Check(DecideSapPhase(t) == SapPhase::EndMoved, "sap opener: a unit that walked off ends it");
        t.landed = true; t.rogueFights = true;
        Check(DecideSapPhase(t) == SapPhase::Cast, "sap opener: once it landed the hold machine judges the rest");
        Check(kSapOpenerWaitMs == 12000 && kSapCastYd < 5.0f, "sap opener: the bound and the spell's reach");
    }
    // the trap: a hunter's own play
    {
        Check(CcKindIsOpening(uint32_t(CcKind::Sap)) && !CcKindIsOpening(uint32_t(CcKind::Trap)) && CcKindIsTrap(uint32_t(CcKind::Trap)) &&
                  !CcKindIsTrap(uint32_t(CcKind::Sap)),
              "trap: only Sap is cast before the pull; the trap is a kind of its own");
        Check(std::string(CcKindCastSpell(uint32_t(CcKind::Trap))) == "distracting shot" &&
                  std::string(CcKindSpell(uint32_t(CcKind::Trap))) == "freezing trap" &&
                  std::string(CcKindCastSpell(uint32_t(CcKind::Polymorph))) == "polymorph",
              "trap: the order's cast is the shot that brings the unit, the others cast their own spell");
        CcCandidate melee;
        melee.id = 1;
        melee.facts.elite = true;
        melee.facts.maxHealth = 100000;
        melee.facts.packMaxHealth = 100000;
        CcCandidate caster = melee;
        caster.id = 2;
        caster.facts.caster = true;
        Check(CcTrapMayHold(melee) && !CcTrapMayHold(caster) && CcMayHold(caster),
              "trap: a unit that fights from range does not run to the hunter, so the trap is not offered for it");

        // the places: the trap lies in front of the hunter, the hunter waits behind it, farther from the unit
        TrapSpot const sp = TrapSpotAt(24.f, 0.f, 0.f, 0.f);
        Check(sp.ok && std::fabs(sp.trapX - (24.f - kTrapFrontYd)) < 0.01f && std::fabs(sp.trapY) < 0.01f &&
                  std::fabs(sp.standX - (24.f - kTrapFrontYd + kTrapBackYd)) < 0.01f,
              "trap: the trap is in front of the lay place and the waiting place is behind it, off the unit");
        Check(!TrapSpotAt(3.f, 0.f, 0.f, 0.f).ok, "trap: no place at the unit's feet");
        Check(std::hypot(sp.standX, sp.standY) <= 33.0f, "trap: the waiting place is within the shot's reach");
        TrapSpot onWay = TrapSpotAt(24.f, 0.f, 0.f, 0.f);
        Check(!TrapSpotClear(onWay, {{19.f, 3.f}}, 40.f, 0.f), "trap: another unit near the trap would trip it");
        Check(!TrapSpotClear(onWay, {{0.f, 2.f}}, 21.f, 6.f), "trap: the trap on the way of another unit to the tank is turned down");
        Check(TrapSpotClear(onWay, {{0.f, 2.f}}, 0.f, 30.f), "trap: a trap off every way to the tank is clear");
        Check(!TrapSpotClear(onWay, {}, onWay.trapX + 4.f, onWay.trapY), "trap: not next to the tank");
        auto const cands = TrapCandidates(0.f, 0.f, 20.f, 15.f, 25.f, 0.f);
        bool sorted = !cands.empty();
        for (size_t i = 1; i < cands.size(); ++i)
            sorted = sorted && std::hypot(cands[i - 1].layX - 20.f, cands[i - 1].layY - 15.f) <=
                                   std::hypot(cands[i].layX - 20.f, cands[i].layY - 15.f) + 0.001f;
        Check(cands.size() == 9 && sorted, "trap: nine places, the one nearest the hunter first");
        for (TrapSpot const& c : cands)
            Check(std::fabs(std::hypot(c.layX, c.layY) - kTrapLayFromUnitYd) < 0.01f, "trap: every place is the lay distance from the unit");

        // the arrow's place on the way to the hunter
        std::vector<WayPoint> way{{0.f, 0.f, 0.f}, {10.f, 0.f, 1.f}, {10.f, 10.f, 2.f}};
        WayPoint pt;
        Check(PointBeforeEnd(way, 4.f, pt) && std::fabs(pt.x - 10.f) < 0.01f && std::fabs(pt.y - 6.f) < 0.01f, "arrow: the place is on the last leg");
        Check(PointBeforeEnd(way, 14.f, pt) && std::fabs(pt.x - 6.f) < 0.01f && std::fabs(pt.y) < 0.01f, "arrow: ... or on an earlier one");
        Check(!PointBeforeEnd(way, 25.f, pt) && !PointBeforeEnd({}, 1.f, pt), "arrow: a way that is too short has no place");

        // the phases
        TrapFacts t;
        t.spotFound = true;
        t.distToLay = 15.f;
        Check(DecideTrapPhase(t) == TrapPhase::Walk, "trap: walk to the lay place first");
        t.distToLay = 1.f;
        Check(DecideTrapPhase(t) == TrapPhase::Lay, "trap: lay it at the place");
        t.canLay = false;
        Check(DecideTrapPhase(t) == TrapPhase::Wait, "trap: wait while the spell is not ready");
        t.msSinceIssue = kTrapPrepMaxMs;
        Check(DecideTrapPhase(t) == TrapPhase::EndNoTrap, "trap: no trap on the ground in time ends the order");
        t = TrapFacts();
        t.spotFound = false;
        Check(DecideTrapPhase(t) == TrapPhase::EndNoSpot, "trap: no place ends the order");
        t = TrapFacts(); t.spotFound = true; t.trapDown = true; t.distToStand = 6.f;
        Check(DecideTrapPhase(t) == TrapPhase::StepBack, "trap: the hunter steps back after the lay");
        t.distToStand = 1.f;
        Check(DecideTrapPhase(t) == TrapPhase::Stand, "trap: and waits for the pull");
        t.pullTaken = true;
        Check(DecideTrapPhase(t) == TrapPhase::Shoot, "trap: the shot goes out when the pull has taken effect and the trap is down");
        t = TrapFacts(); t.spotFound = true; t.pullTaken = true; t.distToUnit = 30.f;
        Check(DecideTrapPhase(t) == TrapPhase::Lay, "trap: laid late where the hunter stands when the unit is far enough off");
        t.distToUnit = 8.f;
        Check(DecideTrapPhase(t) == TrapPhase::Wait, "trap: not late with the unit near");
        t = TrapFacts(); t.spotFound = false; t.pullTaken = true; t.distToUnit = 30.f; t.canLay = true;
        Check(DecideTrapPhase(t) == TrapPhase::EndNoSpot, "trap: the late lay needs the places to have been found too");
        t = TrapFacts(); t.spotFound = true; t.lays = kTrapMaxLays;
        Check(DecideTrapPhase(t) == TrapPhase::EndNoTrap, "trap: laid twice and none on the ground ends the order");
        t = TrapFacts(); t.spotFound = true; t.shotCast = true; t.unitAtHunter = true;
        Check(DecideTrapPhase(t) == TrapPhase::EndReached, "trap: the unit at the hunter without a hold got through");
        t.auraOn = true;
        Check(DecideTrapPhase(t) == TrapPhase::Shoot, "trap: held at the hunter is the hold machine's");
        t = TrapFacts(); t.spotFound = true; t.shotCast = true;
        Check(DecideTrapPhase(t) == TrapPhase::Shoot, "trap: after the shot the hold machine judges the rest");
        Check(std::string(ToString(TrapPhase::EndReached)) == "reached" && std::string(ToString(TrapPhase::EndNoSpot)) == "no_spot",
              "trap: the end names");

        // the threat table's kinds: a unit's mask names the trap and the Sap as it names the other kinds
        {
            ThreatInfo ti;
            ti.known = true;
            ti.ccMask = 1u << static_cast<unsigned>(DungeonThreat::Cc::Trap);
            Check(ThreatKindAllowed(ti, uint32_t(CcKind::Trap)) && !ThreatKindAllowed(ti, uint32_t(CcKind::Sap)) &&
                      !ThreatKindAllowed(ti, uint32_t(CcKind::Polymorph)),
                  "trap: the table's mask lets the trap be used only on a unit it names it for");
            ti.ccMask = 1u << static_cast<unsigned>(DungeonThreat::Cc::SapLow);
            Check(ThreatKindAllowed(ti, uint32_t(CcKind::Sap)) && !ThreatKindAllowed(ti, uint32_t(CcKind::Trap)),
                  "sap: ... and the Sap on a unit it names it (either rank) for");
            ti.known = false;
            ti.ccMask = 0;
            Check(ThreatKindAllowed(ti, uint32_t(CcKind::Trap)) && ThreatKindAllowed(ti, uint32_t(CcKind::Sap)),
                  "trap: a unit without a row is left to the module's own rules");
        }

        // the front distance: the core lands the trap 2 yards ahead at the least (more for a hunter with a larger combat reach)
        Check(kTrapFrontYd == 2.0f, "trap: the trap lands 2 yards in front of the caster at the least");
        TrapSpot const wide = TrapSpotAt(24.f, 0.f, 0.f, 0.f, 3.5f);
        Check(wide.ok && std::fabs(wide.trapX - 20.5f) < 0.01f && std::fabs(wide.standX - 26.5f) < 0.01f,
              "trap: a larger combat reach moves the trap's place with it");

        // the lay place is out of the aggro range of every watcher, the way to it too
        std::vector<TrapWatcher> watch{{0.f, 0.f, 23.f}, {5.f, 30.f, 15.f}};
        Check(!TrapPointClear(24.f, 0.f, watch) && TrapPointClear(28.f, 0.f, {{0.f, 0.f, 23.f}}),
              "trap: the lay place keeps the unit's own aggro range and four yards");
        Check(!TrapPointClear(20.f, 24.f, {{5.f, 30.f, 15.f}}) && TrapPointClear(40.f, 0.f, {{5.f, 30.f, 15.f}}),
              "trap: ... and that of every other unit's, by its own range");
        Check(TrapWayClear({{50.f, 0.f}, {30.f, 0.f}}, {{0.f, 0.f, 23.f}}) && !TrapWayClear({{50.f, 0.f}, {20.f, 0.f}}, {{0.f, 0.f, 23.f}}),
              "trap: the walk stays out of the range as well");
        Check(TrapWayClear({{20.f, 0.f}, {30.f, 0.f}}, {{0.f, 0.f, 23.f}}) && !TrapWayClear({{20.f, 0.f}, {15.f, 0.f}}, {{0.f, 0.f, 23.f}}),
              "trap: a walk that starts inside the range only goes away from it");
        Check(TrapWayClear({}, watch), "trap: no walk is clear");
        // the lay distance follows the unit's range
        auto const far = TrapCandidates(0.f, 0.f, 40.f, 0.f, 25.f, 0.f, 27.f, 2.f);
        bool allFar = !far.empty();
        for (TrapSpot const& c : far)
            allFar = allFar && std::fabs(std::hypot(c.layX, c.layY) - 27.f) < 0.01f;
        Check(allFar, "trap: a unit with a wide aggro range gets a lay place farther off");
        Check(27.f + kTrapBackYd - 2.f <= kTrapShotMaxYd && 23.f + kTrapAggroSlackYd + kTrapBackYd - 2.f <= kTrapShotMaxYd,
              "trap: the waiting place of a wide-range unit is still within the shot's reach");

        // the shot is out, the freeze not yet: no second shot (the shot is on its cooldown), a bounded wait, then no landing
        {
            CcStepFacts sf;
            sf.targetAlive = true;
            sf.pullTaken = true;
            sf.opening = false;
            sf.everCast = true;
            sf.holdWaitMs = kTrapRunMs;
            sf.canCast = false;
            sf.msSinceIssue = kCcOutOfRangeGiveUpMs + 5000;
            sf.msSinceCast = 2600;
            Check(DecideCcStep(sf) == CcStep::Wait, "trap: the unit still runs: wait, no cannot_cast and no second shot");
            sf.msSinceCast = kTrapRunMs;
            Check(DecideCcStep(sf) == CcStep::EndNoLanding, "trap: the freeze does not come within the run: no landing");
            sf.everCast = false;
            sf.holdWaitMs = 0;
            sf.canCast = true;
            sf.msSinceCast = 0;
            Check(DecideCcStep(sf) == CcStep::Cast, "trap: the first shot goes out as any cast");
        }
        // got through: at the hunter for a while without a freeze, or no trap on the ground; a late trap may still catch it
        {
            TrapFacts g;
            g.spotFound = true; g.shotCast = true; g.unitAtHunter = true; g.trapDown = true; g.msAtHunter = kTrapReachedMs - 1;
            Check(DecideTrapPhase(g) == TrapPhase::Shoot, "trap: the unit that has just reached the hunter may still be caught");
            g.msAtHunter = kTrapReachedMs;
            Check(DecideTrapPhase(g) == TrapPhase::EndReached, "trap: ... but not for ever");
            g.msAtHunter = 0; g.trapDown = false;
            Check(DecideTrapPhase(g) == TrapPhase::EndReached, "trap: with no trap on the ground it got through at once");
            g.unitAtHunter = false;
            Check(DecideTrapPhase(g) == TrapPhase::Shoot, "trap: a unit that is still on its way is the hold machine's");
        }
        // the idle end of an order: 15 seconds from the order, but a trap and a Sap run from the moment the opener is ready
        Check(!CcIdleOrderEnds(true, 100000, 0, kTrapStandMaxMs) && !CcIdleOrderEnds(false, kCcIdleOrderMs - 1, 0, kTrapStandMaxMs) &&
                  CcIdleOrderEnds(false, kCcIdleOrderMs, 0, kTrapStandMaxMs),
              "idle order: ends 15 seconds after it was given, never in a fight");
        Check(!CcIdleOrderEnds(false, 20000, 8000, kTrapStandMaxMs) && CcIdleOrderEnds(false, 40000, kTrapStandMaxMs, kTrapStandMaxMs) &&
                  !CcIdleOrderEnds(true, 40000, kTrapStandMaxMs, kTrapStandMaxMs) && !CcIdleOrderEnds(false, 20000, 1, kSapStandMaxMs),
              "idle order: a trap that lies or a Sap that has landed keeps its order until its own life is over");
        // the pull waits for the trap: the trap lies and the hunter stands behind it, or the order ends; a pull that comes
        // too late finds the trap gone
        {
            TrapFacts g;
            g.spotFound = true; g.trapDown = true; g.distToStand = 1.f;
            Check(DecideTrapPhase(g) == TrapPhase::Stand, "trap: lying and the hunter behind it: the pull need not wait");
            g.trapDown = false; g.everDown = true;
            Check(DecideTrapPhase(g) == TrapPhase::EndExpired && std::string(ToString(TrapPhase::EndExpired)) == "expired",
                  "trap: a trap that is gone before the pull took effect ends the order");
            g.pullTaken = true; g.distToUnit = 30.f;
            Check(DecideTrapPhase(g) != TrapPhase::EndExpired, "trap: after the pull the late lay is the exception that stays");
        }

        // at the place: the follow action's own stop distance counts when the hunter stands still there
        Check(TrapAtSpot(1.5f, 0) && !TrapAtSpot(3.f, 0) && !TrapAtSpot(3.f, kTrapStillMs - 1) && TrapAtSpot(3.f, kTrapStillMs) &&
                  !TrapAtSpot(kTrapStopYd + 0.5f, 100000),
              "trap: a hunter that stopped about three yards short and stands still is at the place");
        t = TrapFacts(); t.spotFound = true; t.distToLay = 3.f; t.msStill = kTrapStillMs;
        Check(DecideTrapPhase(t) == TrapPhase::Lay, "trap: laid from where the follow action stopped");
        t.msStill = 0;
        Check(DecideTrapPhase(t) == TrapPhase::Walk, "trap: still walking at three yards");
        t = TrapFacts(); t.spotFound = true; t.trapDown = true; t.distToStand = 3.f; t.msStill = kTrapStillMs;
        Check(DecideTrapPhase(t) == TrapPhase::Stand, "trap: waits where it stopped behind the trap");

        // the shot is judged from the live places
        Check(TrapShotGood(30.f, true, true, 1.f) && !TrapShotGood(35.f, true, true, 1.f) && !TrapShotGood(30.f, false, true, 1.f) &&
                  !TrapShotGood(30.f, true, false, 1.f) && !TrapShotGood(30.f, true, true, 4.f),
              "trap: the shot needs reach, sight, a way and the trap on it");

        // the unit on the taunt is kept away from until it is frozen, at the hunter, or the taunt is out
        Check(CcRunningKept(true, false, false, 100) && !CcRunningKept(false, false, false, 100) && !CcRunningKept(true, true, false, 100) &&
                  !CcRunningKept(true, false, true, 100) && !CcRunningKept(true, false, false, kTrapRunMs),
              "trap: the party stays off the unit that runs to the trap, for a bounded time");
    }
    Check(CcMarkerMayTake(false, false, false) && CcMarkerMayTake(true, true, false) && CcMarkerMayTake(true, false, true) &&
              !CcMarkerMayTake(true, false, false),
          "a marker takes a free icon, its own, or our kill mark's, never another mark that lives");
    Check(CcAoeVetoed(5.0f, 100.0f) && CcAoeVetoed(100.0f, 9.0f) && !CcAoeVetoed(20.0f, 30.0f), "an area attack near a held unit is kept away");
    Check(CcExcludesHeld(0) && CcExcludesHeld(kCcOthersGoneMs - 1) && !CcExcludesHeld(kCcOthersGoneMs),
          "held units are left alone while other enemies are about, and killed when they are the last");
    Check(LivenessRepeatEvent("cc_open") && LivenessRepeatEvent("cc_open_plan") && LivenessRepeatEvent("sap_open") && LivenessRepeatEvent("trap_open") && !LivenessCountsEvent("cc_open"),
          "the crowd control records are no progress of the session");
    auto owned = WithCcOpen({}, true);
    auto hold = WithCcHold({}, false);
    Check(owned.size() == 1 && std::string(owned[0].name) == "dungeon lead cc" && owned[0].on && hold.size() == 1 &&
              std::string(hold[0].name) == "dungeon lead cc hold" && !hold[0].on,
          "the strategies are named and wanted by their settings");
}

void TestInterrupts()
{
    // how dangerous a cast is
    IntSpellFacts f;
    Check(InterruptDanger(f) == IntDanger::Minor, "a cast that does nothing worth noting is minor");
    f.heal = true;
    Check(InterruptDanger(f) == IntDanger::Dangerous, "a heal of the enemy is dangerous");
    f = {};
    f.holdsParty = true;
    Check(InterruptDanger(f) == IntDanger::Dangerous, "a hold of a member is dangerous");
    f = {};
    f.damage = true;
    f.damagePctOfHealth = kIntBigDamagePct - 1;
    Check(InterruptDanger(f) == IntDanger::Minor, "a small hit is minor");
    f.damagePctOfHealth = kIntBigDamagePct;
    Check(InterruptDanger(f) == IntDanger::Damage, "a big hit is damage");
    f.damagePctOfHealth = 1;
    f.area = true;
    Check(InterruptDanger(f) == IntDanger::Damage, "an area hit is damage");

    // who
    auto cand = [](uint32_t id, IntKind kind, bool ranged, uint32_t idle) {
        IntCandidate c;
        c.id = id;
        c.kind = kind;
        c.ranged = ranged;
        c.idleMs = idle;
        return c;
    };
    std::vector<IntCandidate> one{cand(1, IntKind::Interrupt, true, 1000)};
    IntPick pick = PickInterrupters(one, IntDanger::Minor, false);
    Check(pick.primary < 0, "a minor cast is left alone when only one interrupt is ready");
    pick = PickInterrupters(one, IntDanger::Damage, false);
    Check(pick.primary == 0 && pick.backup < 0, "a big hit is interrupted by the one that is ready, with no backup");
    std::vector<IntCandidate> two{cand(1, IntKind::Interrupt, false, 5000), cand(2, IntKind::Interrupt, true, 3000),
                                  cand(3, IntKind::Interrupt, true, 9000)};
    pick = PickInterrupters(two, IntDanger::Minor, false);
    Check(pick.primary == 2 && pick.backup == 0, "the member that has not interrupted for the longest goes first, the next is the backup");
    pick = PickInterrupters(two, IntDanger::Dangerous, true);
    Check(pick.primary == 2 && pick.backup == 1, "a caster away from the tank's target goes to a ranged member first");
    std::vector<IntCandidate> melee{cand(1, IntKind::Interrupt, false, 9000), cand(2, IntKind::Interrupt, true, 100)};
    pick = PickInterrupters(melee, IntDanger::Dangerous, true);
    Check(pick.primary == 1 && pick.backup == 0, "the ranged member before the melee one, however long the melee one has waited");
    pick = PickInterrupters(melee, IntDanger::Dangerous, false);
    Check(pick.primary == 0, "near the tank the rotation decides");
    std::vector<IntCandidate> stuns{cand(1, IntKind::Stun, true, 0)};
    Check(PickInterrupters(stuns, IntDanger::Damage, false).primary < 0 && PickInterrupters(stuns, IntDanger::Minor, false).primary < 0,
          "a stun is not used for a cast that is not dangerous");
    Check(PickInterrupters(stuns, IntDanger::Dangerous, false).primary == 0, "a stun is the fallback for a dangerous cast");
    std::vector<IntCandidate> mixed{cand(1, IntKind::Stun, true, 99999), cand(2, IntKind::Interrupt, false, 10)};
    pick = PickInterrupters(mixed, IntDanger::Dangerous, false);
    Check(pick.primary == 1 && pick.backup == 0, "an interrupt before a stun, the stun as the backup");
    Check(PickInterrupters({}, IntDanger::Dangerous, false).primary < 0, "nobody ready: nobody assigned");

    // a member busy with a cast of its own
    {
        IntCancelFacts cf;
        cf.danger = IntDanger::Dangerous;
        Check(IntMayCancelOwnCast(cf), "a caster may cancel its own cast for a cast that must be stopped");
        cf.danger = IntDanger::Damage;
        Check(!IntMayCancelOwnCast(cf), "never for a cast that need not be stopped (not for damage)");
        cf.danger = IntDanger::Minor;
        Check(!IntMayCancelOwnCast(cf), "and not for a minor one");
        cf.danger = IntDanger::Dangerous;
        cf.used = true;
        Check(!IntMayCancelOwnCast(cf), "once per cast of the enemy");
        cf.used = false;
        cf.ownHeal = true;
        cf.healTargetPct = kIntSafeHealPct - 1;
        Check(!IntMayCancelOwnCast(cf), "a heal on a member below the safe health is never cancelled");
        cf.healTargetPct = kIntSafeHealPct;
        Check(IntMayCancelOwnCast(cf), "a heal on a member that is safe may be");
        cf.ownUncancellable = true;
        Check(!IntMayCancelOwnCast(cf), "never a crowd control, a resurrection or a summon");
        cf.ownUncancellable = false;
        cf.ownHeal = false;
        cf.healTargetPct = 1;
        Check(IntMayCancelOwnCast(cf), "the health of a member matters only for a heal");
        Check(IntOwnCastHoldsGcd(0) && IntOwnCastHoldsGcd(kIntOwnCastGcdMs - 1) && !IntOwnCastHoldsGcd(kIntOwnCastGcdMs),
              "the cancel gives back the global cooldown of a cast that began less than one ago");
        std::vector<IntCandidate> bc{cand(1, IntKind::Interrupt, true, 9000), cand(2, IntKind::Interrupt, false, 10)};
        bc[0].busy = true;
        IntPick bp = PickInterrupters(bc, IntDanger::Dangerous, true);
        Check(bp.primary == 1 && bp.backup < 0, "a member ready as it is goes before one that has to cancel a cast, which is never the backup");
        bp = PickInterrupters({bc[0]}, IntDanger::Dangerous, false);
        Check(bp.primary == 0 && bp.backup < 0, "a busy member is the first when nobody else can act");
        std::vector<IntCandidate> bb{bc[0], bc[0]};
        bb[1].id = 3;
        bp = PickInterrupters(bb, IntDanger::Dangerous, false);
        Check(bp.primary >= 0 && bp.backup < 0, "two busy members: one is asked, the other is no backup");
    }

    // a spell that takes the member to the unit
    Check(IntOptionAllowed(true, IntDanger::Dangerous) && !IntOptionAllowed(true, IntDanger::Damage) && !IntOptionAllowed(true, IntDanger::Minor) &&
              IntOptionAllowed(false, IntDanger::Minor),
          "a charge is used only for a cast that must be stopped, every other spell as before");

    // a warrior in the wrong stance
    {
        IntStanceFacts sf;
        sf.danger = IntDanger::Dangerous;
        sf.rage = 300;
        sf.rageKept = 100;
        sf.cost = 100;
        Check(IntMaySwapStance(sf), "a warrior that keeps the rage the interrupt costs may change its stance for a cast that must be stopped");
        sf.fromDefensive = true;
        Check(!IntMaySwapStance(sf), "never out of the Defensive stance");
        sf.fromDefensive = false;
        sf.refusedForStance = false;
        Check(!IntMaySwapStance(sf), "not when the refusal is not the stance");
        sf.refusedForStance = true;
        sf.rageKept = 99;
        Check(!IntMaySwapStance(sf), "not when the stance change leaves it too little rage");
        sf.rageKept = 150;
        sf.rage = 99;
        Check(!IntMaySwapStance(sf), "not when it has too little rage to begin with");
        sf.rage = 300;
        sf.danger = IntDanger::Damage;
        Check(!IntMaySwapStance(sf), "not for a cast that need not be stopped (not for damage)");
        sf.danger = IntDanger::Dangerous;
        sf.tank = true;
        Check(!IntMaySwapStance(sf), "never a tank");
        sf.tank = false;
        sf.swapped = true;
        Check(!IntMaySwapStance(sf), "once per cast of the enemy");
        std::vector<IntCandidate> sc{cand(1, IntKind::Interrupt, false, 9000), cand(2, IntKind::Interrupt, false, 10)};
        sc[0].swap = true;
        IntPick sp = PickInterrupters(sc, IntDanger::Dangerous, false);
        Check(sp.primary == 1 && sp.backup < 0, "a member that has to change its stance goes after one that is ready, and is never the backup");
        sp = PickInterrupters({sc[0]}, IntDanger::Dangerous, false);
        Check(sp.primary == 0, "and is the first when nobody else can act");
        std::vector<IntCandidate> mix{sc[0], cand(3, IntKind::Stun, false, 9000)};
        sp = PickInterrupters(mix, IntDanger::Dangerous, false);
        Check(sp.primary == 1 && sp.backup < 0, "another member's ready stun comes before a stance change, which is never the backup");
        std::vector<IntCandidate> tk{sc[0], cand(4, IntKind::Interrupt, false, 10)};
        tk[1].tank = true;
        sp = PickInterrupters(tk, IntDanger::Dangerous, false);
        Check(sp.primary == 1, "and so does a tank that is ready");
        std::vector<IntCandidate> bt{sc[0], cand(5, IntKind::Stun, false, 10), cand(6, IntKind::Interrupt, false, 10)};
        bt[0].swap = false;
        bt[0].busy = true;
        bt[2].tank = true;
        sp = PickInterrupters(bt, IntDanger::Dangerous, false);
        Check(sp.primary == 1 && sp.backup == 2, "a busy caster comes after a ready stun and a ready tank");
    }

    // the tick
    IntStepFacts s;
    s.primary = true;
    s.canCast = true;
    s.remainingMs = 1500;
    Check(DecideIntStep(s) == IntStep::Cast, "the assigned member interrupts");
    s.remainingMs = kIntMinRemainingMs - 1;
    Check(DecideIntStep(s) == IntStep::Skip, "a cast that is nearly over is left");
    s.danger = IntDanger::Dangerous;
    s.instant = true;
    s.remainingMs = kIntInstantMinRemainingMs;
    Check(DecideIntStep(s) == IntStep::Cast, "a cast that must be stopped is answered by a member that needs no move or turn, with little left");
    s.remainingMs = kIntInstantMinRemainingMs - 1;
    Check(DecideIntStep(s) == IntStep::Skip, "but not with less than the order takes");
    s.remainingMs = kIntMinRemainingMs - 1;
    s.instant = false;
    Check(DecideIntStep(s) == IntStep::Skip, "a member that has to move or turn first keeps the usual guard");
    s.instant = true;
    s.danger = IntDanger::Damage;
    Check(DecideIntStep(s) == IntStep::Skip, "a cast that need not be stopped keeps the usual guard");
    s.danger = IntDanger::Minor;
    Check(DecideIntStep(s) == IntStep::Skip, "a minor cast keeps the usual guard");
    Check(IntMustStop(IntDanger::Dangerous) && !IntMustStop(IntDanger::Damage) && !IntMustStop(IntDanger::Minor),
          "which casts must be stopped is one decision");
    s = {};
    s.primary = true;
    s.canCast = true;
    s.remainingMs = 1500;
    s.alreadyCast = true;
    Check(DecideIntStep(s) == IntStep::Skip, "once per cast");
    s.alreadyCast = false;
    s.healFirst = true;
    Check(DecideIntStep(s) == IntStep::Skip, "the only healer heals first");
    s.healFirst = false;
    s.canCast = false;
    Check(DecideIntStep(s) == IntStep::Skip, "a member that cannot cast does not");
    IntStepFacts b;
    b.canCast = true;
    b.remainingMs = 1500;
    Check(DecideIntStep(b) == IntStep::Wait, "the backup waits");
    b.primaryCast = true;
    b.msSincePrimaryCast = kIntBackupAfterMs - 1;
    Check(DecideIntStep(b) == IntStep::Wait, "the backup gives the first interrupt time to take");
    b.msSincePrimaryCast = kIntBackupAfterMs;
    Check(DecideIntStep(b) == IntStep::Cast, "and casts when the unit goes on casting");
    b.primaryCast = false;
    b.primaryCannot = true;
    b.msSinceAssigned = kIntBackupAfterMs - 1;
    Check(DecideIntStep(b) == IntStep::Wait, "a backup waits for a short while for a first member that cannot cast");
    b.msSinceAssigned = kIntBackupAfterMs;
    Check(DecideIntStep(b) == IntStep::Cast, "and casts in its place");

    // a cast that must be stopped: the backup does not wait for a first member that has not acted
    {
        IntStepFacts bk;
        bk.canCast = true;
        bk.remainingMs = 1500;
        bk.danger = IntDanger::Dangerous;
        bk.msSincePrimaryNamed = kIntNamedGraceMs - 1;
        Check(DecideIntStep(bk) == IntStep::Wait, "the backup gives the first member a moment to act");
        bk.msSincePrimaryNamed = kIntNamedGraceMs;
        Check(DecideIntStep(bk) == IntStep::Cast, "and casts when the first member, named for a cast that must be stopped, has not cast");
        bk.canCast = false;
        Check(DecideIntStep(bk) == IntStep::Skip, "a backup that cannot cast does not");
        bk.canCast = true;
        bk.danger = IntDanger::Damage;
        Check(DecideIntStep(bk) == IntStep::Wait, "for a cast that need not be stopped it waits as before");
        bk.danger = IntDanger::Dangerous;
        bk.primaryCast = true;
        bk.msSincePrimaryCast = kIntBackupAfterMs - 1;
        Check(DecideIntStep(bk) == IntStep::Wait, "a first member that has cast is given its time");
        IntStepFacts fm;
        fm.primary = true;
        fm.canCast = true;
        fm.remainingMs = 1500;
        fm.backupCast = true;
        fm.msSinceBackupCast = 10;
        Check(DecideIntStep(fm) == IntStep::Skip, "the first member leaves a cast alone that the backup has taken");
        fm.msSinceBackupCast = kIntBackupAfterMs;
        Check(DecideIntStep(fm) == IntStep::Cast, "unless the unit goes on casting");
        Check(IntMemberLate(true, kIntLateMustStopMs, false, 0, true) && !IntMemberLate(true, kIntLateMustStopMs - 1, false, 0, true),
              "a first member named for a cast that must be stopped is passed over after the short bound");
        Check(!IntMemberLate(true, kIntLateMustStopMs, false, 0, false) && IntMemberLate(true, kIntLateMs, false, 0, false),
              "any other cast keeps the long bound");
        Check(!IntMemberLate(true, 5000, true, 0, true), "a first member that has cast is never passed over");
        Check(!IntMemberLate(true, kIntLateMustStopTickMs - 1, false, 0, true, false) && IntMemberLate(true, kIntLateMustStopMs, false, 0, true, true),
              "a member is passed over by the short bound only after a tick since it was named");
        Check(IntMemberLate(true, kIntLateMs, false, 0, false, false), "the long bound does not wait for a tick");
        Check(!IntMemberLate(true, kIntLateMustStopTickMs - 1, false, 0, true, false) &&
                  IntMemberLate(true, kIntLateMustStopTickMs, false, 0, true, false),
              "a member that has not ticked at all is passed over after a second, not waited for for ever");
        Check(IntTickedSince(1000, 1000) && IntTickedSince(1000, 1500) && !IntTickedSince(1000, 999) && !IntTickedSince(1000, 0) &&
                  IntTickedSince(0xFFFFFF00u, 100) && !IntTickedSince(100, 0xFFFFFF00u),
              "a tick since the naming, across the wrap of the clock");
        Check(IntSlowStepFits(2 * 250 + kIntSlowStepSlackMs, 250) && !IntSlowStepFits(2 * 250 + kIntSlowStepSlackMs - 1, 250) &&
                  !IntSlowStepFits(500, 250),
              "a member that needs two ticks needs a cast that lasts for them");
    }

    // the record and the class AI's own interrupts
    auto result = [](bool cast, uint32_t left, bool assigned, bool gone = false, bool held = false) {
        return std::string(InterruptResult(cast, left, assigned, gone, held));
    };
    Check(result(true, 900, true) == "stopped" && result(true, 100, true) == "completed", "what became of a cast that was answered");
    Check(result(false, 100, true) == "not_cast" && result(false, 100, false) == "none",
          "a cast that ran out with nobody to answer it, or nobody that did");
    Check(result(false, 900, true) == "stopped_other" && result(false, 900, false) == "stopped_other",
          "a cast that was stopped with time left and no cast of ours was stopped by somebody else (a real player's kick)");
    Check(result(false, 900, true, false, true) == "held", "a cast that ended because the unit was held");
    Check(result(false, 900, true, true) == "unit_gone" && result(false, 100, false, true) == "unit_gone",
          "a cast that ended because the unit died or is gone");
    Check(result(true, 900, true, true) == "stopped", "a cast of ours that stopped it counts, whatever became of the unit");
    {
        auto unseen = [](bool cast, uint32_t left, bool assigned, bool held = false) {
            return std::string(InterruptResult(cast, left, assigned, false, held, false));
        };
        Check(unseen(false, 900, true) == "ended_unseen" && unseen(false, 900, false) == "ended_unseen",
              "a cast last seen with time left and not seen to end is not called a stop by somebody else");
        Check(unseen(false, 100, true) == "not_cast" && unseen(false, 100, false) == "none" && unseen(false, 900, true, true) == "held",
              "what was left small, or the unit held, is told as before");
        Check(unseen(true, 900, true) == "stopped" && unseen(true, 100, true) == "completed", "a cast of ours is told as before");
        Check(IntRemainingAtEnd(1000, 300) == 700 && IntRemainingAtEnd(1000, 1000) == 0 && IntRemainingAtEnd(200, 900) == 0,
              "the time left when the end was seen is the last look's less the time since it");
        // a cast of 3 s last looked at with 1.2 s left, seen to have ended 600 ms later: it ran 600 ms short at least
        Check(result(false, IntRemainingAtEnd(1200, 600), false) == "stopped_other", "an end seen with time left is a stop by somebody else");
        // the same cast seen to end 1 s after the look that showed 1.2 s left: it ran out
        Check(result(false, IntRemainingAtEnd(1200, 1000), false) == "none" && result(false, IntRemainingAtEnd(1200, 1000), true) == "not_cast",
              "an end seen when the cast was due to end is no stop");
    }
    Check(IsStockInterruptAction("kick") && IsStockInterruptAction("counterspell") && IsStockInterruptAction("wind shear") &&
              !IsStockInterruptAction("frostbolt") && !IsStockInterruptAction("sinister strike"),
          "the class AI's interrupt actions are known by name");
    // the judgement of a cast, effect by effect: what is not known counts as damage
    auto danger = [](std::initializer_list<std::array<uint32_t, 4>> effects) {
        // {effect, aura, positive, damage % (kIntPctUnknown when unknown)}
        IntSpellFacts facts;
        for (auto const& e : effects)
            AddIntEffect(facts, e[0], e[1], e[2] != 0, e[3]);
        return InterruptDanger(facts);
    };
    Check(danger({}) == IntDanger::Minor && danger({{0, 0, 0, 0}}) == IntDanger::Minor, "a cast with no effect is minor");
    Check(danger({{kFxSchoolDamage, 0, 0, 5}}) == IntDanger::Minor, "a small known hit is minor");
    Check(danger({{kFxSchoolDamage, 0, 0, kIntBigDamagePct}}) == IntDanger::Damage, "a big known hit is damage");
    Check(danger({{kFxSchoolDamage, 0, 0, kIntPctUnknown}}) == IntDanger::Damage, "a hit that cannot be sized is damage");
    Check(danger({{kFxSchoolDamage, 0, 0, 5}, {kFxApplyAura, kAuraModDecreaseSpeed, 0, 0}}) == IntDanger::Minor,
          "a small hit with a slow is minor");
    Check(danger({{64, 0, 0, 0}}) == IntDanger::Damage, "a trigger spell is not minor");
    Check(danger({{32, 0, 0, 0}}) == IntDanger::Damage, "a trigger missile is not minor");
    Check(danger({{3, 0, 0, 0}}) == IntDanger::Damage, "a dummy effect (it may heal) is not minor");
    Check(danger({{77, 0, 0, 0}}) == IntDanger::Damage, "a script effect is not minor");
    Check(danger({{28, 0, 0, 0}}) == IntDanger::Damage, "a summon is not minor");
    Check(danger({{kFxApplyAura, 79, 1, 0}}) == IntDanger::Damage, "an enrage (a damage buff) is not minor");
    Check(danger({{kFxApplyAura, 31, 1, 0}}) == IntDanger::Damage, "a speed buff is not the harmless slow");
    {
        IntSpellFacts g;
        AddIntEffect(g, kFxPersistentAreaAura, 0, false, 0);
        Check(g.area && InterruptDanger(g) == IntDanger::Damage, "a ground area is an area hit, not minor");
    }
    Check(danger({{kFxHealthLeech, 0, 0, 3}}) == IntDanger::Dangerous, "a leech heals the caster");
    Check(danger({{kFxApplyAura, kAuraPeriodicLeech, 0, 3}}) == IntDanger::Dangerous, "a periodic leech heals the caster");
    Check(danger({{kFxHeal, 0, 1, 0}}) == IntDanger::Dangerous && danger({{kFxHealPct, 0, 1, 0}}) == IntDanger::Dangerous &&
              danger({{kFxHealMaxHealth, 0, 1, 0}}) == IntDanger::Dangerous,
          "a heal is dangerous");
    Check(danger({{kFxApplyAura, kAuraPeriodicHeal, 1, 0}}) == IntDanger::Dangerous && danger({{kFxApplyAura, kAuraSchoolAbsorb, 1, 0}}) == IntDanger::Dangerous,
          "a heal over time and a shield on an enemy are dangerous");
    Check(danger({{kFxApplyAura, kAuraModStun, 0, 0}}) == IntDanger::Dangerous && danger({{kFxApplyAura, kAuraModFear, 0, 0}}) == IntDanger::Dangerous &&
              danger({{kFxApplyAura, kAuraModCharm, 0, 0}}) == IntDanger::Dangerous && danger({{kFxApplyAreaAuraEnemy, kAuraModSilence, 0, 0}}) == IntDanger::Dangerous,
          "a hold of a member is dangerous");
    Check(danger({{kFxApplyAura, kAuraModStun, 1, 0}}) == IntDanger::Damage, "a stun that is a buff is not a hold of the party");
    Check(danger({{kFxApplyAura, kAuraPeriodicDamage, 0, 5}}) == IntDanger::Minor && danger({{kFxApplyAura, kAuraPeriodicDamage, 0, 50}}) == IntDanger::Damage &&
              danger({{kFxApplyAura, kAuraPeriodicDamage, 0, kIntPctUnknown}}) == IntDanger::Damage,
          "damage over time by its size");
    f = {};
    f.unknown = true;
    Check(InterruptDanger(f) == IntDanger::Damage, "an effect nothing is known about counts as damage");

    // what stops which cast (the core: an interrupt effect needs the silence prevention type and the interrupt flag,
    // a silence only the prevention type, a stun nothing)
    IntCastFacts open{true, true}, noFlag{true, false}, physical{false, true}, none{false, false};
    Check(CastStoppable(IntMethod::Effect, open) && !CastStoppable(IntMethod::Effect, noFlag) && !CastStoppable(IntMethod::Effect, physical) &&
              !CastStoppable(IntMethod::Effect, none),
          "an interrupt effect stops a cast that can be interrupted by a silence");
    Check(CastStoppable(IntMethod::Silence, open) && CastStoppable(IntMethod::Silence, noFlag) && !CastStoppable(IntMethod::Silence, physical),
          "a silence stops a cast the silence prevention type holds");
    Check(CastStoppable(IntMethod::Stun, none) && !CastStoppable(IntMethod::None, open), "a stun stops every cast");
    Check(CastWorthJudging(open, IntDanger::Minor) && CastWorthJudging(noFlag, IntDanger::Minor) && !CastWorthJudging(none, IntDanger::Damage) &&
              CastWorthJudging(none, IntDanger::Dangerous),
          "a cast that cannot be interrupted is judged only when a stun may be used for it");
    Check(IntKindOf(IntMethod::Stun) == IntKind::Stun && IntKindOf(IntMethod::Effect) == IntKind::Interrupt &&
              IntKindOf(IntMethod::Silence) == IntKind::Interrupt,
          "a silence is an interrupt, a stun is not");

    // the same cast, or a new one: by the spell and the time the cast is due to end, however long it was not looked at
    {
        // a cast of 2.5 s seen at 10000 with 1.5 s left is due to end at 11500, and so at every later look
        uint32_t const end = CastEndMs(10000, 1500);
        Check(end == 11500 && CastEndMs(10400, 1100) == end, "the same cast is due to end at the same time at every look");
        Check(CastEndMs(4294967000u, 1000) == 704u, "the clock may wrap");
        Check(IsSameCast(100, 100, end, CastEndMs(10400, 1100)), "the same spell, run on by the time that passed");
        Check(IsSameCast(100, 100, end, CastEndMs(10400, 1100 - kIntCastJitterMs)) &&
                  IsSameCast(100, 100, end, CastEndMs(10400, 1100 + kIntCastJitterMs)) &&
                  !IsSameCast(100, 100, end, CastEndMs(10400, 1100 - kIntCastJitterMs - 1)) &&
                  !IsSameCast(100, 100, end, CastEndMs(10400, 1100 + kIntCastJitterMs + 1)),
              "with a little jitter allowed");
        Check(IsSameCast(100, 100, end, CastEndMs(11000, 500)),
              "a cast not looked at for most of its time, found again near its end, is the same cast");
        Check(IsSameCast(100, 100, end, CastEndMs(11450, 50)), "also a channel, whatever its total time: only the end counts");
        Check(!IsSameCast(100, 100, end, CastEndMs(12600, 2500)), "the same spell cast again is a new cast (it ends later by its cast time)");
        Check(!IsSameCast(100, 200, end, end), "another spell is a new cast");
        Check(IsSameCast(100, 100, 0, 0), "a cast seen again at the same moment");
        Check(IsSameCast(100, 100, 4294967200u, 100u), "also across the wrap of the clock");
    }
    // when a record is over
    Check(!IntRecordOver(false, 0, kIntRecordGapMs, 1500) && !IntRecordOver(false, 0, 1500 + kIntRecordGapMs - 1, 1500) &&
              IntRecordOver(false, 0, 1500 + kIntRecordGapMs, 1500),
          "a cast that is not seen again is over a gap after it was due to end, not when it was only not looked at for a gap");
    Check(IntRecordOver(false, 0, 0 + kIntRecordGapMs, 0) && !IntRecordOver(false, 0, kIntRecordGapMs - 1, 0),
          "one that had nothing left is over a gap after the last look");
    Check(IntRecordOver(false, 0, kIntRecordMaxWaitMs + kIntRecordGapMs, 600000) && !IntRecordOver(false, 0, kIntRecordMaxWaitMs, 600000),
          "the wait for a cast that was due to run on for long is bounded");
    Check(!IntRecordOver(true, kIntRecordGapMs - 1, 10, 5000) && IntRecordOver(true, kIntRecordGapMs, 10, 5000),
          "a cast seen to have ended is over a gap after that look, whatever was left of it");

    // the cast is judged again until the members have cast
    Check(!IntRejudge(false, kIntRejudgeMs - 1) && IntRejudge(false, kIntRejudgeMs) && !IntRejudge(true, 10000),
          "judged again every so often until the backup has cast too");
    {
        // first sight: the only kicker is busy, the other is on cooldown, nobody is ready; a moment later one is
        std::vector<IntCandidate> first;
        Check(PickInterrupters(first, IntDanger::Dangerous, false).primary < 0, "at first sight nobody can act");
        std::vector<IntCandidate> later{cand(7, IntKind::Interrupt, false, 600000)};
        pick = PickInterrupters(later, IntDanger::Dangerous, false);
        Check(pick.primary == 0, "a member that is ready a moment later is named");
    }

    // the rotation keeps the long cooldowns for a dangerous cast
    {
        IntCandidate shortCd = cand(1, IntKind::Interrupt, true, 1000);
        shortCd.cooldownMs = 10000;
        IntCandidate longCd = cand(2, IntKind::Interrupt, true, 90000);
        longCd.cooldownMs = 120000;
        std::vector<IntCandidate> both{longCd, shortCd};
        pick = PickInterrupters(both, IntDanger::Damage, false);
        Check(pick.primary == 1 && pick.backup == 0, "a long cooldown goes last for a cast that is not dangerous");
        pick = PickInterrupters(both, IntDanger::Dangerous, false);
        Check(pick.primary == 0 && pick.backup == 1, "and the rotation decides for a dangerous cast");
    }
    {
        std::vector<IntCandidate> c{cand(4, IntKind::Interrupt, true, 10), cand(5, IntKind::Interrupt, true, 20), cand(6, IntKind::Stun, true, 30)};
        pick = PickInterrupters(c, IntDanger::Dangerous, false);
        Check(PickBackupAfter(c, pick, c[pick.primary].id) == pick.backup, "the backup after the first has cast");
        Check(PickBackupAfter(c, pick, c[pick.backup].id) == pick.primary, "not the member that has cast");
        Check(PickBackupAfter({}, IntPick{}, 4) < 0, "none when nobody is left");
    }

    // the one check of who can act: the backup is told when the first cannot (the rogue with too little energy, the
    // only healer with a member to heal)
    s = IntStepFacts{};
    s.remainingMs = 1500;
    s.canCast = true;
    s.primaryCannot = true;
    s.msSinceAssigned = kIntBackupAfterMs;
    Check(DecideIntStep(s) == IntStep::Cast, "the backup acts for a first member that cannot act");
    s.primaryCannot = false;
    Check(DecideIntStep(s) == IntStep::Wait, "and waits for one that can");

    // the stock actions and the veto
    Check(StockInterruptMethod("kick") == IntMethod::Effect && StockInterruptMethod("pummel") == IntMethod::Effect &&
              StockInterruptMethod("shield bash") == IntMethod::Effect && StockInterruptMethod("counterspell") == IntMethod::Effect &&
              StockInterruptMethod("wind shear") == IntMethod::Effect && StockInterruptMethod("mind freeze") == IntMethod::Effect &&
              StockInterruptMethod("spell lock") == IntMethod::Effect,
          "the class AI's interrupts by effect");
    Check(StockInterruptMethod("silence") == IntMethod::Silence && StockInterruptMethod("strangulate") == IntMethod::Silence &&
              StockInterruptMethod("silencing shot") == IntMethod::Silence,
          "the class AI's silences");
    Check(StockInterruptMethod("hammer of justice") == IntMethod::Stun && StockInterruptMethod("kidney shot") == IntMethod::Stun &&
              StockInterruptMethod("bash") == IntMethod::Stun && StockInterruptMethod("concussion blow") == IntMethod::Stun,
          "the class AI's stuns");
    Check(StockInterruptMethod("kick on enemy healer") == IntMethod::Effect && StockInterruptMethod("counterspell on enemy healer") == IntMethod::Effect &&
              StockInterruptMethod("mind freeze on enemy healer") == IntMethod::Effect && StockInterruptMethod("silence on enemy healer") == IntMethod::Silence &&
              StockInterruptMethod("hammer of justice on enemy healer") == IntMethod::Stun && StockInterruptMethod("bash on enemy healer") == IntMethod::Stun,
          "the class AI's \"on enemy healer\" actions are the same spells");
    Check(StockInterruptMethod("earth shock") == IntMethod::None && StockInterruptMethod(" on enemy healer") == IntMethod::None &&
              StockInterruptMethod("") == IntMethod::None && StockInterruptMethod("frostbolt on enemy healer") == IntMethod::None &&
              !IsStockInterruptAction("earth shock"),
          "earth shock is a damage spell in 3.3.5, and no other action is taken for an interrupt");
    {
        IntVetoFacts v;
        v.method = IntMethod::Effect;
        v.cast = open;
        Check(!StockInterruptVetoed(v), "nobody named: the class AI is the fallback");
        v.namedCanAct = true;
        Check(StockInterruptVetoed(v), "a named member can act: the class AI keeps away (no double kick)");
        v.namedCanAct = false;
        v.cast = physical;
        Check(StockInterruptVetoed(v), "a cast an interrupt effect does not stop is not kicked");
        v.method = IntMethod::Silence;
        v.cast = noFlag;
        Check(!StockInterruptVetoed(v), "a silence stops a cast an interrupt effect would not");
        v.cast = none;
        Check(StockInterruptVetoed(v), "a cast no silence holds is not silenced");
        v.method = IntMethod::Stun;
        v.danger = IntDanger::Dangerous;
        Check(!StockInterruptVetoed(v), "a stun stops any cast, for a dangerous one");
        v.danger = IntDanger::Damage;
        Check(StockInterruptVetoed(v), "but is kept for a dangerous cast");
        v.danger = IntDanger::Minor;
        Check(StockInterruptVetoed(v), "the class AI does not stun a minor cast either (the stun is kept for what follows)");
        v.method = IntMethod::Effect;
        v.cast = open;
        Check(!StockInterruptVetoed(v), "its interrupt spell may answer a minor cast the module leaves alone");
        v.method = IntMethod::Silence;
        Check(!StockInterruptVetoed(v), "also its silence");
        v.method = IntMethod::Stun;
        v.danger = IntDanger::Dangerous;
        v.namedCanAct = true;
        Check(StockInterruptVetoed(v), "no class AI action while the module has an order out for the cast");
        // a cast the module leaves alone is the class AI's: a minor cast with one interrupt ready names nobody, so nobody can act
        std::vector<IntCandidate> lone;
        IntCandidate ready;
        ready.id = 1;
        lone.push_back(ready);
        IntPick const left = PickInterrupters(lone, IntDanger::Minor, false);
        v = IntVetoFacts{};
        v.method = IntMethod::Effect;
        v.cast = open;
        v.namedCanAct = left.primary >= 0;
        Check(left.primary < 0 && !StockInterruptVetoed(v), "a minor cast left alone for lack of a second interrupt is left to the class AI, not vetoed");
        v.namedCanAct = PickInterrupters(lone, IntDanger::Damage, false).primary >= 0;
        Check(StockInterruptVetoed(v), "the same cast with an order out is the module's");
        Check(!StockInterruptVetoed(IntVetoFacts{}), "an action that is no interrupt is never vetoed");
    }

    auto owned = WithInterrupts({}, true);
    Check(owned.size() == 1 && std::string(owned[0].name) == "dungeon lead interrupt" && owned[0].on, "the strategy is named and wanted by its setting");

    // a named member that does not act is passed over
    Check(!IntMemberLate(true, kIntLateMs - 1, false, 0) && IntMemberLate(true, kIntLateMs, false, 0),
          "the first member has its time from the moment it is named");
    Check(!IntMemberLate(true, 5000, true, 100), "a first member that has cast is not late");
    Check(!IntMemberLate(false, 5000, false, 0) && !IntMemberLate(false, 5000, true, kIntBackupAfterMs + kIntLateMs - 1) &&
              IntMemberLate(false, 5000, true, kIntBackupAfterMs + kIntLateMs) &&
              !IntMemberLate(false, kIntLateMs - 1, true, 5000),
          "the backup's time runs from the moment it may cast, and not before it was named");
    // only a member that was passed over is left: it is named again, it does not hold the class AI off
    {
        auto lateCand = [&](uint32_t id, IntKind kind, uint32_t idle) {
            IntCandidate c;
            c.id = id;
            c.kind = kind;
            c.idleMs = idle;
            c.late = true;
            return c;
        };
        IntCandidate fresh;
        fresh.id = 2;
        fresh.idleMs = 10;
        IntPick one = PickInterrupters({lateCand(1, IntKind::Interrupt, 1000)}, IntDanger::Dangerous, false);
        Check(one.primary == 0 && one.backup < 0, "only a late member left: it is named again");
        one = PickInterrupters({lateCand(1, IntKind::Interrupt, 1000), fresh}, IntDanger::Dangerous, false);
        Check(one.primary == 1 && one.backup < 0, "a late member is not named while another candidate is left, not even as the backup");
        one = PickInterrupters({lateCand(1, IntKind::Interrupt, 1000), lateCand(2, IntKind::Interrupt, 5000)}, IntDanger::Dangerous, false);
        Check(one.primary == 1 && one.backup == 0, "late members only: the rotation among them as before");
        one = PickInterrupters({lateCand(1, IntKind::Stun, 1000)}, IntDanger::Dangerous, false);
        Check(one.primary == 0, "also a stun of a late member, for a dangerous cast with nobody else");
        one = PickInterrupters({lateCand(1, IntKind::Interrupt, 1000), lateCand(2, IntKind::Interrupt, 5000)}, IntDanger::Minor, false);
        Check(one.primary == 1, "late members count as ready for a minor cast when nobody else is");
        IntCandidate stun = fresh;
        stun.kind = IntKind::Stun;
        one = PickInterrupters({lateCand(1, IntKind::Interrupt, 1000), stun}, IntDanger::Dangerous, false);
        Check(one.primary == 1, "a fresh stun is a candidate that leaves the late interrupt out");
        // a candidate that cannot be picked for this cast is no "other candidate"
        IntCandidate paladin = fresh;
        paladin.kind = IntKind::Stun;
        one = PickInterrupters({lateCand(1, IntKind::Interrupt, 1000), paladin}, IntDanger::Damage, false);
        Check(one.primary == 0, "a damage cast, a late kicker and a fresh stun that is not used for it: the late kicker is named");
        one = PickInterrupters({lateCand(1, IntKind::Interrupt, 1000), paladin}, IntDanger::Minor, false);
        Check(one.primary < 0, "a minor cast with one interrupt ready is still left alone");
        {
            // a dangerous cast: the first kick missed, the same member has its next spell ready, the late member is the backup
            IntCandidate dk = fresh;
            dk.id = 3;
            dk.cast = true;
            one = PickInterrupters({lateCand(1, IntKind::Interrupt, 1000), dk}, IntDanger::Dangerous, false);
            Check(one.primary == 0 || one.primary == 1, "the late member and the member that has cast are both left for the pick");
            Check(PickBackupAfter({lateCand(1, IntKind::Interrupt, 1000), dk}, one, dk.id) == 0,
                  "the member that has cast is no fresh candidate: the late member is the backup");
        }
        Check(IntNamedBlocksStock(true, false) && !IntNamedBlocksStock(true, true) && !IntNamedBlocksStock(false, false),
              "a named member that can act holds the class AI off, one that was passed over does not");
    }
    // the core's aura numbers: 33 is the slow, 31 the speed buff
    Check(kAuraModDecreaseSpeed == 33, "the harmless slow is the core's MOD_DECREASE_SPEED");
}

void TestEvadingUnits()
{
    // the verdict on a unit
    EvadeFacts e;
    Check(JudgeEvade(e) == EvadeVerdict::Fine, "a unit nothing is known against is a target");
    e.evading = true;
    Check(JudgeEvade(e) == EvadeVerdict::Evading, "a unit in evade mode is not");
    e.attacksParty = true;
    Check(JudgeEvade(e) == EvadeVerdict::Fine, "unless it beats a member of the party: that is no business of this rule");
    e.attacksParty = false;
    e.evading = false;
    e.msSinceEvade = 0;
    Check(JudgeEvade(e) == EvadeVerdict::LeftOut, "one that evaded just now is left out");
    e.msSinceEvade = kEvadeLeftOutMs - 1;
    Check(JudgeEvade(e) == EvadeVerdict::LeftOut, "up to the end of the bounded time");
    e.msSinceEvade = kEvadeLeftOutMs;
    Check(JudgeEvade(e) == EvadeVerdict::Fine, "and a target again after it");
    e.msSinceEvade = 5000;
    e.attacksParty = true;
    Check(JudgeEvade(e) == EvadeVerdict::Fine, "one that evaded and now beats a member is not left out either");
    Check(kEvadeLeftOutMs == 60000, "a minute");

    // the leader's own pull
    OwnPullFacts f;
    f.reachYd = 30.0f;
    f.targetYd = 5.0f;
    f.evade = EvadeVerdict::Evading;
    Check(DecideOwnPull(f) == OwnPull::Evading, "a unit that evades is not pulled, however near");
    f.evade = EvadeVerdict::LeftOut;
    Check(DecideOwnPull(f) == OwnPull::LeftOut, "nor one that evaded a moment ago");
    f.evade = EvadeVerdict::Fine;
    Check(DecideOwnPull(f) == OwnPull::Allowed, "any other near unit is");
    f.evade = EvadeVerdict::Evading;
    f.attacksParty = true;
    Check(DecideOwnPull(f) == OwnPull::Allowed, "a unit that beats the party is engaged whatever the evade state says");
    f.attacksParty = false;
    f.targetYd = -1.0f;
    Check(DecideOwnPull(f) == OwnPull::Allowed, "no target, nothing to hold");
    f.targetYd = 80.0f;
    f.talkNpcNear = true;
    Check(DecideOwnPull(f) == OwnPull::Evading, "the evade is the reason named first");
    Check(std::string(ToString(OwnPull::Evading)) == "evading" && std::string(ToString(OwnPull::LeftOut)) == "evaded",
          "the reasons have names for the event");

    // the pull target of the pull controller: the first that does not evade
    Check(FirstNotEvading({EvadeVerdict::Fine, EvadeVerdict::Fine}) == 0, "the first choice stays when it does not evade");
    Check(FirstNotEvading({EvadeVerdict::Evading, EvadeVerdict::Fine}) == 1, "the next of the pack when it evades");
    Check(FirstNotEvading({EvadeVerdict::LeftOut, EvadeVerdict::Fine}) == 0,
          "a unit that evaded a while ago is still the pack's target: the route needs it");
    Check(FirstNotEvading({EvadeVerdict::Evading, EvadeVerdict::Evading}) == -1, "every one evading: the pull waits");
    Check(FirstNotEvading({}) == -1, "none at all: none");

    // the memory
    std::vector<EvadeEntry> book;
    uint32_t const t0 = 1000;
    Check(MsSinceEvade(book, 7, t0) == kEvadeNever && EvadeCount(book, 7) == 0, "nothing known of a unit that never evaded");
    Check(NoteEvade(book, 7, t0, 3), "the first evade of a unit in a fight is reported");
    Check(!NoteEvade(book, 7, t0 + 5000, 3), "the next one in the same fight is not");
    Check(NoteEvade(book, 7, t0 + 10000, 4), "the first one of the next fight is");
    Check(EvadeCount(book, 7) == 3, "all are counted");
    Check(MsSinceEvade(book, 7, t0 + 10000 + 12345) == 12345, "the time since the last one");
    Check(NoteEvade(book, 8, t0 + 10000, 4) && book.size() == 2, "another unit has its own entry");
    NoteEvade(book, 8, t0 + kEvadeForgetMs + 20000, 4);
    Check(book.size() == 1 && book[0].id == 8, "an evade older than the forget time is dropped with the next note");
    book.clear();
    for (uint64_t id = 1; id <= kEvadeBookMax + 5; ++id)
        NoteEvade(book, id, t0 + uint32_t(id), 1);
    Check(book.size() == kEvadeBookMax && MsSinceEvade(book, 1, t0 + 100) == kEvadeNever &&
              MsSinceEvade(book, kEvadeBookMax + 5, t0 + 100) != kEvadeNever,
          "the memory is bounded and loses its oldest entry first");
    book.clear();
    uint32_t const nearWrap = 0xFFFFFF00u;
    NoteEvade(book, 5, nearWrap, 1);
    Check(MsSinceEvade(book, 5, nearWrap + 1000) == 1000, "the clock may wrap around");

    // the leader's loop, as the session sees it: the unit evades on every engage
    {
        std::vector<EvadeEntry> mem;
        uint32_t now = 0;
        int ownPulls = 0, routePulls = 0;
        uint32_t const fightId = 1;
        for (int i = 0; i < 40; ++i, now += 3000)
        {
            EvadeFacts facts;
            facts.msSinceEvade = MsSinceEvade(mem, 9, now);
            OwnPullFacts of;
            of.reachYd = 30.0f;
            of.targetYd = 10.0f;
            of.evade = JudgeEvade(facts);
            if (DecideOwnPull(of) == OwnPull::Allowed)
            {
                ++ownPulls;
                NoteEvade(mem, 9, now, fightId);  // the pull engages it, it evades
            }
            ++routePulls;
        }
        Check(ownPulls == 2 && routePulls == 40,
              "two minutes at a unit that evades every time: two own pulls, a minute apart, the walk goes on in between");
    }

    // the event is no progress
    Check(!LivenessCountsEvent("unit_evaded") && LivenessRepeatEvent("unit_evaded"),
          "the report of an evade does not keep the stall watch quiet");
    Check(!FightCountsEvent("unit_evaded"), "nor the fight's");
    Check(std::string(EvadeReasonName(0)) == "no_hostiles" && std::string(EvadeReasonName(1)) == "boundary" &&
              std::string(EvadeReasonName(2)) == "sequence_break" && std::string(EvadeReasonName(3)) == "no_path" &&
              std::string(EvadeReasonName(4)) == "other" && std::string(EvadeReasonName(200)) == "other",
          "the core's evade reasons have names");
}

void TestLivenessMove()
{
    uint32_t const sec = 1000, minute = 60 * sec;
    // one pass every two seconds with a leader position; the clock as WatchSessionLiveness keeps it
    struct Sim
    {
        LivenessMark mark;
        uint32_t lastEvent = 0;
        bool stalled = false;
        uint32_t stalledAt = 0;
        void Pass(uint32_t now, float x, float y, float z = 0.0f, bool watching = true)
        {
            uint32_t const sinceMove = LivenessSinceMove(mark, watching, x, y, z, now);
            if (!stalled && watching && SessionStalled(now - lastEvent, sinceMove))
            {
                stalled = true;
                stalledAt = now;
            }
        }
    };
    Check(kLivenessMoveYd == 5.0f, "a leader has moved when it left a five yard spot");
    {
        // circling within two yards of a unit's spawn for six minutes (no progress event in between)
        Sim sim;
        for (uint32_t t = 2 * sec; t <= 6 * minute; t += 2 * sec)
            sim.Pass(t, 2.0f * std::cos(float(t) / 1500.0f), 2.0f * std::sin(float(t) / 1500.0f));
        Check(sim.stalled, "a leader that circles in place for six minutes is stalled");
        Check(sim.stalledAt <= 5 * minute + 4 * sec, "and at the limit, not after it");
    }
    {
        // the same circle with a radius of 2 yd around a point 40 yd away: the same
        Sim sim;
        for (uint32_t t = 2 * sec; t <= 6 * minute; t += 2 * sec)
            sim.Pass(t, 40.0f + 2.0f * std::cos(float(t) / 700.0f), -15.0f + 2.0f * std::sin(float(t) / 700.0f));
        Check(sim.stalled, "wherever it circles");
    }
    {
        // walking ten yards in the middle of the wait starts the clock over
        Sim sim;
        for (uint32_t t = 2 * sec; t <= 10 * minute; t += 2 * sec)
        {
            float const x = t < 4 * minute ? 0.0f : 10.0f;
            sim.Pass(t, x + (t % (4 * sec) ? 1.0f : 0.0f), 0.0f);
        }
        Check(sim.stalled && sim.stalledAt >= 4 * minute + 5 * minute && sim.stalledAt <= 9 * minute + 4 * sec,
              "the walk starts the clock over: the stall comes five minutes after it");
    }
    {
        // a leader that keeps walking never stalls, a ten yard walk is movement
        Sim sim;
        for (uint32_t t = 2 * sec; t <= 30 * minute; t += 2 * sec)
            sim.Pass(t, float(t / (2 * sec)) * 5.0f, 0.0f);
        Check(!sim.stalled, "a leader that walks on does not stall");
        LivenessMark m;
        LivenessSinceMove(m, true, 0.0f, 0.0f, 0.0f, 1000);
        Check(LivenessSinceMove(m, true, 10.0f, 0.0f, 0.0f, 3000) == 0, "walking ten yards restarts the clock");
        Check(LivenessSinceMove(m, true, 12.0f, 0.0f, 0.0f, 5000) == 2000, "and two more yards do not");
    }
    {
        // the spot is where the clock was restarted: a slow drift is no movement until it adds up to five yards
        LivenessMark m;
        LivenessSinceMove(m, true, 0.0f, 0.0f, 0.0f, 1000);
        Check(LivenessSinceMove(m, true, 4.9f, 0.0f, 0.0f, 2000) == 1000, "4.9 yd from the spot: still there");
        Check(LivenessSinceMove(m, true, 5.0f, 0.0f, 0.0f, 3000) == 0, "5 yd: moved");
        LivenessMark h;
        LivenessSinceMove(h, true, 0.0f, 0.0f, 0.0f, 1000);
        Check(LivenessSinceMove(h, true, 0.0f, 0.0f, 4.0f, 2000) == 1000 && LivenessSinceMove(h, true, 3.0f, 0.0f, 4.0f, 3000) == 0,
              "height counts as well");
    }
    {
        // nothing watched: the clock is kept at the leader's position, and starts when watching does
        Sim sim;
        for (uint32_t t = 2 * sec; t <= 10 * minute; t += 2 * sec)
            sim.Pass(t, 0.0f, 0.0f, 0.0f, false);
        Check(!sim.stalled, "not watched: no stall");
        LivenessMark m;
        LivenessSinceMove(m, false, 0.0f, 0.0f, 0.0f, 7000);
        Check(LivenessSinceMove(m, true, 0.0f, 0.0f, 0.0f, 9000) == 2000, "watching starts from the last unwatched pass");
        Check(LivenessSinceMove(m, false, 1.0f, 0.0f, 0.0f, 20000) == 0, "an unwatched pass restarts the clock");
    }
    {
        // the clock may wrap around
        LivenessMark m;
        LivenessSinceMove(m, true, 0.0f, 0.0f, 0.0f, 0xFFFFFFF0u);
        Check(LivenessSinceMove(m, true, 1.0f, 0.0f, 0.0f, 0x00000010u) == 0x20u, "the movement clock wraps with the uptime");
    }
}

void TestSkipAfterWipe()
{
    bool const optionalPack = SkipOptionalEligible(DungeonRouteKind::Optional, 4842);
    Check(optionalPack, "an optional row is a fight the route may leave alone");
    Check(!SkipAfterWipe(optionalPack, 0), "no wipe at it: tried");
    Check(!SkipAfterWipe(optionalPack, 1), "one wipe at it: tried again (most are cleared on the next try)");
    Check(SkipAfterWipe(optionalPack, kOptionalWipesToSkip) && kOptionalWipesToSkip == 2,
          "two wipes at it: left alone");
    Check(SkipAfterWipe(optionalPack, 3), "and it stays so");
    // which rows the rule reaches: the fights the route may leave alone, nothing else
    Check(!SkipAfterWipe(SkipOptionalEligible(DungeonRouteKind::Boss, 4421), 5), "a boss is tried again");
    Check(!SkipAfterWipe(SkipOptionalEligible(DungeonRouteKind::Required, 4421), 5), "so is trash the route needs");
    Check(!SkipAfterWipe(SkipOptionalEligible(DungeonRouteKind::Talk, 7607), 5) &&
              !SkipAfterWipe(SkipOptionalEligible(DungeonRouteKind::Door, 146084), 5) &&
              !SkipAfterWipe(SkipOptionalEligible(DungeonRouteKind::Use, 141070), 5),
          "and a talk, a door and a use step");
    Check(!SkipAfterWipe(SkipOptionalEligible(DungeonRouteKind::Optional, kPathAnchorEntry), 5),
          "a path anchor is no fight");
}

    void TestNearZone()
    {
        NearNote n = ParseNearNote("path bridge; near=233/-464/81/70");
        Check(n.kind == NearNoteKind::Zone && n.x == 233.0f && n.y == -464.0f && n.z == 81.0f && n.r == 70.0f,
              "near=233/-464/81/70 -> the zone");
        n = ParseNearNote("near=-213.25/-375.5/50.5/60.5 more");
        Check(n.kind == NearNoteKind::Zone && n.x == -213.25f && n.y == -375.5f && n.r == 60.5f, "decimals and signs");
        n = ParseNearNote("(near=1/2/3/5), x");
        Check(n.kind == NearNoteKind::Zone && n.r == 5.0f, "the token ends at ')' and 5 is the smallest radius");
        n = ParseNearNote("near=1/2/3/300;");
        Check(n.kind == NearNoteKind::Zone && n.r == 300.0f, "the token ends at ';' and 300 is the largest radius");
        Check(ParseNearNote("").kind == NearNoteKind::None, "empty note -> none");
        Check(ParseNearNote("nearby=1/2/3/4").kind == NearNoteKind::None, "a word ending in near= is no token");
        Check(ParseNearNote("linear=1/2/3/40").kind == NearNoteKind::None, "a longer word is no token");
        Check(ParseNearNote("near=1/2/3").kind == NearNoteKind::Malformed, "three numbers -> malformed");
        Check(ParseNearNote("near=1/2/3/").kind == NearNoteKind::Malformed, "an empty radius -> malformed");
        Check(ParseNearNote("near=1/2/3/4/5").kind == NearNoteKind::Malformed, "five numbers -> malformed");
        Check(ParseNearNote("near=1,2,3,4").kind == NearNoteKind::Malformed, "commas -> malformed");
        Check(ParseNearNote("near=1/2/3/4.9").kind == NearNoteKind::Malformed, "a radius below 5 -> malformed");
        Check(ParseNearNote("near=1/2/3/301").kind == NearNoteKind::Malformed, "a radius above 300 -> malformed");
        Check(ParseNearNote("near=1/2/3/40x").kind == NearNoteKind::Malformed, "a trailing letter -> malformed");

        // a row without a zone is always walked; one with a zone from inside it or once begun
        Check(AnchorNeeded(false, 9999.0f, 0.0f, false), "no zone: needed");
        Check(AnchorNeeded(true, 69.9f, 70.0f, false), "inside the zone: needed");
        Check(AnchorNeeded(true, 70.0f, 70.0f, false), "on the zone's edge: needed");
        Check(!AnchorNeeded(true, 70.1f, 70.0f, false), "outside the zone: passed");
        Check(AnchorNeeded(true, 400.0f, 70.0f, true), "the walk has begun: needed wherever the leader is");
    }

    void TestStandSpot()
    {
        // the token: three numbers with slashes, anywhere in the note
        StandNote n = ParseStandNote("waves; stand=-379/-761/28.5");
        Check(n.kind == StandNoteKind::Spot && n.x == -379.0f && n.y == -761.0f && n.z == 28.5f,
              "stand=-379/-761/28.5 -> the spot");
        n = ParseStandNote("stand=10.25/-3/0.5");
        Check(n.kind == StandNoteKind::Spot && n.x == 10.25f && n.y == -3.0f && n.z == 0.5f, "decimals and signs");
        n = ParseStandNote("pops out (stand=1/2/3), encounter=-");
        Check(n.kind == StandNoteKind::Spot && n.x == 1.0f && n.y == 2.0f && n.z == 3.0f, "the token ends at ')'");
        n = ParseStandNote("stand=1/2/3; confirm=state");
        Check(n.kind == StandNoteKind::Spot && n.z == 3.0f, "the token ends at ';'");
        n = ParseStandNote("stand=1/2/3 and more");
        Check(n.kind == StandNoteKind::Spot, "the token ends at a space");
        n = ParseStandNote("stand=-12.5/-0.5/100");
        Check(n.kind == StandNoteKind::Spot && n.x == -12.5f && n.y == -0.5f && n.z == 100.0f, "negative decimals, integer z");

        // no token, a word that only ends in it, or anything that is not three plain numbers: no spot
        Check(ParseStandNote("").kind == StandNoteKind::None, "empty note -> none");
        Check(ParseStandNote("waves").kind == StandNoteKind::None, "no token -> none");
        Check(ParseStandNote("outstand=1/2/3").kind == StandNoteKind::None, "a word ending in stand= is no token");
        Check(ParseStandNote("stand=1/2").kind == StandNoteKind::Malformed, "two numbers -> malformed");
        Check(ParseStandNote("stand=1/2/").kind == StandNoteKind::Malformed, "an empty third number -> malformed");
        Check(ParseStandNote("stand=1/2/3/4").kind == StandNoteKind::Malformed, "four numbers -> malformed");
        Check(ParseStandNote("stand=a/b/c").kind == StandNoteKind::Malformed, "letters -> malformed");
        Check(ParseStandNote("stand=1,2,3").kind == StandNoteKind::Malformed, "commas -> malformed");
        Check(ParseStandNote("stand=1/2/3x").kind == StandNoteKind::Malformed, "trailing letters -> malformed");
        Check(ParseStandNote("stand=").kind == StandNoteKind::Malformed, "stand= alone -> malformed");
        Check(ParseStandNote("stand=-/2/3").kind == StandNoteKind::Malformed, "a bare minus -> malformed");
        Check(ParseStandNote("stand=5./2/3").kind == StandNoteKind::Malformed, "a point without decimals -> malformed");
        Check(ParseStandNote("stand=.5/2/3").kind == StandNoteKind::Malformed, "no whole part -> malformed");
        Check(ParseStandNote("stand=12345678/2/3").kind == StandNoteKind::Malformed, "an eight-digit number -> malformed");
        Check(ParseStandNote("stand=1/2/3a; stand=4/5/6").kind == StandNoteKind::Malformed,
              "the first token counts: a malformed one is not rescued by a later one");

        // where a spot may be
        Check(CheckStandPlacement(-379, -761, 28.5f, -379.3f, -737.7f, 27.3f) == StandPlacement::Ok, "23 yd away on the floor -> ok");
        Check(CheckStandPlacement(-379, -690, 27.3f, -379.3f, -737.7f, 27.3f) == StandPlacement::Ok, "47 yd away -> ok (a pull range up to 60)");
        Check(CheckStandPlacement(-379, -800, 27.3f, -379.3f, -737.7f, 27.3f) == StandPlacement::FarFromRow, "62 yd away -> far from the row");
        Check(CheckStandPlacement(-379, -761, 60.0f, -379.3f, -737.7f, 27.3f) == StandPlacement::OtherFloor, "33 yd higher -> other floor");
        Check(CheckStandPlacement(-379, -761, 43.0f, -379.3f, -737.7f, 27.3f) == StandPlacement::OtherFloor, "15.7 yd higher -> another floor");
        Check(CheckStandPlacement(-379, -761, 41.0f, -379.3f, -737.7f, 27.3f) == StandPlacement::Ok, "13.7 yd higher -> the same floor (a ramp)");
        Check(CheckStandPlacement(20000, 0, 0, 0, 0, 0) == StandPlacement::OutOfWorld, "beyond the world's edge");
        Check(CheckStandPlacement(0, -17100, 0, 0, 0, 0) == StandPlacement::OutOfWorld, "beyond the world's edge, y");

        // arrival is tighter than ArriveDistance, never looser
        Check(StandArriveYd(8.0f) == 3.0f, "ArriveDistance 8 -> the leader must be within 3 yd of the spot");
        Check(StandArriveYd(2.0f) == 2.0f, "ArriveDistance 2 stays 2");
        Check(StandReached(false, 99.0f, 8.0f), "a row without a spot has no reach condition");
        Check(StandOpensOther(true, true, false, false, true), "at the spot, the first target out of reach, another unit of the row in it: that one opens");
        Check(!StandOpensOther(true, true, false, true, true), "not while the first target is in reach");
        Check(!StandOpensOther(true, false, false, false, true), "not on the way to the spot");
        Check(!StandOpensOther(true, true, true, false, true), "not in a fight");
        Check(!StandOpensOther(true, true, false, false, false), "not with nobody in reach: the patrol is waited for");
        Check(!StandOpensOther(false, true, false, false, true), "a row without a spot is walked up to");
        Check(StandReached(true, 2.9f, 8.0f) && StandReached(true, 3.0f, 8.0f), "within 3 yd -> reached");
        Check(!StandReached(true, 3.1f, 8.0f) && !StandReached(true, 7.0f, 8.0f), "farther than 3 yd -> not reached, though within ArriveDistance");

        // attackable: any of the three flags protects the unit
        Check(BossAttackable(false, false, false), "no flag -> attackable");
        Check(!BossAttackable(true, false, false), "NON_ATTACKABLE -> not attackable");
        Check(!BossAttackable(false, true, false), "NOT_SELECTABLE -> not attackable");
        Check(!BossAttackable(false, false, true), "IMMUNE_TO_PC -> not attackable");
        Check(!BossAttackable(true, true, false), "Novos's phase one (both flags) -> not attackable");

        // the party waits only for a unit it sees and cannot attack, and only with a spot
        Check(StandHoldsParty(true, true, false), "spot, unit seen, not attackable -> hold");
        Check(!StandHoldsParty(true, true, true), "attackable -> no hold: a normal fight");
        Check(!StandHoldsParty(true, false, false), "unit not seen -> no hold");
        Check(!StandHoldsParty(false, true, false), "no spot -> no hold: nothing changes for other rows");
        // a scripted boss that feigns death holds the pull, for a bounded time, on a clock of its own
        {
            ScriptHold h;
            Check(ScriptHoldPass(h, true, 1000) && h.since == 1000, "scripted boss unattackable: held, the clock starts");
            Check(ScriptHoldPass(h, true, 1000 + kScriptHoldMaxMs - 1) && !h.spent, "held just before the bound");
            Check(!ScriptHoldPass(h, true, 1000 + kScriptHoldMaxMs) && h.spent, "at the bound the pull goes the old way");
            // cycling through other pull states (their own clocks restart) does not start it again
            bool again = false;
            for (uint32_t t = 1000 + kScriptHoldMaxMs; t < 1000 + 5 * kScriptHoldMaxMs; t += 2000)
                again = again || ScriptHoldPass(h, true, t);
            Check(!again, "once spent it stays off while the condition holds");
            Check(!ScriptHoldPass(h, false, 2000000) && h.since == 0 && !h.spent, "the condition false once: the clock is cleared");
            Check(ScriptHoldPass(h, true, 2002000) && h.since == 2002000, "and it can hold again, with a new bound");
            ScriptHold w;
            Check(ScriptHoldPass(w, true, 4294967000u) && !ScriptHoldPass(w, true, 4294967000u + kScriptHoldMaxMs),
                  "the bound holds over the wrap of the tick");
            ScriptHold z;
            Check(ScriptHoldPass(z, true, 0) && z.since == 1, "tick 0 is not read as a clock that is not running");
        }
        {
            // the held pull stays in Approaching (no Marking, no order, no establishing timeout) and goes on when
            // the boss can be attacked or the hold is over
            PullPolicy pol;
            PullFacts pf;
            pf.pullablePack = true;
            pf.packAlive = true;
            pf.inPullRange = true;
            pf.partyReady = true;
            pf.current = PullState::Approaching;
            pf.targetHeld = true;
            Check(DecidePull(pf, pol) == PullState::Approaching, "held: stays approaching");
            pf.current = PullState::Marking;
            Check(DecidePull(pf, pol) == PullState::Approaching, "held in marking: back to approaching");
            pf.targetHeld = false;
            pf.current = PullState::Approaching;
            Check(DecidePull(pf, pol) == PullState::Marking, "the hold over: the pull goes on");
        }

        // the spot is the fight's anchor when the fight began at it and the unit is within the leash of it
        Check(StandHoldsFight(true, 1.0f, 22.3f, 25.0f), "pull from the spot, unit 22 yd away, boss leash 25 -> the spot holds the fight");
        Check(StandHoldsFight(true, 1.0f, 22.3f, 30.0f), "combat leash 30 -> the spot holds the fight");
        Check(!StandHoldsFight(true, 1.0f, 26.0f, 25.0f), "unit 26 yd away, leash 25 -> out of reach: the fight's own anchor");
        Check(!StandHoldsFight(true, 40.0f, 5.0f, 25.0f), "the fight began 40 yd from the spot -> not held there");
        Check(StandHoldsFight(true, 1.0f, -1.0f, 25.0f), "unit not seen -> nothing contradicts the spot");
        Check(!StandHoldsFight(false, 0.0f, 0.0f, 25.0f), "no spot -> never");

        // the pull: a unit that cannot be attacked is waited for, not pulled again
        PullFacts f;
        f.current = PullState::Approaching;
        f.pullablePack = true;
        f.packAlive = true;
        f.inPullRange = true;
        f.partyReady = true;
        PullPolicy const policy;
        Check(DecidePull(f, policy) == PullState::Marking, "baseline: in range, ready -> marking");
        f.targetHeld = true;
        Check(DecidePull(f, policy) == PullState::Approaching, "unit not attackable -> no pull, the leader waits");
        f.current = PullState::Marking;
        Check(DecidePull(f, policy) == PullState::Approaching, "a marking that sees the unit turn untargetable stops");
        f.current = PullState::Established;
        f.leaderInCombat = true;
        f.packEngaged = true;
        Check(DecidePull(f, policy) == PullState::Established, "in the fight with it: still established");
        f.leaderInCombat = false;
        f.packEngaged = false;
        f.packAlive = false;
        f.targetHeld = true;
        Check(DecidePull(f, policy) == PullState::None, "the unit gone: the hold does not keep the pull alive");

        // a lull in the held phase is no reset of the pack: the unit is engaged but nobody can hurt it
        Check(PackFightCounts(true, false), "the pack engaged, its unit attackable -> a fight of the pack");
        Check(!PackFightCounts(true, true), "the pack engaged, its unit held (Novos's first phase) -> not counted");
        Check(!PackFightCounts(false, false) && !PackFightCounts(false, true), "the pack not engaged -> never counted");
        {
            // three held lulls in a row: Established -> Approaching each time, no reset counted
            PullFacts g;
            g.pullablePack = true;
            g.packAlive = true;
            g.targetHeld = true;
            g.packEngaged = true;
            uint8_t resets = 0;
            bool fought = false;
            for (int lull = 0; lull < 3; ++lull)
            {
                g.current = PullState::Established;
                g.leaderInCombat = true;
                if (PackFightCounts(g.packEngaged, g.targetHeld))
                    fought = true;
                g.leaderInCombat = false;  // the lull: the stale combat flag is dropped after kStaleCombatMs
                PullState const next = DecidePull(g, policy);
                if (next == PullState::Approaching && fought)
                {
                    fought = false;
                    ++resets;
                }
            }
            Check(resets == 0, "three held lulls count no pack reset (kMaxPackResets 3 is never reached)");
            // the same lulls with the unit attackable are resets: a boss that evades is still caught
            g.targetHeld = false;
            g.inPullRange = true;
            for (int lull = 0; lull < 3; ++lull)
            {
                g.current = PullState::Established;
                g.leaderInCombat = true;
                if (PackFightCounts(g.packEngaged, g.targetHeld))
                    fought = true;
                g.leaderInCombat = false;
                if (DecidePull(g, policy) == PullState::Approaching && fought)
                {
                    fought = false;
                    ++resets;
                }
            }
            Check(resets == 3, "the same lulls with the unit attackable count as resets");
        }

        // the hold at the spot is bounded: time with no pull under way, a fight starts it over
        Check(kStandIdleMaxMs == 240000, "the hold is bounded at 4 minutes");
        Check(StandPullIdle(PullState::None) && StandPullIdle(PullState::Approaching) && StandPullIdle(PullState::Failed),
              "no pull, approaching, failed -> nothing under way at the spot");
        Check(!StandPullIdle(PullState::Marking) && !StandPullIdle(PullState::WaitingParty) &&
                  !StandPullIdle(PullState::WaitingPatrol) && !StandPullIdle(PullState::Initiating) &&
                  !StandPullIdle(PullState::Establishing) && !StandPullIdle(PullState::Established),
              "a pull under way (waits, marking, initiating, a fight) has its own bounds, not this one");
        Check(AdvanceStandIdle(0, 1000, true) == 1000 && AdvanceStandIdle(1000, 1000, true) == 2000, "idle time adds up");
        Check(AdvanceStandIdle(5000, 14999, true) == 19999, "a tick gap just under 15 s still counts");
        Check(AdvanceStandIdle(5000, 15000, true) == 0, "a gap of 15 s (a fight in between) starts it over");
        Check(AdvanceStandIdle(5000, 1000, false) == 0, "a pull under way starts it over");
        Check(!StandIdleExpired(kStandIdleMaxMs - 1) && StandIdleExpired(kStandIdleMaxMs), "expires at the bound");
        Check(StandIdleLimit(true, true, true, false) == kStandIdleStillMs, "a unit that stands still out of reach never comes");
        Check(StandUnitStays(true, false, 0.f, false) && !StandUnitStays(true, false, 0.f, true), "standing, or pushed on its way");
        Check(StandUnitStays(false, true, 3.f, true) && !StandUnitStays(false, true, 15.f, false), "a stroll round the spawn, a wide one");
        Check(!StandUnitStays(false, false, 0.f, false), "a patrol at rest walks on");
        Check(StandIdleLimit(true, true, false, false) == kStandIdleMaxMs, "a patrol comes back");
        Check(StandIdleLimit(true, false, true, false) == kStandIdleMaxMs, "a unit that cannot be attacked yet is waited for");
        Check(StandIdleLimit(true, true, true, true) == kStandIdleMaxMs, "a unit in reach is pulled");
        Check(StandIdleLimit(false, true, true, false) == kStandIdleMaxMs, "a row the run needs is not given up early");
        Check(StandIdleExpired(kStandIdleStillMs, kStandIdleStillMs) && !StandIdleExpired(kStandIdleStillMs), "the limit asked for counts");
        Check(kStandIdleStillMs > kStandOpenOtherMs, "another unit of the row opens first");
        {
            // a leader that holds with the unit out of sight: 1 s ticks for 4 minutes
            uint32_t idle = 0;
            uint32_t ticks = 0;
            while (!StandIdleExpired(idle) && ticks < 1000)
            {
                idle = AdvanceStandIdle(idle, 1000, StandPullIdle(PullState::Approaching));
                ++ticks;
            }
            Check(ticks == 240, "a hold that never gets a pull expires after 240 one-second ticks");
            // Novos's waves: a fight (gap of 25 s) every 30 s never lets it expire
            idle = 0;
            for (int i = 0; i < 1000; ++i)
                idle = AdvanceStandIdle(idle, i % 2 ? 25000 : 5000, true);
            Check(!StandIdleExpired(idle), "a hold with a fight every half minute never expires");
        }
    }

    void TestBossState()
    {
        // the note's encounter token
        Check(ParseEncounterNote("").kind == EncounterNoteKind::Derive, "no note -> derive from the row's entry");
        Check(ParseEncounterNote("upper walkway").kind == EncounterNoteKind::Derive, "a plain note -> derive");
        EncounterNote const credit = ParseEncounterNote("Sneed pops out (encounter=643)");
        Check(credit.kind == EncounterNoteKind::Entry && credit.entry == 643, "encounter=<entry> names the credit entry");
        Check(ParseEncounterNote("encounter=-").kind == EncounterNoteKind::Disabled, "encounter=- disables the row");
        Check(ParseEncounterNote("clear first; encounter=- (no credit)").kind == EncounterNoteKind::Disabled,
              "encounter=- inside a note");
        Check(ParseEncounterNote("encounter=").kind == EncounterNoteKind::Disabled, "empty token disables");
        Check(ParseEncounterNote("encounter=abc").kind == EncounterNoteKind::Disabled, "non-numeric token disables");
        Check(ParseEncounterNote("encounter=0").kind == EncounterNoteKind::Disabled, "entry 0 disables");
        Check(ParseEncounterNote("encounter=99999999999").kind == EncounterNoteKind::Disabled, "overlong number disables");
        Check(ParseEncounterNote("encounter=3977 and more").entry == 3977, "text after the number is ignored");
        Check(ParseEncounterNote("encounter=643)").entry == 643 && ParseEncounterNote("a; encounter=643, b").entry == 643,
              "a closing bracket, comma or semicolon ends the number");
        Check(ParseEncounterNote("encounter=64a").kind == EncounterNoteKind::Disabled &&
                  ParseEncounterNote("encounter=643x").kind == EncounterNoteKind::Disabled,
              "letters after the number disable");
        Check(EncounterCreditEntry(ParseEncounterNote(""), 646) == 646, "derived: the row's own entry");
        Check(EncounterCreditEntry(ParseEncounterNote("encounter=643"), 642) == 643, "override: the note's entry");
        Check(EncounterCreditEntry(ParseEncounterNote("encounter=-"), 7274) == 0, "disabled: no credit entry");

        // the mask
        Check(EncounterDone(0x8u, 3) && !EncounterDone(0x8u, 2) && !EncounterDone(0x8u, 4), "one bit of the mask");
        Check(EncounterDone(0x80000000u, 31), "the top bit");
        Check(!EncounterDone(0xFFFFFFFFu, kNoEncounterBit) && !EncounterDone(0xFFFFFFFFu, 32) && !EncounterDone(0xFFFFFFFFu, 200),
              "no bit and bits beyond the mask are never done");

        // the verdict
        auto facts = [](int bit, uint32_t mask, uint32_t aliveSeen, bool aliveInMap)
        {
            BossStateFacts f;
            f.encounterBit = bit;
            f.completedMask = mask;
            f.aliveSeen = aliveSeen;
            f.aliveInMap = aliveInMap;
            return f;
        };
        Check(DecideBossState(facts(kNoEncounterBit, 0xFFFFFFFFu, 0, false)) == BossStateVerdict::Unmapped,
              "a row without an encounter is unmapped, whatever the mask says");
        Check(DecideBossState(facts(3, 0, 0, false)) == BossStateVerdict::NotDone, "an empty mask: not done");
        Check(DecideBossState(facts(3, 0xFFFFFFF7u, 0, false)) == BossStateVerdict::NotDone,
              "every other encounter done, this one not: not done");
        Check(DecideBossState(facts(3, 0x8u, 0, false)) == BossStateVerdict::Done, "credited, nothing alive: done");
        Check(DecideBossState(facts(3, 0x8u, 1, false)) == BossStateVerdict::Conflict, "credited, one seen alive: conflict");
        Check(DecideBossState(facts(3, 0x8u, 0, true)) == BossStateVerdict::Conflict,
              "credited, one alive at a static spawn: conflict");
        Check(DecideBossState(facts(3, 0, 2, true)) == BossStateVerdict::NotDone, "alive and not credited: not done");
        bool freshNeverDone = true;
        for (int bit = 0; bit < kEncounterBits; ++bit)
            freshNeverDone = freshNeverDone && DecideBossState(facts(bit, 0, 0, false)) == BossStateVerdict::NotDone;
        Check(freshNeverDone, "a fresh instance (empty mask) never settles a boss");

        // only a done verdict settles a step
        Check(BossStateClears(BossStateVerdict::Done), "done settles the step");
        Check(!BossStateClears(BossStateVerdict::Conflict) && !BossStateClears(BossStateVerdict::NotDone) &&
                  !BossStateClears(BossStateVerdict::Unmapped),
              "conflict, not done and unmapped never settle it");

        // a boss that is alive again is fought: only a conflict takes a remembered kill back
        Check(BossStateUnmarks(BossStateVerdict::Conflict), "conflict takes the remembered kill back");
        Check(!BossStateUnmarks(BossStateVerdict::Done) && !BossStateUnmarks(BossStateVerdict::NotDone) &&
                  !BossStateUnmarks(BossStateVerdict::Unmapped),
              "done, not done and unmapped never take a kill back");
        Check(BossStateClears(DecideBossState(facts(3, 0x8u, 0, false))) &&
                  BossStateUnmarks(DecideBossState(facts(3, 0x8u, 0, true))) &&
                  !BossStateClears(DecideBossState(facts(3, 0x8u, 0, true))),
              "one boss, credited: nothing alive settles it, a respawn unsettles it and is never settled");

        // never under a fight
        Check(BossStateSyncAllowed(false, false), "no fight: the mask is read");
        Check(!BossStateSyncAllowed(true, false) && !BossStateSyncAllowed(false, true), "a fight or a combat flag: not read");

        // telemetry on change
        Check(BossStateChanged(0, BossStateVerdict::NotDone), "nothing written yet: write");
        Check(!BossStateChanged(BossStateTold(BossStateVerdict::NotDone), BossStateVerdict::NotDone), "same verdict: no line");
        Check(BossStateChanged(BossStateTold(BossStateVerdict::NotDone), BossStateVerdict::Done), "a new verdict: write");
        Check(BossStateChanged(BossStateTold(BossStateVerdict::Done), BossStateVerdict::Conflict), "done to conflict: write");
        Check(std::string(ToString(BossStateVerdict::Conflict)) == "conflict" &&
                  std::string(ToString(BossStateVerdict::NotDone)) == "not_done",
              "verdict names");
    }

    void TestAvoidAoeStrategy()
    {
        // the switch: the module's and the server's
        Check(SessionKeepsAvoidAoe(true, true), "both on: the session keeps avoid aoe");
        Check(!SessionKeepsAvoidAoe(false, true), "the module's switch off: the bot's own set is left alone");
        Check(!SessionKeepsAvoidAoe(true, false), "Playerbots.AutoAvoidAoe = 0 is the server owner's choice");

        // the lists
        Check(WithAvoidAoe(FollowerCombatStrategies(), false).size() == FollowerCombatStrategies().size() &&
                  WithAvoidAoe(LeaderCombatStrategies(), false).size() == LeaderCombatStrategies().size(),
              "off: the owned lists are as they were");
        Check(StrategyAll(WithAvoidAoe(FollowerCombatStrategies(), true)) == "+cc,+avoid aoe", "follower combat set with avoid aoe");
        Check(StrategyAll(WithAvoidAoe(LeaderCombatStrategies(), true)) == "+dungeon lead,+cc,+mark rti,+avoid aoe",
              "leader combat set with avoid aoe");
        Check(StrategyAll(FollowerCombatStrategies()) == "+cc" && StrategyAll(LeaderCombatStrategies()) == "+dungeon lead,+cc,+mark rti",
              "the base lists never carry it (the orphan sweep takes off only what a session adds on its own)");

        // a bot without a real-player master has none: the guard pass adds just that
        auto hasSet = [](std::vector<std::string> names)
        { return [names](char const* n) { return std::find(names.begin(), names.end(), n) != names.end(); }; };
        auto canCreate = [](char const*) { return true; };
        std::vector<OwnedStrategy> const follower = AvailableStrategies(WithAvoidAoe(FollowerCombatStrategies(), true), canCreate);
        Check(StrategyDelta(follower, hasSet({"cc"})) == "+avoid aoe", "a follower with cc only gets avoid aoe added");
        Check(StrategyDelta(follower, hasSet({"cc", "avoid aoe"})).empty(), "a bot that has it is not touched");
        Check(StrategyDelta(follower, hasSet({"avoid aoe"})) == "+cc", "a lost cc is repaired, avoid aoe stays");
        auto cannotCreate = [](char const* n) { return std::string(n) != "avoid aoe"; };
        Check(StrategyDelta(AvailableStrategies(WithAvoidAoe(FollowerCombatStrategies(), true), cannotCreate), hasSet({"cc"})).empty(),
              "a context that cannot create it is not asked for it on every pass");
    }

namespace
{
    void TestTeamRows()
    {
        // The Nexus, heroic: the Commander is Stoutbeard for a Horde party and Kolurg for an Alliance one
        TeamNoteKind const stoutbeard = ParseTeamNote("heroic only; stand=404/173.8/-34.9; team=horde");
        TeamNoteKind const kolurg = ParseTeamNote("team=alliance; stand=404/173.8/-34.9");
        Check(stoutbeard == TeamNoteKind::Horde && kolurg == TeamNoteKind::Alliance, "team= names the faction, anywhere in the note");
        Check(!RowAbsentForTeam(stoutbeard, false) && RowAbsentForTeam(stoutbeard, true),
              "the Horde row is passed by an Alliance party only");
        Check(RowAbsentForTeam(kolurg, false) && !RowAbsentForTeam(kolurg, true), "the Alliance row is passed by a Horde party only");
        Check(!RowAbsentForTeam(TeamNoteKind::None, true) && !RowAbsentForTeam(TeamNoteKind::None, false),
              "a row without the token is passed by no party");
        Check(!RowAbsentForTeam(TeamNoteKind::Malformed, true) && !RowAbsentForTeam(TeamNoteKind::Malformed, false),
              "a malformed token passes nothing");
        Check(ParseTeamNote("(team=horde), x") == TeamNoteKind::Horde, "the token ends at ')'");
        Check(ParseTeamNote("team=alliance, x") == TeamNoteKind::Alliance, "the token ends at a comma");
        Check(ParseTeamNote("") == TeamNoteKind::None && ParseTeamNote("an Alliance party") == TeamNoteKind::None, "no token -> none");
        Check(ParseTeamNote("steam=horde") == TeamNoteKind::None, "a word ending in team= is no token");
        for (char const* bad : {"team=", "team=Horde", "team=hordes", "team=horde1", "team=both", "team=alliance_"})
            Check(ParseTeamNote(bad) == TeamNoteKind::Malformed, "another value -> malformed");
        Check(ParseTeamNote("steam=x; team=horde") == TeamNoteKind::Horde, "a later real token is found past a lookalike");

        // a pack's lock to creatures that are gone (their group was respawned as new objects)
        Check(PackLockStale(3, 0, false, kPackLockGoneMs), "locked to three creatures, none in the world for the wait, no fight: stale");
        Check(!PackLockStale(3, 0, false, kPackLockGoneMs - 1), "gone for less than the wait (the respawn gap): not stale yet");
        Check(!PackLockStale(3, 0, false, 0), "the first tick of the gap: not stale");
        Check(!PackLockStale(3, 1, false, kPackLockGoneMs), "one of them is still in the world (a corpse counts): not stale");
        Check(!PackLockStale(3, 0, true, kPackLockGoneMs), "a fight is under way: the lock stays");
        Check(!PackLockStale(0, 0, false, kPackLockGoneMs), "no lock, nothing to let go");
        {
            // the gap clock: a respawn that comes back inside the wait never releases the lock
            GapClock c;
            Check(ObserveGapClock(c, 1000) == 0 && ObserveGapClock(c, 4000) == 3000, "the gone clock runs across ticks");
            Check(!PackLockStale(3, 0, false, ObserveGapClock(c, 4000 + 4000)), "7 s of gap: the lock stays");
            c = GapClock();  // a locked creature (or a fight) came back: the clock starts over
            Check(ObserveGapClock(c, 20000) == 0, "after a reset the wait starts over");
        }
    }

    void TestBringSpot()
    {
        // a pack that stands awake with its aggro reaching the spot and a line of sight to it
        BringSpotUnit awake;
        awake.alive = true;
        awake.hostile = true;
        awake.lineOfSight = true;
        awake.dist = 18.0f;
        awake.attackDist = 20.0f;
        Check(BringSpotDanger(awake), "awake, aggro reaches the spot, line of sight: a danger");
        BringSpotUnit u = awake;
        u.attackDist = 17.0f;
        Check(!BringSpotDanger(u), "its aggro distance does not reach the spot: no danger, however near");
        u = awake;
        u.dist = 25.0f;
        u.attackDist = 20.0f;
        Check(!BringSpotDanger(u), "a pack 25 yd off whose aggro stops at 20: no danger");
        u = awake;
        u.lineOfSight = false;
        Check(!BringSpotDanger(u), "no line of sight to the spot: no danger");
        u = awake;
        u.asleep = true;
        u.lineOfSight = false;
        Check(!BringSpotDanger(u), "asleep at 18 yd: no danger");
        u.dist = kBringSpotSleepYd;
        Check(BringSpotDanger(u), "asleep right next to the spot: a danger");
        u = awake;
        u.fightsParty = true;
        Check(!BringSpotDanger(u), "an enemy that fights the party is the normal case: the member is wanted there");
        u = awake;
        u.alive = false;
        Check(!BringSpotDanger(u), "a corpse is no danger");
        u = awake;
        u.hostile = false;
        Check(!BringSpotDanger(u), "a pet, a critter or a unit the member cannot attack is no danger");
        u = awake;
        u.heightDiff = kEnemyFloorYd + 1.0f;
        Check(!BringSpotDanger(u), "on another floor: it does not aggro");
        u = awake;
        u.attackDist = 60.0f;
        u.dist = kBringSpotScanYd + 1.0f;
        Check(!BringSpotDanger(u), "beyond the widest distance looked at");

        BringSpotUnit fight;
        fight.alive = true;
        fight.hostile = true;
        fight.inCombat = true;
        fight.dist = 28.0f;
        Check(BringSpotDanger(fight), "in a fight (with something else) within 30 yd of the spot: a danger, aggro or not");
        fight.dist = kBringSpotCombatYd + 1.0f;
        Check(!BringSpotDanger(fight), "in a fight farther than that: no danger");
        fight.dist = 10.0f;
        fight.fightsParty = true;
        Check(!BringSpotDanger(fight), "in a fight with the party: the normal case");

        Check(DecideBringSpot(false, 0, 0, 60000) == BringSpotVerdict::Bring, "no enemy near: bring at once");
        Check(DecideBringSpot(false, 2, 0, 60000) == BringSpotVerdict::Hold, "an awake group by the spot: hold");
        Check(DecideBringSpot(false, 2, kBringSpotWaitMaxMs - 1, 60000) == BringSpotVerdict::Hold, "held almost the limit: still hold");
        Check(DecideBringSpot(false, 2, kBringSpotWaitMaxMs, 60000) == BringSpotVerdict::Bring, "held the limit: bring as before");
        Check(DecideBringSpot(true, 2, 0, 60000) == BringSpotVerdict::Bring, "the party fights: bring, the member is wanted");

        GapClock h;
        Check(ObserveGapClock(h, 1000) == 0, "the first tick of a wait: 0 ms");
        Check(ObserveGapClock(h, 3000) == 2000 && ObserveGapClock(h, 7000) == 6000, "the clock runs across ticks");
        Check(ObserveGapClock(h, 7000 + kGapClockMs + 1) == 0, "a gap ends the wait: a new one starts at 0");
        GapClock fresh;
        Check(ObserveGapClock(fresh, 0) == 0 && ObserveGapClock(fresh, 4000) > 0, "a clock reading of 0 is no wait mark");

        Check(AbortWaitsForEscalation(true, false), "an abort before any escalation: the escalation is tried once first");
        Check(!AbortWaitsForEscalation(true, true), "an abort while the step is Escalate (a hold keeps it): the abort stands");
        Check(!AbortWaitsForEscalation(false, false), "no abort decided: nothing to turn");

        // the abort and the hold: the hold uses only the time before the abort
        RecoveryPolicy pol;  // 60 s act, 60 s escalate, episode cap 240 s
        Check(MsBeforeAbort(false, 0, 0, pol) == 120000, "a fresh recovery: the whole reason window is left");
        Check(MsBeforeAbort(false, 100000, 100000, pol) == 20000, "100 s into the reason: 20 s left");
        Check(MsBeforeAbort(false, 10000, 235000, pol) == 5000, "the episode cap is nearer than the reason window");
        Check(MsBeforeAbort(false, 130000, 130000, pol) == 0, "past the window: nothing left");
        Check(MsBeforeAbort(true, 0, 0, pol) == 0, "an abort that is due: nothing left, whatever the clocks say");
        Check(DecideBringSpot(false, 2, 0, 20000) == BringSpotVerdict::Hold, "20 s before the abort: the hold may run");
        Check(DecideBringSpot(false, 2, 0, kBringAbortMarginMs + 1) == BringSpotVerdict::Hold, "just outside the margin: hold");
        Check(DecideBringSpot(false, 2, 0, kBringAbortMarginMs) == BringSpotVerdict::Bring, "at the margin: bring before the abort");
        {
            // the clock ran on through a fight: the abort is decided with the escalation never tried (step Act)
            bool const turned = AbortWaitsForEscalation(true, false);
            Check(turned, "the abort is turned into the escalation");
            Check(DecideBringSpot(false, 3, 0, MsBeforeAbort(turned, 130000, 130000, pol)) == BringSpotVerdict::Bring,
                  "an abort turned into the escalation with an enemy at the spot: bring at once, the hold does not stand in the way");
            // the hold ran to the end of the window with the step kept at Escalate: the abort stands, and the bring
            // came before it (the margin before the end)
            bool const kept = AbortWaitsForEscalation(true, true);
            Check(!kept, "the step is Escalate already: the abort stands");
            Check(DecideBringSpot(false, 3, 20000, MsBeforeAbort(kept, 115000, 115000, pol)) == BringSpotVerdict::Bring,
                  "5 s before the end of the window a hold has brought the member already");
        }

        // the hold keeps the escalation step: it asks again on every tick of an open hold, and not otherwise
        GapClock hold;
        Check(!GapClockOpen(hold, 5000), "no hold: not open");
        Check(!EscalationTicks(false, GapClockOpen(hold, 5000)), "a step already escalated, no hold: nothing to do");
        Check(EscalationTicks(true, false), "the tick the recovery enters the step: runs");
        ObserveGapClock(hold, 5000);
        Check(EscalationTicks(false, GapClockOpen(hold, 7000)), "an open hold asks again without a new step");
        Check(!EscalationTicks(false, GapClockOpen(hold, 5000 + kGapClockMs + 1)), "a hold that was not asked for a while is closed");
    }

    void TestKillFirst()
    {
        // the token: entries separated by slashes, anywhere in the note
        FirstNote n = ParseFirstNote("Anomalus; first=26918");
        Check(n.kind == FirstNoteKind::List && n.entries.size() == 1 && n.entries[0] == 26918, "first=26918 -> one entry");
        n = ParseFirstNote("first=26918/7/4000000000; encounter=-");
        Check(n.kind == FirstNoteKind::List && n.entries.size() == 3 && n.entries[1] == 7 && n.entries[2] == 4000000000u,
              "several entries, the token ends at ';'");
        n = ParseFirstNote("(first=5/6), stand=1/2/3");
        Check(n.kind == FirstNoteKind::List && n.entries.size() == 2, "the token ends at ')'");
        n = ParseFirstNote("first=5 and more");
        Check(n.kind == FirstNoteKind::List && n.Names(5) && !n.Names(6), "the token ends at a space; Names() tells the entries");
        Check(ParseFirstNote("").kind == FirstNoteKind::None, "empty note -> none");
        Check(ParseFirstNote("waves").kind == FirstNoteKind::None, "no token -> none");
        Check(ParseFirstNote("unfirst=5").kind == FirstNoteKind::None, "a word ending in first= is no token");
        for (char const* bad : {"first=", "first=/5", "first=5/", "first=5//6", "first=a", "first=0", "first=5/0",
                                "first=4294967296", "first=12345678901", "first=5x", "first=-5", "first=1/2/3/4/5/6/7/8/9"})
            Check(ParseFirstNote(bad).kind == FirstNoteKind::Malformed && ParseFirstNote(bad).entries.empty(),
                  "not a list of entries -> malformed, and names nothing");
        Check(ParseFirstNote("first=1/2/3/4/5/6/7/8").kind == FirstNoteKind::List, "eight entries are the most");
        n = ParseFirstNote("first=5, then more");
        Check(n.kind == FirstNoteKind::List && n.entries.size() == 1, "a comma ends the token like a space");
        Check(ParseFirstNote("first=5a; first=6").kind == FirstNoteKind::Malformed,
              "the first token counts: a malformed one is not rescued by a later one");

        // The Nexus, Anomalus: the boss is the skull while no rift is up; a rift takes it, also from
        // the kept boss; the second rift takes the cross from a kept secondary; the wraiths stay behind.
        enum : uint64_t { Boss = 1, Rift1 = 2, Rift2 = 3, Wraith1 = 4, Wraith2 = 5 };
        auto boss = T(Boss, true, true, true, 12);
        auto rift = [](uint64_t id, float dist)
        {
            TargetCandidate c = T(id, false, true, true, dist);
            c.killFirst = true;
            return c;
        };
        TargetPlan p = PickTargetPlan({boss, T(Wraith1, false, true, false, 5)}, TargetPlan(), false);
        Check(p.primary == Boss, "no rift: the boss is the skull");
        TargetPlan prev;
        prev.primary = Boss;
        prev.secondary = Wraith1;
        std::vector<TargetCandidate> c{boss, T(Wraith1, false, true, false, 5), rift(Rift1, 20)};
        p = PickTargetPlan(c, prev, false);
        Check(p.primary == Rift1, "a rift takes the skull from the kept boss");
        Check(p.secondary == Wraith1, "the kept secondary stays while no second kill-first unit is up");
        // a kill-first unit is the skull even when the boss is the nearer and the kept one
        c[2].distToAnchor = 40;
        p = PickTargetPlan(c, prev, false);
        Check(p.primary == Rift1, "farther than the boss: still the skull");
        // the rift is kept as the skull while it lives, and the boss comes back when it is dead
        prev.primary = Rift1;
        prev.secondary = Boss;
        c.push_back(rift(Rift2, 18));
        p = PickTargetPlan(c, prev, false);
        Check(p.primary == Rift1 && p.secondary == Rift2, "a second rift takes the cross from the kept boss, the first stays the skull");
        prev.primary = Rift1;
        prev.secondary = Rift2;
        c.erase(c.begin() + 2);  // Rift1 dead
        p = PickTargetPlan(c, prev, false);
        Check(p.primary == Rift2 && p.secondary == Boss, "the first rift dead: the second is the skull, the boss the cross");
        c.erase(c.begin() + 2);  // Rift2 dead
        prev.primary = Rift2;
        prev.secondary = Boss;
        p = PickTargetPlan(c, prev, false);
        Check(p.primary == Boss, "all rifts dead: the boss is the skull again");
        // a kept primary that is no kill-first unit yields to one, whatever it is
        std::vector<TargetCandidate> trash{T(10, false, false, false, 3), rift(Rift1, 30), T(11, false, true, true, 4)};
        TargetPlan keep;
        keep.primary = 11;
        Check(PickTargetPlan(trash, keep, false).primary == Rift1, "a kept elite caster yields the skull to a kill-first unit");
        // a mob running for help and a totem still go before it
        std::vector<TargetCandidate> withTotem{boss, rift(Rift1, 5), T(20, false, false, false, 9)};
        withTotem[2].totem = true;
        Check(PickTargetPlan(withTotem, TargetPlan(), false).primary == 20, "an enemy totem is still first");
        TargetPlan keepTotem;
        keepTotem.primary = 20;
        Check(PickTargetPlan(withTotem, keepTotem, false).primary == 20, "a kept totem keeps the skull");
        std::vector<TargetCandidate> fleeing{boss, rift(Rift1, 5), T(21, false, false, true, 9)};
        fleeing[2].fleeing = true;
        Check(PickTargetPlan(fleeing, TargetPlan(), false).primary == 21, "a mob running for help is still first");
        // a kill-first unit under crowd control waits for its turn; a kept primary then holds
        std::vector<TargetCandidate> sheep{boss, rift(Rift1, 5)};
        sheep[1].controlled = true;
        TargetPlan keepBoss;
        keepBoss.primary = Boss;
        Check(PickTargetPlan(sheep, keepBoss, false).primary == Boss, "a controlled kill-first unit does not take the skull");
        // never the moon
        std::vector<TargetCandidate> moon{boss, rift(Rift1, 5), T(22, false, false, true, 6), T(23, false, false, true, 7)};
        p = PickTargetPlan(moon, TargetPlan(), true);
        Check(p.cc != Rift1, "a kill-first unit is never the CC target");
        TargetPlan keepMoon;
        keepMoon.cc = Rift1;
        Check(PickTargetPlan(moon, keepMoon, true).cc != Rift1, "and does not keep a moon it somehow had");
        // a plan without any kill-first unit is the old plan
        std::vector<TargetCandidate> old{T(1, false, false, true, 5), T(2, false, true, true, 8), T(3, true, false, true, 10)};
        p = PickTargetPlan(old, TargetPlan(), true);
        Check(p.primary == 3 && p.secondary == 2, "no kill-first unit: boss, then elite caster, as before");
    }
}

namespace
{
    // One walk of the leader's stuck watch (what MoveRouteTo does with a call that makes no progress):
    // the clock starts at the first call, every later call counts an attempt.
    struct WalkWatch
    {
        uint32_t ts = 0;
        uint32_t attempts = 0;
        bool kill = false;
        bool fired = false;

        void Call(uint32_t now, uint32_t limitMs)
        {
            if (!ts)
            {
                ts = now ? now : 1;
                attempts = 0;
                kill = false;
                return;
            }
            ++attempts;
            if (WalkStuckExpired(attempts, ts != 0, now - ts, limitMs))
                fired = true;
        }
        // the brain goes back to Travelling after being away for awayMs
        void Return(uint32_t awayMs)
        {
            if (DecideWalkClockAtTravel(kill) == WalkClockAtTravel::Restart)
            {
                ts = 0;
                attempts = 0;
            }
            else
                ts = WalkClockAfterAway(ts, awayMs);
            kill = false;
        }
    };

    void TestWalkStuckWatch()
    {
        uint32_t const limit = 45 * 1000;
        Check(!WalkStuckExpired(4, true, limit * 10, limit), "fewer than 5 attempts never fire");
        Check(!WalkStuckExpired(5, false, limit * 10, limit), "a clock that is not running never fires");
        Check(!WalkStuckExpired(5, true, limit - 1, limit), "not yet StuckSeconds of walking");
        Check(WalkStuckExpired(5, true, limit, limit), "5 attempts and StuckSeconds of walking fire");
        Check(DecideWalkClockAtTravel(true) == WalkClockAtTravel::Restart, "a kill while away: measure afresh");
        Check(DecideWalkClockAtTravel(false) == WalkClockAtTravel::Carry, "no kill while away: carry on");
        Check(WalkClockAfterAway(1000, 500) == 1500, "the clock's start moves forward by the time away");
        Check(WalkClockAfterAway(0, 500) == 0, "a clock that is not running stays so");
        Check(WalkClockAfterAway(0xFFFFFFFFu - 10, 11) == 1, "a wrapped start is never 0");

        // The measured loop: the leader stands where it cannot path from, three walk calls 4 s apart,
        // then a member dies, and the party is away 130 s (fights with no kill, a recovery, a wait)
        // before the next cycle. Before: every return restarted the measurement and it never fired.
        // Now: it fires in the cycle that brings the walking time to 45 s.
        {
            WalkWatch w;
            uint32_t now = 1000;
            int cycles = 0;
            while (!w.fired && cycles < 100)
            {
                ++cycles;
                for (int call = 0; call < 3; ++call)
                {
                    w.Call(now, limit);
                    now += 4000;
                }
                now += 130000;
                w.Return(130000 + 4000);
            }
            Check(w.fired && cycles <= 6, "a loop of fruitless cycles fires the watch within about 6 cycles");
        }
        {
            WalkWatch w;  // the old behaviour, for the record: restart at every return
            uint32_t now = 1000;
            for (int cycles = 0; cycles < 100; ++cycles)
            {
                for (int call = 0; call < 3; ++call)
                {
                    w.Call(now, limit);
                    now += 4000;
                }
                now += 130000;
                w.kill = true;
                w.Return(0);
            }
            Check(!w.fired, "restarting at every return never fires (the loop this fixes)");
        }
        // a kill in the loop starts the measurement afresh, and only that cycle
        {
            WalkWatch w;
            uint32_t now = 1000;
            for (int cycle = 0; cycle < 4; ++cycle)
            {
                for (int call = 0; call < 3; ++call)
                {
                    w.Call(now, limit);
                    now += 4000;
                }
                w.kill = cycle == 2;
                w.Return(130000);
                now += 130000;
            }
            Check(!w.fired, "a kill in the third cycle starts the count over: no fire after the fourth");
        }
        // a long wait with no fight at all is time away: it does not count as being stuck either
        {
            WalkWatch w;
            uint32_t now = 1000;
            for (int call = 0; call < 3; ++call)
            {
                w.Call(now, limit);
                now += 4000;
            }
            now += 600000;
            w.Return(600000);
            w.Call(now, limit);
            now += 4000;
            w.Call(now, limit);
            Check(!w.fired, "ten minutes away are not walking time");
        }
        // progress in the walk itself restarts the measurement (MoveRouteTo, unchanged)
        {
            WalkWatch w;
            uint32_t now = 1000;
            for (int call = 0; call < 3; ++call)
            {
                w.Call(now, limit);
                now += 4000;
            }
            w.ts = 0;  // progress: the clock starts again at the next call
            w.Call(now, limit);
            Check(w.attempts == 0 && w.ts == now, "progress restarts the clock and the attempts");
        }
    }
}

void TestGearSummary()
{
    auto item = [](uint8_t slot, uint32_t ilvl, uint8_t quality, uint8_t invType = 1)
    {
        GearItem g;
        g.slot = slot;
        g.itemLevel = ilvl;
        g.quality = quality;
        g.inventoryType = invType;
        return g;
    };
    auto near = [](double a, double b) { return a > b - 0.001 && a < b + 0.001; };

    GearSummary const none = SummarizeGear(nullptr, 0);
    Check(none.items == 0 && none.weight == 0 && none.avgItemLevel == 0.0, "no items: empty summary, no division by zero");

    // shirt (3) and tabard (18) never count, in no field
    GearItem const sheet[] = {item(0, 200, 4), item(3, 999, 4), item(18, 999, 5), item(1, 100, 3)};
    GearSummary const a = SummarizeGear(sheet, 4);
    Check(a.items == 2 && a.weight == 2 && a.levelSum == 300, "shirt and tabard are left out");
    Check(near(a.avgItemLevel, 150.0), "average of the counted items");
    Check(a.epic == 1 && a.rare == 1 && a.higher == 0 && a.common == 0, "shirt and tabard are not in the quality counts");

    // a two-hand weapon counts twice in the average, once in the item and quality counts
    GearItem const two[] = {item(0, 100, 3), item(15, 200, 4, kInvTypeTwoHand)};
    GearSummary const b = SummarizeGear(two, 2);
    Check(b.items == 2 && b.weight == 3 && b.levelSum == 500, "two-hand weapon: weight 2, item count 1");
    Check(near(b.avgItemLevel, 500.0 / 3.0), "two-hand weapon counts twice in the average");
    Check(b.rare == 1 && b.epic == 1, "two-hand weapon counts once in the quality counts");

    // a one-hand weapon in the main hand counts once
    GearItem const one[] = {item(15, 200, 4, 13), item(16, 100, 4, 13)};
    Check(near(SummarizeGear(one, 2).avgItemLevel, 150.0), "dual wield: both weapons once");

    // quality buckets: poor and common together, legendary and up above
    GearItem const q[] = {item(0, 10, 0), item(1, 10, 1), item(2, 10, 2), item(4, 10, 3), item(5, 10, 4), item(6, 10, 5), item(7, 10, 7)};
    GearSummary const c = SummarizeGear(q, 7);
    Check(c.common == 2 && c.uncommon == 1 && c.rare == 1 && c.epic == 1 && c.higher == 2, "quality buckets");

    // a slot outside the equipment range is ignored
    GearItem const bad[] = {item(19, 500, 4), item(255, 500, 4)};
    Check(SummarizeGear(bad, 2).items == 0, "slot out of range is ignored");
    Check(GearSlotCounts(0) && GearSlotCounts(17) && !GearSlotCounts(3) && !GearSlotCounts(18) && !GearSlotCounts(19),
          "slots that count");
}

void TestPrePull()
{
    using namespace DungeonPrePull;
    Policy const pol;   // max 4 units, slack 3 yd, wait 20 s, budget 30 s
    auto cand = [](uint64_t id, float x, float y, float aggro = 20.0f, bool patrol = false, float speed = 2.5f)
    {
        Cand c;
        c.id = id;
        c.pos = {x, y, 0};
        c.aggroYd = aggro;
        c.patrol = patrol;
        c.speedYdPerS = speed;
        return c;
    };
    SightFn const clear = [](Pt const&, Pt const&) { return true; };
    SightFn const blind = [](Pt const&, Pt const&) { return false; };
    Pt const spot{0, -25, 0};

    // the chain of the target: 5 yd and 9 yd links, a unit 11 yd from the chain is no member
    std::vector<Cand> pack = {cand(1, 0, 0), cand(2, 5, 0), cand(3, 14, 0), cand(4, 40, 0)};
    Check(PackChain(pack, 0).size() == 3, "the pack is the chain of units within the assistance radius");
    Check(PackChain(pack, 9).empty(), "no target, no pack");

    // a patrol is the target and passes a group of three that stands 12 yd apart from the end of its way
    {
        auto passer = [&](uint64_t id, Pt at, std::vector<WpNode> next)
        {
            Cand u = cand(id, at.x, at.y);
            u.formation = 7;
            u.atShot = ShotPlaces(at, next);
            return u;
        };
        std::vector<Cand> const still = {cand(11, 0, 0), cand(12, 4, 0), cand(13, 13, 0)};
        auto with = [&](Cand const& t, Cand const& follower)
        {
            std::vector<Cand> all{t, follower};
            all.insert(all.end(), still.begin(), still.end());
            return all;
        };
        WpNode const end{{0, -13, 0}, 2000, 2.5f}, back{{0, 30, 0}, 0, 2.5f};
        Pt const far{0, -45, 0};
        // beside the group now, at the end of its way when the shot lands
        std::vector<Cand> in = with(passer(1, {0, -8.5f, 0}, {end, back}), passer(2, {1, -8.5f, 0}, {end, back}));
        Check(PackChain(in, 0).size() == 2, "a group the patrol passes is no part of its pack");
        Check(CountJoiners(in, 0, far, pol, clear).Joiners() == 0, "and does not join where the patrol is alone when the shot lands");
        // at the end of its way now, beside the group when the shot lands
        std::vector<Cand> out = with(passer(1, {0, -13, 0}, {back}), passer(2, {1, -13, 0}, {back}));
        Count const p = CountJoiners(out, 0, far, pol, clear);
        Check(p.pack == 2 && p.patrol == 3 && p.Static() == 0, "it joins, with the units its own call takes, when the patrol is beside it then");
        Facts pf;
        pf.covered = true;
        pf.count = p;
        Check(Decide(pf, pol).verdict == Verdict::Wait, "the pull waits for the patrol to walk on");
        pf.waitedMs = pol.waitMaxMs;
        Check(Decide(pf, pol).verdict == Verdict::PullAnyway, "for a time");
        Check(CountJoiners(out, 0, far, pol, blind).Joiners() == 0, "not without sight");
        // a patrol that walks out of the pull range before the shot lands
        Pt const stand{0, -42, 0};
        Cand const away = passer(1, {0, -13, 0}, {{{0, 30, 0}, 0, 4.0f}}), comes = passer(1, {0, -13, 0}, {{{0, -40, 0}, 0, 4.0f}});
        Check(LeavesReach(away, stand, 32), "29 yd away and walking off at 4 yd/s: out of reach when the shot lands");
        Check(!LeavesReach(away, stand, 46), "not with a longer reach");
        Check(!LeavesReach(comes, stand, 32) && !LeavesReach(cand(1, 0, 30), stand, 32), "not when it comes nearer, not a target that stands");
        Facts lf;
        lf.covered = lf.targetLeaves = true;
        Check(Decide(lf, pol).verdict == Verdict::Wait && Decide(lf, pol).why == Why::Leaving, "the pull waits, with no joiner too");
        lf.waitedMs = pol.waitMaxMs;
        Check(Decide(lf, pol).verdict == Verdict::PullAnyway, "for as long as it waits for any patrol");
        lf.waitedMs = 0;
        lf.memberFights = true;
        Check(Decide(lf, pol).why == Why::MemberFight, "a fight in the party ends the wait");
        // a target that stands still is taken with its neighbours as before
        out[0].atShot.clear();
        Check(PackChain({cand(1, 0, -8), cand(11, 0, 0), cand(12, 4, 0)}, 0).size() == 3, "a target that stands: the chain as before");
    }

    // nothing else around
    Count c = CountJoiners({cand(1, 0, 0), cand(2, 5, 0)}, 0, spot, pol, clear);
    Check(c.pack == 2 && c.Joiners() == 0, "a lone pack brings nothing");

    // a unit whose detection range reaches the spot, with and without sight, and with the slack
    c = CountJoiners({cand(1, 0, 0), cand(2, 40, -25, 20)}, 0, spot, pol, clear);
    Check(c.aggro == 0, "40 yd from the spot, detection range 20: out of reach");
    c = CountJoiners({cand(1, 0, 0), cand(2, 22, -25, 20)}, 0, spot, pol, clear);
    Check(c.aggro == 1 && c.ids.size() == 1 && c.ids[0] == 2, "22 yd from the spot, 20 yd and the 3 yd slack: it joins");
    c = CountJoiners({cand(1, 0, 0), cand(2, 22, -25, 20)}, 0, spot, pol, blind);
    Check(c.Joiners() == 0, "without sight of the spot it does not");
    c = CountJoiners({cand(1, 0, 0), cand(2, 27, -25, 20)}, 0, spot, pol, clear);
    Check(c.aggro == 0, "27 yd is past range and slack");

    // the server's aggro rate is in the range given: a short range (14 yd = 20 * 0.7) reaches less
    c = CountJoiners({cand(1, 0, 0), cand(2, 22, -25, 14)}, 0, spot, pol, clear);
    Check(c.aggro == 0, "the range handed in is the one used");

    // assist: within 10 yd of the pack, out of range of the spot; and a chain through a joiner
    c = CountJoiners({cand(1, 0, 0), cand(2, 6, 6, 5)}, 0, {0, -60, 0}, pol, clear);
    Check(c.pack == 2, "a unit within 10 yd is of the pack, not a joiner");
    c = CountJoiners({cand(1, 0, 0), cand(2, 5, 0), cand(3, 8, -9, 5), cand(4, 15, -25, 5)}, 0, {0, 30, 0}, pol, clear);
    Check(c.pack == 3 && c.Joiners() == 0, "a unit 17 yd from the chain, out of reach, brings nothing");
    // a unit 9 yd from the chain's edge is the chain; a unit 13 yd from the chain is not an assist
    std::vector<Cand> chainOnly = {cand(1, 0, 0), cand(2, 9.5f, 0), cand(3, 19, 0)};
    Check(CountJoiners(chainOnly, 0, spot, pol, clear).pack == 3, "links of 9.5 yd chain");
    // assist through a joiner: 2 is in reach of the spot, 3 stands 8 yd from 2 and out of reach of the spot
    c = CountJoiners({cand(1, 0, 0), cand(2, 0, -48, 30), cand(3, 6, -55, 5)}, 0, spot, pol, clear);
    Check(c.aggro == 1 && c.assist == 1, "a joiner calls a neighbour of its own");
    c = CountJoiners({cand(1, 0, 0), cand(2, 0, -48, 30), cand(3, 6, -55, 5)}, 0, spot, pol,
                     [](Pt const& a, Pt const& b) { return !(a.y < -50 || b.y < -50); });
    Check(c.assist == 0, "a call needs sight");
    // depth is bounded at 3 links
    std::vector<Cand> line = {cand(1, 0, 0), cand(2, 0, -48, 30), cand(3, 0, -57, 1), cand(4, 0, -66, 1), cand(5, 0, -75, 1), cand(6, 0, -84, 1)};
    c = CountJoiners(line, 0, spot, pol, clear);
    Check(c.aggro == 1 && c.assist == 3, "the call goes three links on");

    // a patrol whose way is known: where it is within the look-ahead (8 s) decides, not how far it could walk
    auto walker = [&](uint64_t id, Pt from, std::vector<WpNode> next, float aggro = 20.0f)
    {
        Cand u = cand(id, from.x, from.y, aggro, true, 2.5f);
        u.path = PatrolTrack(from, next, kPatrolLookMs);
        u.pathKnown = true;
        return u;
    };
    // it comes towards the spot: 40 yd off at 2.5 yd/s, 20 yd in 8 s, ends 20 yd from the spot
    c = CountJoiners({cand(1, 0, 0), walker(2, {40, -25, 0}, {WpNode{{0, -25, 0}, 0, 2.5f}})}, 0, spot, pol, clear);
    Check(c.patrol == 1 && c.aggro == 0, "a patrol that walks to the spot is in its range within 8 s");
    // the same unit walking away does not come within it
    c = CountJoiners({cand(1, 0, 0), walker(2, {40, -25, 0}, {WpNode{{90, -25, 0}, 0, 2.5f}})}, 0, spot, pol, clear);
    Check(c.Joiners() == 0, "a patrol that walks away from the spot is no joiner");
    c = CountJoiners({cand(1, 0, 0), walker(2, {60, -25, 0}, {WpNode{{0, -25, 0}, 0, 2.5f}})}, 0, spot, pol, clear);
    Check(c.Joiners() == 0, "one that is too far to arrive within 8 s is not");
    // its way is a corner: it turns before it comes near
    c = CountJoiners({cand(1, 0, 0), walker(2, {40, -25, 0}, {WpNode{{40, -85, 0}, 0, 2.5f}, WpNode{{0, -85, 0}, 0, 2.5f}})}, 0,
                     spot, pol, clear);
    Check(c.Joiners() == 0, "a way that bends away within the look-ahead");
    // a delay at a node holds it there
    c = CountJoiners({cand(1, 0, 0), walker(2, {40, -25, 0}, {WpNode{{30, -25, 0}, 20000, 2.5f}, WpNode{{0, -25, 0}, 0, 2.5f}})}, 0,
                     spot, pol, clear);
    Check(c.Joiners() == 0, "it waits at a node for longer than the look-ahead");
    // near the pack: passes within 10 yd of a unit of it
    c = CountJoiners({cand(1, 0, 0), walker(2, {0, 28, 0}, {WpNode{{0, 5, 0}, 0, 2.5f}}, 5)}, 0, {0, -60, 0}, pol, clear);
    Check(c.patrol == 1, "a patrol that comes within 10 yd of the pack calls itself in");
    c = CountJoiners({cand(1, 0, 0), walker(2, {0, 28, 0}, {WpNode{{0, 5, 0}, 0, 2.5f}}, 5)}, 0, {0, -60, 0}, pol, blind);
    Check(c.patrol == 0, "... with sight of it only");
    // a path that is not known: only near the pack within its walk, with sight
    {
        Cand u = cand(2, 0, 28, 5, true, 2.5f);
        c = CountJoiners({cand(1, 0, 0), u}, 0, {0, -60, 0}, pol, clear);
        Check(c.patrol == 1, "no way known: within 10 yd and its walk of the pack, in sight");
        c = CountJoiners({cand(1, 0, 0), u}, 0, {0, -60, 0}, pol, blind);
        Check(c.patrol == 0, "no way known and no sight of the pack");
        u.pos = {40, -25, 0};
        c = CountJoiners({cand(1, 0, 0), u}, 0, spot, pol, clear);
        Check(c.patrol == 0, "no way known: far from the pack it is not guessed at");
    }
    {
        // a patrol that stands where it is (path of one point) is looked at where it stands
        Cand u = walker(2, {22, -25, 0}, {});
        Check(CountJoiners({cand(1, 0, 0), u}, 0, spot, pol, clear).patrol == 1, "a patrol in range now counts");
        Check(CountJoiners({cand(1, 0, 0), u}, 0, spot, pol, blind).patrol == 0, "not without sight");
    }
    // PatrolTrack: the points of a way
    {
        std::vector<Pt> t = PatrolTrack({0, 0, 0}, {WpNode{{10, 0, 0}, 1000, 2.0f}, WpNode{{10, 10, 0}, 0, 2.0f}}, 8000);
        Check(t.size() == 3 && std::fabs(t[1].x - 10) < 0.01f && t[2].y > 3.9f && t[2].y < 4.1f,
              "5 s to the first node, 1 s of delay there, 2 s up the second leg: 4 yd");
        Check(PatrolTrack({0, 0, 0}, {WpNode{{10, 0, 0}, 0, 0.0f}}, 8000).size() == 1, "a leg with no speed is not walked");
        t = PatrolTrack({0, 0, 0}, {WpNode{{100, 0, 0}, 0, 2.0f}}, 8000);
        Check(t.size() == 2 && std::fabs(t[1].x - 16) < 0.01f, "the point it is at when the time is up");
    }

    // what the core asks of a creature to join (Creature::CanStartAttack, CanAssistTo)
    {
        Cand a = cand(2, 22, -25, 20);
        a.aggressive = false;
        Check(CountJoiners({cand(1, 0, 0), a}, 0, spot, pol, clear).Joiners() == 0, "a neutral or passive unit does not aggro");
        a = cand(2, 20, -25, 20);
        a.zReachYd = 3.5f;
        a.pos.z = 8;
        Check(CountJoiners({cand(1, 0, 0), a}, 0, spot, pol, clear).aggro == 0, "8 yd above the spot, 3.5 yd of reach: no aggro");
        a.zReachYd = 1e9f;
        Check(CountJoiners({cand(1, 0, 0), a}, 0, spot, pol, clear).aggro == 1, "a flier has no height limit");
        a = cand(2, 22, -25, 20);
        a.held = true;
        Check(CountJoiners({cand(1, 0, 0), a}, 0, spot, pol, clear).Joiners() == 0, "a unit that is held takes no part");
        // assist: the same faction and one that answers
        Cand p1 = cand(1, 0, 0), n1 = cand(2, 0, -8, 5);
        p1.faction = 7;
        n1.faction = 7;
        Check(CountJoiners({p1, n1}, 0, {0, 60, 0}, pol, clear).pack == 2, "the same faction within 10 yd is of the pack");
        n1.faction = 9;
        c = CountJoiners({p1, n1}, 0, {0, 60, 0}, pol, clear);
        Check(c.pack == 1 && c.Joiners() == 0, "another faction does not answer a call: not the pack, no joiner");
        n1.faction = 7;
        n1.answers = false;
        c = CountJoiners({p1, n1}, 0, {0, 60, 0}, pol, clear);
        Check(c.pack == 1 && c.Joiners() == 0, "one that does not answer calls");
        // the caller that does not call (the core's DONT_CALL_ASSISTANCE) brings nobody
        Cand t1 = cand(1, 0, 0), far = cand(2, 0, -48, 30), tail = cand(3, 6, -55, 5);
        far.calls = false;
        c = CountJoiners({t1, far, tail}, 0, spot, pol, clear);
        Check(c.aggro == 1 && c.assist == 0, "a joiner that does not call for help brings nobody");
        // the row's own units are the pack, wherever they stand, and never joiners
        Cand own = cand(2, 40, -25, 20);
        own.inPack = true;
        c = CountJoiners({cand(1, 0, 0), own}, 0, spot, pol, clear);
        Check(c.pack == 2 && c.Joiners() == 0, "a unit of the row is of the pack, not a joiner");
        Cand own2 = cand(2, 22, -25, 20);
        own2.inPack = true;
        c = CountJoiners({cand(1, 0, 0), own2}, 0, spot, pol, clear);
        Check(c.aggro == 0 && c.pack == 2, "also when it stands in reach of the spot");
    }

    // bounded: no more creatures than the limit are looked at, no more ids than named
    std::vector<Cand> crowd = {cand(1, 0, 0)};
    for (int i = 0; i < 200; ++i)
        crowd.push_back(cand(uint64_t(100 + i), 5, -25 + float(i % 3), 20));
    c = CountJoiners(crowd, 0, spot, pol, clear);
    Check(c.pack + c.Joiners() <= kMaxCands && c.ids.size() == kMaxIds, "the creatures looked at and the joiners named are bounded");

    // the decision
    auto facts = [](uint32_t pack, uint32_t aggro, uint32_t assist, uint32_t patrol)
    {
        Facts f;
        f.covered = true;
        f.count.pack = pack;
        f.count.aggro = aggro;
        f.count.assist = assist;
        f.count.patrol = patrol;
        f.backAllowed = true;
        f.spotFound = true;
        return f;
    };
    Decision d = Decide(Facts(), pol);
    Check(d.verdict == Verdict::Pull && d.why == Why::Off, "not covered: the order as before");
    d = Decide(facts(3, 0, 0, 0), pol);
    Check(d.verdict == Verdict::Pull && d.why == Why::Clear, "nothing would join");
    d = Decide(facts(3, 1, 0, 0), pol);
    Check(d.verdict == Verdict::Pull && d.why == Why::Small, "3 and 1 is within 4");
    d = Decide(facts(5, 1, 0, 0), pol);
    Check(d.verdict == Verdict::Pull && d.why == Why::Large, "a pack that is above the limit alone is pulled as before");
    d = Decide(facts(3, 2, 0, 0), pol);
    Check(d.verdict == Verdict::Back && d.why == Why::Static, "3 and 2 is above 4: another spot");
    Facts f = facts(3, 2, 0, 0);
    f.spotFound = false;
    d = Decide(f, pol);
    Check(d.verdict == Verdict::PullAnyway && d.why == Why::NoSpot, "no spot found: the order, and the record says why");
    f = facts(3, 2, 0, 0);
    f.backAllowed = false;
    d = Decide(f, pol);
    Check(d.verdict == Verdict::PullAnyway && d.why == Why::NoSpot, "a place where the leader is not moved: the order");
    f = facts(3, 2, 0, 0);
    f.movesDone = 1;
    d = Decide(f, pol);
    Check(d.verdict == Verdict::PullAnyway && d.why == Why::NoSpot, "one move per row and round");
    d = Decide(facts(3, 0, 0, 2), pol);
    Check(d.verdict == Verdict::Wait && d.why == Why::Patrol, "a patrol alone: wait");
    f = facts(3, 0, 0, 2);
    f.waitedMs = pol.waitMaxMs;
    d = Decide(f, pol);
    Check(d.verdict == Verdict::PullAnyway && d.why == Why::WaitBound, "the wait is bounded");
    f = facts(3, 0, 0, 2);
    f.spentMs = pol.budgetMs;
    d = Decide(f, pol);
    Check(d.verdict == Verdict::PullAnyway && d.why == Why::Budget, "the whole decision is bounded");
    f = facts(3, 2, 0, 0);
    f.spentMs = pol.budgetMs;
    d = Decide(f, pol);
    Check(d.verdict == Verdict::PullAnyway && d.why == Why::Budget, "also before a spot is looked for");
    // a static joiner that is within the limit and a patrol that is not: wait for the patrol, no move
    d = Decide(facts(2, 1, 0, 2), pol);
    Check(d.verdict == Verdict::Wait, "the static joiners are within the limit, the patrol is what makes it too many");
    // the party's own affairs end the decision at once
    f = facts(3, 2, 0, 0);
    f.playerAhead = true;
    d = Decide(f, pol);
    Check(d.verdict == Verdict::PullAnyway && d.why == Why::PlayerAhead, "a real player ahead");
    f = facts(3, 0, 0, 2);
    f.memberFights = true;
    d = Decide(f, pol);
    Check(d.verdict == Verdict::PullAnyway && d.why == Why::MemberFight, "a member fights while waiting");
    f = facts(3, 2, 0, 0);
    f.leaderInCombat = true;
    d = Decide(f, pol);
    Check(d.verdict == Verdict::PullAnyway && d.why == Why::LeaderFight, "the leader is in combat");
    Check(PlayerAhead(true, 50, 10) && PlayerAhead(false, 10, 20) && !PlayerAhead(false, 18, 20) && !PlayerAhead(false, 25, 20),
          "a real player is ahead when in combat or more than 3 yd nearer the target");
    Check(Covers(kHeroic, true) && !Covers(kHeroic, false) && Covers(kAll, false) && !Covers(kOff, true), "the switch");

    // the walk to another spot ends at the spot or after its bound
    Check(BackEnded(2.0f, 100) && !BackEnded(10.0f, 100) && BackEnded(10.0f, kBackWalkMaxMs), "the walk to a spot is bounded");
    Check(FactsDue(kFactsEveryMs) && !FactsDue(kFactsEveryMs - 1), "the facts are read once a second at most");

    // the clock starts at the first wait or walk, not at the first pass
    {
        Clock k;
        Tick(k, 1000, false);
        Tick(k, 9000, false);
        Check(!k.Started() && k.waitedMs == 0, "passes that neither wait nor walk start no clock");
        Start(k, 11000);
        Check(k.Started() && k.startedMs == 11000, "the clock starts at the first wait");
        Start(k, 12000);
        Check(k.startedMs == 11000, "and only once");
        Tick(k, 13000, true);
        Tick(k, 15000, false);
        Check(k.waitedMs == 2000, "the wait grows while the verdict was a wait");
    }

    // another spot to pull from: out of everybody's reach with the slack, the pack included, never nearer to the pack
    {
        // the pack at the origin, reach 20 yd, slack 3: the band is 20..23 yd
        std::vector<Cand> cs = {cand(1, 0, 0), cand(2, 5, 0)};
        std::vector<std::size_t> const ch = PackChain(cs, 0);
        Pt const me{0, -30, 0};
        Check(SpotClear(cs, ch, {0, -40, 0}, me, pol), "10 yd further from the pack than the leader: clear");
        Check(!SpotClear(cs, ch, {0, -22, 0}, me, pol), "a spot nearer to the pack than the leader stands now");
        Check(!SpotClear(cs, ch, {12, -18, 0}, me, pol), "inside the pack's detection range");
        Check(SpotClear(cs, ch, {-8, -30, 0}, me, pol), "a spot to the side, no nearer to the pack");
        // the slack: a spot 22 yd from the pack's edge unit, when the leader stands at 31 yd
        Check(!SpotClear(cs, ch, {0, -22.5f, 0}, {0, -31, 0}, pol), "in the slack band and nearer than the leader: refused");
        // a leader that already stands in the slack band may walk out of it
        Check(SpotClear(cs, ch, {0, -30, 0}, {0, -21.5f, 0}, pol), "a leader in the band may walk away from the pack");
        // the way: a straight walk that cuts through the pack's reach
        Check(WalkClear(cs, {{0, -40, 0}, {0, -60, 0}}, pol), "a walk away");
        Check(!WalkClear(cs, {{-30, -15, 0}, {30, -15, 0}}, pol), "a walk across the reach of the pack");
        Check(WalkClear(cs, {{0, -21.5f, 0}, {0, -40, 0}}, pol), "a walk that starts in the band and leaves it");
        Check(!WalkClear(cs, {{0, -30, 0}, {0, -21.5f, 0}}, pol), "a walk into the band is refused");
        // the others: a stranger's reach with the slack
        std::vector<Cand> cs2 = {cand(1, 0, 0), cand(9, 40, -30, 10)};
        Check(!WalkClear(cs2, {{0, -30, 0}, {40, -30, 0}}, pol), "a walk through a stranger's reach");
        cs2[1].aggressive = false;
        Check(WalkClear(cs2, {{0, -30, 0}, {40, -30, 0}}, pol), "one that would not attack is no obstacle");
        cs2[1].aggressive = true;
        cs2[1].held = true;
        Check(WalkClear(cs2, {{0, -30, 0}, {40, -30, 0}}, pol), "nor one that is held");
        cs2[1].held = false;
        cs2[1].zReachYd = 3.5f;
        cs2[1].pos.z = 9;
        Check(WalkClear(cs2, {{0, -30, 0}, {40, -30, 0}}, pol), "nor one that is 9 yd above the way");
        // the order of spots: the one on the party's side first
        Check(SpotCost(10, 5) < SpotCost(8, 20) && SpotCost(8, 20) < SpotCost(12, 30), "the side the party stands on is preferred");
    }

    // property: whatever the facts, passes with growing clocks end in a pull or an order within the budget
    for (uint32_t pack = 1; pack <= 4; ++pack)
        for (uint32_t st = 0; st <= 4; ++st)
            for (uint32_t pa = 0; pa <= 3; ++pa)
            {
                Clock clock;
                Verdict last = Verdict::Pull;
                uint32_t now = 1000, moves = 0;
                bool ended = false;
                for (int pass = 0; pass < 100 && !ended; ++pass)
                {
                    Tick(clock, now, last == Verdict::Wait);
                    Facts g = facts(pack, st, 0, pa);
                    g.movesDone = moves;
                    g.waitedMs = clock.waitedMs;
                    g.spentMs = clock.Started() ? now - clock.startedMs : 0;
                    Decision e = Decide(g, pol);
                    if (e.verdict == Verdict::Wait || e.verdict == Verdict::Back)
                        Start(clock, now);
                    if (e.verdict == Verdict::Back)
                        ++moves;
                    last = e.verdict;
                    ended = e.verdict == Verdict::Pull || e.verdict == Verdict::PullAnyway;
                    now += 2000;
                }
                Check(ended, "every decision ends");
                Check(!clock.Started() || now - clock.startedMs <= pol.budgetMs + 4000, "and within the budget");
            }
}

void TestExtraPack()
{
    using namespace DungeonExtraPack;
    auto node = [](uint64_t id, float x, float y, uint64_t formation = 0) { Node n; n.id = id; n.x = x; n.y = y; n.formation = formation; return n; };
    // the chain: 1 - 2 - 3 (9 yd apart each), 4 far away, 5 and 6 one formation far from the rest
    std::vector<Node> const nodes = {node(1, 0, 0), node(2, 9, 0), node(3, 18, 0), node(4, 60, 0), node(5, 0, 100, 7), node(6, 0, 140, 7)};
    std::vector<uint64_t> const chain = ChainClosure(nodes, 0);
    Check(chain.size() == 3 && std::find(chain.begin(), chain.end(), 3) != chain.end() && std::find(chain.begin(), chain.end(), 4) == chain.end(),
          "the pack is the chain of homes within 10 yd, also past the units that never join");
    Check(ChainClosure(nodes, 4).size() == 2, "units of one formation are one pack");
    Check(ChainClosure(nodes, 99).empty(), "no seed, no pack");
    std::vector<Node> many;
    for (int i = 0; i < 200; ++i)
        many.push_back(node(uint64_t(i + 1), float(i), 0));
    Check(ChainClosure(many, 0).size() == kMaxNodes, "the closure looks at no more than the node limit");
    Check(AggroYd(70, 70) == 20.0f && AggroYd(75, 70) == 25.0f && AggroYd(40, 70) == 5.0f && AggroYd(200, 70) == 45.0f, "the detection range");

    auto join = [&](uint64_t id, Node home, uint32_t ms, float from = 0) { JoinFacts j; j.id = id; j.hasSpawn = true; j.home = home; j.ms = ms; j.fromHomeYd = from; return j; };
    Tracker t;
    Check(!t.IsOpen() && t.Join(join(1, nodes[0], 0)).role == Role::OwnPack && t.Totals().ownPack == 0, "a tracker that was not opened counts nothing");
    t.Open(nodes, 1, 0, -15);
    Check(t.IsOpen(), "opened");
    Check(t.Join(join(1, nodes[0], 0)).role == Role::OwnPack, "the opener is the pack");
    Check(t.Join(join(3, nodes[2], 100)).role == Role::OwnPack, "a member that is only in the chain joins the pack");
    JoinFacts summon = join(900, node(0, 0, 0), 500);
    summon.hasSpawn = false;
    Check(t.Join(summon).role == Role::OwnSummon, "a unit with no spawn is a summon");
    Check(t.Join(join(1, nodes[0], 900)).role == Role::OwnPack && t.Totals().ownPack == 2, "a unit that is already known is not counted twice");
    // a patrol and a far unit, at the pull
    JoinFacts patrol = join(10, node(10, 30, 0), 1000);
    patrol.waypoint = true;
    Verdict v = t.Join(patrol);
    Check(v.role == Role::Extra && v.reason == Reason::Patrol, "a waypoint unit is a patrol");
    v = t.Join(join(11, node(11, 40, 0), 1200, 35));
    Check(v.reason == Reason::AwayFromHome, "a unit far from its home when it joined");
    // joins with the pull: in range of the leader at the start (home 25 yd from (0,-15)) or not
    v = t.Join(join(12, node(12, 15, -15), 1500));
    Check(v.reason == Reason::PullInRange, "with the pull and in range of the leader");
    v = t.Join(join(13, node(13, 70, -15), 2000));
    Check(v.reason == Reason::PullLinked, "with the pull and out of range of the leader");
    // later: the leader walks toward 14, stays out of range of 15
    t.NoteLeader(5000, 60, -10);
    v = t.Join(join(14, node(14, 75, -10), 6000));
    Check(v.reason == Reason::TankMovedIn, "the leader came into range later");
    v = t.Join(join(15, node(15, 0, -20), 6500));
    Check(v.reason == Reason::InRangeLate, "in range from the start, joined late");
    JoinFacts member = join(16, node(16, -90, -15), 9000);
    member.victimIsMember = true;
    v = t.Join(member);
    Check(v.reason == Reason::MemberOrPet, "a member that is not the tank was its victim");
    member = join(17, node(17, -90, 100), 9000);
    member.victimIsMember = true;
    member.victimIsTank = true;
    v = t.Join(member);
    Check(v.reason == Reason::Unexplained, "nothing explains a unit that attacked the tank from afar");
    v = t.Join(join(18, node(18, -90, 108), 9500));
    Check(v.reason == Reason::CallChain, "a unit next to one that is in the fight called it");
    t.NoteFlee(9600, 200, 200);
    v = t.Join(join(19, node(19, 210, 200), 12000));
    Check(v.reason == Reason::FleeHelp, "a unit that ran for help brought it");
    v = t.Join(join(20, node(20, 210, 200), 40000));
    Check(v.reason != Reason::FleeHelp, "a flee note counts for 12 s only");
    Summary const& total = t.Totals();
    Check(total.ownPack == 2 && total.ownSummons == 1 && total.extras == 11, "totals by role");
    Check(total.firstExtraMs == 1000 && total.byReason[size_t(Reason::Patrol)] == 1, "first extra and reasons");
    Check(total.peakAlive == 14, "peak alive");
    t.NoteDeath(10);
    t.NoteDeath(10);
    t.Join(join(21, node(21, 0, 300), 41000));
    Check(ReasonsJson(total).find("\"patrol\":1") != std::string::npos && ReasonsJson(Summary()) == "{}", "reasons as json");
    // bounds
    Tracker big;
    big.Open(nodes, 1, 0, 0);
    for (uint64_t i = 100; i < 400; ++i)
        big.Join(join(i, node(i, 500.0f + float(i) * 20, 0), 1000));
    Check(big.Totals().extras == 300 && big.Totals().peakAlive == 300, "many units are counted, the memory is bounded");
    for (int i = 0; i < 100; ++i)
        big.NoteLeader(uint32_t(i), 0, 0);
    for (int i = 0; i < 100; ++i)
        big.NoteFlee(uint32_t(i), 0, 0);
    Check(big.Join(join(9999, node(9999, 0, 0), 5000)).role == Role::Extra, "a long list of samples does not break a join");
    Check(std::string(ReasonName(Reason::TankMovedIn)) == "tank_moved_in" && std::string(RoleName(Role::OwnPack)) == "own" &&
              std::string(ReasonName(Reason::Count)).empty(),
          "names");
}

void TestPullTelemetry()
{
    using namespace DungeonLeadKernel;
    // who broke a hold
    Check(HoldBrokenByDamage(true, true, true, 0) && HoldBrokenByDamage(true, true, true, kHoldBreakDamageMs),
          "hold break: the removal inside the damage's call is the damage's");
    Check(!HoldBrokenByDamage(false, true, true, 0), "hold break: an expiry or a dispel names nobody");
    Check(!HoldBrokenByDamage(true, false, true, 0), "hold break: a hold that damage does not break names nobody");
    Check(!HoldBrokenByDamage(true, true, false, 0), "hold break: the damage of another unit is not the break");
    Check(!HoldBrokenByDamage(true, true, true, kHoldBreakDamageMs + 1), "hold break: an old hit is not the break");
    Check(HitSpellKnown(true, true, 0) && !HitSpellKnown(true, false, 0) && !HitSpellKnown(false, true, 0) &&
              !HitSpellKnown(true, true, kHoldBreakSpellMs + 1),
          "hold break: the spell is the one calculated just before for the same pair");
    // the pull id: a decision opens a pull, its order takes the same one, the fight takes it once
    PullIdBook book;
    Check(book.Fight(1000) == 0, "pull id: a fight no pull record precedes has none");
    uint32_t const decided = book.Decide(1000);
    Check(decided == 1, "pull id: the first decision is pull 1");
    Check(book.Order(5000) == decided, "pull id: the order takes the id of the decision before it");
    Check(book.Fight(9000) == decided, "pull id: the fight takes the id");
    Check(book.Fight(9100) == 0, "pull id: ... once");
    Check(book.Order(20000) == 2, "pull id: an order with no decision before it is a pull of its own");
    Check(book.Order(25000) == 3, "pull id: a second order (a retry) is another pull");
    Check(book.Fight(25000 + kPullIdFightMs + 1) == 0, "pull id: a fight long after the last record is not that pull's");
    book.Decide(30000);
    Check(book.Order(30000 + kPullIdOrderMs + 1) == 5, "pull id: a decision long before the order is not the order's");
    book.Decide(40000);
    Check(book.Decide(41000) == 7, "pull id: a new decision replaces one never ordered");
    Check(book.Fight(42000) == 7, "pull id: ... and the fight takes the newer");
    book.Decide(0xFFFFFF00u);
    Check(book.Order(0x100u) == 8, "pull id: the clock wrapping does not end it");
    // the opener wait
    OpenerWait wait;
    Check(wait.WaitedMs(5000) == 0, "opener wait: none seen, none told");
    wait.Note(false, 1000);
    Check(!wait.seen, "opener wait: a pass without one starts nothing");
    wait.Note(true, 2000);
    wait.Note(true, 4000);
    Check(wait.seen && wait.WaitedMs(8000) == 6000, "opener wait: from the first pass that saw it");
    wait.Clear();
    Check(!wait.seen && wait.WaitedMs(9000) == 0, "opener wait: cleared");
}

void TestJumpStep()
{
    // the token
    StandNote n = ParseDropNote("authored jump; drop=530/553/288.5");
    Check(n.kind == StandNoteKind::Spot && n.x == 530.0f && n.y == 553.0f && n.z == 288.5f, "drop=530/553/288.5 -> the landing");
    Check(ParseDropNote("stand=1/2/3").kind == StandNoteKind::None, "a stand token is no drop token");
    Check(ParseStandNote("drop=1/2/3").kind == StandNoteKind::None, "a drop token is no stand spot");
    Check(ParseDropNote("drop=1/2").kind == StandNoteKind::Malformed, "two numbers -> malformed");
    Check(ParseDropNote("redrop=1/2/3").kind == StandNoteKind::None, "a word ending in drop= is no token");
    // placement
    Check(CheckDropPlacement(525, 553, 645.6f, 530, 553, 288.5f) == DropPlacement::Ok, "the Azjol-Nerub jump is a placement");
    Check(CheckDropPlacement(525, 553, 300.f, 530, 553, 288.5f) == DropPlacement::TooShort, "a fall of a dozen yards is the staged drop's");
    Check(CheckDropPlacement(525, 553, 645.6f, 580, 553, 288.5f) == DropPlacement::TooWide, "a landing far off the take-off");
    Check(CheckDropPlacement(525, 553, 645.6f, 530, 553, 1e6f) == DropPlacement::OutOfWorld, "outside the world");
    // below the drop
    Check(BelowDrop(288.5f, 288.5f) && BelowDrop(320.f, 288.5f) && !BelowDrop(400.f, 288.5f), "below the drop: within 40 yd of the landing");
    Check(JumpLanded(288.5f, 288.5f) && JumpLanded(280.f, 288.5f) && !JumpLanded(300.f, 288.5f) && !JumpLanded(250.f, 288.5f),
          "landed: at the surface or a little under it");
    Check(PlayerHasJumped(500.f, 5.f, 645.6f) && !PlayerHasJumped(640.f, 5.f, 645.6f) && !PlayerHasJumped(500.f, 200.f, 645.6f),
          "a player has jumped when well under the take-off and near it");
    Check(AtJumpEdge(3.f, 1.f) && !AtJumpEdge(12.f, 0.f) && !AtJumpEdge(3.f, 20.f), "at the edge");
    Check(MemberStaysBelow(290.f, 645.f, 288.5f) && !MemberStaysBelow(290.f, 290.f, 288.5f) && !MemberStaysBelow(645.f, 645.f, 288.5f),
          "a member below stays while the leader is above");
    Check(RunBackNeedsJump(645.f, 290.f, 288.5f) && !RunBackNeedsJump(645.f, 645.f, 288.5f) && !RunBackNeedsJump(290.f, 290.f, 288.5f),
          "a run back above a leader below takes the jump");
    // the gather
    JumpGatherFacts g;
    Check(DecideJumpGather(g) == JumpGather::Go, "everyone here, healed, quiet: go");
    g.anyInCombat = true;
    Check(DecideJumpGather(g) == JumpGather::Wait, "a fight: wait");
    g.msGathering = kJumpGatherMaxMs + 1;
    Check(DecideJumpGather(g) == JumpGather::Wait, "a fight is waited out whatever the clock says");
    g.anyInCombat = false;
    g.msGathering = 0;
    g.minHealthPct = 60;
    Check(DecideJumpGather(g) == JumpGather::Wait, "not healed: wait");
    g.minHealthPct = 100;
    g.botsNotAtEdge = 1;
    Check(DecideJumpGather(g) == JumpGather::Wait, "a bot not at the edge: wait");
    g.botsNotAtEdge = 0;
    g.deadAbove = 1;
    Check(DecideJumpGather(g) == JumpGather::Wait, "someone dead above: wait for the run back");
    g.deadAbove = 0;
    g.playersAway = 1;
    Check(DecideJumpGather(g) == JumpGather::Wait, "a real player away from the edge: nobody is left behind");
    g.msGathering = kJumpGatherMaxMs;
    Check(DecideJumpGather(g) == JumpGather::GoTimeout, "the wait is bounded");
    g.msGathering = 0;
    g.playerJumped = true;
    g.botsNotAtEdge = 2;
    g.minHealthPct = 30;
    Check(DecideJumpGather(g) == JumpGather::Wait, "the player went first: the bots come to the edge first");
    g.msGathering = kJumpTurnMaxMs;
    Check(DecideJumpGather(g) == JumpGather::GoPlayerJumped, "...for a turn's wait, then they follow, hurt or not");
    g.msGathering = 0;
    g.botsNotAtEdge = 0;
    Check(DecideJumpGather(g) == JumpGather::GoPlayerJumped, "at the edge they follow at once");
    g.anyInCombat = true;
    Check(DecideJumpGather(g) == JumpGather::Wait, "a fight is waited out even then");
    g.anyInCombat = false;
    g = JumpGatherFacts();
    g.leaderAtEdge = false;
    Check(DecideJumpGather(g) == JumpGather::Wait, "the leader away from the edge: nothing starts");
    g.playerJumped = true;
    g.msGathering = kJumpGatherMaxMs;
    Check(DecideJumpGather(g) == JumpGather::Wait, "...not for a player who went first, not after the wait either");
    // who is left out of the party's facts: a living member below while the leader is above - a bot or a real player
    Check(MemberLeftOut(true, true, 290.f, 645.f, 288.5f), "a living member below the drop, the leader above: left out");
    Check(!MemberLeftOut(false, true, 290.f, 645.f, 288.5f) && !MemberLeftOut(true, false, 290.f, 645.f, 288.5f),
          "a dead member and one on another map are not");
    Check(!MemberLeftOut(true, true, 645.f, 645.f, 288.5f) && !MemberLeftOut(true, true, 290.f, 290.f, 288.5f),
          "nor one on the leader's side");
    // the follow holds
    Check(MemberHeldByJump(false, false, true, false) && MemberHeldByJump(false, false, false, true),
          "a bot on the other side of the drop from the leader is held, whatever the order does");
    Check(!MemberHeldByJump(false, true, false, false) && !MemberHeldByJump(false, false, true, true),
          "same side, no order running: it follows");
    Check(MemberHeldByJump(true, true, false, false) && MemberHeldByJump(true, false, true, true),
          "the order runs: a bot at the edge waits its turn, and every bot once the leader is down");
    Check(MemberHeldByJump(true, false, false, false, true) && !MemberHeldByJump(false, false, false, false, true),
          "the leader in the air counts as gone for a bot that follows it - while the order runs");
    // in the air: sent, within the flight's bound and margin, not yet on the landing - the one condition every stop,
    // clear and hold looks at (DungeonLead::JumpAirborne, DungeonLead::MidJump)
    Check(JumpAirborne(true, 0, 645.f, 288.5f) && JumpAirborne(true, 12000, 450.f, 288.5f),
          "sent and high above the landing: in the air");
    Check(!JumpAirborne(false, 3000, 600.f, 288.5f), "never sent: not in the air");
    Check(!JumpAirborne(true, 5000, 289.f, 288.5f) && !JumpAirborne(true, 5000, 280.f, 288.5f),
          "on the landing (or sunk in the deep water): landed, an ordinary bot again");
    Check(JumpAirborne(true, kJumpFlightMaxMs, 400.f, 288.5f) && !JumpAirborne(true, kJumpFlightMaxMs + kJumpFlightMarginMs, 400.f, 288.5f),
          "the flight's bound plus its margin ends it, landed or not");
    Check(!HoldStopsLeader(true, false, true, JumpAirborne(true, 4000, 500.f, 288.5f)) &&
              HoldStopsLeader(true, false, true, JumpAirborne(false, 0, 645.f, 288.5f)),
          "the hold stops a walking leader - not one in its jump");
    // nothing new starts while paused, held for the player, or with the player gone
    Check(!JumpStartHeld(false, false, false), "a bot-only session (no player hold, no master) is never held");
    Check(JumpStartHeld(true, false, false) && JumpStartHeld(false, true, false) && JumpStartHeld(false, false, true),
          "paused, on the player hold, or the master gone: held");
    Check(!JumpStartHeld(false, true, true, true) && !JumpStartHeld(false, false, true, true),
          "a master who lies dead below the drop is not waited for: the way to him is the jump");
    Check(JumpStartHeld(true, true, true, true) && JumpStartHeld(true, false, false, false, true),
          "...but a pause is always obeyed, whatever else lets the party go");
    Check(!JumpStartHeld(false, true, true, false, true) && !JumpStartHeld(false, false, true, false, true) &&
              JumpStartHeld(false, false, true, false, false),
          "the leader goes to a bot below that fights although the master is dead or offline - not otherwise");
    Check(!JumpStartHeld(false, true, true, false, false, true) && !JumpStartHeld(false, false, true, false, false, true),
          "the leader is down or in the air: the bots above are not held for the player any more");
    Check(JumpStartHeld(true, true, true, false, false, true) && JumpStartHeld(false, false, true, false, false, false),
          "...a pause still holds, and a leader still above does hold for the player");
    // a member's flight as its gate keeps it: it ends at the landing, at the bound, and with the member's death
    Check(JumpFlightLive(true, 3000, 500.f, 288.5f) && !JumpFlightLive(false, 3000, 500.f, 288.5f),
          "in the air: the flight stands; dead: it ends");
    Check(!JumpFlightLive(true, 3000, 290.f, 288.5f) && !JumpFlightLive(true, kJumpFlightMaxMs + kJumpFlightMarginMs, 500.f, 288.5f),
          "on the landing or past the bound (also with nothing that ends it): it ends");
    // the recovery during the jump sees the missing player and nothing it would move anybody for
    Check(JumpRecoveryObserved(true, RecoveryReason::MasterUnavailable) == RecoveryReason::MasterUnavailable &&
              JumpRecoveryObserved(true, RecoveryReason::MasterTooFar) == RecoveryReason::MasterTooFar,
          "while the party jumps the player's absence is still observed");
    Check(JumpRecoveryObserved(true, RecoveryReason::PartyFragmented) == RecoveryReason::None &&
              JumpRecoveryObserved(true, RecoveryReason::MemberLost) == RecoveryReason::None &&
              JumpRecoveryObserved(true, RecoveryReason::MemberDead) == RecoveryReason::None &&
              JumpRecoveryObserved(true, RecoveryReason::PersistentWait) == RecoveryReason::None,
          "...and nothing else, so that no straggler is walked or brought");
    Check(JumpRecoveryObserved(false, RecoveryReason::PartyFragmented) == RecoveryReason::PartyFragmented,
          "off the jump nothing changes");
    {
        JumpGatherFacts eat;
        eat.anyEating = true;
        eat.leaderAtEdge = true;
        eat.msGathering = 1000;
        Check(DecideJumpGather(eat) == JumpGather::Wait, "a member at his meal is waited for");
        eat.msGathering = kJumpGatherMaxMs;
        Check(DecideJumpGather(eat) == JumpGather::GoTimeout, "...for the 3 minutes");
        eat.anyEating = false;
        eat.msGathering = 1000;
        Check(DecideJumpGather(eat) == JumpGather::Go, "...and no longer than he eats");
    }
    Check(JumpGatherClockRuns(true, false) && !JumpGatherClockRuns(false, false) && !JumpGatherClockRuns(true, true),
          "the gather's clock runs at the edge when nothing holds it - not while held, not away from the edge");
    Check(!MemberHeldByJump(true, false, false, false), "a bot on its way to the edge follows the leader there while the leader is up");
    Check(ClearsFollowGenerator(true, false, true) && !ClearsFollowGenerator(true, true, true) &&
              !ClearsFollowGenerator(false, false, true) && !ClearsFollowGenerator(true, false, false),
          "a held bot loses the core's follow movement - never in flight, never when it has none");
    Check(LeaderFollowBlocked(true, false, false, false) && LeaderFollowBlocked(true, false, true, false) &&
              !LeaderFollowBlocked(false, false, false, false) && LeaderFollowBlocked(false, true, false, false) &&
              !LeaderFollowBlocked(false, true, true, false),
          "the leader's follow action: held by the jump (also in a fight), by the dead player's hold out of combat only");
    Check(LeaderFollowBlocked(false, false, false, true) && !LeaderFollowBlocked(false, false, true, true),
          "a leader that prepares a pull does not go back to its master, unless a fight runs");
    Check(StatePreparesPull(LeadState::PrePull) && StatePreparesPull(LeadState::Pulling) && StatePreparesPull(LeadState::BossPrep) &&
              !StatePreparesPull(LeadState::Travelling) && !StatePreparesPull(LeadState::WaitingReady) &&
              !StatePreparesPull(LeadState::Recovery) && !StatePreparesPull(LeadState::Combat),
          "only the states between the arrival and the fight prepare a pull");
    Check(std::string(ToString(JumpGather::GoTimeout)) == "timeout" && std::string(ToString(JumpPhase::Jumping)) == "jumping" &&
              std::string(ToString(DropPlacement::TooWide)) == "too_wide",
          "names");
    // the order: tank first, the leader last
    int waiting = -2;
    std::vector<JumpMember> m(4);
    m[0].leader = true;
    m[1].tank = true;
    for (auto& x : m)
        x.alive = x.atEdge = true;
    Check(NextJumper(m, waiting) == 1 && waiting == -1, "the tank goes first");
    m[1].sent = true;
    Check(NextJumper(m, waiting) == 2, "then the others in order");
    m[2].sent = true;
    Check(NextJumper(m, waiting) == 3, "...");
    m[3].sent = true;
    Check(NextJumper(m, waiting) == 0, "the leader goes last");
    m[0].sent = true;
    Check(NextJumper(m, waiting) == -1 && waiting == -1, "all have gone");
    // a tank that is the leader goes first
    m.assign(3, JumpMember());
    for (auto& x : m)
        x.alive = x.atEdge = true;
    m[2].leader = m[2].tank = true;
    Check(NextJumper(m, waiting) == 2, "a leader that tanks is the first");
    Check(NextJumper(m, waiting, true) == 0, "with a real player in the party the leader goes last: the others first");
    m[0].sent = m[1].sent = true;
    Check(NextJumper(m, waiting, true) == 2, "...and then it does");
    Check(LeaderMayJump(false, 0) && !LeaderMayJump(true, 0) && !LeaderMayJump(true, kJumpMarkerMaxMs - 1) &&
              LeaderMayJump(true, kJumpMarkerMaxMs),
          "the leader marks the hole for a player who has not jumped, for a bounded time");
    Check(kJumpFlightMaxMs >= 20000 && kJumpFlightMaxMs > 357.f / kJumpSpeedXY * 1000.f, "a flight at the core's spline speed fits in its bound");
    // a member not at the edge holds the line; one dead or already below is passed over
    m.assign(3, JumpMember());
    for (auto& x : m)
        x.alive = x.atEdge = true;
    m[0].tank = true;
    m[0].atEdge = false;
    Check(NextJumper(m, waiting) == -1 && waiting == 0, "the tank is not at the edge yet: its turn is waited for");
    m[0].alive = false;
    Check(NextJumper(m, waiting) == 1, "a dead tank is passed over");
    m[1].below = true;
    Check(NextJumper(m, waiting) == 2, "a member already below is passed over");
    // the turns
    Check(!JumpTurnReady(1000, true), "the spacing comes first");
    Check(JumpTurnReady(kJumpSpacingMs, true), "the last jumper is down");
    Check(!JumpTurnReady(kJumpSpacingMs, false), "...not yet down");
    Check(JumpTurnReady(kJumpFlightMaxMs, false), "the flight's bound");
    Check(JumpStepFinished(JumpPhase::Done, true) && JumpStepFinished(JumpPhase::None, true) &&
              !JumpStepFinished(JumpPhase::Jumping, true) && !JumpStepFinished(JumpPhase::Done, false),
          "the step is finished once the leader is down and the order has run");
}

// A living bot of a session is teleported out of its dungeon: the instance reset and a teleport that
// keeps coming are let through, anything else is cancelled once.
void TestForcedExit()
{
    // the reset shows as a live dungeon map without its instance save
    Check(InstanceWasReset(true, false), "a dungeon map whose save is gone was reset");
    Check(!InstanceWasReset(true, true), "a dungeon map with its save was not");
    Check(!InstanceWasReset(false, false), "a map that is no dungeon has no instance save to lose");

    // an ordinary stray teleport out of the dungeon is cancelled
    SessionTeleportFacts f;
    Check(DecideSessionTeleport(f) == SessionTeleport::Cancel, "a first teleport out is cancelled");
    f.cancelsInRow = kTeleportCancelLimit - 1;
    Check(DecideSessionTeleport(f) == SessionTeleport::Cancel, "still cancelled one short of the limit");

    // the core's reset is let through at once, whatever came before
    f = SessionTeleportFacts();
    f.instanceReset = true;
    Check(DecideSessionTeleport(f) == SessionTeleport::AllowInstanceReset, "the reset's teleport is let through");
    f.cancelsInRow = 3;
    Check(DecideSessionTeleport(f) == SessionTeleport::AllowInstanceReset, "the reset wins over the count");

    // a teleport that comes every tick is cancelled a few times, then let through - never for ever
    uint32_t cancels = 0;
    uint32_t attempts = 0;
    SessionTeleport verdict = SessionTeleport::Cancel;
    while (verdict == SessionTeleport::Cancel && attempts < 1000)
    {
        SessionTeleportFacts g;
        g.cancelsInRow = CancelsInRow(cancels, 100);  // one attempt every 100 ms
        verdict = DecideSessionTeleport(g);
        ++attempts;
        if (verdict == SessionTeleport::Cancel)
            cancels = g.cancelsInRow + 1;
    }
    Check(verdict == SessionTeleport::AllowRepeated, "a teleport that keeps coming is let through");
    Check(attempts == kTeleportCancelLimit + 1, "after exactly the limit of cancels");

    // the row is broken by a pause: a teleport that comes now and then is cancelled each time
    Check(CancelsInRow(4, kTeleportRepeatGapMs - 1) == 4, "within the gap the row goes on");
    Check(CancelsInRow(4, kTeleportRepeatGapMs) == 0, "after the gap a new row starts");
    Check(CancelsInRow(0, 0) == 0, "no cancels, no row");
    SessionTeleportFacts slow;
    slow.cancelsInRow = CancelsInRow(kTeleportCancelLimit * 3, 30000);
    Check(DecideSessionTeleport(slow) == SessionTeleport::Cancel, "a teleport every half minute is cancelled every time");

    // what is noted for the session: the first reason stands, the reset is not hidden by a repeat
    Check(MergeForcedExit(ForcedExit::None, ForcedExit::TeleportRepeated) == ForcedExit::TeleportRepeated, "first note");
    Check(MergeForcedExit(ForcedExit::InstanceReset, ForcedExit::TeleportRepeated) == ForcedExit::InstanceReset,
          "a later repeat does not replace the reset");
    Check(MergeForcedExit(ForcedExit::TeleportRepeated, ForcedExit::InstanceReset) == ForcedExit::InstanceReset,
          "the reset replaces an earlier repeat");
    Check(MergeForcedExit(ForcedExit::InstanceReset, ForcedExit::InstanceReset) == ForcedExit::InstanceReset,
          "the same note twice is one");

    // the close-out
    Check(DecideForcedExit(ForcedExit::None, false) == ForcedExitStep::Nothing, "nothing noted, nothing done");
    Check(DecideForcedExit(ForcedExit::None, true) == ForcedExitStep::Nothing, "nothing noted, whatever the result");
    Check(DecideForcedExit(ForcedExit::InstanceReset, false) == ForcedExitStep::End, "noted: the run ends with it");
    Check(DecideForcedExit(ForcedExit::TeleportRepeated, false) == ForcedExitStep::End, "noted repeat: the run ends");
    Check(DecideForcedExit(ForcedExit::InstanceReset, true) == ForcedExitStep::Forget,
          "a run with its result written keeps it; the note is dropped");

    // one line for a real player's party, none for bots
    Check(!ForcedExitSay(ForcedExit::InstanceReset, true).empty(), "a real player is told of the reset");
    Check(!ForcedExitSay(ForcedExit::TeleportRepeated, true).empty(), "a real player is told of the repeated teleport");
    Check(ForcedExitSay(ForcedExit::InstanceReset, false).empty(), "a party of bots is told nothing");
    Check(ForcedExitSay(ForcedExit::None, true).empty(), "no reason, no line");
    Check(ForcedExitSay(ForcedExit::InstanceReset, true).find('\n') == std::string::npos, "one line");
}

void TestGearBand()
{
    // level tiers: numbers and min/mid/max of the dungeon's finder range (Deadmines 15-25)
    uint32_t bad = 99;
    auto tiers = ParseLevelTiers("15,20,25", 15, 25, &bad);
    Check(tiers == std::vector<uint32_t>({15, 20, 25}) && bad == 0, "tiers by number");
    tiers = ParseLevelTiers("min mid,max", 15, 25, &bad);
    Check(tiers == std::vector<uint32_t>({15, 20, 25}) && bad == 0, "tiers by min, mid and max");
    tiers = ParseLevelTiers("14,20,26,x,20,mid,0", 15, 25, &bad);
    Check(tiers == std::vector<uint32_t>({20}) && bad == 4, "a level outside the finder range is no tier; none twice");
    Check(ParseLevelTiers("", 15, 25, &bad).empty() && bad == 0, "no tiers: the dungeon's target level as before");
    Check(ParseLevelTiers("max,min", 16, 26).front() == 26, "the order of the list is kept");
    tiers = ParseLevelTiers("17,20,25", 15, 25, &bad);
    Check(tiers == std::vector<uint32_t>({17, 20, 25}) && bad == 0, "a lowest tier above the finder's lowest level is a tier");

    // tier of a run: every party of the set meets every tier equally often, whatever the sizes
    {
        std::vector<uint32_t> const t3 = {15, 20, 25};
        std::map<std::pair<uint32_t, uint32_t>, int> grid;  // (party index, tier)
        for (uint32_t pass = 1; pass <= 12; ++pass)
            ++grid[{(pass - 1) % 4, TierForRun(t3, 4, pass, 0)}];
        bool even = grid.size() == 12;
        for (auto const& g : grid)
            even = even && g.second == 1;
        Check(even, "a set of four over three tiers: each pair once in 12 passes");
        std::map<std::pair<uint32_t, uint32_t>, int> two;
        for (uint32_t pass = 1; pass <= 8; ++pass)
            ++two[{(pass - 1) % 4, TierForRun({15, 25}, 4, pass, 0)}];
        bool evenTwo = two.size() == 8;
        for (auto const& g : two)
            evenTwo = evenTwo && g.second == 1;
        Check(evenTwo, "four parties over two tiers: no party is tied to one tier");
        Check(TierForRun({}, 4, 3, 0) == 0, "no tiers, no tier");
        Check(TierForRun(t3, 0, 1, 0) == 15 && TierForRun(t3, 1, 2, 0) == 20, "an empty set counts as one slot");
        Check(TierForRun(t3, 1, 1, 2) == 25, "the dungeon's place shifts the tier");
    }

    // roles by the facts of the class AI
    Check(BandRoleFor(1, 2, true, false) == BandRole::Tank && BandRoleFor(1, 0, false, false) == BandRole::Melee, "warrior roles");
    Check(BandRoleFor(2, 0, false, true) == BandRole::Healer && BandRoleFor(2, 2, false, false) == BandRole::Melee &&
              BandRoleFor(2, 1, true, false) == BandRole::Tank, "paladin roles");
    Check(BandRoleFor(11, 1, true, false) == BandRole::Tank && BandRoleFor(11, 1, false, false) == BandRole::Melee &&
              BandRoleFor(11, 0, false, false) == BandRole::Caster && BandRoleFor(11, 2, false, true) == BandRole::Healer,
          "druid roles");
    Check(BandRoleFor(5, 2, false, false) == BandRole::Caster && BandRoleFor(5, 1, false, true) == BandRole::Healer, "priest roles");
    Check(BandRoleFor(7, 1, false, false) == BandRole::Melee && BandRoleFor(7, 0, false, false) == BandRole::Caster, "shaman roles");
    Check(BandRoleFor(3, 0, false, false) == BandRole::Hunter && BandRoleFor(4, 0, false, false) == BandRole::Melee &&
              BandRoleFor(8, 0, false, false) == BandRole::Caster, "hunter, rogue, mage roles");

    // the band file and the outfit
    std::string const file =
        "# comment\n#tier\t20\t12\t26\t4\t5\n#tier\t15\t7\t21\t2\t3\n"
        "class\trole\ttier\tslot\trank\tpick\titem\tname\tilvl\treq\tquality\tsource\tfrom\tscore\n"
        "priest\thealer\t15\thead\t1\t1\t90\tA Cap\t15\t10\t2\tloot\tx\t2.0\n"
        "priest\thealer\t20\thead\t1\t1\t100\tA Hood\t22\t18\t2\tloot\tx\t5.0\n"
        "priest\thealer\t20\thead\t2\t0\t101\tAn Alternate\t22\t18\t2\tloot\tx\t4.0\n"
        "priest\thealer\t20\tfinger\t1\t1\t110\tRing One\t20\t15\t2\tquest\tx\t3.0\n"
        "priest\thealer\t20\tfinger\t2\t1\t111\tRing Two\t21\t16\t3\tquest\tx\t3.0\n"
        "priest\thealer\t20\tfinger\t3\t1\t112\tRing Three\t21\t16\t3\tquest\tx\t3.0\n"
        "priest\thealer\t20\tchest\t1\t1\t120\tToo High\t25\t21\t2\tcraft\tx\t9.0\n"
        "priest\thealer\t20\tback\t1\t1\t130\tAn Epic\t30\t18\t4\tloot\tx\t9.0\n"
        "warrior\ttank\t20\tmainhand\t1\t1\t200\tA Sword\t21\t17\t2\tloot\tx\t9.0\n"
        "warrior\ttank\t20\toffhand\t1\t1\t201\tA Shield\t21\t17\t3\tloot\tx\t9.0\n"
        "nobody\ttank\t20\toffhand\t1\t1\t201\tA Shield\t21\t17\t3\tloot\tx\t9.0\n"
        "short line\n";
    uint32_t badLines = 99;
    GearBands const bands = ParseGearBands(file, &badLines);
    Check(!bands.Empty() && badLines == 2, "a class that does not exist and a short line are counted, not read");
    Check(bands.Tier(20) && bands.Tier(20)->ilvlLo == 12 && bands.Tier(20)->ilvlHi == 26 && bands.Tier(20)->maxBlue == 4 &&
              bands.Tier(20)->minItems == 5 && bands.Tier(15) && !bands.Tier(25),
          "the tier lines are read in any order");
    Check(bands.items.at(20).count(101) == 1 && bands.items.at(20).count(200) == 1, "every item of the tier is known");
    auto const outfit = OutfitFor(bands, 5, BandRole::Healer, 20, 20);
    std::set<uint32_t> got;
    std::map<uint32_t, int> slotOf;
    for (OutfitPiece const& p : outfit)
    {
        got.insert(p.item);
        slotOf[p.item] = p.slot;
    }
    Check(got == std::set<uint32_t>({100, 110, 111, 130 * 0 + 0}) || got == std::set<uint32_t>({100, 110, 111}),
          "the outfit is the marked rows within the level: no alternate, no third ring, nothing above the level, no epic");
    Check(slotOf[100] == 0 && slotOf[110] == 10 && slotOf[111] == 11, "the second ring goes in the second finger slot");
    Check(OutfitFor(bands, 5, BandRole::Healer, 18, 18).empty() && OutfitFor(bands, 9, BandRole::Caster, 20, 20).empty(),
          "no rows, no outfit");
    Check(OutfitFor(bands, 5, BandRole::Healer, 20, 15).size() == 1, "a character below the required levels takes what it can");
    Check(OutfitFor(bands, 1, BandRole::Tank, 20, 20).size() == 2, "a warrior tank has its weapon and its shield");

    // the fit of a member
    BandTier const band = *bands.Tier(20);
    auto facts = [](uint32_t level, double avg, uint32_t items, uint32_t uncommon, uint32_t rare, uint32_t epic,
                    uint32_t maxReq, int off = -1) {
        FitFacts f;
        f.level = level;
        f.gear.items = items;
        f.gear.avgItemLevel = avg;
        f.gear.uncommon = uncommon;
        f.gear.rare = rare;
        f.gear.epic = epic;
        f.gear.common = items - uncommon - rare - epic;
        f.maxReqLevel = maxReq;
        f.offBand = off;
        return f;
    };
    Check(Fits(facts(20, 20.0, 10, 8, 2, 0, 20, 0), 20, &band), "a member at the tier, in the band: fits");
    Check(FitReasons(facts(21, 20.0, 10, 8, 2, 0, 20), 20, &band) == std::vector<std::string>({"level"}), "a level above the tier");
    Check(FitReasons(facts(19, 20.0, 10, 8, 2, 0, 19), 20, &band) == std::vector<std::string>({"level"}), "a level below the tier");
    Check(FitReasons(facts(20, 20.0, 10, 8, 2, 0, 21), 20, &band) == std::vector<std::string>({"req_level"}), "an item needs more than the level");
    Check(FitReasons(facts(20, 20.0, 10, 8, 2, 1, 20), 20, &band) == std::vector<std::string>({"epic"}), "an epic item");
    Check(FitReasons(facts(20, 20.0, 10, 4, 5, 0, 20), 20, &band) == std::vector<std::string>({"blue"}), "more blue than the band allows");
    Check(FitReasons(facts(20, 20.0, 10, 3, 1, 0, 20), 20, &band) == std::vector<std::string>({"quality"}), "mostly white is no band");
    Check(FitReasons(facts(20, 11.5, 10, 8, 2, 0, 20), 20, &band) == std::vector<std::string>({"item_level"}), "item level below the band");
    Check(FitReasons(facts(20, 26.5, 10, 8, 2, 0, 20), 20, &band) == std::vector<std::string>({"item_level"}), "item level above the band");
    Check(Fits(facts(20, 12.0, 10, 8, 2, 0, 20), 20, &band) && Fits(facts(20, 26.0, 10, 8, 2, 0, 20), 20, &band),
          "the band's own limits are in it");
    Check(FitReasons(facts(20, 20.0, 4, 4, 0, 0, 20), 20, &band) == std::vector<std::string>({"items"}), "too few slots filled");
    Check(FitReasons(facts(20, 20.0, 10, 8, 2, 0, 20, 2), 20, &band) == std::vector<std::string>({"off_band"}), "items that no row names");
    Check(FitReasons(facts(20, 20.0, 0, 0, 0, 0, 0), 20, &band) == std::vector<std::string>({"items"}), "a naked member has no gear");
    Check(FitReasons(facts(15, 20.0, 10, 8, 2, 0, 15), 15, nullptr) == std::vector<std::string>({"no_band"}), "no band for the tier");
    Check(FitReasons(facts(16, 20.0, 10, 8, 2, 0, 15), 15, nullptr).size() == 2, "a wrong level and no band are both said");
    Check(FitReasons(facts(21, 11.0, 3, 0, 0, 3, 25), 20, &band).size() == 6, "every reason is listed");

    // generated compositions
    for (uint32_t level : {15u, 20u, 25u, 60u})
    {
        std::set<std::string> distinct;
        bool valid = true, reproducible = true;
        for (uint32_t pass = 1; pass <= 200; ++pass)
        {
            uint64_t const seed = MixSeed(7, pass % 5, pass);
            std::vector<MixedSeat> const seats = MixComposition(seed, level);
            valid = valid && seats.size() == 5 && seats[0].role == 0 && seats[1].role == 1 && seats[2].role == 2 &&
                    seats[3].role == 2 && seats[4].role == 2;
            std::map<uint8_t, int> perClass;
            std::set<std::pair<uint8_t, int>> dps;
            for (MixedSeat const& m : seats)
            {
                bool inCatalog = false;
                for (MixSeat const& c : MixCatalog())
                    inCatalog = inCatalog || (c.role == m.role && c.classId == m.classId && c.specNo == m.specNo && c.minLevel <= level);
                valid = valid && inCatalog && ++perClass[m.classId] <= 2;
                if (m.role == 2)
                    valid = valid && dps.insert({m.classId, m.specNo}).second;
            }
            reproducible = reproducible && MixPartyId(seats) == MixPartyId(MixComposition(seed, level));
            distinct.insert(MixPartyId(seats));
        }
        Check(valid, "every composition has a tank, a healer and three damage dealers the level can field");
        Check(reproducible, "a composition is a function of its seed");
        Check(distinct.size() > 20, "the seeds make many different compositions");
    }
    {
        // the facts of the level: no paladin tank below 16, no death knight below 55, no Feral druid as damage
        bool paladinTankAt15 = false, dkAt25 = false, feralDps = false, paladinTankAt20 = false;
        for (uint32_t pass = 1; pass <= 300; ++pass)
        {
            for (MixedSeat const& m : MixComposition(MixSeed(1, 0, pass), 15))
                paladinTankAt15 = paladinTankAt15 || (m.role == 0 && m.classId == 2);
            for (MixedSeat const& m : MixComposition(MixSeed(1, 0, pass), 20))
            {
                paladinTankAt20 = paladinTankAt20 || (m.role == 0 && m.classId == 2);
                feralDps = feralDps || (m.role == 2 && m.classId == 11 && m.specNo == 1);
            }
            for (MixedSeat const& m : MixComposition(MixSeed(1, 0, pass), 25))
                dkAt25 = dkAt25 || m.classId == 6;
        }
        Check(!paladinTankAt15 && paladinTankAt20, "a Protection paladin tanks from 16, not at 15");
        Check(!dkAt25 && !feralDps, "no death knight below 55, no Feral druid as a damage dealer");
        Check(MixComposition(5, 9).empty(), "a level nobody can fill has no composition");
        Check(MixPartyId(MixComposition(MixSeed(1, 0, 1), 20)).size() == 8 && MixPartyId({}).substr(0, 2) == "MX", "the id of a composition");
        Check(!MixRun(0, 5) && MixRun(100, 5), "0 percent: never, 100 percent: always");
        uint32_t taken = 0;
        for (uint32_t pass = 1; pass <= 1000; ++pass)
            taken += MixRun(30, MixSeed(3, 1, pass));
        Check(taken > 240 && taken < 360, "30 percent of the runs take a generated composition");
        Check(MixRun(30, MixSeed(3, 1, 9)) == MixRun(30, MixSeed(3, 1, 9)), "the choice is a function of the run");
    }

    // a tier line without a row is no band (the lookup of its items must not fail)
    {
        std::string const file =
            "#tier\t15\t7\t21\t4\t8\n#tier\t20\t12\t26\t4\t9\n"
            "class\trole\ttier\tslot\trank\tpick\titem\tname\tilvl\treq\tquality\tsource\tfrom\tscore\n"
            "priest\thealer\t15\thead\t1\t1\t1001\tHat\t15\t10\t2\tquest\tq\t5\n";
        uint32_t invalid = 0;
        GearBands const b = ParseGearBands(file, &invalid);
        Check(b.Tier(15) && !b.Tier(20) && b.items.count(15) && !b.items.count(20) && !b.Empty(),
              "a tier with no rows is dropped, one with rows stays");
    }
    {
        // a rank-two weapon of the same item for the other hand is not worn twice
        std::string const file =
            "#tier\t15\t7\t21\t4\t8\n"
            "class\trole\ttier\tslot\trank\tpick\titem\tname\tilvl\treq\tquality\tsource\tfrom\tscore\n"
            "rogue\tmelee\t15\tmainhand\t1\t1\t3848\tKnife\t15\t10\t2\tquest\tq\t5\n"
            "rogue\tmelee\t15\toffhand\t1\t1\t3848\tKnife\t15\t10\t2\tquest\tq\t5\n";
        GearBands const b = ParseGearBands(file);
        auto const out = OutfitFor(b, 4, BandRole::Melee, 15, 15);
        Check(out.size() == 1 && out[0].item == 3848, "an item is worn once");
    }

    // with every party fit setting off, the records are what they always were
    {
        std::string const base = JsonLine().Str("record", "run_result").Num("lfg_id", uint32_t(6)).Done();
        JsonLine start;
        start.Str("record", "run_result");
        AddResultFit(start, PartyFitOn("", 0, false, false), 20, 20);
        start.Num("lfg_id", uint32_t(6));
        Check(start.Done() == base, "a run result is unchanged with the party fit off");
        JsonLine camp;
        camp.Str("record", "campaign_started");
        AddCampaignFit(camp, PartyFitOn("", 0, false, false), "", 0, 0, false, false);
        Check(camp.Done() == JsonLine().Str("record", "campaign_started").Done(), "a campaign start is unchanged with the party fit off");
        JsonLine st;
        st.Str("party_id", "P1");
        AddStartFit(st, 0, "");
        Check(st.Done() == JsonLine().Str("party_id", "P1").Done(), "a start event is unchanged without a tier or a fit");
        JsonLine on;
        AddStartFit(on, 20, "");
        Check(on.Done().find("\"tier\":20") != std::string::npos && on.Done().find("\"fit\":null") != std::string::npos,
              "a start event of a run at a tier carries it");
        Check(PartyFitOn("15", 0, false, false) && PartyFitOn("", 10, false, false) && PartyFitOn("", 0, true, false) &&
                  PartyFitOn("", 0, false, true),
              "each party fit setting turns the fields on");
        JsonLine camp2;
        AddCampaignFit(camp2, true, "15,20", 30, 7, true, false);
        Check(camp2.Done() == "{\"level_tiers\":\"15,20\",\"party_mix\":30,\"party_mix_seed\":7,\"gear_bands\":true,\"fit_check\":false}",
              "the campaign fields with the party fit on");
    }
}

// ---- capability table, route needs, spellbook check ---------------------------------------------------------------------
namespace
{
    // A small table: a warrior tank (Protection is tree 2), a mage and a hunter, with the columns of the real file.
    constexpr char const* kMiniTable =
        "# comment\n"
        "class\tspec\tcategory\tsubtype\ttag\tspell\trank\tchain\tname\tplayer\tpool\tpool_any\tplayer_source\tpool_source\tneeds\n"
        "warrior\t*\ttaunt\tsingle\t\t355\t1\t355\tTaunt\t10-80\t10-80\t10-80\tquest:1498@10\tfactory\tform:defensive_stance\n"
        "warrior\t*\tinterrupt\tmelee\t\t72\t1\t72\tShield Bash\t12-80\t12-80\t12-80\ttrainer:1@12\ttrainer:1@12\t-\n"
        "warrior\t*\tinterrupt\tmelee\t\t1671\t2\t72\tShield Bash\t24-80\t24-80\t24-80\ttrainer:1@24\ttrainer:1@24\t-\n"
        "mage\t*\tcc\thumanoid\tpolymorph\t118\t1\t118\tPolymorph\t8-80\t8-80\t8-80\ttrainer:8@8\ttrainer:8@8\t-\n"
        "mage\t*\tcc\thumanoid\tpolymorph\t12824\t2\t118\tPolymorph\t14-80\t14-80\t14-80\ttrainer:8@14\ttrainer:8@14\t-\n"
        "mage\t*\tcc\tany\troots\t122\t1\t122\tFrost Nova\t10-80\t10-80\t10-80\ttrainer:8@10\ttrainer:8@10\t-\n"
        "mage\t1\taoe\tarea\t\t11113\t1\t11113\tBlast Wave\t30-80\t35-79\t35-79\ttalent:1.4.0\ttalent:1.4.0\t-\n"
        "hunter\t*\tcc\tany\ttrap\t1499\t1\t1499\tFreezing Trap\t20-80\t20-80\t20-80\ttrainer:7@20\ttrainer:7@20\tvia:trap\n"
        "warrior\t*\ttaunt\tsingle\t\t694\t1\t694\tMocking Blow\t16-80\t16-80\t16-80\ttrainer:1@16\ttrainer:1@16\tform:battle_stance|defensive_stance;melee_weapon\n"
        "hunter\t*\ttaunt\tsingle\t\t20736\t1\t20736\tDistracting Shot\t40-80\t40-80\t40-80\ttrainer:7@40\ttrainer:7@40\tranged_weapon;ammo\n"
        "priest\t*\theal\tdirect\t\t139\t1\t139\tRenew\t8-80\t8-80\t8-80\ttrainer:5@8\ttrainer:5@8\t-\n"
        "priest\t*\theal\tdirect\t\t6074\t2\t139\tRenew\t14-80\t14-80\t12-80\ttrainer:5@14\ttrainer:5@14+learn_spells\t-\n"
        "mage\t3\tcc\tany\troots\t122\t1\t122\tFrost Nova\t10-80\t10-80\t10-80\ttrainer:8@10\ttrainer:8@10\t-\n"
        "broken line\n";

    constexpr char const* kMiniNeeds =
        "# comment\n"
        "lfg_id\tmap\tstep\tkind\tboss\tcategory\tsubtype\tseverity\tfallback\tbecause\n"
        "6\t36\t0\troute\t\ttaunt\tsingle\tmust\ttank_positioning\ta party\n"
        "6\t36\t1\tboss\tX\tcc\thumanoid\twant\tkill_order\t1 A\n"
        "6\t36\t2\tboss\tY\tcc\thumanoid\twant\tkill_order\t1 A\n"
        "6\t36\t2\tboss\tY\tinterrupt\tranged\twant\tline_of_sight\t2 B\n"
        "7\t36\t1\tboss\tZ\tcc\tundead\twant\tkill_order\t3 C\n";

    std::function<bool(uint32_t)> Knows(std::set<uint32_t> spells)
    {
        return [spells](uint32_t s) { return spells.count(s) > 0; };
    }

    std::string FileText(std::string const& path)
    {
        std::ifstream in(path, std::ios::binary);
        std::stringstream buf;
        buf << in.rdbuf();
        return buf.str();
    }

    char const* CapClassName(uint8_t id)
    {
        static std::pair<uint8_t, char const*> const names[] = {{1, "warrior"}, {2, "paladin"}, {3, "hunter"}, {4, "rogue"},
                                                                 {5, "priest"}, {6, "death_knight"}, {7, "shaman"},
                                                                 {8, "mage"}, {9, "warlock"}, {11, "druid"}};
        for (auto const& n : names)
            if (n.first == id)
                return n.second;
        return "?";
    }

    // The test pool bot of a class, tree and level as the table says it is: it knows what the pool column lists.
    std::function<bool(uint32_t)> PoolBook(CapTable const& t, uint8_t classId, int tab, uint32_t level)
    {
        std::set<uint32_t> have;
        for (CapRow const* r : CapAvailable(t, classId, tab, level, CapScope::Pool))
            have.insert(r->spell);
        return Knows(have);
    }
}

void TestCapability()
{
    // levels
    {
        bool ok = false;
        CapSpans s = ParseCapSpans("12-80,63-80", &ok);
        Check(ok && s.Has(12) && s.Has(80) && !s.Has(11), "capability: a span is read");
        s = ParseCapSpans("5", &ok);
        Check(ok && s.Has(5) && !s.Has(6), "capability: a single level");
        s = ParseCapSpans("-", &ok);
        Check(ok && s.Empty() && !s.Has(1), "capability: never");
        ParseCapSpans("3-2", &ok);
        Check(!ok, "capability: a backwards span is refused");
        ParseCapSpans("x", &ok);
        Check(!ok, "capability: a word is no level");
    }
    // the table and the needs
    uint32_t bad = 0;
    CapTable const mini = ParseCapTable(kMiniTable, &bad);
    Check(mini.rows.size() == 12 && bad == 2, "capability: a table of twelve rows and two lines left out (a short one, a tree 3)");
    Check(CapAvailable(mini, 1, 2, 9, CapScope::Pool).empty(), "capability: a warrior of 9 has none of these");
    Check(CapAvailable(mini, 1, 2, 10, CapScope::Pool, "taunt").size() == 1, "capability: Taunt from 10");
    Check(CapAvailable(mini, 8, 0, 40, CapScope::Pool, "aoe").empty(), "capability: Blast Wave is the Fire tree's");
    Check(CapAvailable(mini, 8, 1, 30, CapScope::Pool, "aoe").empty() && CapAvailable(mini, 8, 1, 30, CapScope::Player, "aoe").size() == 1,
          "capability: a player has it at 30, a pool bot not before 35");
    Check(CapAvailable(mini, 8, 1, 80, CapScope::PoolAny, "aoe").empty(), "capability: and none at 80 in the pool by the table's span");
    std::vector<CapNeed> const needs = ParseCapNeeds(kMiniNeeds, &bad);
    Check(needs.size() == 5 && bad == 0, "capability: five needs");
    Check(CapNeedsOf(needs, 6).size() == 4 && CapNeedsOf(needs, 7).size() == 1, "capability: the needs of a dungeon");
    Check(needs[0].must && needs[0].step == 0 && needs[1].fallback == "kill_order" && !needs[1].must, "capability: a need's fields");

    // a pick: the highest rank, the spellbook decides, a root is the weak kind
    CapNeed const polyNeed = needs[1];
    CapRow const* pick = CapPick(mini, 8, 0, 20, polyNeed, Knows({118, 12824, 122}));
    Check(pick && pick->spell == 12824, "capability: the highest rank of the spells it has");
    pick = CapPick(mini, 8, 0, 20, polyNeed, Knows({118, 122}));
    Check(pick && pick->spell == 118, "capability: the lower rank when that is what it has");
    pick = CapPick(mini, 8, 0, 12, polyNeed, Knows({12824, 122}));
    Check(pick && pick->spell == 122, "capability: a spell the table does not give it at the level is not used (a root is left)");
    pick = CapPick(mini, 8, 0, 20, polyNeed, Knows({122}));
    Check(pick && pick->tag == "roots", "capability: a root serves when nothing better is there");
    Check(!CapPick(mini, 8, 0, 20, polyNeed, Knows({})), "capability: a spellbook without the spell has no pick");
    Check(!CapPick(mini, 8, 0, 7, polyNeed, Knows({118, 12824, 122})), "capability: below its level the table has no Polymorph");
    Check(!CapPick(mini, 1, 2, 20, polyNeed, Knows({118})), "capability: a warrior has no Polymorph");
    CapNeed trap = polyNeed;
    trap.subtype = "beast";
    pick = CapPick(mini, 3, 0, 20, trap, Knows({1499}));
    Check(pick && pick->spell == 1499, "capability: a trap holds a creature of any type");
    Check(!CapPick(mini, 3, 0, 19, trap, Knows({1499})), "capability: no Freezing Trap at 19");

    // the taunt: Taunt, not the melee-weapon Mocking Blow learned later
    {
        CapNeed taunt;
        taunt.category = "taunt";
        taunt.subtype = "single";
        CapRow const* t = CapPick(mini, 1, 2, 20, taunt, Knows({355, 694}));
        Check(t && t->spell == 355, "capability: Taunt is picked before Mocking Blow");
        t = CapPick(mini, 1, 2, 20, taunt, Knows({694}));
        Check(t && t->spell == 694, "capability: Mocking Blow serves when it is all there is");
        Check(!CapNeedsUnchecked(*CapPick(mini, 1, 2, 20, taunt, Knows({355}))), "capability: Taunt has no need to check");
        Check(!CapNeedsUnchecked(*CapPick(mini, 1, 2, 20, taunt, Knows({694}))), "capability: a melee weapon and a stance are the bot's own");
        t = CapPick(mini, 3, 0, 40, taunt, Knows({20736}));
        Check(t && CapNeedsUnchecked(*t), "capability: Distracting Shot wants a ranged weapon and ammunition: not checked");
    }

    // resolving a party's needs
    {
        CapMember tank{1, 2, 20, CapRole::Tank, Knows({355, 72})};
        CapMember mage{8, 0, 20, CapRole::Dps, Knows({118, 12824})};
        std::vector<CapResolution> const r = CapResolve(mini, needs, {mage, tank});
        Check(r.size() == 5 && r[0].Resolved() && r[0].member == 1 && r[0].row->spell == 355, "capability: the tank takes the taunt");
        Check(r[1].Resolved() && r[1].member == 0, "capability: the mage takes the control");
        Check(!r[3].Resolved() || r[3].row->category == "interrupt", "capability: an interrupt is the warrior's Shield Bash");
        Check(r[3].Resolved() && r[3].member == 1 && r[3].row->spell == 72, "capability: the rank 2 is not there at 20");
        Check(!r[4].Resolved(), "capability: nothing holds an undead");
        std::vector<CapNoTool> const none = CapNoTools(r);
        Check(none.size() == 1 && none[0].category == "cc" && none[0].subtype == "undead" && none[0].fallback == "kill_order" &&
                  !none[0].must && none[0].steps == std::vector<uint32_t>{1},
              "capability: one no_tool with its fallback and step");
        CapMember bare{8, 0, 20, CapRole::Dps, Knows({})};
        CapMember healerWarrior{1, 2, 20, CapRole::Healer, Knows({355})};
        std::vector<CapResolution> const r2 = CapResolve(mini, CapNeedsOf(needs, 6), {bare, healerWarrior});
        Check(!r2[0].Resolved(), "capability: a taunt is the tank's: a healer's Taunt is no tool");
        std::vector<CapNoTool> const none2 = CapNoTools(r2);
        Check(none2.size() == 3 && none2[0].must, "capability: three kinds of need left, the taunt a must");
        Check(none2[1].steps.size() == 2, "capability: the two steps of the control need are one entry");
    }

    // the spellbook check
    {
        SpellbookDiff d = DiffSpellbook(mini, 8, 0, 20, Knows({118, 12824, 122}));
        Check(!d.Differs(), "capability: a mage with the table's spells has no difference");
        Check(d.book["cc"] == std::vector<uint32_t>{122, 12824}, "capability: the book lists the highest rank of each chain");
        d = DiffSpellbook(mini, 8, 0, 20, Knows({118, 122}));
        Check(d.missing == std::vector<uint32_t>{12824} && d.extra.empty(), "capability: Polymorph rank 2 is missing");
        d = DiffSpellbook(mini, 8, 0, 20, Knows({}));
        Check(d.missing.size() == 2, "capability: an empty book misses Polymorph and Frost Nova");
        d = DiffSpellbook(mini, 8, 0, 10, Knows({118, 12824, 122}));
        Check(d.extra == std::vector<uint32_t>{12824} && d.missing.empty(), "capability: rank 2 at 10 is a spell too many");
        d = DiffSpellbook(mini, 3, 0, 19, Knows({1499}));
        Check(d.extra == std::vector<uint32_t>{1499}, "capability: Freezing Trap at 19 is a spell too many");
        d = DiffSpellbook(mini, 8, 1, 36, Knows({118, 12824, 122, 11113}));
        Check(!d.Differs(), "capability: Blast Wave is fine in the Fire tree at 36");
        d = DiffSpellbook(mini, 8, 0, 36, Knows({118, 12824, 122, 11113}));
        Check(d.extra == std::vector<uint32_t>{11113}, "capability: Blast Wave in the Arcane tree is not");
        // a player of the tree can have it at 32, no pool bot has it before 35: listed, no difference
        d = DiffSpellbook(mini, 8, 1, 32, Knows({118, 12824, 122, 11113}));
        Check(!d.Differs() && d.extraKnown == std::vector<uint32_t>{11113}, "capability: what a player can have and the pool not is extra_known");
        Check(SpellbookJson(d, 1) == "{\"tab\":1,\"aoe\":[11113],\"cc\":[122,12824],\"missing\":[],\"extra\":[],\"extra_known\":[11113]}",
              "capability: extra_known is in the dump");
        d = DiffSpellbook(mini, 1, 2, 10, Knows({355}));
        Check(!d.Differs(), "capability: a warrior of 10 has Taunt");
        Check(SpellbookJson(d, 2) == "{\"tab\":2,\"taunt\":[355],\"missing\":[],\"extra\":[],\"extra_known\":[]}", "capability: the book as JSON");
        // a rank the level-up module gave on the way up: listed as extra_known, no difference
        d = DiffSpellbook(mini, 5, 0, 13, Knows({139, 6074}));
        Check(!d.Differs() && d.extraKnown == std::vector<uint32_t>{6074}, "capability: a rank the level-up module gave is extra_known");
        d = DiffSpellbook(mini, 5, 0, 13, Knows({139}));
        Check(!d.Differs() && d.extraKnown.empty(), "capability: and the rank below it is what the pool has");
        d = DiffSpellbook(mini, 5, 0, 11, Knows({139, 6074}));
        Check(d.extra == std::vector<uint32_t>{6074}, "capability: below the module's level the same rank is extra");
        d = DiffSpellbook(mini, 8, 0, 20, Knows({118, 122}));
        Check(SpellbookJson(d, 0) == "{\"tab\":0,\"cc\":[118,122],\"missing\":[12824],\"extra\":[],\"extra_known\":[]}", "capability: the book and the difference as JSON");
    }
    // the fit reasons carry the spellbook
    {
        FitFacts f;
        f.level = 20;
        f.spellbook = 2;
        std::vector<std::string> const reasons = FitReasons(f, 20, nullptr);
        Check(reasons == std::vector<std::string>{"spellbook", "no_band"}, "capability: spellbook is a reason of the fit");
        f.spellbook = 0;
        Check(FitReasons(f, 20, nullptr) == std::vector<std::string>{"no_band"}, "capability: no difference, no reason");
        f.spellbook = -1;
        Check(FitReasons(f, 21, nullptr)[0] == "level", "capability: not asked, no reason");
    }

#if defined(DL_DATA_DIR) && defined(DL_FIXTURE_DIR)
    // the real table and the Deadmines route
    CapTable const table = ParseCapTable(FileText(std::string(DL_DATA_DIR) + "/capabilities.tsv"), &bad);
    Check(table.rows.size() > 1000 && bad == 0, "capability: the table file is read whole");
    std::vector<CapNeed> const route = CapNeedsOf(ParseCapNeeds(FileText(std::string(DL_DATA_DIR) + "/route_needs.tsv"), &bad), 6);
    Check(!route.empty() && bad == 0, "capability: the Deadmines needs are read whole");

    // the edge cases, from the data
    auto firstLevel = [&](uint8_t cls, int tab, uint32_t spell, CapScope scope) {
        for (uint32_t lv = 1; lv <= 80; ++lv)
            for (CapRow const* r : CapAvailable(table, cls, tab, lv, scope))
                if (r->spell == spell)
                    return lv;
        return uint32_t(0);
    };
    for (int tab = 0; tab < 3; ++tab)
    {
        Check(firstLevel(3, tab, 1499, CapScope::Player) == 20 && firstLevel(3, tab, 1499, CapScope::Pool) == 20,
              "capability: Freezing Trap from 20, for a player and for the pool");
        Check(firstLevel(9, tab, 710, CapScope::Player) == 28 && firstLevel(9, tab, 710, CapScope::Pool) == 28,
              "capability: Banish from 28");
        Check(firstLevel(2, tab, 62124, CapScope::Player) == 16, "capability: Hand of Reckoning from 16");
    }
    Check(firstLevel(11, 1, 16857, CapScope::Player) == 18 && firstLevel(11, 1, 16857, CapScope::Pool) == 18,
          "capability: Faerie Fire (Feral) from 18");
    Check(firstLevel(11, 1, 6795, CapScope::Pool) == 10 && firstLevel(1, 2, 355, CapScope::Pool) == 10,
          "capability: a pool bear and a pool warrior have Growl and Taunt at 10");
    Check(firstLevel(11, 1, 8946, CapScope::Pool) == 0 && firstLevel(11, 1, 8946, CapScope::Player) != 0,
          "capability: Cure Poison is a quest spell: a player's and not the pool's");
    {
        CapNeed beast;
        beast.category = "cc";
        beast.subtype = "beast";
        beast.fallback = "kill_order";
        CapRow const* hib = CapPick(table, 11, 1, 25, beast, PoolBook(table, 11, 1, 25));
        Check(hib && hib->tag == "hibernate", "capability: a druid holds a beast with Hibernate at 25");
        Check(CapPick(table, 11, 1, 17, beast, PoolBook(table, 11, 1, 17)) == nullptr ||
                  CapPick(table, 11, 1, 17, beast, PoolBook(table, 11, 1, 17))->tag == "roots",
              "capability: not before 18");
    }

    // a pool bot of every class, tree and level has exactly the table's pool spells: no difference
    for (uint8_t cls : {1, 2, 3, 4, 5, 6, 7, 8, 9, 11})
        for (int tab = 0; tab < 3; ++tab)
            for (uint32_t lv = 1; lv <= 80; lv += 1)
            {
                SpellbookDiff const d = DiffSpellbook(table, cls, tab, lv, PoolBook(table, cls, tab, lv));
                if (d.Differs() || !d.extraKnown.empty())
                {
                    Check(false, "capability: a pool bot of the table differs from the table");
                    std::printf("  class %u tab %d level %u: %zu missing, %zu extra\n", unsigned(cls), tab, lv, d.missing.size(),
                                d.extra.size());
                    cls = 99, tab = 3, lv = 81;
                }
            }
    Check(true, "capability: no pool bot of the table differs");
    {
        // a druid of 20 who did the Cure Poison quest: listed as extra_known, no difference
        std::set<uint32_t> book;
        for (CapRow const* r : CapAvailable(table, 11, 1, 20, CapScope::Pool))
            book.insert(r->spell);
        book.insert(8946);
        SpellbookDiff const d = DiffSpellbook(table, 11, 1, 20, Knows(book));
        Check(!d.Differs() && d.extraKnown == std::vector<uint32_t>{8946}, "capability: Cure Poison of a druid is extra_known");
    }
    {
        // a death knight taunts with Death Grip from 55 (a spell the core's script completes, not the DBC), Dark Command from 65
        CapNeed taunt;
        taunt.category = "taunt";
        taunt.subtype = "single";
        Check(!CapPick(table, 6, 2, 54, taunt, Knows({49576, 56222})), "capability: no Death Grip before 55");
        CapRow const* dg = CapPick(table, 6, 2, 55, taunt, PoolBook(table, 6, 2, 55));
        Check(dg && dg->spell == 49576, "capability: Death Grip taunts from 55");
        dg = CapPick(table, 6, 2, 70, taunt, PoolBook(table, 6, 2, 70));
        Check(dg && (dg->spell == 49576 || dg->spell == 56222), "capability: a death knight of 70 has a taunt");
    }
    {
        // one spell off the book is missing; one above the pool's is extra
        std::set<uint32_t> book;
        for (CapRow const* r : CapAvailable(table, 3, 0, 22, CapScope::Pool))
            book.insert(r->spell);
        book.erase(1499);
        SpellbookDiff d = DiffSpellbook(table, 3, 0, 22, Knows(book));
        Check(d.missing == std::vector<uint32_t>{1499} && d.extra.empty(), "capability: a hunter of 22 without Freezing Trap");
        book.insert(1499);
        d = DiffSpellbook(table, 3, 0, 19, Knows(book));
        Check(std::find(d.extra.begin(), d.extra.end(), 1499) != d.extra.end(), "capability: a hunter of 19 with Freezing Trap");
    }

    // Deadmines: every need of the route against P1-P4 at 15, 17, 20 and 25 resolves to a spell or an explicit no_tool; the
    // result is the one the Python tool wrote (tests/fixtures/capability_plan.tsv)
    {
        std::vector<std::string> got;
        std::set<std::string> fallbacks = {"kill_order", "line_of_sight", "tank_positioning", "none"};
        for (int party = 1; party <= 4; ++party)
            for (uint32_t level : {15u, 17u, 20u, 25u})
            {
                if (!PartyUsableAt(party, level))
                    continue;
                std::vector<PartySeat> const seats = PartySeats(party);
                for (CapNeed const& n : route)
                {
                    int seat = -1;
                    CapRow const* row = nullptr;
                    for (size_t i = 0; i < seats.size() && seat < 0; ++i)
                    {
                        PartySeat const& s = seats[i];
                        CapRole const role = s.role == SeatRole::Tank ? CapRole::Tank : s.role == SeatRole::Healer ? CapRole::Healer : CapRole::Dps;
                        if (!CapRoleFits(n.category, role))
                            continue;
                        // a seat that keeps the randomizer's spec fills a need only if every spec it can roll does
                        std::vector<int> tabs = s.specNo == kKeepSpec ? std::vector<int>{0, 1, 2} : std::vector<int>{s.specNo};
                        CapRow const* best = nullptr;
                        bool all = true;
                        for (int tab : tabs)
                        {
                            CapRow const* p = CapPick(table, s.classId, tab, level, n, PoolBook(table, s.classId, tab, level));
                            if (!p)
                                all = false;
                            else if (!best || (tabs.size() > 1 ? CapPreference(*p) < CapPreference(*best) : false))
                                best = p;
                        }
                        if (all && best)
                        {
                            seat = int(i);
                            row = best;
                        }
                    }
                    Check(row || fallbacks.count(n.fallback), "capability: an unresolved need names its fallback");
                    if (n.must)
                        Check(row != nullptr, "capability: a must need of the Deadmines route is resolved");
                    std::string who = "-";
                    if (seat >= 0)
                        who = std::string(CapClassName(seats[size_t(seat)].classId)) + ":" + std::to_string(seats[size_t(seat)].specNo);
                    got.push_back(std::to_string(party) + "\t" + std::to_string(level) + "\t" + std::to_string(n.step) + "\t" +
                                  n.category + "\t" + n.subtype + "\t" + (n.must ? "must" : "want") + "\t" + who + "\t" +
                                  (row ? std::to_string(row->spell) : "no_tool:" + n.fallback));
                }
            }
        std::vector<std::string> want;
        {
            std::istringstream in(FileText(std::string(DL_FIXTURE_DIR) + "/capability_plan.tsv"));
            std::string line;
            while (std::getline(in, line))
                if (!line.empty() && line[0] != '#')
                    want.push_back(line);
        }
        Check(got.size() == want.size() && !got.empty(), "capability: the Deadmines plan has as many lines as the fixture");
        for (size_t i = 0; i < std::min(got.size(), want.size()); ++i)
            if (got[i] != want[i])
            {
                Check(false, "capability: a line of the Deadmines plan differs from the fixture");
                std::printf("  got  %s\n  want %s\n", got[i].c_str(), want[i].c_str());
                break;
            }
    }

    // generated compositions: at 15, 17, 20 and 25 every need of the route is resolved or has its fallback, and the taunt and
    // the heal are found whenever the composition has a tank and a healer (they always do)
    {
        uint32_t compositions = 0, unresolvedMust = 0;
        for (uint32_t level : {15u, 17u, 20u, 25u})
            for (uint32_t pass = 0; pass < 60; ++pass)
            {
                std::vector<MixedSeat> const mix = MixComposition(MixSeed(7, 0, pass), level);
                if (mix.size() != 5)
                    continue;
                ++compositions;
                std::vector<CapMember> members;
                for (MixedSeat const& s : mix)
                {
                    CapMember m;
                    m.classId = s.classId;
                    m.tab = s.specNo < 0 ? 0 : s.specNo;
                    m.level = level;
                    m.role = s.role == 0 ? CapRole::Tank : s.role == 1 ? CapRole::Healer : CapRole::Dps;
                    m.has = PoolBook(table, s.classId, m.tab, level);
                    members.push_back(std::move(m));
                }
                for (CapResolution const& r : CapResolve(table, route, members))
                {
                    if (!r.Resolved() && r.need.must)
                        ++unresolvedMust;
                    Check(r.Resolved() || !r.need.fallback.empty(), "capability: a mixed party's need has a spell or a fallback");
                }
            }
        Check(compositions >= 100, "capability: enough generated compositions were tried");
        Check(unresolvedMust == 0, "capability: every generated composition has its taunt and its heal at 15, 17, 20 and 25");
    }
#endif
}

void TestDrownGuard()
{
    // the spots are tried from the nearest, height counts double, and the floor of a pool (the nearest of all) is no dry ground
    {
        float const from[3] = {0.f, -30.f, 0.f};
        float const pool[3] = {0.f, -30.2f, 0.f}, shore[3] = {10.f, -8.f, 0.f}, ledge[3] = {0.f, -5.f, 30.f}, far[3] = {39.f, -8.f, 39.f};
        std::vector<DrySpot> spots = {MakeDrySpot(from, far), MakeDrySpot(from, ledge), MakeDrySpot(from, shore), MakeDrySpot(from, pool)};
        SortDrySpots(spots);
        auto const dry = [](DrySpot const& d) { return d.pt[1] > -9.f; };
        Check(spots[0].pt[1] == pool[1], "the pool floor under the bot is the nearest spot");
        int const pick = FirstDrySpot(spots, dry);
        Check(pick == 1 && spots[size_t(pick)].pt[1] == shore[1] && spots[size_t(pick)].pt[0] == shore[0], "the shore is the nearest dry spot");
        Check(FirstDrySpot(spots, [](DrySpot const&) { return false; }) == -1, "water everywhere: no spot");
        Check(FirstDrySpot({}, dry) == -1, "no spots: no spot");
        float const up[3] = {0.f, -20.f, 0.f}, side[3] = {15.f, -30.f, 0.f};
        Check(MakeDrySpot(from, side).score < MakeDrySpot(from, up).score, "15 yd along the ground come before 10 yd up");
    }
    // a bot under the water for 15 seconds is moved; one that comes up is not
    {
        DrownTrack t;
        DrownVerdict v = DrownVerdict::None;
        for (int i = 0; i < 14; ++i)
            v = StepDrownTrack(t, 1000, true);
        Check(v == DrownVerdict::None && t.underMs == 14000, "14 seconds under the water: not yet");
        Check(WaterStep(3, 5) == 3 && WaterStep(5, 5) == 4 && WaterStep(9, 5) == 4 && WaterStep(0, 0) == 0,
              "the step whose note counts: the one the party is on, the last one of a route that is done");
        v = StepDrownTrack(t, 1000, true);
        Check(v == DrownVerdict::Move, "15 seconds under the water: moved");
        DrownTrackMoved(t);
        Check(StepDrownTrack(t, 1000, true) == DrownVerdict::None, "just moved: the clock of the move holds the next one back");
        // breaking the surface starts the count again
        DrownTrack u;
        for (int i = 0; i < 10; ++i)
            StepDrownTrack(u, 1000, true);
        Check(StepDrownTrack(u, 1000, false) == DrownVerdict::None && u.underMs == 0, "at the surface: nothing, the count starts over");
        for (int i = 0; i < 14; ++i)
            v = StepDrownTrack(u, 1000, true);
        Check(v == DrownVerdict::None, "a new dive: 14 seconds, not yet");
    }
    // the breath: down to 30 seconds is enough, however the dives were cut up; it comes back ten times as fast at the surface
    {
        DrownTrack t;
        t.breathMs = kDrownBreathLowMs + 2000;
        Check(StepDrownTrack(t, 1000, true) == DrownVerdict::None && t.breathMs == kDrownBreathLowMs + 1000, "breath above the limit: nothing");
        Check(StepDrownTrack(t, 1000, true) == DrownVerdict::Move && t.breathMs == kDrownBreathLowMs, "breath at the limit under the water: moved");
        DrownTrack r;
        r.breathMs = 1000;
        StepDrownTrack(r, 1000, false);
        Check(r.breathMs == 1000 + kDrownBreathRegen * 1000, "breath comes back at the surface");
        for (int i = 0; i < 100; ++i)
            StepDrownTrack(r, 1000, false);
        Check(r.breathMs == kDrownBreathMaxMs, "breath is capped");
        DrownTrack z;
        z.breathMs = 0;
        Check(StepDrownTrack(z, 1000, true) == DrownVerdict::Move && z.breathMs == 0, "no breath left: moved, no underflow");
        Check(StepDrownTrack(z, 1000, false) == DrownVerdict::None, "a bot at the surface is never moved, however low its breath is");
    }
    // a step under the water on purpose: only the breath counts
    {
        DrownTrack t;
        DrownVerdict v = DrownVerdict::None;
        for (int i = 0; i < 40; ++i)
            v = StepDrownTrack(t, 1000, true, false);
        Check(v == DrownVerdict::None && t.underMs == 40000, "40 seconds under the water on a step that goes under: not moved by the time");
        for (int i = 0; i < 200 && v == DrownVerdict::None; ++i)
            v = StepDrownTrack(t, 1000, true, false);
        Check(v == DrownVerdict::Move && t.breathMs <= kDrownBreathLowMs, "the low breath still moves it");
        Check(NoteMarksUnderwater("underwater") && NoteMarksUnderwater("swim, underwater, then up"),
              "a note with the word underwater marks the step");
        Check(!NoteMarksUnderwater("") && !NoteMarksUnderwater("kill the boss") && !NoteMarksUnderwater("underwaterlike") &&
                  !NoteMarksUnderwater("preunderwater"),
              "other notes do not");
    }
    // records and chat lines at most once in their time
    {
        Check(ThrottleOpen(false, 0, 30000), "the first one is made");
        Check(!ThrottleOpen(true, 29999, 30000) && ThrottleOpen(true, 30000, 30000), "the next one comes at the limit");
        Check(WaterHoldSettled(false, true, true, 4999), "a hold ends no sooner than 5 seconds after it began");
        Check(WaterHoldSettled(true, true, true, 0), "a hold that goes on goes on");
        Check(!WaterHoldSettled(false, true, true, 5000), "the end comes after 5 seconds");
        Check(!WaterHoldSettled(true, false, true, 4000), "a new start waits as long after an end");
        Check(WaterHoldSettled(true, false, false, 0), "the first start is not held back");
        Check(WaterHoldSettled(true, false, true, 5000), "a start after 5 seconds is made");
        Check(kDrownMovesPerPass >= 1, "at least one bot is moved in a pass");
    }
    // a bot is moved again only after kDrownRepeatMs
    {
        DrownTrack t;
        t.breathMs = 0;
        DrownTrackMoved(t);
        uint32_t ms = 0;
        DrownVerdict v = DrownVerdict::None;
        while (ms < 20000 && (v = StepDrownTrack(t, 1000, true)) == DrownVerdict::None)
            ms += 1000;
        Check(v == DrownVerdict::Move && ms + 1000 >= kDrownRepeatMs, "moved again no sooner than the repeat time");
    }
    // the water hold: a real player in the water out of the soft range; it ends when he is out of the water or 10 yards nearer
    {
        Check(!WaterHoldNext(false, false, 80.f, 40.f), "a player on dry ground: no water hold, whatever the distance");
        Check(!WaterHoldNext(false, true, 35.f, 40.f), "in the water but near: no hold");
        Check(WaterHoldNext(false, true, 41.f, 40.f), "in the water beyond the soft range: hold");
        Check(WaterHoldNext(true, true, 35.f, 40.f), "a hold that is on lasts a little nearer than it began");
        Check(!WaterHoldNext(true, true, 29.f, 40.f), "and ends when the player is 10 yards inside the soft range");
        Check(!WaterHoldNext(true, false, 80.f, 40.f), "and when he is out of the water");
        PartyFacts f;
        ReadinessPolicy p;
        f.master.assigned = true;
        f.master.alive = true;
        f.master.online = true;
        f.master.sameMap = true;
        f.master.distance = 45.f;
        Check(!MasterTooFar(f, p), "45 yards is inside the leash");
        f.waterHold = true;
        Check(MasterTooFar(f, p), "with the water hold the player counts as too far: nobody swims out, the walk waits");
        f.master.alive = false;
        Check(!MasterTooFar(f, p), "a dead player is the dead-player hold's business");
    }
    // after a session: the bots hold on the ground for up to 2 minutes, less when no player has been in the water for 5 seconds
    Check(WaterTailHolds(0, 0) && WaterTailHolds(kWaterTailHoldMs - 1, kWaterTailDryMs - 1), "the tail hold lasts");
    Check(!WaterTailHolds(kWaterTailHoldMs, 0) && !WaterTailHolds(1000, kWaterTailDryMs), "it ends at 2 minutes, or when the player has been dry for 5 seconds");
}

void TestQueueFill()
{
    // the account list
    {
        uint32_t bad = 0;
        std::vector<uint32_t> ids = ParseAccountIdList("", &bad);
        Check(ids.empty() && bad == 0, "empty list: nobody");
        ids = ParseAccountIdList(" 1001, 1002;1003 ,1001", &bad);
        Check(ids.size() == 3 && ids[0] == 1001 && ids[1] == 1002 && ids[2] == 1003 && bad == 0, "list parsed, duplicate dropped");
        ids = ParseAccountIdList("12,abc,0,-5,99999999999,7x,8", &bad);
        Check(ids.size() == 2 && ids[0] == 12 && ids[1] == 8 && bad == 5, "bad entries are left out and counted");
    }

    // who the player is, what the bots are
    FillPlan p = PlanFill(kFillRoleHealer);
    Check(p.playerRole == kFillRoleHealer && p.tanks == 1 && p.healers == 0 && p.dps == 3 && p.Bots() == 4,
          "healer: 1 tank and 3 damage dealers");
    p = PlanFill(kFillRoleTank | kFillRoleLeader);
    Check(p.playerRole == kFillRoleTank && p.tanks == 0 && p.healers == 1 && p.dps == 3, "tank: 1 healer and 3 damage dealers");
    p = PlanFill(kFillRoleDamage);
    Check(p.playerRole == kFillRoleDamage && p.tanks == 1 && p.healers == 1 && p.dps == 2, "damage: tank, healer and 2 damage dealers");
    p = PlanFill(kFillRoleHealer | kFillRoleDamage);
    Check(p.playerRole == kFillRoleHealer && p.Bots() == 4, "several roles: the healer before the damage dealer");
    p = PlanFill(kFillRoleTank | kFillRoleHealer | kFillRoleDamage);
    Check(p.playerRole == kFillRoleTank, "several roles: the tank first");
    p = PlanFill(0);
    Check(p.playerRole == kFillRoleDamage && p.Bots() == 4, "no role: damage dealer");
    for (uint8_t mask : {uint8_t(2), uint8_t(4), uint8_t(8), uint8_t(6), uint8_t(14), uint8_t(0)})
        Check(PlanFill(mask).Bots() == 4, "a party of five: the player and four bots");

    std::vector<FillSeat> const seats = FillSeats(PlanFill(kFillRoleHealer));
    Check(seats.size() == 4 && seats[0].role == kFillRoleTank && seats[1].role == kFillRoleDamage &&
              seats[1].classId == 8 && seats[2].classId == 4 && seats[3].classId == 1,
          "seats: the tank, then damage dealers of mage, rogue, warrior");
    std::vector<FillSeat> const dseats = FillSeats(PlanFill(kFillRoleDamage));
    Check(dseats.size() == 4 && dseats[0].role == kFillRoleTank && dseats[1].role == kFillRoleHealer && dseats[2].classId == 8 &&
              dseats[3].classId == 4,
          "seats: tank, healer, 2 damage dealers");

    // the level
    Check(FillLevel(18, 15, 25, 10, 80) == 18, "the player's own level");
    Check(FillLevel(30, 15, 25, 10, 80) == 25, "above the dungeon: its top");
    Check(FillLevel(12, 15, 25, 10, 80) == 15, "below the dungeon: its bottom");
    Check(FillLevel(5, 1, 25, 10, 80) == 10, "below what the pool prepares: the pool's lowest");
    Check(FillLevel(85, 70, 0, 10, 80) == 80, "no top on the dungeon: the pool's highest");
    Check(FillLevel(60, 90, 100, 10, 80) == 90, "an empty range: the dungeon's bottom");

    // who gets a fill
    FillFacts f;
    f.queued = true;
    f.dungeons = 1;
    f.specificDungeon = true;
    f.routeKnown = true;
    Check(JudgeFill(f) == FillVerdict::Start, "queued alone for one dungeon with a route: a fill");
    FillFacts g = f;
    g.filling = true;
    Check(JudgeFill(g) == FillVerdict::Busy, "a fill is running");
    g = f;
    g.queued = false;
    Check(JudgeFill(g) == FillVerdict::NotQueued, "not queued");
    g = f;
    g.inGroup = true;
    Check(JudgeFill(g) == FillVerdict::NotSolo, "in a group");
    g = f;
    g.dungeons = 2;
    Check(JudgeFill(g) == FillVerdict::NotOneDungeon, "several dungeons");
    g = f;
    g.specificDungeon = false;
    Check(JudgeFill(g) == FillVerdict::NotOneDungeon, "a random dungeon");
    g = f;
    g.routeKnown = false;
    Check(JudgeFill(g) == FillVerdict::NoRoute, "no route");
    g = f;
    g.failedThisJoin = true;
    Check(JudgeFill(g) == FillVerdict::AlreadyTried, "a fill of this queue join failed: not again");
    g.queued = false;
    Check(JudgeFill(g) == FillVerdict::NotQueued, "after he left the queue the verdict is the plain one again");

    // what a queueing fill does
    FillQueueFacts q;
    q.playerQueued = true;
    q.botsExpected = 4;
    q.botsQueued = 4;
    Check(JudgeFillQueue(q) == FillStep::Wait, "all queued: wait");
    FillQueueFacts r = q;
    r.queuedMs = kFillQueueMaxMs;
    Check(JudgeFillQueue(r) == FillStep::TimedOut, "no group in time");
    r = q;
    r.playerQueued = false;
    r.playerProposal = true;
    r.botsQueued = 2;
    Check(JudgeFillQueue(r) == FillStep::Wait, "a proposal in the making is left alone");
    r = q;
    r.playerQueued = false;
    r.playerGrouped = true;
    Check(JudgeFillQueue(r) == FillStep::Grouped, "the finder made the group");
    r = q;
    r.playerQueued = false;
    Check(JudgeFillQueue(r) == FillStep::PlayerLeft, "the player left the queue");
    r = q;
    r.playerGone = true;
    Check(JudgeFillQueue(r) == FillStep::PlayerLeft, "the player is gone");
    r = q;
    r.botsQueued = 3;
    Check(JudgeFillQueue(r) == FillStep::Requeue, "a bot is out of the queue: queue again");
    r.retries = kFillMaxRetries;
    Check(JudgeFillQueue(r) == FillStep::GiveUp, "out of retries: give up");
    r = q;
    r.playerQueued = false;
    r.playerTeleporting = true;
    Check(JudgeFillQueue(r) == FillStep::Wait, "the player on his way into the dungeon (not queued, not yet grouped as far as he can be read): wait");
    r.playerGone = true;
    Check(JudgeFillQueue(r) == FillStep::PlayerLeft, "a connected player is gone only when he is gone");
    r = q;
    r.playerQueued = false;
    r.playerTeleporting = true;
    r.playerGrouped = true;
    Check(JudgeFillQueue(r) == FillStep::Grouped, "the group made in the finder counts also while he is between maps");
    r = q;
    r.playerQueued = false;
    r.playerTeleporting = true;
    r.queuedMs = kFillQueueMaxMs - 1;
    Check(JudgeFillQueue(r) == FillStep::Wait, "a teleport window is waited out");
    r.queuedMs = kFillQueueMaxMs;
    Check(JudgeFillQueue(r) == FillStep::TimedOut, "a player who stays between maps does not hold the bots for ever");
    r.playerGrouped = true;
    Check(JudgeFillQueue(r) == FillStep::Grouped, "a group made in the finder still wins at the time limit");
    // the run of the group
    FillRunningFacts run;
    Check(FillIntruder(false, true, true, false, true), "a random bot waiting alone for the dungeon of the fill is in the way");
    Check(!FillIntruder(true, true, true, false, true), "a bot of the fill is not");
    Check(!FillIntruder(false, false, true, false, true), "one that is not in the finder is not");
    Check(!FillIntruder(false, true, false, false, true), "one that queues for another dungeon is not");
    Check(!FillIntruder(false, true, true, true, true), "one in a group is left alone");
    Check(!FillIntruder(false, true, true, false, false), "a bot of the pool or a player is left alone");
    Check(FillRunningDone(run), "no bot in the group (the default): done");
    run.botsInGroup = 4;
    Check(!FillRunningDone(run), "a running fill: the player and 4 bots in the group");
    FillRunningFacts runG = run;
    runG.playerGone = true;
    Check(FillRunningDone(runG), "the player logged out: done");
    runG = run;
    runG.groupGone = true;
    Check(FillRunningDone(runG), "the group is gone: done");
    runG = run;
    runG.playerInGroup = false;
    Check(FillRunningDone(runG), "the player left the group: done");
    runG = run;
    runG.botsInGroup = 0;
    Check(FillRunningDone(runG), "no bot left in the group: done");
    runG = run;
    runG.runningMs = kFillRunningMaxMs - 1;
    Check(!FillRunningDone(runG), "a long run is still a run");
    runG.runningMs = kFillRunningMaxMs;
    Check(FillRunningDone(runG) && kFillRunningMaxMs == 90u * 60u * 1000u, "a run is let go after 90 minutes");
    Check(FillFailed(FillResult::PoolShort) && FillFailed(FillResult::ProposalFailed) && !FillFailed(FillResult::PlayerLeft) &&
              !FillFailed(FillResult::Grouped),
          "a failure counts against the join, the player's own leaving and a group do not");
    Check(std::string(ToString(FillResult::Grouped)) == "grouped" && std::string(ToString(FillResult::QueueRefused)) == "queue_refused",
          "result names");
}

void TestBuffUp()
{
    constexpr uint32_t kMax = 20000;
    // who gets the hold: a player's session with the key on; bots alone never
    Check(BuffUpApplies(20, false, false, false, true), "a player's session gets the hold");
    Check(!BuffUpApplies(0, false, false, false, true), "key 0 = off");
    Check(!BuffUpApplies(20, true, false, false, true), "a test run of bots has none");
    Check(!BuffUpApplies(20, false, true, false, true), "a validation campaign has none: its timing stays");
    Check(!BuffUpApplies(20, false, false, true, true), "an unattended canary has none");
    Check(!BuffUpApplies(20, false, false, false, false), "a party that a bot leads (no real player as its master) has none either");

    BuffUpHold h;
    Check(StepBuffUp(h, true, false, false, 1000, kMax) == BuffUpEnd::None && !h.running, "not armed: nothing");
    ArmBuffUp(h);
    Check(h.armed && !h.running, "armed");
    // the clock waits for the readiness
    Check(StepBuffUp(h, false, true, false, 3000, kMax) == BuffUpEnd::None && !h.running && h.heldMs == 0,
          "the party is not ready: the clock does not run, and the readiness decides");
    Check(StepBuffUp(h, true, false, false, 1000, kMax) == BuffUpEnd::None && h.running && h.heldMs == 1000,
          "ready: the clock runs");
    // quiet from the start, but not before the shortest hold
    Check(StepBuffUp(h, true, false, false, 3000, kMax) == BuffUpEnd::None,
          "4 s of quiet before the shortest hold: held");
    Check(StepBuffUp(h, true, false, false, 1000, kMax) == BuffUpEnd::Quiet && !h.armed,
          "the shortest hold passed and quiet for 4 s: ends");
    Check(StepBuffUp(h, true, false, false, 1000, kMax) == BuffUpEnd::None, "an ended hold stays ended");

    // a buff cast keeps it
    ArmBuffUp(h);
    StepBuffUp(h, true, false, false, 2000, kMax);
    StepBuffUp(h, true, true, false, 2000, kMax);
    Check(StepBuffUp(h, true, false, false, 3000, kMax) == BuffUpEnd::None && h.heldMs == 7000 && h.quietMs == 3000,
          "a buff 3 s ago: past the shortest hold, not quiet long enough");
    Check(h.buffs == 1, "one pass saw a buff");
    Check(StepBuffUp(h, true, true, false, 1000, kMax) == BuffUpEnd::None && h.quietMs == 0, "another buff restarts the quiet");
    Check(StepBuffUp(h, true, false, false, 4000, kMax) == BuffUpEnd::Quiet, "4 s without one: ends");

    // the bound
    ArmBuffUp(h);
    BuffUpEnd end = BuffUpEnd::None;
    uint32_t passes = 0;
    while (end == BuffUpEnd::None && passes < 100)
    {
        end = StepBuffUp(h, true, true, false, 1000, kMax);  // buffs without end
        ++passes;
    }
    Check(end == BuffUpEnd::Bound && passes == 20, "a party that buffs for ever is held to the bound");
    ArmBuffUp(h);
    Check(StepBuffUp(h, true, true, false, 3000, 2000) == BuffUpEnd::Bound, "a bound below the shortest hold wins");

    // the bound counts from the first ready pass, not from the arming
    ArmBuffUp(h);
    StepBuffUp(h, false, true, false, 60000, kMax);
    Check(StepBuffUp(h, true, true, false, 1000, kMax) == BuffUpEnd::None, "time spent waiting for the readiness is not the hold's");

    // the player's word
    ArmBuffUp(h);
    BuffUpPlayerReady(h);
    Check(StepBuffUp(h, false, false, false, 0, kMax) == BuffUpEnd::PlayerReady && !h.armed,
          "\"ready\" ends it at once, before the party is ready too");
    BuffUpPlayerReady(h);
    Check(!h.playerReady, "a word with no hold on is not kept");
    ArmBuffUp(h);
    Check(!h.playerReady, "a new hold starts without the word");

    // something else takes the party
    ArmBuffUp(h);
    StepBuffUp(h, true, true, false, 1000, kMax);
    Check(StepBuffUp(h, true, true, true, 1000, kMax) == BuffUpEnd::Interrupted && !h.armed, "a fight ends the hold");

    // the chat word: "ready" is heard while the start hold is on, and "oom" is not refused for it
    ChatWordFacts c;
    c.word = ChatWord::Ready;
    c.senderIsSessionPlayer = true;
    c.sessionHasPlayer = true;
    Check(DecideChatWord(c) == ChatWhy::NoHold, "ready with no hold: nothing to release");
    c.buffHoldOn = true;
    Check(DecideChatWord(c) == ChatWhy::Accepted, "ready while the start hold is on: accepted");
    c.senderIsSessionPlayer = false;
    Check(DecideChatWord(c) == ChatWhy::OtherPlayer, "another player's ready does not count");
    c.senderIsSessionPlayer = true;
    c.word = ChatWord::Rest;
    Check(DecideChatWord(c) == ChatWhy::Accepted, "oom during the start hold is not 'already holding'");

    // the state machine: held while ready, then on its way
    ActiveFacts f = Active(LeadState::WaitingReady);
    f.buffHold = true;
    Transition t = DecideActive(f);
    Check(t.next == LeadState::WaitingReady && t.reason == TransitionReason::BuffUp, "ready, hold on: stands, reason buff_up");
    Check(std::string(ToString(t.reason)) == "buff_up", "the reason's name");
    f.walkReady = false;
    t = DecideActive(f);
    Check(t.next == LeadState::WaitingReady && t.reason == TransitionReason::PartyNotReady, "not ready: the readiness's reason");
    f.walkReady = true;
    f.anyInCombat = true;
    Check(DecideActive(f).next == LeadState::Combat, "a fight is a fight, hold or none");
    f.anyInCombat = false;
    f.paused = true;
    Check(DecideActive(f).reason == TransitionReason::Paused, "paused stays paused");
    f.paused = false;
    f.buffHold = false;
    f.buffHoldEnded = true;
    t = DecideActive(f);
    Check(t.next == LeadState::Travelling && t.reason == TransitionReason::BuffUpDone &&
              std::string(ToString(t.reason)) == "buff_up_done",
          "the hold ended: walks on, reason buff_up_done");
    f.buffHoldEnded = false;
    Check(DecideActive(f).reason == TransitionReason::PartyReady, "no hold: as before");
}

void TestDrinkOrderLiveness()
{
    Check(kDrinkOrderMs == 5000, "at most one order to drink in 5 seconds for a bot");
    Check(!LivenessCountsEvent("drink_order"), "the order is no progress for the stall watch");
    Check(!LivenessCountsEvent("water_hold") && !LivenessCountsEvent("drown_guard"), "water holds and drown moves are no progress for the stall watch");
}

void TestAutostart()
{
    // the slots held, with and without the solo queue fills
    Check(CanarySlotsHeld(1, 2, 1, true) == 4 && CanarySlotsHeld(1, 2, 1, false) == 3, "a queue fill holds a slot of the budget, but is no test session");
    Check(CanarySlotsHeld(0, 0, 1, false) == 0 && CanarySlotsHeld(0, 0, 1, true) == 1, "a fill alone does not stop a campaign");

    // the autostart tries again
    Check(JudgeAutostart(false, 0, 0) == AutostartStep::Try, "the first try is made at once");
    Check(JudgeAutostart(true, 5000, 5000) == AutostartStep::Wait, "inside 30 seconds it waits");
    Check(JudgeAutostart(true, 30000, 30000) == AutostartStep::Try, "after 30 seconds it tries again");
    Check(JudgeAutostart(true, 600000, 10000) == AutostartStep::Wait, "ten minutes in, a try 10 seconds ago: wait");
    Check(JudgeAutostart(true, 600000, 30000) == AutostartStep::Try, "and every 30 seconds for 15 minutes");
    Check(JudgeAutostart(true, 15 * 60 * 1000, 30000) == AutostartStep::GiveUp && JudgeAutostart(true, 20 * 60 * 1000, 0) == AutostartStep::GiveUp,
          "after 15 minutes from the first try it gives up");
}

void TestDryGround()
{
    // the slope a client can walk
    {
        PathPoint const flat[] = {{0.f, 0.f, 0.f}, {4.f, 0.f, 0.f}, {8.f, 0.f, 0.5f}, {12.f, 0.f, 1.f}};
        Check(PathClimbable(flat, 4) && PathClimbable(flat, 0) && PathClimbable(flat, 1), "a path on the flat or almost, or with no segment, is walkable");
        PathPoint const cliff[] = {{0.f, 0.f, 0.f}, {2.f, 0.f, 3.f}};
        Check(!PathClimbable(cliff, 2), "a segment steeper than 50 degrees is not");
        PathPoint const wall[] = {{0.f, 0.f, 0.f}, {0.f, 0.f, 3.f}};
        Check(!PathClimbable(wall, 2), "straight up is not");
        PathPoint const step[] = {{0.f, 0.f, 0.f}, {0.5f, 0.f, 0.6f}};
        Check(PathClimbable(step, 2), "a step of under a yard is left alone");
        PathPoint const down[] = {{0.f, 0.f, 10.f}, {2.f, 0.f, 0.f}, {20.f, 0.f, 0.f}};
        Check(PathClimbable(down, 3), "going down is not judged");
        PathPoint const ramp[] = {{0.f, 0.f, 0.f}, {10.f, 0.f, 5.f}, {20.f, 0.f, 10.f}};
        Check(PathClimbable(ramp, 3), "a ramp of 27 degrees is walkable however long");
        // the cove's climb: segments of about 40 degrees that go on for eight yards and more
        PathPoint const cove[] = {{9.2f, -785.9f, 4.5f}, {5.8f, -783.7f, 8.0f}, {2.5f, -781.5f, 11.0f}};
        Check(!PathClimbable(cove, 3), "40 degrees held for eight yards of run is not walkable");
        PathPoint const hill[] = {{0.f, 0.f, 0.f}, {4.f, 0.f, 3.f}, {8.f, 0.f, 3.2f}, {12.f, 0.f, 3.4f}, {16.f, 0.f, 6.f}};
        Check(PathClimbable(hill, 5), "a short steep rise followed by a flat is walkable");
    }
}

void TestControlledOpening()
{
    using namespace DungeonLeadKernel;
    auto unit = [](uint64_t id, bool held, bool elite = false)
    {
        TargetCandidate c;
        c.id = id;
        c.controlled = held;
        c.elite = elite;
        return c;
    };
    // one enemy left and it is a sheep: the plan names it, and it is the one to open on
    std::vector<TargetCandidate> one{unit(1, true)};
    TargetPlan const plan = PickTargetPlan(one, TargetPlan(), true);
    Check(plan.primary == 1 && plan.cc == 0, "a lone held unit is the plan's primary");
    Check(ControlledOpening(one, plan, false) == 1, "every enemy held: open on the primary");
    Check(ControlledOpening(one, plan, true) == 0, "... never while another enemy fights");

    // two held units: one at a time, the plan's primary first
    std::vector<TargetCandidate> two{unit(1, true), unit(2, true)};
    TargetPlan const p2 = PickTargetPlan(two, TargetPlan(), true);
    Check(p2.primary != 0 && ControlledOpening(two, p2, false) == p2.primary, "two held units: the primary is opened on");
    Check(ControlledOpening(two, p2, false) != p2.cc, "... not the one that stays held");

    // a unit that is not held: nothing is broken
    std::vector<TargetCandidate> mixed{unit(1, true), unit(2, false)};
    TargetPlan const p3 = PickTargetPlan(mixed, TargetPlan(), true);
    Check(p3.primary == 2, "a free unit is the kill target before a held one");
    Check(ControlledOpening(mixed, p3, false) == 0, "a held unit is not opened on while a free one fights");
    Check(ControlledOpening(mixed, TargetPlan(), false) == 0, "no primary: nothing to open on");
    Check(ControlledOpening(std::vector<TargetCandidate>(), TargetPlan(), false) == 0, "no enemies: nothing to open on");

    // after the first is dead the other is alone and is next
    std::vector<TargetCandidate> rest{unit(2, true)};
    TargetPlan const p4 = PickTargetPlan(rest, p2, true);
    Check(ControlledOpening(rest, p4, false) == 2, "the next held unit has its turn when the first is dead");

    Check(!ControlledOpenDue(true, kControlledOpenGapMs - 1) && ControlledOpenDue(true, kControlledOpenGapMs),
          "the same unit is opened on again only after the gap");
    Check(ControlledOpenDue(false, 0), "another unit is opened on at once");
}

void TestWardFight()
{
    using namespace DungeonLeadKernel;
    float const radius = 40.f, leash = 30.f, pickup = 40.f;
    // a ward that an enemy summoned: no combat of its own, no victim
    FightCandidateFacts w;
    w.totem = true;
    w.distToAnchor = 12.f;
    Check(IsFightCandidate(w, radius, leash, pickup), "a ward within the fight's radius is part of the fight");
    w.distToAnchor = 55.f;
    Check(!IsFightCandidate(w, radius, leash, pickup), "... a ward far from the anchor whose summoner is not in the fight is not");
    w.ownerFights = true;
    Check(IsFightCandidate(w, radius, leash, pickup), "... but it is when its summoner is a fight member");
    FightCandidateFacts plain;
    plain.distToAnchor = 12.f;
    Check(!IsFightCandidate(plain, radius, leash, pickup), "a unit that is neither in combat nor a totem is still no candidate");

    // the ward takes the skull from a kept primary
    TargetCandidate mob;
    mob.id = 1;
    mob.caster = true;
    mob.elite = true;
    mob.threatKey = kThreatKeyOrder + 20;
    TargetCandidate ward;
    ward.id = 2;
    ward.totem = true;
    ward.threatKey = kThreatKeyOrder + 10;
    TargetPlan keep;
    keep.primary = 1;
    TargetPlan const p = PickTargetPlan({mob, ward}, keep, false);
    Check(p.primary == 2 && p.secondary == 1, "a totem-type unit takes the skull from a kept primary");
    Check(TargetRank(ward) == -2, "a totem ranks before anything the table orders");
}

void TestDpsManaAndSitting()
{
    // a member who uses mana and is no healer holds the walk and the pull below DpsManaPct
    PartyFacts f = Party();
    f.members[3].manaPct = 20.0f;
    Readiness const bot = EvaluateReadiness(f, kReady, ReadyPurpose::Walk);
    Check(bot.status == ReadyStatus::LowDpsMana && !bot.byPlayer, "a caster bot at 20 % mana: the party waits, not only for a player");
    Check(Pull(f) == ReadyStatus::LowDpsMana, "the pull waits too");
    f.members[3].manaPct = 30.0f;
    Check(Walk(f) == ReadyStatus::Ready, "at the line: the party goes on");
    f.members[3].manaPct = 29.0f;
    Check(Walk(f) == ReadyStatus::LowDpsMana, "just under it: it waits");
    f.members[3].usesMana = false;
    f.members[3].manaPct = 0.0f;
    Check(Walk(f) == ReadyStatus::Ready, "a member without a mana pool is not waited for");
    f.members[3].usesMana = true;
    f.members[3].gameMaster = true;
    Check(Walk(f) == ReadyStatus::Ready, "nor a game master");
    f.members[3].gameMaster = false;
    ReadinessPolicy off = kReady;
    off.dpsManaPct = 0.0f;
    Check(EvaluateReadiness(f, off, ReadyPurpose::Walk).status == ReadyStatus::Ready, "line 0: off");
    f.members[3].returningFar = true;
    Check(Walk(f) == ReadyStatus::Ready, "a member walking back from afar is judged by its distance alone");
    f.members[3].returningFar = false;
    f.members[3].inCombat = true;
    Check(Pull(f) != ReadyStatus::LowDpsMana, "one in a fight is not waited for");
    f.members[3].inCombat = false;
    f.members[3].isBot = false;
    Readiness const player = EvaluateReadiness(f, kReady, ReadyPurpose::Walk);
    Check(player.status == ReadyStatus::LowDpsMana && player.byPlayer, "a real player's mana is his own wait, bounded as every wait for a player is");
    Check(RecoveryFor(ReadyStatus::LowDpsMana, true) == RecoveryReason::PersistentWait, "same recovery bounds as a healer's mana");
    // a low healer wins over a low damage dealer (the healer's wait comes first)
    f.members[2].manaPct = 5.0f;
    Check(Walk(f) == ReadyStatus::LowHealerMana, "the healer's mana is judged first");

    // a member who sits down after the check: the next look stops the walk and the pull, whatever his mana
    PartyFacts g = Party();
    Check(Walk(g) == ReadyStatus::Ready && Pull(g) == ReadyStatus::Ready, "ready");
    g.members[2].isBot = false;
    g.members[2].sitting = true;
    g.members[2].manaPct = 100.0f;
    Readiness const sits = EvaluateReadiness(g, kReady, ReadyPurpose::Walk);
    Check(sits.status == ReadyStatus::Drinking && sits.byPlayer, "a player healer who sits (mana full): the walk waits, for the player");
    Check(Pull(g) == ReadyStatus::Drinking, "and the pull");
    g.members[2].isBot = true;
    Readiness const botSits = EvaluateReadiness(g, kReady, ReadyPurpose::Walk);
    Check(botSits.status == ReadyStatus::Drinking && !botSits.byPlayer, "a bot that sits: the same hold, bounded by the recovery windows");

    // the brain looks at it every pass: travelling, approaching a pack or resting after a fight, a wait that is not ready stops it
    for (LeadState state : {LeadState::Travelling, LeadState::PrePull})
    {
        ActiveFacts a;
        a.current = state;
        a.msInState = 60000;
        a.preparingPull = state == LeadState::PrePull;
        a.walkReady = true;
        Check(DecideActive(a).next == state, "ready: the leader goes on");
        a.walkReady = false;
        Check(DecideActive(a).next == LeadState::WaitingReady && DecideActive(a).reason == TransitionReason::PartyNotReady,
              "someone sits down while the leader walks or prepares the pull: the leader holds");
    }
    ActiveFacts post;
    post.current = LeadState::PostCombat;
    post.msInState = 10000;
    post.walkReady = false;
    Check(DecideActive(post).next == LeadState::PostCombat, "a member who sits during the pause after a fight extends it");
}

void TestPeel()
{
    using namespace DungeonLeadKernel;
    auto unit = [](uint64_t id, bool onHealer, bool onTank, float dist, bool chaseOk = true)
    {
        PeelCandidate c;
        c.id = id;
        c.onHealer = onHealer;
        c.onTank = onTank;
        c.distToTank = dist;
        c.chaseOk = chaseOk;
        return c;
    };
    PeelFacts quiet;

    Check(PickPeel({}, quiet).id == 0, "no enemy on a member: nothing to peel");
    Check(PickPeel({unit(1, false, true, 5.f), unit(2, false, true, 9.f)}, quiet).id == 0, "enemies on the tank only: nothing to peel");
    PeelPick const onHealer = PickPeel({unit(1, false, true, 5.f), unit(2, true, false, 20.f)}, quiet);
    Check(onHealer.id == 2 && onHealer.healer, "an enemy on the healer is the pick");
    Check(PickPeel({unit(1, true, false, 25.f), unit(2, true, false, 8.f), unit(3, true, false, 8.f)}, quiet).id == 2,
          "of several on the healer the nearest, the lower id when equal");

    // the healer before any other member, however far the unit on the healer is
    PeelPick const both = PickPeel({unit(1, false, false, 3.f), unit(2, true, false, 30.f)}, quiet);
    Check(both.id == 2 && both.healer, "the healer's unit before another member's");
    PeelPick const member = PickPeel({unit(1, false, true, 3.f), unit(2, false, false, 12.f)}, quiet);
    Check(member.id == 2 && !member.healer, "an enemy on a damage dealer is next, while the tank's target is on the tank");
    PeelFacts busy;
    busy.tankTargetOnTank = false;
    Check(PickPeel({unit(2, false, false, 12.f)}, busy).id == 0, "... not while the tank's own target is on somebody else");
    Check(PickPeel({unit(2, false, false, 12.f), unit(3, true, false, 12.f)}, busy).id == 3, "but a unit on the healer always is");

    // the leash
    Check(PickPeel({unit(1, true, false, 40.f, false)}, quiet).id == 0, "a unit the leash does not let the tank go for is no pick");
    Check(PickPeel({unit(1, true, false, 40.f, false), unit(2, false, false, 10.f)}, quiet).id == 2, "the next one is, then");
    Check(PickPeel({unit(1, true, false, 40.f, false), unit(2, true, false, 15.f)}, quiet).id == 2, "or the healer's other unit");

    // the throttle: no turn to another unit within 2 seconds of the last
    PeelFacts turned;
    turned.lastId = 1;
    turned.msSinceLast = kPeelMinGapMs - 1;
    PeelPick const held = PickPeel({unit(1, false, false, 9.f), unit(2, true, false, 9.f)}, turned);
    Check(held.id == 0 && held.throttled, "turned less than 2 seconds ago: no turn to another unit");
    Check(PickPeel({unit(1, true, false, 9.f)}, turned).id == 1, "the same unit again is no turn");
    turned.msSinceLast = kPeelMinGapMs;
    Check(PickPeel({unit(1, false, false, 9.f), unit(2, true, false, 9.f)}, turned).id == 2, "after the gap the tank turns");
}

void TestTankStand()
{
    TankStandFacts f;
    f.inCombat = f.targetFights = f.rangedUp = f.idleNearTarget = true;
    f.targetYd = 22.f;
    auto const with = [&f](auto change)
    {
        TankStandFacts g = f;
        change(g);
        return DecideTankStand(g);
    };
    Check(DecideTankStand(f) == TankStand::Stay, "a caster beside the next group is left to the ranged members");
    Check(with([](TankStandFacts& g) { g.inCombat = false; }) == TankStand::NoCase, "out of a fight the pull controller decides");
    Check(with([](TankStandFacts& g) { g.boss = true; }) == TankStand::NoCase, "a boss is fought where it stands");
    Check(with([](TankStandFacts& g) { g.targetMoves = true; }) == TankStand::NoCase, "one on its way is met");
    Check(with([](TankStandFacts& g) { g.targetYd = kTankStandReachYd; }) == TankStand::Close, "one at the tank is fought");
    Check(with([](TankStandFacts& g) { g.targetOnMember = true; }) == TankStand::OnMember, "one that beats a member is taken");
    Check(with([](TankStandFacts& g) { g.rangedUp = false; }) == TankStand::NoRanged, "nobody else can reach it");
    Check(with([](TankStandFacts& g) { g.idleNearTarget = false; }) == TankStand::Clear, "nobody idle there: go");
    Check(with([](TankStandFacts& g) { g.msHeld = kTankStandMaxMs - 1; }) == TankStand::Stay, "still waiting before the bound");
    Check(with([](TankStandFacts& g) { g.msHeld = kTankStandMaxMs; }) == TankStand::TimeLimit, "the wait is bounded");
}

void TestFarFight()
{
    auto const unit = [](uint64_t id, bool onBot, bool onHealer, bool inSight, float dist)
    {
        FarFightUnit u;
        u.id = id;
        u.onBot = onBot;
        u.onHealer = onHealer;
        u.inSight = inSight;
        u.distYd = dist;
        return u;
    };
    Check(PickFarFight({}) == 0, "no enemy, nowhere to go");
    Check(PickFarFight({unit(1, false, true, false, 48.f)}) == 1, "an enemy on the healer around the corner");
    Check(PickFarFight({unit(1, false, true, false, 48.f), unit(2, true, false, false, 60.f)}) == 0, "an enemy on the bot is its own fight");
    Check(PickFarFight({unit(1, false, true, false, 48.f), unit(2, false, false, true, 12.f)}) == 0, "so is one near and in sight");
    Check(PickFarFight({unit(1, false, false, false, 20.f), unit(2, false, true, false, 48.f)}) == 2, "the one on the healer first");
    Check(PickFarFight({unit(1, false, false, false, 40.f), unit(2, false, false, false, 20.f)}) == 2, "then the nearest");
    Check(PickFarFight({unit(1, false, false, true, 45.f)}) == 1, "in sight, but too far to be fought from here");
    Check(PickFarFight({unit(1, false, false, true, 36.f)}, kFarFightHealNearYd) == 0, "a healer reaches the member from here");
    Check(PickFarFight({unit(1, false, false, false, 20.f)}, kFarFightHealNearYd) == 1, "not one behind a wall");

    std::vector<FarFightPoint> const path = {{true, 32.f}, {false, 23.f}, {true, 22.f}, {true, 10.f}, {true, 0.f}};
    Check(FarFightStop(path, kFarFightRangedYd) == 2, "a ranged bot ends in range and in sight");
    Check(FarFightStop(path, 0.f) == 4, "a melee bot goes all the way");
    Check(FarFightStop({{false, 40.f}, {false, 20.f}, {false, 1.f}}, kFarFightRangedYd) == 2, "never in sight: the path's end");
    Check(FarFightStop({}, kFarFightRangedYd) == 0, "no path");

    FarFightClock w;
    Check(NoteFarFightWay(w, 1000, 7, false) && FarFightNoWay(w, 4000, 7), "no way to the unit: told once");
    Check(!NoteFarFightWay(w, 4000, 7, false) && FarFightNoWay(w, 14000, 7), "the same answer again is not told");
    Check(!FarFightNoWay(w, 14001, 7) && !FarFightNoWay(w, 5000, 8), "an old answer, or another unit's, says nothing");
    Check(NoteFarFightWay(w, 7000, 7, true) && !FarFightNoWay(w, 7000, 7), "a whole path ends it");
    Check(!FarFightNoWay(FarFightClock{}, 100, 0), "no unit, no answer");

    FarFightClock c;
    uint32_t const t = 1000;
    Check(!AdvanceFarFight(c, t, true, true, false) && !AdvanceFarFight(c, t + 4000, true, true, false), "the wait comes first");
    Check(AdvanceFarFight(c, t + kFarFightMs, true, true, false), "then the walk is due");
    Check(!AdvanceFarFight(c, t + kFarFightMs + 1000, true, true, false), "not again at once");
    Check(!AdvanceFarFight(c, t + kFarFightMs + 4000, true, true, true), "nor while the bot walks");
    Check(!AdvanceFarFight(c, t + kFarFightMs + 5000, true, false, false), "nor while it may not be sent");
    Check(AdvanceFarFight(c, t + kFarFightMs + 6000, true, true, false), "stopped short: again");
    Check(!AdvanceFarFight(c, t + 13000, false, true, false) && c.sinceTs == 0, "an enemy in sight ends the wait");
    Check(!AdvanceFarFight(c, t + 14000, true, true, false) && !AdvanceFarFight(c, t + 30000, true, true, false),
          "passes far apart are no wait");
}

void TestManaWaitWayOut()
{
    // a bot damage dealer that never drinks is not waited for for ever: the order to drink, then the way out
    PartyFacts f = Party();
    f.members[3].manaPct = 10.0f;
    PartyMemberFacts const mage = f.members[3];
    Check(EvaluateReadiness(f, kReady, ReadyPurpose::Walk).status == ReadyStatus::LowDpsMana, "held for its mana");
    Check(DpsDrinkOrderDue(ReadyStatus::LowDpsMana, mage, false, 30.0f, false, 0), "a bot that stands below the line is told to drink");
    Check(!DpsDrinkOrderDue(ReadyStatus::LowDpsMana, mage, true, 30.0f, false, 0), "not in a form that cannot drink");
    Check(!DpsDrinkOrderDue(ReadyStatus::LowDpsMana, mage, false, 30.0f, true, kDrinkOrderMs - 1), "a second order waits");
    Check(DpsDrinkOrderDue(ReadyStatus::LowDpsMana, mage, false, 30.0f, true, kDrinkOrderMs), "and comes after the limit");
    Check(!DpsDrinkOrderDue(ReadyStatus::LowHealerMana, mage, false, 30.0f, false, 0), "only for the damage dealers' wait");
    PartyMemberFacts sits = mage;
    sits.sitting = true;
    Check(!DpsDrinkOrderDue(ReadyStatus::LowDpsMana, sits, false, 30.0f, false, 0), "one that sits has drunk already");
    PartyMemberFacts player = mage;
    player.isBot = false;
    Check(!DpsDrinkOrderDue(ReadyStatus::LowDpsMana, player, false, 30.0f, false, 0), "a real player is never told");
    // what counts as eating or drinking: both kinds of food aura, only while sitting
    Check(EatsOrDrinks(true, true, false, false), "a drink with a fixed amount per tick");
    Check(EatsOrDrinks(true, false, true, false), "a meal with a share of the pool per second (the one the bots take)");
    Check(!EatsOrDrinks(true, false, true, true), "that meal runs on with full pools: not waited for");
    Check(EatsOrDrinks(true, true, false, true), "a fixed amount per tick counts until the member stands up");
    Check(!EatsOrDrinks(false, true, true, false), "standing: the meal is over");
    Check(!EatsOrDrinks(true, false, false, false), "a member that only sits does not hold the party");
    {
        // a mage above the line but still at its drink: the walk waits for the drink, not only for the line
        PartyFacts d = f;
        for (PartyMemberFacts& m : d.members)
            if (!m.isSelf && !m.isHealerRole && m.usesMana)
            {
                m.manaPct = 60.0f;
                m.sitting = EatsOrDrinks(true, false, true, false);
            }
        Check(EvaluateReadiness(d, kReady, ReadyPurpose::Walk).status == ReadyStatus::Drinking, "the party waits until the drink is done");
    }
    Check(!DpsDrinkGivenUp(kDpsDrinkGiveUpMs - 1) && DpsDrinkGivenUp(kDpsDrinkGiveUpMs), "30 seconds without a drink: given up for this rest");
    Check(DpsManaLow(mage, 30.0f) && !DpsManaLow(mage, 0.0f) && !DpsManaLow(sits, 0.0f), "the member the wait is about");
    // the clock runs only for the time the wait is the bot's mana, in steps of at most 2 seconds
    uint32_t waited = 0;
    waited = DpsGateAdvance(waited, 1000);
    waited = DpsGateAdvance(waited, 600000);  // a look after a long gap adds a step, not the gap
    Check(waited == 1000 + kDpsGateStepMaxMs && !DpsDrinkGivenUp(waited), "a gap in the looks is not counted as waiting");
    for (int i = 0; i < 14; ++i)
        waited = DpsGateAdvance(waited, 2000);
    Check(DpsDrinkGivenUp(waited), "30 seconds of waiting for it: given up");
    PartyMemberFacts far = mage;
    far.returningFar = true;
    Check(!DpsManaLow(far, 30.0f), "a bot that walks back from afar is never the wait (its clock does not run)");
    PartyFacts other = Party();
    other.members[3].manaPct = 10.0f;
    other.members[1].healthPct = 10.0f;  // a hurt member is the wait first
    Check(Walk(other) == ReadyStatus::LowHealth, "while a higher wait holds the status is not the damage dealer's: its clock stands");
    f.members[3].manaGateOff = true;
    Check(EvaluateReadiness(f, kReady, ReadyPurpose::Walk).status == ReadyStatus::Ready, "given up: the party goes on");
    Check(Pull(f) == ReadyStatus::Ready, "also for the pull");
    f.members[3].manaGateOff = false;
    f.members[2].manaPct = 5.0f;
    f.members[2].manaGateOff = true;
    Check(Walk(f) == ReadyStatus::LowDpsMana, "the healer's gate off: the damage dealer's wait is the one left");

    // the player's `ready` ends his own mana wait, the healer's or the damage dealer's
    ChatWordFacts c;
    c.word = ChatWord::Ready;
    c.sessionHasPlayer = true;
    c.senderIsSessionPlayer = true;
    Check(DecideChatWord(c) == ChatWhy::NoHold, "ready with nothing to end");
    c.manaWaitOn = true;
    Check(DecideChatWord(c) == ChatWhy::Accepted, "ready with the party waiting for his mana: heard");
    c.senderIsSessionPlayer = false;
    Check(DecideChatWord(c) == ChatWhy::OtherPlayer, "not another player's");
    PartyFacts g = Party();
    g.members[1].isBot = false;
    g.members[1].manaPct = 10.0f;
    Readiness const wait = EvaluateReadiness(g, kReady, ReadyPurpose::Walk);
    Check(wait.status == ReadyStatus::LowDpsMana && wait.byPlayer, "a player at 10 % mana: the party waits for him");
    g.members[1].manaGateOff = true;
    Check(Walk(g) == ReadyStatus::Ready, "after his ready: the party goes on");
    g.members[2].isBot = false;
    g.members[2].manaPct = 10.0f;
    Check(EvaluateReadiness(g, kReady, ReadyPurpose::Walk).status == ReadyStatus::LowHealerMana, "his healer's mana is the wait as well");
    g.members[2].manaGateOff = true;
    Check(Walk(g) == ReadyStatus::Ready, "and ready ends it too");
}

void TestDisplacedEnemy()
{
    // a feared enemy out of sight: no pack is cleared while it lives
    PackObservation corpses;
    corpses.found = 4;
    Check(DecidePackState(PackState::Engaged, corpses) == PackState::Cleared, "only corpses left: cleared");
    corpses.displaced = true;
    Check(DecidePackState(PackState::Engaged, corpses) == PackState::Engaged, "... not while an enemy of the fight lives out there");
    Check(DecidePackState(PackState::Available, corpses) == PackState::Available, "the state stays as it was");
    corpses.rememberedKilled = true;
    Check(DecidePackState(PackState::Engaged, corpses) == PackState::Cleared, "the instance's own kill memory still settles it");
    PackObservation back;
    back.found = 5;
    back.alive = 1;
    back.engaged = 1;
    back.displaced = true;
    Check(DecidePackState(PackState::Engaged, back) == PackState::Engaged, "it comes back into sight: the fight logic as before");
    PackObservation done;
    done.found = 3;
    Check(DecidePackState(PackState::Cleared, done) == PackState::Cleared, "a pack that is cleared stays so");

    Check(DisplacedCounts(true, 64.0f) && DisplacedCounts(true, kDisplacedFarYd) && !DisplacedCounts(true, kDisplacedFarYd + 1.0f),
          "one that ran 64 yards still counts, one beyond the bound does not");
    Check(!DisplacedCounts(false, 10.0f), "another map: no");

    // it holds the walk and the pull like an enemy on a member, and it is bounded
    PartyFacts f = Party();
    f.enemyOnParty = true;
    Check(Walk(f) == ReadyStatus::PartyInCombat && Pull(f) == ReadyStatus::PartyInCombat, "a displaced enemy holds the walk and the pull");
    EnemyOnPartyClock clock;
    Check(EnemyOnPartyHolds(clock, true, 9, 1000) && !EnemyOnPartyHolds(clock, true, 9, 1000 + kEnemyOnPartyStaleMs),
          "and for a bounded time when nothing changes");

    // the displaced enemy that keeps a pack from being cleared goes stale as well: the same one for a minute counts no more
    EnemyOnPartyClock packClock;
    uint32_t t = 5000;
    PackObservation lost;
    lost.found = 3;
    lost.displaced = EnemyOnPartyHolds(packClock, true, 42, t);
    Check(DecidePackState(PackState::Engaged, lost) == PackState::Engaged, "a displaced enemy keeps the pack open");
    t += kEnemyOnPartyStaleMs;
    lost.displaced = EnemyOnPartyHolds(packClock, true, 42, t);
    Check(DecidePackState(PackState::Engaged, lost) == PackState::Cleared, "a minute later, with nothing changed, the pack is cleared");

    // no fear from the class AIs
    Check(IsFearAction("fear") && IsFearAction("fear on cc") && IsFearAction("psychic scream") && IsFearAction("howl of terror") &&
              IsFearAction("intimidating shout") && IsFearAction("scare beast"),
          "the fear actions are known");
    Check(IsFearAction("turn undead") && IsFearAction("turn evil"), "the paladin's turns make the unit run too");
    Check(!IsFearAction("death coil") && !IsFearAction("polymorph") && !IsFearAction("taunt"), "Death Coil and the other holds are not");
}

void TestEnemyKind()
{
    EnemyKind mob;
    mob.inFight = true;
    mob.threatOnParty = true;
    Check(CountsAsEnemy(mob), "a hostile unit with threat on a member is an enemy in a fight");
    EnemyKind rat = mob;
    rat.critter = true;
    Check(!CountsAsEnemy(rat), "a critter drawn into the fight is no enemy, whatever its threat");
    EnemyKind friendly = mob;
    friendly.hostile = false;
    Check(!CountsAsEnemy(friendly), "a unit that is not hostile to the party is none");
    EnemyKind idle = mob;
    idle.threatOnParty = false;
    Check(!CountsAsEnemy(idle), "in a fight a unit with no threat on a member is none");
    idle.inFight = false;
    Check(CountsAsEnemy(idle), "before a pull the units around the pack are judged as before");
    EnemyKind ward = idle;
    ward.inFight = true;
    ward.totemLike = true;
    Check(CountsAsEnemy(ward), "a totem or a ward has no threat and is the plan's own business");
    ward.critter = true;
    Check(!CountsAsEnemy(ward), "but a critter never is");

    // the facts as the plan builds them
    Check(CountsAsEnemy(MakeEnemyKind(true, false, false, true, true, false)), "a critter that has a party member as its victim stays in the plan");
    Check(!CountsAsEnemy(MakeEnemyKind(true, false, false, true, false, true)), "a critter with threat but no victim on the party does not");
    Check(CountsAsEnemy(MakeEnemyKind(false, false, false, false, false, false)), "before a pull a neutral route unit stays in the plan");
    Check(!CountsAsEnemy(MakeEnemyKind(true, false, false, false, false, false)), "a critter near the pack does not");
    Check(CountsAsEnemy(MakeEnemyKind(false, false, false, true, false, true)), "in a fight a neutral unit the party fights is an enemy");
    Check(!CountsAsEnemy(MakeEnemyKind(false, false, false, true, false, false)), "a neutral unit nobody fights is not");
}

void TestLeashOnParty()
{
    // a unit on a party member is never dropped by the flee guard's hold
    float const leash = 30.0f, pickup = 200.0f;
    LeashFacts onParty = MakeLeashFacts(true, true, true, 43.0f, /*victimInParty*/ true, /*victimIsTank*/ false, 20.0f, /*holdPosition*/ true);
    Check(!onParty.holdPosition && onParty.targetAttackingParty, "a flee-guarded unit on a member: no hold");
    Check(ChaseAllowed(onParty, leash, pickup), "the tank goes for it, 43 yards from the anchor");
    LeashFacts onPartyFar = MakeLeashFacts(true, true, true, 90.0f, true, false, 20.0f, true);
    Check(ChaseAllowed(onPartyFar, leash, pickup), "also far from the anchor (the pickup radius)");
    LeashFacts onTank = MakeLeashFacts(true, true, true, 43.0f, true, true, 0.0f, true);
    Check(ChaseAllowed(onTank, leash, pickup), "or on the tank itself");
    LeashFacts forced = onParty;
    forced.holdPosition = true;  // facts built by hand: the chase rule alone also keeps to it
    Check(ChaseAllowed(forced, leash, pickup), "the chase rule does not drop a unit on a member whatever the hold says");
    // an untouched runner that attacks nobody keeps the leash
    LeashFacts runner = MakeLeashFacts(true, true, true, 43.0f, false, false, 0.0f, false);
    Check(!ChaseAllowed(runner, leash, pickup), "an untouched runner that attacks nobody beyond the leash: not chased");
    LeashFacts guardedRunner = MakeLeashFacts(true, true, true, 20.0f, false, false, 0.0f, true);
    Check(guardedRunner.holdPosition && !ChaseAllowed(guardedRunner, leash, pickup), "a guarded runner on nobody: held as before");
    LeashFacts near = MakeLeashFacts(true, true, true, 10.0f, false, false, 0.0f, false);
    Check(ChaseAllowed(near, leash, pickup), "within the leash: chased");

    // no walk on while an enemy is on a party member
    PartyFacts f = Party();
    Check(Walk(f) == ReadyStatus::Ready, "quiet party: ready");
    f.enemyOnParty = true;
    Check(Walk(f) == ReadyStatus::PartyInCombat, "an enemy on a member (no combat flag): no walk");
    Check(Pull(f) == ReadyStatus::PartyInCombat, "... nor a pull");
    f.enemyOnParty = false;
    Check(Walk(f) == ReadyStatus::Ready, "gone: ready again");
    Check(Pull(f) != ReadyStatus::PartyInCombat, "... the pull too");

    // the hold is bounded: the same enemies at the same health for a minute are stale
    EnemyOnPartyClock clock;
    uint32_t t = 1000;
    Check(EnemyOnPartyHolds(clock, true, 77, t), "an enemy on a member holds");
    t += kEnemyOnPartyStaleMs - 1;
    Check(EnemyOnPartyHolds(clock, true, 77, t), "... until the bound");
    t += 1;
    Check(!EnemyOnPartyHolds(clock, true, 77, t), "... and then it is stale");
    Check(!EnemyOnPartyHolds(clock, true, 77, t + 5000), "... and stays stale while nothing changes");
    Check(EnemyOnPartyHolds(clock, true, 78, t + 6000), "a change (health, another enemy) starts the clock again");
    Check(!EnemyOnPartyHolds(clock, false, 0, t + 7000) && clock.since == 0, "nobody on the party: no hold, the clock is clear");
    Check(EnemyOnPartyHolds(clock, true, 77, t + 8000), "a new enemy holds again");
}

void TestPlayerRez()
{
    // a dead bot's release is held for a real player who can resurrect, besides for a bot
    RezFacts bots;  // as before: a bot resurrecter
    bots.resurrecterAlive = true;
    bots.partyInCombat = true;
    bots.msDead = 30000;
    Check(HoldRelease(bots), "a bot resurrecter holds during the fight");
    bots.partyInCombat = false;
    bots.msOutOfCombat = kRezCastWindowMs - 1;
    Check(HoldRelease(bots), "and in its cast window");
    bots.msOutOfCombat = kRezCastWindowMs;
    Check(!HoldRelease(bots), "and not after it");
    bots.partyInCombat = true;
    bots.msDead = kRezHoldMaxMs;
    Check(!HoldRelease(bots), "nor past its bound");
    RezFacts none;
    none.partyInCombat = true;
    Check(!HoldRelease(none), "no resurrecter: released at once, as before");

    RezFacts p;
    p.playerResurrecter = true;
    p.partyInCombat = true;
    p.msDead = 5000;
    Check(HoldRelease(p), "a real player who can resurrect: held during the fight");
    p.msDead = kPlayerRezHoldMaxMs - 1000;
    Check(HoldRelease(p), "a long fight, up to the player's own bound");
    p.partyInCombat = false;
    p.msOutOfCombat = kPlayerRezCastWindowMs - 1000;
    p.msDead = kPlayerRezHoldMaxMs - 20000;
    Check(HoldRelease(p), "and for about 90 seconds after it");
    p.msOutOfCombat = kPlayerRezCastWindowMs;
    Check(!HoldRelease(p), "then released");
    p.partyInCombat = true;
    p.msDead = kPlayerRezHoldMaxMs;
    Check(!HoldRelease(p), "a fight that lasts for ever does not hold for ever");
    p.msDead = 1000;
    p.releaseWord = true;
    Check(!HoldRelease(p), "the player's release word lets go at once");
    bots.releaseWord = true;
    bots.partyInCombat = true;
    bots.msDead = 1000;
    Check(!HoldRelease(bots), "also a bot's hold");
    Check(ReleaseWordAfterDeath(5000, 4000) && ReleaseWordAfterDeath(5000, 5000), "a word after the death counts");
    Check(!ReleaseWordAfterDeath(4000, 5000) && !ReleaseWordAfterDeath(0, 5000), "not one before it, nor none");
    Check(ReleaseWordAfterDeath(100, 0xFFFFFF00u), "the clock wraps");

    Check(PlayerRezHoldApplies(true, false, false), "a run a player asked for");
    Check(!PlayerRezHoldApplies(false, false, false) && !PlayerRezHoldApplies(true, true, false) && !PlayerRezHoldApplies(true, false, true),
          "not the canary, a test run or a campaign: bots alone behave as before");
    Check(kPlayerRezHoldMaxMs < kRunBackEntryMaxMs, "the player's hold ends before the entry's bound for a dead bot");
}

void TestEventHold()
{
    // An event row's NPC that someone else started: hold while it runs, go on when it is over
    EventHoldClock c;
    uint32_t t = 1000;
    EventHoldFacts idle;
    idle.npcAlive = true;
    idle.eligible = true;
    Check(StepEventHold(c, 2, idle, t) == EventHold::Idle, "an NPC that stands idle: nobody started it");
    t += 120000;
    Check(StepEventHold(c, 2, idle, t) == EventHold::Idle, "and it stays idle however long we stand there");
    EventHoldFacts fight = idle;
    fight.partyFightsNear = true;
    Check(StepEventHold(c, 2, fight, t + 1000) == EventHold::Idle, "a fight of the party near it is not the event's beginning");

    // the player talks to it: it walks, the waves come
    EventHoldFacts walking = idle;
    walking.moving = true;
    walking.scripted = true;
    walking.bossKnown = true;
    t += 5000;
    Check(StepEventHold(c, 2, walking, t) == EventHold::Hold, "the NPC walks its escort: hold");
    EventHoldFacts waves = idle;
    waves.addsNear = true;
    waves.npcInCombat = true;
    waves.bossKnown = true;
    t += 20000;
    Check(StepEventHold(c, 2, waves, t) == EventHold::Hold, "waves at it: hold");
    // it pauses between legs: a fight of the party near it keeps the event going, a still NPC alone for a while does not end it
    // (the walk passes every few seconds)
    EventHoldFacts paused = idle;
    paused.bossKnown = true;
    auto const run = [&](EventHoldClock& clock, EventHoldFacts const& facts, uint32_t ms) {
        EventHold h = EventHold::Hold;
        for (uint32_t end = t + ms; t < end && h == EventHold::Hold;)
        {
            t += 3000;
            h = StepEventHold(clock, 2, facts, t);
        }
        return h;
    };
    Check(run(c, paused, 30000) == EventHold::Hold, "a pause between two legs: still hold");
    EventHoldFacts partyFights = paused;
    partyFights.partyFightsNear = true;
    Check(run(c, partyFights, kEventQuietMs + 20000) == EventHold::Hold, "the party fighting near it: the event goes on");
    Check(run(c, paused, kEventQuietMs - 10000) == EventHold::Hold, "under the quiet bound since the last sign: hold");
    Check(run(c, paused, 20000) == EventHold::Quiet, "no sign of it for the quiet bound: the step's own bounds decide");

    // the event's boss: seen alive, then dead
    EventHoldClock b;
    t = 5000;
    EventHoldFacts noBossYet = walking;  // the boss is not there yet (script-spawned): not a kill
    Check(StepEventHold(b, 2, noBossYet, t) == EventHold::Hold, "the boss is not spawned yet: hold");
    EventHoldFacts bossUp = waves;
    bossUp.bossAlive = true;
    t += 10000;
    Check(StepEventHold(b, 2, bossUp, t) == EventHold::Hold, "the boss fights: hold");
    EventHoldFacts bossDead = paused;
    bossDead.bossAlive = false;
    bossDead.partyFightsNear = false;
    t += 8000;
    Check(StepEventHold(b, 2, bossDead, t) == EventHold::Done, "the boss that was alive is dead: the event is over");
    EventHoldFacts noBossRow = walking;
    noBossRow.bossKnown = false;
    EventHoldClock n;
    Check(StepEventHold(n, 4, noBossRow, 1000) == EventHold::Hold, "a row with no known boss: hold on the NPC's own signs");

    // a fight of the party (the walk does not run in it) is no quiet: the clock does not run through passes far apart
    EventHoldClock fightGap;
    Check(StepEventHold(fightGap, 2, walking, 1000) == EventHold::Hold, "started");
    Check(StepEventHold(fightGap, 2, paused, 1000 + 5 * kEventQuietMs) == EventHold::Hold,
          "the first pass after a long fight: the event went on meanwhile, no quiet yet");
    {
        uint32_t tq = 1000 + 5 * kEventQuietMs;
        EventHold h = EventHold::Hold;
        for (uint32_t n = 0; n < 2 * kEventQuietMs / 3000 && h == EventHold::Hold; ++n)
        {
            tq += 3000;
            h = StepEventHold(fightGap, 2, paused, tq);
        }
        Check(h == EventHold::Quiet, "but passes close together with no sign do end in the quiet bound");
    }

    // what is no event to hold for: a plain walk, a hostile or stand-spot row, a run of bots alone
    {
        EventHoldClock wander;
        EventHoldFacts plain = idle;
        plain.moving = true;
        plain.npcInCombat = true;
        Check(StepEventHold(wander, 2, plain, 1000) == EventHold::Idle && StepEventHold(wander, 2, plain, 5000) == EventHold::Idle,
              "an NPC that only walks or fights is no escort");
        EventHoldFacts stray = walking;
        stray.eligible = EventHoldEligible(true, false, false, false, true, true);
        EventHoldClock hostile;
        Check(!stray.eligible && StepEventHold(hostile, 2, stray, 1000) == EventHold::Idle,
              "a hostile NPC with a script (a boss, a wanderer) is no event to hold for");
        Check(EventHoldEligible(true, false, false, false, false, false), "a friendly NPC of a run with a player");
        Check(!EventHoldEligible(true, false, false, true, false, false), "a row with a stand spot is held at the spot");
        Check(!EventHoldEligible(true, false, false, false, true, false) && !EventHoldEligible(true, false, false, false, false, true),
              "hostile, or an attackable target");
        Check(!EventHoldEligible(false, false, false, false, false, false), "a run nobody asked for (canary, bots alone)");
        Check(!EventHoldEligible(true, true, false, false, false, false) && !EventHoldEligible(true, false, true, false, false, false),
              "a test run or a validation campaign");
        // a hold that began cannot be kept up by a NPC that turns hostile or by a run that is no player's: idle at once
        EventHoldClock turned;
        Check(StepEventHold(turned, 2, walking, 1000) == EventHold::Hold, "started");
        EventHoldFacts nowHostile = walking;
        nowHostile.eligible = false;
        Check(StepEventHold(turned, 2, nowHostile, 4000) == EventHold::Idle, "no longer eligible: no hold");
    }

    // the NPC dies or goes: over
    EventHoldClock d;
    Check(StepEventHold(d, 2, walking, 1000) == EventHold::Hold, "started");
    EventHoldFacts gone;
    gone.npcAlive = false;
    gone.eligible = true;
    Check(StepEventHold(d, 2, gone, 5000) == EventHold::Done, "the NPC is dead or despawned: over");
    EventHoldClock never;
    Check(StepEventHold(never, 2, gone, 1000) == EventHold::Idle, "an NPC that was never seen in its event and is not there: idle");

    // an upper bound
    EventHoldClock m;
    uint32_t tm = 1;
    EventHold last = EventHold::Hold;
    for (; tm < kEventHoldMaxMs + 10000 && last == EventHold::Hold; tm += 5000)
        last = StepEventHold(m, 2, walking, tm);
    Check(last == EventHold::TimedOut && tm - 5000 >= kEventHoldMaxMs, "a hold that goes on without end is bounded");

    // another step starts over
    Check(StepEventHold(m, 3, idle, tm) == EventHold::Idle, "another step: its own clock");
    Check(StepEventHold(m, 2, walking, tm + 1000) == EventHold::Hold && m.startTs == tm + 1000, "and the first again starts afresh");

    // the clock wraps like the game's
    EventHoldClock w;
    Check(StepEventHold(w, 2, walking, 0xFFFFFF00u) == EventHold::Hold && StepEventHold(w, 2, walking, 0x00001000u) == EventHold::Hold,
          "a wrapped clock is no timeout");
    Check(!LivenessCountsEvent("event_hold"), "the hold's records are no progress for the stall watch");
}

void TestCcOrderAura()
{
    uint32_t const roots = uint32_t(CcKind::Roots), poly = uint32_t(CcKind::Polymorph), sleep = uint32_t(CcKind::Hibernate);
    Check(CcOrderAuraCounts(roots, false, true), "a root counts for a root order");
    Check(CcOrderAuraCounts(roots, true, false), "a hold aura counts for a root order as before");
    Check(!CcOrderAuraCounts(roots, false, false), "no hold and no root: nothing for a root order");
    for (uint32_t k = 0; k < kCcKinds; ++k)
        if (k != roots)
            Check(!CcOrderAuraCounts(k, false, true), "a root is no hold for any other kind");
    Check(CcOrderAuraCounts(poly, true, false) && CcOrderAuraCounts(sleep, true, false), "a polymorph and a sleep count for their kind as before");
    Check(CcOrderAuraCounts(poly, true, true), "a hold aura that is also a root counts for every kind, as before");
    Check(!CcOrderAuraCounts(poly, false, false) && !CcOrderAuraCounts(uint32_t(CcKind::Count), false, true),
          "nothing counts for a kind with no hold and no root, nor for no kind in particular");
}

int main()
{
    TestGearBand();
    TestDropDecision();
    TestLeadership();
    TestHealer();
    TestReadiness();
    TestHealerReach();
    TestApproachHold();
    TestBrain();
    TestRouteEnd();
    TestRouteTypes();
    TestSkipOptionalEligibility();
    TestRepeatedEntryObjectives();
    TestPack();
    TestPull();
    TestLeash();
    TestStaleWalk();
    TestTargets();
    TestRecovery();
    TestStragglerLimits();
    TestCheckpoint();
    TestAssembly();
    TestDungeonDifficulty();
    TestTelemetryBuffer();
    TestSinkHealth();
    TestLogFilesRotation();
    TestLogFilesTotal();
    TestLogFilesOldBigFile();
    TestLogFilesKeepsWriting();
    TestLogFilesFailure();
    TestTelemetryV2();
    TestObjectivePolicy();
    TestRequiredRouteContract();
    TestPackIdentity();
    TestRowOwnGroup();
    TestInteraction();
    TestMissingDoor();
    TestKeyUser();
    TestUnitFellFromRow();
    TestPullStand();
    TestMeleeStand();
    TestThreatHold();
    TestShotRange();
    TestMarksWait();
    TestStandMove();
    TestWayStop();
    TestPauseGates();
    TestQueuedLeaderChange();
    TestRecoveryDelta();
    TestStrategyDelta();
    TestRunContext();
    TestRouteScope();
    TestEventCreature();
    TestDurationWindow();
    TestGuardParts();
    TestTalentSignature();
    TestStrategySetKey();
    TestStepWalkAndAvailability();
    TestMoonRelease();
    TestMasterGate();
    TestLeaderOffGround();
    TestFallRescue();
    TestPartyTeam();
    TestDpsSpec();
    TestPartySet();
    TestBearPull();
    TestWalkForm();
    TestBossOutOfPackScan();
    TestQueueStart();
    TestSimPlayer();
    TestRunBack();
    TestGhostWalk();
    TestRejoinBounds();
    TestLivenessWaitsForPlayer();
    TestPlayerHold();
    TestPartyChat();
    TestEventHold();
    TestPlayerRez();
    TestLeashOnParty();
    TestControlledOpening();
    TestPeel();
    TestEnemyKind();
    TestDisplacedEnemy();
    TestTankStand();
    TestFarFight();
    TestManaWaitWayOut();
    TestDpsManaAndSitting();
    TestWardFight();
    TestUseByState();
    TestChestUse();
    TestFightWatch();
    TestStuckEnemy();
    TestFightVitals();
    TestPickupEvidence();
    TestTalkTargetGone();
    TestValidationRefill();
    TestLeverChoice();
    TestPoolStart();
    TestPartyGroup();
    TestGearSummary();
    TestSpawnSpots();
    TestRouteWaypointFallback();
    TestSessionHygiene();
    TestOwnPull();
    TestFightOpener();
    TestFirstHit();
    TestStandMarkHold();
    TestTankOpensBoss();
    TestTankOpensPack();
    TestArrivalHold();
    TestCcOpen();
    TestCcReach();
    TestInterrupts();
    TestLeaderHold();
    TestOwnRangedPull();
    TestHeroicRest();
    TestBleedRest();
    TestHealProbe();
    TestConeDodge();
    TestPullEndHeld();
    TestGroundHazard();
    TestThreatTable();
    TestKickList();
    TestCcNeed();
    TestCcNeedGate();
    TestThreatWiring();
    TestBossFightTelemetry();
    TestScriptStall();
    TestEvadingUnits();
    TestEnemyCasts();
    TestLivenessMove();
    TestSkipAfterWipe();
    TestExtraPack();
    TestPullTelemetry();
    TestPrePull();
    TestBossState();
    TestNearZone();
    TestStandSpot();
    TestJumpStep();
    TestKillFirst();
    TestTeamRows();
    TestBringSpot();
    TestWalkStuckWatch();
    TestAvoidAoeStrategy();
    TestForcedExit();
    RunScanTests(g_checks, g_failures);
    TestCapability();
    TestDrownGuard();
    TestDryGround();
    TestQueueFill();
    TestAutostart();
    TestFleeGuard();
    TestCcExtras();
    TestDrinkOrderLiveness();
    TestBuffUp();
    TestCcOrderAura();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
