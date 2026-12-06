#include <gtest/gtest.h>

#include "Character/FallDamage.h"
#include "Character/PlayerMotor.h"
#include "Character/Health.h"
#include "Character/HealthComponent.h"
#include "Combat/CombatSystem.h"
#include "Combat/PlayerMode.h"
#include "ECS/World.h"

using namespace Dark;
using namespace Dark::Math;

TEST(FallDamage, AmountFollowsTheCharacterProfile)
{
    EXPECT_FLOAT_EQ(fallDamageAmount(-16.0f, 16.0f, 8.0f, 0.0f), 0.0f);
    EXPECT_FLOAT_EQ(fallDamageAmount(-20.0f, 16.0f, 8.0f, 0.0f), 32.0f);
    EXPECT_FLOAT_EQ(fallDamageAmount(-40.0f, 16.0f, 8.0f, 48.0f), 48.0f);
    EXPECT_FLOAT_EQ(fallDamageAmount(-40.0f, 16.0f, 0.0f, 0.0f), 0.0f);
    EXPECT_FLOAT_EQ(fallDamageAmount(12.0f, 16.0f, 8.0f, 0.0f), 0.0f);
}

TEST(FallDamage, ResolveDealsCrushAndGodModeRefusesIt)
{
    World world;
    const Entity body = world.createEntity();
    HealthComponent& health = world.emplace<HealthComponent>(body);
    health.health = Health(HealthSettings{ 200.0f, 0.0f, 99.0f });
    EntityCombat profile{};
    profile.fallMinSpeed       = 16.0f;
    profile.fallDamagePerSpeed = 8.0f;
    profile.fallDamageCap      = 0.0f;
    Combat::CombatSystem combat;
    const Combat::ResolveResult hit = applyFallDamage(world, combat, body, -20.0f, profile, Math::Vector3f{ 0.0f, 1.0f, 0.0f });
    EXPECT_TRUE(hit.applied);
    EXPECT_NEAR(health.health.hp(), 168.0f, 1.0e-3f);

    world.emplace<Combat::PlayerModeComponent>(body).godMode = true;
    const float kept = health.health.hp();
    const Combat::ResolveResult spared = applyFallDamage(world, combat, body, -40.0f, profile, Math::Vector3f{ 0.0f, 1.0f, 0.0f });
    EXPECT_FALSE(spared.applied);
    EXPECT_FLOAT_EQ(health.health.hp(), kept);
}

TEST(PlayerMotorFall, LandingRecordsDownwardSpeed)
{
    PlayerMotor motor;
    PlayerGroundQuery q;
    q.heightAt = +[](void*, float, float) { return 0.0f; };
    q.waterY   = -100.0f;
    Vector3f pos(0.0f, 40.0f, 0.0f);
    PlayerMotorInput in{};
    bool landed = false;
    float landSpeed = 0.0f;
    for (int i = 0; i < 60 * 8 && !landed; ++i)
    {
        const PlayerMotorResult step = motor.tick(pos, in, 1.0f / 60.0f, q);
        if (step.landed)
        {
            landed    = true;
            landSpeed = step.landSpeed;
        }
    }
    EXPECT_TRUE(landed);
    EXPECT_LT(landSpeed, -16.0f);

    PlayerMotor hop;
    Vector3f hopPos(0.0f, hop.settings().groundOffset, 0.0f);
    PlayerMotorInput jump{};
    jump.jumpPressed = true;
    hop.tick(hopPos, jump, 1.0f / 60.0f, q);
    jump.jumpPressed = false;
    bool hopLanded = false;
    float hopSpeed = 0.0f;
    for (int i = 0; i < 60 * 4 && !hopLanded; ++i)
    {
        const PlayerMotorResult step = hop.tick(hopPos, jump, 1.0f / 60.0f, q);
        if (step.landed)
        {
            hopLanded = true;
            hopSpeed  = step.landSpeed;
        }
    }
    EXPECT_TRUE(hopLanded);
    EXPECT_LT(hopSpeed, 0.0f);
    EXPECT_GT(hopSpeed, -20.0f);
}
