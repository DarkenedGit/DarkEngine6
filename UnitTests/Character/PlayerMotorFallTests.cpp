#include <gtest/gtest.h>

#include "Character/PlayerMotor.h"

using namespace Dark;
using namespace Dark::Math;

namespace
{
    float farGround(void*, float, float)
    {
        return -10000.0f;
    }
} // namespace

TEST(PlayerMotorFall, FallSpeedStopsAtTerminal)
{
    PlayerMotor       motor;
    PlayerGroundQuery q;
    q.heightAt = farGround;
    q.waterY   = -20000.0f;
    Vector3f         pos(0.0f, 5000.0f, 0.0f);
    PlayerMotorInput in{};
    float            lowest = 0.0f;
    for (int i = 0; i < 60 * 8; ++i)
    {
        motor.tick(pos, in, 1.0f / 60.0f, q);
        lowest = motor.velocity().y < lowest ? motor.velocity().y : lowest;
    }
    EXPECT_GE(lowest, -motor.settings().maxFallSpeed - 1.0e-3f);
    EXPECT_LE(lowest, -motor.settings().maxFallSpeed + 1.0e-3f);
}

TEST(PlayerMotorFall, StopRisingCancelsJumpUpwardSpeed)
{
    PlayerMotor       motor;
    PlayerGroundQuery q;
    q.heightAt = +[](void*, float, float) { return 0.0f; };
    q.waterY   = -100.0f;
    Vector3f         pos(0.0f, 0.5f, 0.0f);
    PlayerMotorInput in{};
    in.jumpPressed = true;
    motor.tick(pos, in, 1.0f / 60.0f, q);
    in.jumpPressed = false;
    ASSERT_GT(motor.velocity().y, 0.0f);
    motor.stopRising();
    EXPECT_FLOAT_EQ(motor.velocity().y, 0.0f);
    EXPECT_EQ(motor.state(), PlayerMoveState::Falling);
    motor.stopRising(); // already falling: no change
    EXPECT_EQ(motor.state(), PlayerMoveState::Falling);
}
