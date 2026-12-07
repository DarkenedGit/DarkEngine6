#include <gtest/gtest.h>

#include "Play/HitPrediction.h"

using namespace Dark;

namespace
{
    constexpr EntityID kGuard = 22;

    NetHitEvent hostHit(NetAttackKind kind, uint8_t result, uint8_t seq)
    {
        NetHitEvent hit;
        hit.kind   = kind;
        hit.result = result;
        hit.seq    = seq;
        return hit;
    }
} // namespace

TEST(HitPrediction, MeleePredictsImpactAndHitStopButNeverWounds)
{
    const uint8_t melee = predictedHitCues(NetAttackKind::Melee);
    EXPECT_EQ(melee, HitCue::Impact | HitCue::HitStop);
    EXPECT_EQ(melee & HitCue::Wound, 0);
    EXPECT_EQ(predictedHitCues(NetAttackKind::Ranged), 0);
    EXPECT_EQ(predictedHitCues(NetAttackKind::Takedown), 0);
    EXPECT_EQ(predictedHitCues(NetAttackKind::Parry), 0);
}

TEST(HitPrediction, ConfirmPlaysOnlyWhatThePredictionDidNotAndOnlyOnce)
{
    HitPredictor  p;
    const uint8_t predicted = predictedHitCues(NetAttackKind::Melee);
    const uint8_t seq       = p.begin(kGuard, NetAttackKind::Melee, predicted);
    ASSERT_NE(seq, 0);
    EXPECT_TRUE(p.pending(seq));

    uint8_t already = 0;
    EXPECT_EQ(p.confirm(seq, already), HitReconcile::Confirmed);
    EXPECT_EQ(already, predicted);
    EXPECT_FALSE(p.pending(seq));

    // Damaged: the wound is added; impact and hit stop are not played a second time.
    const uint8_t full = hostHitCues(hostHit(NetAttackKind::Melee, NetHitResult::Damaged, seq), true);
    EXPECT_EQ(full & static_cast<uint8_t>(~already), HitCue::Wound);
    // Blocked: softened to the block reaction.
    const uint8_t blocked = hostHitCues(hostHit(NetAttackKind::Melee, NetHitResult::Blocked, seq), true);
    EXPECT_EQ(blocked & static_cast<uint8_t>(~already), HitCue::Block);

    // The same answer again plays nothing.
    EXPECT_EQ(p.confirm(seq, already), HitReconcile::Duplicate);
}

TEST(HitPrediction, RejectCancelsAndALateAnswerDoesNotReplayTheImpact)
{
    HitPredictor  p;
    const uint8_t seq = p.begin(kGuard, NetAttackKind::Melee, predictedHitCues(NetAttackKind::Melee));
    p.tick(0.1f);
    uint8_t cues = 0;
    float   age  = 0.0f;
    ASSERT_TRUE(p.reject(seq, cues, age));
    EXPECT_EQ(cues, HitCue::Impact | HitCue::HitStop);
    EXPECT_FLOAT_EQ(age, 0.1f);
    EXPECT_FALSE(p.pending(seq));
    EXPECT_FALSE(p.reject(seq, cues, age)); // answered once only
    EXPECT_EQ(p.pendingCount(), 0);

    uint8_t already = 0;
    EXPECT_EQ(p.confirm(seq, already), HitReconcile::Late);
    EXPECT_EQ(already, HitCue::Impact | HitCue::HitStop);
    EXPECT_EQ(p.confirm(seq, already), HitReconcile::Duplicate);
}

TEST(HitPrediction, UnansweredPredictionsTimeOut)
{
    HitPredictor  p;
    const uint8_t a = p.begin(kGuard, NetAttackKind::Melee, HitCue::Impact);
    p.tick(HitPredictor::kTimeout * 0.5f);
    const uint8_t b = p.begin(kGuard, NetAttackKind::Melee, HitCue::Impact);
    EXPECT_EQ(p.pendingCount(), 2);
    EXPECT_EQ(p.tick(HitPredictor::kTimeout * 0.6f), 1);
    EXPECT_FALSE(p.pending(a));
    EXPECT_TRUE(p.pending(b));
    uint8_t already = 0;
    EXPECT_EQ(p.confirm(a, already), HitReconcile::Late);
    EXPECT_EQ(already, HitCue::Impact);
    EXPECT_EQ(p.confirm(b, already), HitReconcile::Confirmed);
}

TEST(HitPrediction, UnnumberedAndUnknownAnswersPlayInFull)
{
    HitPredictor p;
    uint8_t      already = 0xFF;
    EXPECT_EQ(p.confirm(0, already), HitReconcile::Unpredicted);
    EXPECT_EQ(already, 0);
    EXPECT_EQ(p.confirm(9, already), HitReconcile::Unpredicted);
    EXPECT_EQ(already, 0);
    // Another player's hit (not ours) carries the full set, attacker-only parts excluded.
    const uint8_t theirs = hostHitCues(hostHit(NetAttackKind::Melee, NetHitResult::Damaged, 4), false);
    EXPECT_EQ(theirs, HitCue::Impact | HitCue::Wound);
    EXPECT_EQ(hostHitCues(hostHit(NetAttackKind::Takedown, NetHitResult::Damaged | NetHitResult::Killed, 0), true), HitCue::Grunt);
    EXPECT_EQ(hostHitCues(hostHit(NetAttackKind::Melee, 0, 3), true), 0); // an answer that changed nothing
}

TEST(HitPrediction, RequestNumbersWrapAndSkipZero)
{
    HitPredictor p;
    uint8_t      seq = 0;
    for (int i = 0; i < 255; ++i)
        seq = p.begin(kGuard, NetAttackKind::Melee, 0);
    EXPECT_EQ(seq, 255);
    EXPECT_EQ(p.begin(kGuard, NetAttackKind::Melee, 0), 1);
    p.clear();
    EXPECT_EQ(p.pendingCount(), 0);
    EXPECT_EQ(p.begin(kGuard, NetAttackKind::Melee, 0), 1);
}

TEST(HitPrediction, RejectReturnsTheHitStopStampOnlyForThatPrediction)
{
    HitPredictor p;
    const uint8_t seq = p.begin(kGuard, NetAttackKind::Melee, predictedHitCues(NetAttackKind::Melee));
    p.noteHitStop(seq, 7);
    // A stamp on a different request, or after reject, is ignored.
    p.noteHitStop(0, 99);

    uint8_t  cues  = 0;
    float    age   = 0.0f;
    uint32_t stamp = 0;
    ASSERT_TRUE(p.reject(seq, cues, age, &stamp));
    EXPECT_EQ(stamp, 7u);
    // Once dropped, a later block/parry stamp must not be attributed to this request.
    p.noteHitStop(seq, 8);
    stamp = 99;
    EXPECT_FALSE(p.reject(seq, cues, age, &stamp));
    EXPECT_EQ(stamp, 0u);
}
