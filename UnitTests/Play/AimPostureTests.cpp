#include <gtest/gtest.h>

#include "Play/AimPosture.h"

#include <limits>

using namespace Dark;

TEST(AimPosture, GroundedSpeed)
{
    AimPostureInput in;
    in.state = PlayerMoveState::Grounded;
    in.horizontalSpeed = 0.0f;
    EXPECT_EQ(classifyAimPosture(in), AimPosture::Still);
    in.horizontalSpeed = 0.24f;
    EXPECT_EQ(classifyAimPosture(in), AimPosture::Still);
    in.horizontalSpeed = 0.25f;
    EXPECT_EQ(classifyAimPosture(in), AimPosture::Walk);
    in.horizontalSpeed = 0.0f;
    in.sprint = true;
    EXPECT_EQ(classifyAimPosture(in), AimPosture::Run);
}

TEST(AimPosture, CrouchWins)
{
    AimPostureInput in;
    in.state = PlayerMoveState::Crouch;
    in.sprint = true;
    in.horizontalSpeed = 8.0f;
    EXPECT_EQ(classifyAimPosture(in), AimPosture::Crouch);
}

TEST(AimPosture, AirAndMappedStates)
{
    AimPostureInput in;
    in.state = PlayerMoveState::Jumping;
    EXPECT_EQ(classifyAimPosture(in), AimPosture::Air);
    in.state = PlayerMoveState::Falling;
    EXPECT_EQ(classifyAimPosture(in), AimPosture::Air);
    in.state = PlayerMoveState::Dodge;
    EXPECT_EQ(classifyAimPosture(in), AimPosture::Run);
    in.state = PlayerMoveState::WallRun;
    EXPECT_EQ(classifyAimPosture(in), AimPosture::Run);
    in.state = PlayerMoveState::Swimming;
    EXPECT_EQ(classifyAimPosture(in), AimPosture::Walk);
    in.state = PlayerMoveState::Hang;
    EXPECT_EQ(classifyAimPosture(in), AimPosture::Still);
}

TEST(AimPosture, Scales)
{
    const StanceTuning tuning;
    EXPECT_FLOAT_EQ(stanceScale(AimPosture::Still, tuning), 0.55f);
    EXPECT_FLOAT_EQ(stanceScale(AimPosture::Walk, tuning), 1.0f);
    EXPECT_FLOAT_EQ(stanceScale(AimPosture::Run, tuning), 1.65f);
    EXPECT_FLOAT_EQ(stanceScale(AimPosture::Crouch, tuning), 0.40f);
    EXPECT_FLOAT_EQ(stanceScale(AimPosture::Air, tuning), 1.85f);
}

TEST(AimPosture, GaitFollowsSpeed)
{
    const AimGait idle = aimGait(0.0f);
    const AimGait creep = aimGait(1.0f);
    const AimGait walk = aimGait(kAimWalkSpeed);
    const AimGait sprint = aimGait(7.0f);
    const AimGait bad = aimGait(std::numeric_limits<float>::quiet_NaN());

    EXPECT_NEAR(walk.amplitude, 1.0f, 1.0e-5f);
    EXPECT_NEAR(walk.timeScale, 1.0f, 1.0e-5f);
    EXPECT_LT(idle.amplitude, creep.amplitude);
    EXPECT_LT(creep.amplitude, walk.amplitude);
    EXPECT_LT(walk.amplitude, sprint.amplitude);
    EXPECT_LT(idle.timeScale, creep.timeScale);
    EXPECT_LT(creep.timeScale, walk.timeScale);
    EXPECT_LT(walk.timeScale, sprint.timeScale);
    EXPECT_FLOAT_EQ(bad.amplitude, idle.amplitude);
    EXPECT_FLOAT_EQ(bad.timeScale, idle.timeScale);
}
