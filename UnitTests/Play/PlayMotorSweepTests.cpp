#include <gtest/gtest.h>

#include "Math/AABox3f.h"
#include "Math/Sphere3f.h"
#include "Math/Vector3f.h"
#include "Play/PlayMotor.h"

using namespace Dark;
using Dark::Math::AABox3f;
using Dark::Math::Sphere3f;
using Dark::Math::Vector3f;

namespace
{
    const AABox3f kWall(Vector3f(-4.0f, 0.0f, -0.5f), Vector3f(4.0f, 3.0f, 0.5f));
}

TEST(PlayMotorSweep, OverlappingWallPushesOutSideways)
{
    const Sphere3f   ball(Vector3f(0.0f, 1.0f, 0.7f), 0.45f); // 0.2 m into the +z face
    const Vector3f   push = depenetrateBallFromBox(ball, kWall);
    EXPECT_NEAR(push.z, 0.25f, 1.0e-4f);
    EXPECT_FLOAT_EQ(push.x, 0.0f);
    EXPECT_FLOAT_EQ(push.y, 0.0f);
    const Sphere3f out(ball.Center + push, ball.Radius);
    EXPECT_TRUE(depenetrateBallFromBox(out, kWall).MagnitudeSqrd() < 1.0e-8f);
}

TEST(PlayMotorSweep, CenterInsideLeavesByNearestFaceWithCap)
{
    const Sphere3f ball(Vector3f(0.0f, 1.0f, 0.3f), 0.45f);
    const Vector3f push = depenetrateBallFromBox(ball, kWall);
    EXPECT_GT(push.z, 0.0f);
    EXPECT_NEAR(push.z, kMaxDepenetrationMetres, 1.0e-5f); // 0.2 + 0.45 would be 0.65
}

TEST(PlayMotorSweep, StandingOnOrUnderASolidIsNotPushed)
{
    const Vector3f above = depenetrateBallFromBox(Sphere3f(Vector3f(0.0f, 3.2f, 0.0f), 0.45f), kWall);
    EXPECT_TRUE(above.MagnitudeSqrd() < 1.0e-8f);
    const Vector3f below = depenetrateBallFromBox(Sphere3f(Vector3f(0.0f, -0.2f, 0.0f), 0.45f), kWall);
    EXPECT_TRUE(below.MagnitudeSqrd() < 1.0e-8f);
}

TEST(PlayMotorSweep, SpherePushIsHorizontal)
{
    const Sphere3f solid(Vector3f(0.0f, 1.0f, 0.0f), 0.5f);
    const Vector3f push = depenetrateBallFromSphere(Sphere3f(Vector3f(0.6f, 1.2f, 0.0f), 0.45f), solid);
    EXPECT_NEAR(push.x, 0.35f, 1.0e-4f);
    EXPECT_FLOAT_EQ(push.y, 0.0f);
}

TEST(PlayMotorSweep, CeilingStopsRise)
{
    const AABox3f slab(Vector3f(-2.0f, 3.0f, -2.0f), Vector3f(2.0f, 4.0f, 2.0f));
    const Sphere3f ball(Vector3f(0.0f, 1.0f, 0.0f), 0.45f);
    // Contact when the center is 3 - 0.45 = 2.55: 1.55 m up of a 3 m rise.
    EXPECT_NEAR(ceilingFraction(ball, 3.0f, slab), 1.55f / 3.0f, 1.0e-3f);
    EXPECT_FLOAT_EQ(ceilingFraction(ball, 1.0f, slab), 1.0f);
    // Already touching or embedded in the slab: cancel the rise instead of passing through.
    EXPECT_FLOAT_EQ(ceilingFraction(Sphere3f(Vector3f(0.0f, 2.55f, 0.0f), 0.45f), 1.0f, slab), 0.0f);
    EXPECT_FLOAT_EQ(ceilingFraction(Sphere3f(Vector3f(0.0f, 3.2f, 0.0f), 0.45f), 1.0f, slab), 0.0f);
}

TEST(PlayMotorSweep, CeilingStopsRiseIntoSphere)
{
    const Sphere3f solid(Vector3f(0.0f, 4.0f, 0.0f), 1.0f);
    const Sphere3f ball(Vector3f(0.0f, 1.0f, 0.0f), 0.45f);
    // Contact when the centers are 1.45 m apart: 1.55 m up of a 3 m rise.
    EXPECT_NEAR(ceilingFraction(ball, 3.0f, solid), 1.55f / 3.0f, 1.0e-3f);
    EXPECT_FLOAT_EQ(ceilingFraction(Sphere3f(Vector3f(0.0f, 2.55f, 0.0f), 0.45f), 1.0f, solid), 0.0f);
}

TEST(PlayMotorSweep, StandingOnLargeSphereIsNotPushed)
{
    // R = 2, planted on the upper hemisphere at horizontal 1.4 m (normal ~44 deg off vertical).
    const Sphere3f solid(Vector3f(0.0f, 0.0f, 0.0f), 2.0f);
    const Sphere3f ball(Vector3f(1.4f, 1.52f, 0.0f), 0.45f);
    EXPECT_TRUE(depenetrateBallFromSphere(ball, solid).MagnitudeSqrd() < 1.0e-8f);
    // Under the same sphere: also no sideways shove.
    const Sphere3f under(Vector3f(1.4f, -1.52f, 0.0f), 0.45f);
    EXPECT_TRUE(depenetrateBallFromSphere(under, solid).MagnitudeSqrd() < 1.0e-8f);
}

TEST(PlayMotorSweep, FrameBudgetCapsStackedPushes)
{
    float remaining = kMaxDepenetrationMetres;
    const Vector3f first = takeDepenetration(Vector3f(0.4f, 0.0f, 0.0f), remaining);
    EXPECT_NEAR(first.x, 0.4f, 1.0e-5f);
    const Vector3f second = takeDepenetration(Vector3f(0.4f, 0.0f, 0.0f), remaining);
    EXPECT_NEAR(second.x, 0.1f, 1.0e-5f);
    EXPECT_NEAR(remaining, 0.0f, 1.0e-6f);
    EXPECT_TRUE(takeDepenetration(Vector3f(1.0f, 0.0f, 0.0f), remaining).MagnitudeSqrd() < 1.0e-8f);
}
