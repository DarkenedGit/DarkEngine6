#include <gtest/gtest.h>

#include "Math/MathDefines.h"
#include "Play/AimSway.h"

#include <cmath>

using namespace Dark;

namespace
{
    SwayState at(float t, uint32_t seed = 1)
    {
        SwayState state;
        state.t    = t;
        state.seed = seed;
        return state;
    }
}

TEST(AimSway, ZeroAmplitudeIsZero)
{
    SwayTuning tuning;
    tuning.ampYawDeg    = 0.0f;
    tuning.ampPitchDeg  = 0.0f;
    tuning.breathAmpDeg = 0.0f;
    SwayState state;
    for (int i = 0; i < 60; ++i)
    {
        const AimAngles angles = sampleSway(state, tuning, 0.5f, 1.65f, 1.0f / 60.0f);
        EXPECT_FLOAT_EQ(angles.yaw, 0.0f);
        EXPECT_FLOAT_EQ(angles.pitch, 0.0f);
    }
    EXPECT_NEAR(state.t, 1.0f, 1.0e-4f);
}

TEST(AimSway, Bounded)
{
    const SwayTuning tuning;
    SwayState state;
    const float yawLimit = tuning.ampYawDeg * Math::DegToRad + 1.0e-5f;
    const float pitchLimit = (tuning.ampPitchDeg + tuning.breathAmpDeg) * Math::DegToRad + 1.0e-5f;
    for (int i = 0; i < 100000; ++i)
    {
        const AimAngles angles = sampleSway(state, tuning, 0.0f, 1.0f, 1.0f / 60.0f);
        EXPECT_LE(std::fabs(angles.yaw), yawLimit);
        EXPECT_LE(std::fabs(angles.pitch), pitchLimit);
    }
}

TEST(AimSway, Deterministic)
{
    const SwayTuning tuning;
    SwayState a;
    SwayState b;
    SwayState other;
    other.seed = 2;
    bool differ = false;
    for (int i = 0; i < 180; ++i)
    {
        const AimAngles left  = sampleSway(a, tuning, 0.0f, 1.0f, 1.0f / 60.0f);
        const AimAngles right = sampleSway(b, tuning, 0.0f, 1.0f, 1.0f / 60.0f);
        const AimAngles alt   = sampleSway(other, tuning, 0.0f, 1.0f, 1.0f / 60.0f);
        EXPECT_FLOAT_EQ(left.yaw, right.yaw);
        EXPECT_FLOAT_EQ(left.pitch, right.pitch);
        if (left.yaw != alt.yaw || left.pitch != alt.pitch)
            differ = true;
    }
    EXPECT_TRUE(differ);
}

TEST(AimSway, DtSumMatches)
{
    const SwayTuning tuning;
    SwayState fine;
    SwayState coarse;
    AimAngles fineAngles;
    AimAngles coarseAngles;
    for (int i = 0; i < 60; ++i)
        fineAngles = sampleSway(fine, tuning, 0.0f, 1.0f, 1.0f / 60.0f);
    for (int i = 0; i < 30; ++i)
        coarseAngles = sampleSway(coarse, tuning, 0.0f, 1.0f, 1.0f / 30.0f);
    EXPECT_NEAR(fine.t, coarse.t, 1.0e-4f);
    EXPECT_NEAR(fineAngles.yaw, coarseAngles.yaw, 1.0e-3f);
    EXPECT_NEAR(fineAngles.pitch, coarseAngles.pitch, 1.0e-3f);
}

TEST(AimSway, AdsScale)
{
    const SwayTuning tuning;
    float t = 0.0f;
    AimAngles hip;
    for (int i = 0; i < 400 && std::fabs(hip.yaw) + std::fabs(hip.pitch) < 1.0e-4f; ++i)
    {
        SwayState probe = at(t);
        hip = sampleSway(probe, tuning, 0.0f, 1.0f, 0.0f);
        t += 0.05f;
    }
    ASSERT_GT(std::fabs(hip.yaw) + std::fabs(hip.pitch), 1.0e-4f);
    SwayState hipState = at(t - 0.05f);
    SwayState adsState = hipState;
    hip = sampleSway(hipState, tuning, 0.0f, 1.0f, 0.0f);
    const AimAngles ads = sampleSway(adsState, tuning, 1.0f, 1.0f, 0.0f);
    EXPECT_NEAR(ads.yaw, hip.yaw * tuning.adsScale, 1.0e-5f);
    EXPECT_NEAR(ads.pitch, hip.pitch * tuning.adsScale, 1.0e-5f);
    EXPECT_FLOAT_EQ(hipState.t, adsState.t);
}

TEST(AimSway, StanceScalesAmplitude)
{
    const SwayTuning tuning;
    float t = 0.0f;
    AimAngles full;
    for (int i = 0; i < 400 && std::fabs(full.yaw) + std::fabs(full.pitch) < 1.0e-4f; ++i)
    {
        SwayState probe = at(t);
        full = sampleSway(probe, tuning, 0.0f, 1.0f, 0.0f);
        t += 0.05f;
    }
    ASSERT_GT(std::fabs(full.yaw) + std::fabs(full.pitch), 1.0e-4f);
    SwayState fullState = at(t - 0.05f);
    SwayState lowState  = fullState;
    full = sampleSway(fullState, tuning, 0.0f, 1.0f, 0.0f);
    const AimAngles low = sampleSway(lowState, tuning, 0.0f, 0.40f, 0.0f);
    EXPECT_NEAR(low.yaw, full.yaw * 0.40f, 1.0e-5f);
    EXPECT_NEAR(low.pitch, full.pitch * 0.40f, 1.0e-5f);
    EXPECT_FLOAT_EQ(fullState.t, lowState.t);
}

TEST(AimSway, ArmArcIsUpperHalf)
{
    const ArmArc plant = sampleArmArc(0.0f, 1);
    EXPECT_NEAR(plant.yaw, -1.0f, 1.0e-5f);
    EXPECT_NEAR(plant.pitch, 0.0f, 1.0e-5f);

    const ArmArc push = sampleArmArc(0.5f, 1);
    EXPECT_NEAR(push.yaw, 0.0f, 1.0e-5f);
    EXPECT_NEAR(push.pitch, 1.0f, 1.0e-5f);

    const ArmArc next = sampleArmArc(1.0f, 1);
    EXPECT_NEAR(next.yaw, 1.0f, 1.0e-5f);
    EXPECT_NEAR(next.pitch, 0.0f, 1.0e-5f);

    const ArmArc cont = sampleArmArc(0.0f, -1);
    EXPECT_NEAR(cont.yaw, next.yaw, 1.0e-5f);
    EXPECT_NEAR(cont.pitch, next.pitch, 1.0e-5f);

    const ArmArc pushBack = sampleArmArc(0.5f, -1);
    EXPECT_NEAR(pushBack.yaw, 0.0f, 1.0e-5f);
    EXPECT_NEAR(pushBack.pitch, 1.0f, 1.0e-5f);
}
