#include <gtest/gtest.h>

#include "ECS/World.h"
#include "Network/Replication.h"
#include "Play/PlayPawnWeapon.h"
#include "Weapons/WeaponLoadoutComponent.h"

#include <memory>

using namespace Dark;

namespace
{
    Entity spawnArmedPawn(World& world)
    {
        const Entity pawn = world.createEntity();
        world.emplace<NetworkedComponent>(pawn);
        WeaponLoadoutComponent& wlc = world.emplace<WeaponLoadoutComponent>(pawn);
        wlc.loadout                 = std::make_unique<WeaponLoadout>();
        return pawn;
    }

    PlayHost clientHost(World& world, Entity player)
    {
        PlayHost host;
        host.world        = &world;
        host.player       = player;
        host.simAuthority = false;
        return host;
    }
} // namespace

TEST(PawnWeaponHook, ClientPublishesTheLoadoutSlotOnTheNetworkedComponent)
{
    World        world;
    const Entity pawn = spawnArmedPawn(world);
    const PlayHost host = clientHost(world, pawn);

    publishLocalWeaponSlot(host);
    EXPECT_EQ(world.get<NetworkedComponent>(pawn)->weaponSlot, NetWeaponSlot::Melee);

    ASSERT_TRUE(world.get<WeaponLoadoutComponent>(pawn)->loadout->selectProjectile());
    publishLocalWeaponSlot(host);
    EXPECT_EQ(world.get<NetworkedComponent>(pawn)->weaponSlot, NetWeaponSlot::Projectile);

    ASSERT_TRUE(world.get<WeaponLoadoutComponent>(pawn)->loadout->selectMelee());
    publishLocalWeaponSlot(host);
    EXPECT_EQ(world.get<NetworkedComponent>(pawn)->weaponSlot, NetWeaponSlot::Melee);
}

TEST(PawnWeaponHook, HostAuthorityAndMissingPartsPublishNothing)
{
    World        world;
    const Entity pawn = spawnArmedPawn(world);
    ASSERT_TRUE(world.get<WeaponLoadoutComponent>(pawn)->loadout->selectProjectile());

    PlayHost host = clientHost(world, pawn);
    host.simAuthority = true;
    publishLocalWeaponSlot(host);
    EXPECT_EQ(world.get<NetworkedComponent>(pawn)->weaponSlot, NetWeaponSlot::Melee);

    // No NetworkedComponent, no loadout: nothing to write, nothing to crash on.
    const Entity bare = world.createEntity();
    publishLocalWeaponSlot(clientHost(world, bare));
    const Entity noLoadout = world.createEntity();
    world.emplace<NetworkedComponent>(noLoadout);
    publishLocalWeaponSlot(clientHost(world, noLoadout));
    EXPECT_EQ(world.get<NetworkedComponent>(noLoadout)->weaponSlot, NetWeaponSlot::Melee);
}
