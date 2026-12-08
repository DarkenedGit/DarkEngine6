#include <gtest/gtest.h>

#include "ContentDb/ArchetypeNet.h"

using namespace Dark;

namespace
{
    Archetype replicated(const char* name, const char* netPrefab)
    {
        Archetype a;
        a.name      = name;
        a.netPrefab = netPrefab;
        a.replicate = true;
        return a;
    }
} // namespace

// DE6-057: the client resolves a Spawn's archetype index against its own table.
TEST(ArchetypeNet, IndexZeroIsTheLegacyPrefab)
{
    const Archetype           hunter = replicated("core:hunter", "");
    const NetSpawnResolution r      = classifyNetSpawnArchetype(NetPrefab::Cube, 0, &hunter);
    EXPECT_EQ(r.kind, NetSpawnArchetype::Legacy);
    EXPECT_EQ(r.archetype, nullptr);
    EXPECT_EQ(r.prefab, NetPrefab::Cube);
}

TEST(ArchetypeNet, UnknownPrefabResolvesToTheNamedArchetype)
{
    // An Editor host sends archetype objects as Unknown plus the index.
    const Archetype           hunter = replicated("core:hunter", "");
    const NetSpawnResolution r      = classifyNetSpawnArchetype(NetPrefab::Unknown, 3, &hunter);
    EXPECT_EQ(r.kind, NetSpawnArchetype::Resolved);
    EXPECT_EQ(r.archetype, &hunter);
    EXPECT_EQ(r.prefab, NetPrefab::Unknown);

    const Archetype           sphere = replicated("core:sphere", "sphere");
    const NetSpawnResolution s      = classifyNetSpawnArchetype(NetPrefab::Unknown, 2, &sphere);
    EXPECT_EQ(s.kind, NetSpawnArchetype::Resolved);
    EXPECT_EQ(s.prefab, NetPrefab::Sphere); // the archetype's net prefab fills in an Unknown wire prefab
}

TEST(ArchetypeNet, AgreeingPrefabResolves)
{
    const Archetype           sphere = replicated("core:sphere", "sphere");
    const NetSpawnResolution r      = classifyNetSpawnArchetype(NetPrefab::Sphere, 2, &sphere);
    EXPECT_EQ(r.kind, NetSpawnArchetype::Resolved);
    EXPECT_EQ(r.prefab, NetPrefab::Sphere);

    // A pawn's archetype names no net prefab; the wire prefab stands.
    const Archetype           player = replicated("core:player", "");
    const NetSpawnResolution p      = classifyNetSpawnArchetype(NetPrefab::PlayerPawn, 4, &player);
    EXPECT_EQ(p.kind, NetSpawnArchetype::Resolved);
    EXPECT_EQ(p.prefab, NetPrefab::PlayerPawn);
}

TEST(ArchetypeNet, UnusableIndexFallsBackToAKnownPrefab)
{
    EXPECT_EQ(classifyNetSpawnArchetype(NetPrefab::Cube, 99, nullptr).kind, NetSpawnArchetype::Fallback); // out of range

    const Archetype sphere = replicated("core:sphere", "sphere");
    const auto      mismatch = classifyNetSpawnArchetype(NetPrefab::Coin, 2, &sphere); // tables disagree
    EXPECT_EQ(mismatch.kind, NetSpawnArchetype::Fallback);
    EXPECT_EQ(mismatch.archetype, nullptr);
    EXPECT_EQ(mismatch.prefab, NetPrefab::Coin);

    Archetype local = replicated("core:cube", "cube");
    local.replicate = false; // not replicated on this client
    EXPECT_EQ(classifyNetSpawnArchetype(NetPrefab::Cube, 1, &local).kind, NetSpawnArchetype::Fallback);
    local.replicate = true;
    local.enabled   = false;
    EXPECT_EQ(classifyNetSpawnArchetype(NetPrefab::Cube, 1, &local).kind, NetSpawnArchetype::Fallback);
}

TEST(ArchetypeNet, UnusableIndexWithUnknownPrefabIsRefused)
{
    EXPECT_EQ(classifyNetSpawnArchetype(NetPrefab::Unknown, 99, nullptr).kind, NetSpawnArchetype::Refused);
    Archetype off = replicated("core:hunter", "");
    off.replicate = false;
    const auto r  = classifyNetSpawnArchetype(NetPrefab::Unknown, 3, &off);
    EXPECT_EQ(r.kind, NetSpawnArchetype::Refused);
    EXPECT_EQ(r.archetype, nullptr);
}
