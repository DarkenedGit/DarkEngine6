#include <gtest/gtest.h>

#include "Sandbox2DGame/Sandbox2DCamera.h"
#include "Scene/Scene2DScroll.h"

using namespace Dark;
using namespace Dark::Math;

TEST(Scene2DScroll, ParseModeAndAxis)
{
    Scene2DScrollMode mode = Scene2DScrollMode::Forward;
    EXPECT_TRUE(tryParseScene2DScrollMode("follow", mode));
    EXPECT_EQ(mode, Scene2DScrollMode::Follow);
    EXPECT_TRUE(tryParseScene2DScrollMode("forward", mode));
    EXPECT_EQ(mode, Scene2DScrollMode::Forward);
    EXPECT_FALSE(tryParseScene2DScrollMode("orbit", mode));

    Scene2DScrollAxis axis = Scene2DScrollAxis::X;
    EXPECT_TRUE(tryParseScene2DScrollAxis("y", axis));
    EXPECT_EQ(axis, Scene2DScrollAxis::Y);
    EXPECT_TRUE(tryParseScene2DScrollAxis("horizontal", axis));
    EXPECT_EQ(axis, Scene2DScrollAxis::X);
    EXPECT_FALSE(tryParseScene2DScrollAxis("z", axis));
}

TEST(Scene2DScroll, ClampDirectionAndSpeed)
{
    Scene2DScrollDesc scroll{};
    scroll.direction = -4.0f;
    scroll.speed     = 0.0f;
    clampScene2DScroll(scroll);
    EXPECT_NEAR(scroll.direction, -1.0f, 1.0e-5f);
    EXPECT_NEAR(scroll.speed, 3.0f, 1.0e-5f);

    scroll.speed = 80.0f;
    clampScene2DScroll(scroll);
    EXPECT_NEAR(scroll.speed, 40.0f, 1.0e-5f);
    EXPECT_TRUE(scene2dForwardScroll(Scene2DScrollDesc{ Scene2DScrollMode::Forward, Scene2DScrollAxis::Y, 1.0f, 3.0f }));
    EXPECT_FALSE(scene2dForwardScroll(Scene2DScrollDesc{}));
}

TEST(Sandbox2DCamera, ForwardBeginPlacesPlayerTowardTrailingEdge)
{
    Scene2DScrollDesc scroll{};
    scroll.mode      = Scene2DScrollMode::Forward;
    scroll.axis      = Scene2DScrollAxis::Y;
    scroll.direction = 1.0f;
    scroll.speed     = 4.0f;

    Vector2f cam{};
    float    axisPos = 0.0f;
    const Vector2f spawn(16.0f, 5.0f);
    sandbox2dBeginForwardCamera(cam, axisPos, spawn, scroll, 20.0f, 12.0f, Vector2f(0.0f, 0.0f), Vector2f(32.0f, 88.0f));

    EXPECT_NEAR(cam.x, spawn.x, 1.0e-4f);
    EXPECT_GT(cam.y, spawn.y);
    EXPECT_NEAR(axisPos, cam.y, 1.0e-4f);
    EXPECT_LT(spawn.y, cam.y);
}

TEST(Sandbox2DCamera, ForwardStepAdvancesOnScrollAxis)
{
    Scene2DScrollDesc scroll{};
    scroll.mode      = Scene2DScrollMode::Forward;
    scroll.axis      = Scene2DScrollAxis::Y;
    scroll.direction = 1.0f;
    scroll.speed     = 4.0f;

    Vector2f cam(16.0f, 8.0f);
    float    axisPos = cam.y;
    const Vector2f follow(18.0f, 6.0f);
    cam = sandbox2dStepForwardCamera(cam, axisPos, follow, 0.5f, scroll, 10.0f, 6.0f, Vector2f(0.0f, 0.0f), Vector2f(32.0f, 88.0f));

    EXPECT_NEAR(axisPos, 10.0f, 1.0e-4f);
    EXPECT_NEAR(cam.y, 10.0f, 1.0e-4f);
    EXPECT_GT(cam.x, 16.0f);
    EXPECT_LT(cam.x, 18.0f);
}

TEST(Sandbox2DCamera, ForwardStepStopsAtWorldMax)
{
    Scene2DScrollDesc scroll{};
    scroll.mode      = Scene2DScrollMode::Forward;
    scroll.axis      = Scene2DScrollAxis::Y;
    scroll.direction = 1.0f;
    scroll.speed     = 40.0f;

    Vector2f cam(16.0f, 80.0f);
    float    axisPos = cam.y;
    cam = sandbox2dStepForwardCamera(cam, axisPos, Vector2f(16.0f, 80.0f), 1.0f, scroll, 10.0f, 6.0f, Vector2f(0.0f, 0.0f), Vector2f(32.0f, 88.0f));

    EXPECT_NEAR(cam.y, 82.0f, 1.0e-4f);
    EXPECT_NEAR(axisPos, 82.0f, 1.0e-4f);
}

TEST(Sandbox2DCamera, ClampPlayerStaysInsideView)
{
    const Vector2f clamped = sandbox2dClampPlayerToCamera(Vector2f(0.0f, 0.0f), Vector2f(0.38f, 0.68f), Vector2f(16.0f, 10.0f), 10.0f, 6.0f);
    EXPECT_GT(clamped.x, 6.0f);
    EXPECT_GT(clamped.y, 4.0f);
    EXPECT_LT(clamped.x, 16.0f);
    EXPECT_LT(clamped.y, 10.0f);
}
