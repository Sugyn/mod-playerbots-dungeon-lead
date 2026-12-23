// Unit tests for src/DungeonLead/DungeonLeadKernels.h - no worldserver needed.
// Run: tools/run_tests.sh

#include "DungeonExtraPack.h"
#include "DungeonLeadKernels.h"
#include "DungeonRouteTypes.h"
#include "DungeonThreat.h"
#include "DungeonTelemetryBuffer.h"
#include "DungeonTelemetryV2.h"

#include <algorithm>
#include <cstdio>
#include <string>

using namespace DungeonLeadKernel;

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
        // standing near the row, spawned far (a unit that ran in): the row's too
        std::vector<PackUnitFacts> ranIn{U(1, true, false, false, false, 2, 2), U(5, true, true, false, false, 20, 80)};
        Check(ResolvePack(ranIn, {}, radius, lead).lead == 5, "standing 20 yd from the row: the row's");
        // the radius itself
        std::vector<PackUnitFacts> edge{U(1, true, false, false, false, 2, 2), U(6, true, true, false, false, 30, 30)};
        Check(ResolvePack(edge, {}, radius, lead).lead == 6, "exactly at the lead radius: the row's");
        edge[1].distToPack = edge[1].spawnDistToPack = 30.5f;
        Check(ResolvePack(edge, {}, radius, lead).lead == 0, "just beyond it: not");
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

        Check(!WalkBackFromEntrance(true, 5, true, 150.0f), "150 yd exactly -> resume directly");
        Check(WalkBackFromEntrance(true, 5, true, 150.5f), "past 150 yd on an anchor route -> walk back");
        Check(!WalkBackFromEntrance(false, 5, true, 630.0f), "no anchors -> resume directly however far");
        Check(!WalkBackFromEntrance(true, 0, true, 630.0f), "resume step 0 -> nothing to walk back");
        Check(!WalkBackFromEntrance(true, 5, false, 630.0f), "resume step without a position -> no walk back");

        // steps: anchor, pack (cleared), anchor, boss (killed), anchor, resume
        std::vector<uint8_t> visited = {1, 1, 1, 1, 1, 0};
        std::vector<bool> const isAnchor = {true, false, true, false, true, false};
        ReopenPathAnchors(visited, isAnchor, 5);
        Check(visited == std::vector<uint8_t>({0, 1, 0, 1, 0, 0}), "only anchors reopen; pack and boss stay done");
        std::vector<uint8_t> v2 = {1, 1, 1};
        ReopenPathAnchors(v2, {true, true, true}, 1);
        Check(v2 == std::vector<uint8_t>({0, 1, 1}), "anchors at or after the resume step are untouched");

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
        Check(StrategyDelta(LeaderNonCombatStrategies(), hasSet({"dungeon lead", "grind"})).empty(),
              "leader non-combat as set -> no change");
        Check(StrategyAll(FollowerNonCombatStrategies()) == "+follow,-passive,-stay,-grind,-dungeon lead,-new rpg,-rpg,-loot,+dungeon lead run back",
              "session start: the follower set, with the run back");
        Check(StrategyAll(DeadStrategies()) == "+dungeon lead run back", "session start: the dead state, leader and followers");
        Check(StrategyDelta(FollowerNonCombatStrategies(), hasSet({"follow"})) == "+dungeon lead run back",
              "lost the run back -> +dungeon lead run back only");
        Check(StrategyAll(LeaderNonCombatStrategies()) == "+dungeon lead,+grind,-passive,-stay,-new rpg,-rpg,-loot",
              "session start: the same leader non-combat set as before");
        Check(StrategyAll(LeaderCombatStrategies()) == "+dungeon lead,+cc,+mark rti", "session start: leader combat set");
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
                                   "unit_evaded", "fall_rescue", "rest_hold"})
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
        Check(kind("oom pls") == ChatWord::None && kind("I am oom") == ChatWord::None && kind("ready ready") == ChatWord::None &&
                  kind("ready to go") == ChatWord::None && kind("no oom") == ChatWord::None,
              "a word inside a sentence is not the word");
        Check(kind("ready?") == ChatWord::None && kind("mana?") == ChatWord::None, "a question is not a command");
        Check(kind("") == ChatWord::None && kind("!") == ChatWord::None && kind("   ") == ChatWord::None && kind(".") == ChatWord::None,
              "nothing, or marks alone");
        Check(kind("oomm") == ChatWord::None && kind("g") == ChatWord::None && kind("goo") == ChatWord::None &&
                  kind("drink") == ChatWord::None && kind("drinkin") == ChatWord::None && kind("rdy") == ChatWord::None &&
                  kind("o om") == ChatWord::None && kind("oo!m") == ChatWord::None,
              "near misses are not words");
        Check(kind("oom\n") == ChatWord::None && kind("oom\n!") == ChatWord::None, "no control characters inside");
        Check(kind("!oom") == ChatWord::None && kind("/oom") == ChatWord::None && kind("#p oom") == ChatWord::None,
              "a prefix is not the word");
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
            Check(!o.on && onList(LeaderNonCombatStrategies(), o.name), "non-combat strip is something the leader session adds");
        for (OwnedStrategy const& o : OrphanCombatStrips())
            Check(!o.on && onList(LeaderCombatStrategies(), o.name), "combat strip is something the leader session adds");
        for (OwnedStrategy const& o : OrphanDeadStrips())
            Check(!o.on && onList(DeadStrategies(), o.name), "dead strip is something the session adds");
        auto hasOnly = [](std::vector<std::string> names)
        {
            return [names](char const* n) { return std::find(names.begin(), names.end(), n) != names.end(); };
        };
        Check(StrategyDelta(OrphanNonCombatStrips(), hasOnly({"dungeon lead", "grind", "loot"})) == "-dungeon lead,-grind",
              "orphan non-combat: the leader strategy and grind go, the owner's others stay");
        Check(StrategyDelta(OrphanCombatStrips(), hasOnly({"dungeon lead", "cc", "mark rti"})) == "-dungeon lead,-mark rti",
              "orphan combat: cc (stock) stays");
        Check(StrategyDelta(OrphanNonCombatStrips(), hasOnly({"follow"})).empty(), "nothing of the session -> nothing to remove");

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
            {[](StuckEnemySample& x) { x.shielded = true; }, StuckExcuse::Shielded, "shielded"},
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
            s.shielded = true;
            shield.Pass(now, {Unit(1, s)}, 40 * k);
        }
        Check(shield.log.empty(), "a unit behind an absorb shield is not stuck");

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

