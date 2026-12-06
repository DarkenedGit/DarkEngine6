#include <gtest/gtest.h>

#include "Character/Health.h"
#include "Character/HealthComponent.h"
#include "Combat/CombatSystem.h"
#include "Combat/RemoteAuthority.h"
#include "ECS/World.h"

using namespace Dark;
using namespace Dark::Combat;

namespace
{
    struct Forwarded
    {
        int         count = 0;
        DamageEvent last{};
    };

    void recordForward(World&, const DamageEvent& ev, void* user)
    {
        Forwarded* f = static_cast<Forwarded*>(user);
        ++f->count;
        f->last = ev;
    }

    Entity makeTarget(World& world)
    {
        const Entity e = world.createEntity();
        HealthComponent hc{};
        hc.health = Health{ HealthSettings{ 100.0f, 0.0f, 99.0f } };
        world.emplace<HealthComponent>(e, std::move(hc));
        return e;
    }

    DamageEvent hitOn(Entity target, Entity source, float amount)
    {
        DamageEvent ev{};
        ev.target = target;
        ev.source = source;
        ev.amount = amount;
        ev.type   = DamageType::Laceration;
        ev.hitDir = Math::Vector3f{ 0.0f, 0.0f, 1.0f };
        return ev;
    }
} // namespace

TEST(RemoteAuthority, ForwardsInsteadOfApplying)
{
    World        world;
    CombatSystem sys;
    const Entity target = makeTarget(world);
    const Entity source = world.createEntity();
    Forwarded    fwd;
    world.emplace<RemoteAuthorityComponent>(target, RemoteAuthorityComponent{ &recordForward, &fwd });

    const ResolveResult r = sys.resolve(world, hitOn(target, source, 30.0f));
    EXPECT_FALSE(r.applied);
    EXPECT_TRUE(r.filtered);
    EXPECT_TRUE(r.forwarded);
    EXPECT_EQ(fwd.count, 1);
    EXPECT_FLOAT_EQ(fwd.last.amount, 30.0f);
    EXPECT_EQ(fwd.last.target, target);
    EXPECT_FLOAT_EQ(world.get<HealthComponent>(target)->health.hp(), 100.0f);
}

TEST(RemoteAuthority, WithoutForwardDropsDamage)
{
    World        world;
    CombatSystem sys;
    const Entity target = makeTarget(world);
    const Entity source = world.createEntity();
    world.emplace<RemoteAuthorityComponent>(target, RemoteAuthorityComponent{});

    const ResolveResult r = sys.resolve(world, hitOn(target, source, 30.0f));
    EXPECT_TRUE(r.filtered);
    EXPECT_FALSE(r.forwarded);
    EXPECT_FLOAT_EQ(world.get<HealthComponent>(target)->health.hp(), 100.0f);
}

TEST(RemoteAuthority, LocalBodyStillTakesDamage)
{
    World        world;
    CombatSystem sys;
    const Entity target = makeTarget(world);
    const Entity source = world.createEntity();

    const ResolveResult r = sys.resolve(world, hitOn(target, source, 30.0f));
    EXPECT_TRUE(r.applied);
    EXPECT_FALSE(r.forwarded);
    EXPECT_FLOAT_EQ(world.get<HealthComponent>(target)->health.hp(), 70.0f);
}
