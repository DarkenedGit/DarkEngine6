#include <gtest/gtest.h>

#include "Character/HealthComponent.h"
#include "ECS/World.h"
#include "Play/PlayPawnVital.h"

using namespace Dark;

namespace
{
    struct Seen
    {
        void*  user = nullptr;
        Entity pawn{};
        float  hp   = -1.0f;
        int    n    = 0;
    };

    Seen* g_seen = nullptr;

    void captureVital(void* user, Entity pawn, float hp)
    {
        if (!g_seen)
            return;
        g_seen->user = user;
        g_seen->pawn = pawn;
        g_seen->hp   = hp;
        ++g_seen->n;
    }

    HealthComponent* spawnPlayer(World& world, Entity& player)
    {
        player = world.createEntity();
        world.emplace<HealthComponent>(player);
        return world.get<HealthComponent>(player);
    }
} // namespace

TEST(PawnVitalHook, PassesHostUserWhenFeedbackIsSet)
{
    struct App
    {
        int token = 0x51A7E01;
    } app;
    int feedback = 0xFEED;

    Seen         seen;
    g_seen = &seen;

    World        world;
    Entity       player{};
    HealthComponent* hc = spawnPlayer(world, player);
    ASSERT_TRUE(hc);
    ASSERT_TRUE(hc->health.alive());
    EXPECT_FALSE(hc->health.applyDamage(40.0f));
    EXPECT_FLOAT_EQ(hc->health.hp(), 60.0f);

    PlayHost host;
    host.world        = &world;
    host.player       = player;
    host.user         = &app;
    host.feedback     = &feedback;
    host.simAuthority = false;
    host.onPawnVital  = &captureVital;

    reportLocalPawnVital(host);

    EXPECT_EQ(seen.n, 1);
    EXPECT_EQ(seen.user, static_cast<void*>(&app));
    EXPECT_NE(seen.user, static_cast<void*>(&feedback));
    EXPECT_EQ(seen.pawn, player);
    EXPECT_FLOAT_EQ(seen.hp, 60.0f);

    g_seen = nullptr;
}

TEST(PawnVitalHook, HostAuthorityDoesNotReport)
{
    Seen   seen;
    g_seen = &seen;

    World  world;
    Entity player{};
    ASSERT_TRUE(spawnPlayer(world, player));

    int app = 1;
    PlayHost host;
    host.world        = &world;
    host.player       = player;
    host.user         = &app;
    host.simAuthority = true;
    host.onPawnVital  = &captureVital;

    reportLocalPawnVital(host);
    EXPECT_EQ(seen.n, 0);

    g_seen = nullptr;
}

TEST(PawnVitalHook, MissingHealthDoesNotReport)
{
    Seen   seen;
    g_seen = &seen;

    World        world;
    const Entity player = world.createEntity();

    int app = 1;
    PlayHost host;
    host.world        = &world;
    host.player       = player;
    host.user         = &app;
    host.simAuthority = false;
    host.onPawnVital  = &captureVital;

    reportLocalPawnVital(host);
    EXPECT_EQ(seen.n, 0);

    g_seen = nullptr;
}