void TestConeDodge()
{
    // which casts
    uint32_t const off = kConeDodgeOff, named = kConeDodgeNamed;
    Check(kConeDodgeModeMax == 1, "the modes are off and the named spells");
    Check(ConeCastApplies(named, 574, 42669) && ConeCastApplies(named, 574, 59706) && ConeCastApplies(named, 574, 42723) &&
              ConeCastApplies(named, 574, 59709),
          "Smash and Dark Smash, normal and heroic, in Utgarde Keep");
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
    Check(!c.empty() && c.size() <= 6, "candidates are offered");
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
    Check(!c.empty() && ConeDistance(z, c[0].x, c[0].y) <= z.radius + 0.01f, "never beyond the radius it came from");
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
    Check(IsGapCloserAction("charge") && IsGapCloserAction("intercept") && IsGapCloserAction("shadowstep") &&
              IsGapCloserAction("feral charge - cat") && !IsGapCloserAction("heroic strike") && !IsGapCloserAction(""),
          "the jumps and charges are known by name");
    Check(IsUpstreamConeDodge("ingvar dodge smash") && IsUpstreamConeDodge("ingvar smash return") && !IsUpstreamConeDodge("flee"),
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

int main()
{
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
    TestTargets();
    TestRecovery();
    TestStragglerLimits();
    TestCheckpoint();
    TestAssembly();
    TestDungeonDifficulty();
    TestTelemetryBuffer();
    TestSinkHealth();
    TestTelemetryV2();
    TestObjectivePolicy();
    TestRequiredRouteContract();
    TestPackIdentity();
    TestRowOwnGroup();
    TestInteraction();
    TestMissingDoor();
    TestKeyUser();
    TestPauseGates();
    TestQueuedLeaderChange();
    TestRecoveryDelta();
    TestStrategyDelta();
    TestRunContext();
    TestRouteScope();
    TestEventCreature();
    TestDurationWindow();
    TestStepWalkAndAvailability();
    TestMoonRelease();
    TestMasterGate();
    TestLeaderOffGround();
    TestFallRescue();
    TestPartyTeam();
    TestDpsSpec();
    TestPartySet();
    TestBearPull();
    TestBossOutOfPackScan();
    TestQueueStart();
    TestSimPlayer();
    TestRunBack();
    TestGhostWalk();
    TestRejoinBounds();
    TestLivenessWaitsForPlayer();
    TestPlayerHold();
    TestPartyChat();
    TestUseByState();
    TestChestUse();
    TestFightWatch();
    TestStuckEnemy();
    TestFightVitals();
    TestPickupEvidence();
    TestTalkTargetGone();
    TestValidationRefill();
    TestLeverChoice();
    TestSpawnSpots();
    TestRouteWaypointFallback();
    TestSessionHygiene();
    TestOwnPull();
    TestFightOpener();
    TestFirstHit();
    TestStandMarkHold();
    TestTankOpensBoss();
    TestTankOpensPack();
    TestHeroicRest();
    TestConeDodge();
    TestThreatTable();
    TestBossFightTelemetry();
    TestEvadingUnits();
    TestEnemyCasts();
    TestLivenessMove();
    TestSkipAfterWipe();
    TestExtraPack();
    TestBossState();
    TestNearZone();
    TestStandSpot();
    TestKillFirst();
    TestTeamRows();
    TestBringSpot();
    TestWalkStuckWatch();
    TestAvoidAoeStrategy();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
