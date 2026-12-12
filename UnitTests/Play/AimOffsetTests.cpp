#include <gtest/gtest.h>

#include "Play/AimOffset.h"

#include <cmath>
#include <limits>

using namespace Dark;

TEST(AimOffset, SpringReturnsWithoutCrossing)
{
    AimSpring spring;
    spring.x = 1.0f;
    const float halfLife = 0.12f;
    const float dt = 1.0f / 60.0f;
    float t = 0.0f;
    bool sawTen = false;
    for (int i = 0; i < 120; ++i)
    {
        stepAimSpring(spring, halfLife, dt);
        t += dt;
        EXPECT_GT(spring.x, 0.0f);
        EXPECT_LE(spring.x, 1.0f);
        if (!sawTen && t + 1.0e-4f >= halfLife * 10.0f)
        {
            EXPECT_LT(std::fabs(spring.x), 1.0e-3f);
            sawTen = true;
        }
    }
    EXPECT_TRUE(sawTen);
    EXPECT_LT(std::fabs(spring.x), 1.0e-3f);
}

TEST(AimOffset, SpringHalfLifeMatchesAnalytic)
{
    AimSpring spring;
    spring.x = 1.0f;
    const float halfLife = 0.12f;
    stepAimSpring(spring, halfLife, halfLife);
    const float expected = 0.25f * (1.0f + 2.0f * std::log(2.0f));
    EXPECT_NEAR(spring.x, expected, 1.0e-5f);
}

TEST(AimOffset, KickSplitDefaultIsAllSpring)
{
    const AimKickSplit none = splitKick(0.2f, -0.4f, 0.0f);
    EXPECT_FLOAT_EQ(none.climbYaw, 0.0f);
    EXPECT_FLOAT_EQ(none.climbPitch, 0.0f);
    EXPECT_FLOAT_EQ(none.springYaw, 0.2f);
    EXPECT_FLOAT_EQ(none.springPitch, -0.4f);

    const AimKickSplit all = splitKick(0.2f, -0.4f, 1.0f);
    EXPECT_FLOAT_EQ(all.climbYaw, 0.2f);
    EXPECT_FLOAT_EQ(all.climbPitch, -0.4f);
    EXPECT_FLOAT_EQ(all.springYaw, 0.0f);
    EXPECT_FLOAT_EQ(all.springPitch, 0.0f);

    const AimKickSplit part = splitKick(0.2f, -0.4f, 0.25f);
    EXPECT_NEAR(part.climbYaw, 0.05f, 1.0e-6f);
    EXPECT_NEAR(part.climbPitch, -0.10f, 1.0e-6f);
    EXPECT_NEAR(part.springYaw, 0.15f, 1.0e-6f);
    EXPECT_NEAR(part.springPitch, -0.30f, 1.0e-6f);
}

TEST(AimOffset, ViewFractionZeroLeavesCamera)
{
    const AimViewFire hidden = splitViewFire(0.30f, -0.10f, 0.0f);
    EXPECT_FLOAT_EQ(hidden.cameraYaw, 0.0f);
    EXPECT_FLOAT_EQ(hidden.cameraPitch, 0.0f);
    EXPECT_FLOAT_EQ(hidden.fireYaw, 0.30f);
    EXPECT_FLOAT_EQ(hidden.firePitch, -0.10f);

    const AimViewFire shown = splitViewFire(0.30f, -0.10f, 1.0f);
    EXPECT_FLOAT_EQ(shown.cameraYaw, 0.30f);
    EXPECT_FLOAT_EQ(shown.cameraPitch, -0.10f);
    EXPECT_FLOAT_EQ(shown.fireYaw, 0.0f);
    EXPECT_FLOAT_EQ(shown.firePitch, 0.0f);
}

TEST(AimOffset, DegenerateDtAndHalfLife)
{
    AimSpring spring;
    spring.x = 0.40f;
    spring.v = 0.10f;
    stepAimSpring(spring, 0.12f, -1.0f);
    EXPECT_FLOAT_EQ(spring.x, 0.40f);
    EXPECT_FLOAT_EQ(spring.v, 0.10f);
    stepAimSpring(spring, 0.12f, std::numeric_limits<float>::quiet_NaN());
    EXPECT_FLOAT_EQ(spring.x, 0.40f);
    EXPECT_FLOAT_EQ(spring.v, 0.10f);
    stepAimSpring(spring, 1.0e-5f, 0.016f);
    EXPECT_FLOAT_EQ(spring.x, 0.0f);
    EXPECT_FLOAT_EQ(spring.v, 0.0f);

    AimSpring kicked;
    kicked.x = 0.25f;
    impulseAimSpring(kicked, std::numeric_limits<float>::quiet_NaN());
    EXPECT_FLOAT_EQ(kicked.x, 0.25f);
    const AimKickSplit nanClimb = splitKick(0.2f, 0.1f, std::numeric_limits<float>::quiet_NaN());
    EXPECT_FLOAT_EQ(nanClimb.climbYaw, 0.0f);
    EXPECT_FLOAT_EQ(nanClimb.springYaw, 0.2f);
}
