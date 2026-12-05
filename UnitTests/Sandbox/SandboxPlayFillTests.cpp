#include <gtest/gtest.h>

#include "ECS/World.h"
#include "Play/PlaySession.h"
#include "SandboxPlay/SandboxPlay.h"

using namespace Dark;

TEST(SandboxPlayFill, NullWorldLeavesHost)
{
    PlayHost host;
    host.waterLevel = 42.0f;
    host.camouflage = true;

    SandboxPlayServices services;
    EXPECT_FALSE(sandboxFillPlayHost(services, host));
    EXPECT_FLOAT_EQ(host.waterLevel, 42.0f);
    EXPECT_TRUE(host.camouflage);
}

TEST(SandboxPlayFill, WaterLevelSentinel)
{
    World world;
    PlayHost host;
    host.waterLevel = 42.0f;

    SandboxPlayServices services;
    services.world      = &world;
    services.waterLevel = -1.0e9f;
    EXPECT_TRUE(sandboxFillPlayHost(services, host));
    EXPECT_FLOAT_EQ(host.waterLevel, -1.0e9f);
}

TEST(SandboxPlayFill, DefaultCameraEntity)
{
    World world;
    PlayHost host;
    host.cameraEntity = Entity{ 7 };

    SandboxPlayServices services;
    services.world = &world;
    EXPECT_TRUE(sandboxFillPlayHost(services, host));
    EXPECT_EQ(host.cameraEntity, Entity{});
}

TEST(SandboxPlayFill, CamouflageCopies)
{
    World world;
    PlayHost host;
    host.camouflage = true;

    SandboxPlayServices services;
    services.world      = &world;
    services.camouflage = false;
    EXPECT_TRUE(sandboxFillPlayHost(services, host));
    EXPECT_FALSE(host.camouflage);

    services.camouflage = true;
    EXPECT_TRUE(sandboxFillPlayHost(services, host));
    EXPECT_TRUE(host.camouflage);
}

TEST(SandboxPlayFill, NullFeedbackDoesNotCrash)
{
    World world;
    PlayHost host;
    SandboxPlayServices services;
    services.world    = &world;
    services.feedback = nullptr;
    EXPECT_TRUE(sandboxFillPlayHost(services, host));
    EXPECT_EQ(host.world, &world);
    EXPECT_EQ(host.feedback, nullptr);
}
