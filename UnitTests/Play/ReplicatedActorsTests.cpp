#include <gtest/gtest.h>

#include "AI/AiComponents.h"
#include "Character/Health.h"
#include "Character/HealthComponent.h"
#include "Combat/CombatSystem.h"
#include "Combat/RemoteAuthority.h"
#include "ECS/World.h"
#include "Play/ReplicatedActors.h"

using namespace Dark;

namespace
{
    Entity makeActor(World& world, float hp, float maxHp)
    {
        const Entity e = world.createEntity();
        HealthComponent hc{};
        hc.health = Health{ HealthSettings{ maxHp, 0.0f, 99.0f } };
        hc.health.restore(hp, 0.0f);
        world.emplace<HealthComponent>(e, std::move(hc));
        return e;
    }
} // namespace

TEST(ReplicatedActors, HostSamplesAgentHealthAndMotion)
{
    World        world;
    const Entity e = makeActor(world, 60.0f, 120.0f);
    NetActorSample s;
    EXPECT_FALSE(sampleReplicatedActor(world, e, s)); // no AI agent: not replicated
    AiAgentComponent ai{};
    ai.planarVelocity = Math::Vector3f{ 2.0f, 5.0f, -1.0f };
    ai.meleeWindup    = 0.3f;
    world.emplace<AiAgentComponent>(e, std::move(ai));
    ASSERT_TRUE(sampleReplicatedActor(world, e, s));
    EXPECT_FLOAT_EQ(s.health, 60.0f);
    EXPECT_FLOAT_EQ(s.maxHealth, 120.0f);
    EXPECT_FALSE(s.dead);
    EXPECT_FLOAT_EQ(s.planarVelocity.x, 2.0f);
    EXPECT_FLOAT_EQ(s.planarVelocity.y, 0.0f);
    EXPECT_FLOAT_EQ(s.planarVelocity.z, -1.0f);
    EXPECT_FLOAT_EQ(s.windup, 0.3f);
}

TEST(ReplicatedActors, ClientMirrorsHealthAndDeath)
{
    World        world;
    const Entity e = makeActor(world, 100.0f, 100.0f);
    NetActorState st;
    st.sample.health    = 40.0f;
    st.sample.maxHealth = 150.0f;
    EXPECT_FALSE(applyReplicatedActor(world, e, st)); // unmarked
    markReplicaActor(world, e, false);
    ASSERT_TRUE(isReplicaActor(world, e));
    ASSERT_TRUE(applyReplicatedActor(world, e, st));
    EXPECT_FLOAT_EQ(world.get<HealthComponent>(e)->health.maxHp(), 150.0f);
    EXPECT_FLOAT_EQ(world.get<HealthComponent>(e)->health.hp(), 40.0f);
    st.sample.dead = true;
    ASSERT_TRUE(applyReplicatedActor(world, e, st));
    EXPECT_TRUE(world.get<HealthComponent>(e)->health.dead());
    EXPECT_TRUE(world.get<ReplicaActorComponent>(e)->dead);
}

TEST(ReplicatedActors, OneShotEdgesFireOnRiseOnly)
{
    World        world;
    const Entity e = makeActor(world, 100.0f, 100.0f);
    markReplicaActor(world, e, true);
    NetActorState st;
    st.sample.health = 100.0f;
    st.sample.jumping = true;
    applyReplicatedActor(world, e, st);
    ReplicaActorComponent* r = world.get<ReplicaActorComponent>(e);
    EXPECT_TRUE(r->jumpEdge);
    EXPECT_TRUE(r->wolf);
    r->jumpEdge = false;
    applyReplicatedActor(world, e, st); // still jumping: no new edge
    EXPECT_FALSE(r->jumpEdge);
}

TEST(ReplicatedActors, ReplicaDropsLocalDamage)
{
    World        world;
    const Entity e = makeActor(world, 100.0f, 100.0f);
    markReplicaActor(world, e, false);
    EXPECT_TRUE(world.has<Combat::RemoteAuthorityComponent>(e));
    Combat::CombatSystem sys;
    Combat::DamageEvent  ev{};
    ev.target = e;
    ev.source = world.createEntity();
    ev.amount = 50.0f;
    const Combat::ResolveResult res = sys.resolve(world, ev);
    EXPECT_TRUE(res.filtered);
    EXPECT_FLOAT_EQ(world.get<HealthComponent>(e)->health.hp(), 100.0f);
}

TEST(ReplicatedActors, PawnDamageRoundTripAndEnumClamp)
{
    Combat::DamageEvent ev{};
    ev.amount           = 25.0f;
    ev.type             = Combat::DamageType::Laceration;
    ev.armorPen         = 0.25f;
    ev.hitDir           = Math::Vector3f{ 0.0f, 0.0f, 1.0f };
    ev.knockbackMetres  = 1.5f;
    NetPawnDamage d = toNetPawnDamage(ev, 9);
    EXPECT_EQ(d.source, 9u);
    const Entity pawn{ 7 };
    Combat::DamageEvent back = fromNetPawnDamage(d, pawn, Entity{});
    EXPECT_EQ(back.target, pawn);
    EXPECT_EQ(back.type, Combat::DamageType::Laceration);
    EXPECT_FLOAT_EQ(back.amount, 25.0f);
    EXPECT_FLOAT_EQ(back.armorPen, 0.25f);
    EXPECT_FLOAT_EQ(back.knockbackMetres, 1.5f);
    d.type = 250;
    d.part = 250;
    back   = fromNetPawnDamage(d, pawn, Entity{});
    EXPECT_EQ(back.type, Combat::DamageType::Laceration);
    EXPECT_EQ(back.part, Combat::HitPart::None);
}
