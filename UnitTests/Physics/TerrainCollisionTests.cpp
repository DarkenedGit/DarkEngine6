#include <gtest/gtest.h>

#include "Math/Quaternion.h"
#include "Math/Vector3f.h"
#include "Physics/PhysicsWorld.h"
#include "Physics/TerrainCollision.h"
#include "Terrain/HeightMap.h"

#include <vector>

using Dark::Math::Quaternion;
using Dark::Math::Vector3f;
using Dark::Physics::PhysicsBodyId;
using Dark::Physics::PhysicsBoxDesc;
using Dark::Physics::PhysicsWorld;
using Dark::Physics::PhysicsWorldDesc;
using Dark::Physics::TerrainCollision;
using Dark::Physics::TerrainCollisionTile;
using Dark::Physics::kNullPhysicsBody;
using Dark::Physics::terrainHolesUnderTiles;
using Dark::Terrain::HeightMap;

namespace
{
    // Coarse: 9x9 at 4 m covering [0, 32]^2, flat at `height`.
    HeightMap flatMap(uint32_t n, float cell, float height, const Vector3f& origin)
    {
        HeightMap m;
        EXPECT_TRUE(m.create(n, n, cell, 1.0f));
        for (uint32_t z = 0; z < n; ++z)
            for (uint32_t x = 0; x < n; ++x)
                m.setHeight(static_cast<int>(x), static_cast<int>(z), height);
        m.setOrigin(origin);
        return m;
    }

    struct Scene
    {
        PhysicsWorld     phys;
        HeightMap        coarse = flatMap(9, 4.0f, 1.0f, Vector3f(0.0f, 0.0f, 0.0f));
        // Fine tile over [0, 16]^2, 1 m lower than the coarse map, as when coarse
        // downsampling smooths a dip.
        HeightMap        tile   = flatMap(33, 0.5f, 0.0f, Vector3f(0.0f, 0.0f, 0.0f));
        TerrainCollision ground;
        PhysicsBodyId    coarseBody = kNullPhysicsBody;

        bool build()
        {
            PhysicsWorldDesc desc;
            desc.enabled = true;
            if (!phys.create(desc))
                return false;
            coarseBody = ground.bind(phys, coarse);
            return coarseBody != kNullPhysicsBody;
        }

        float dropBoxY(float x, float z)
        {
            PhysicsBoxDesc box;
            box.position    = Vector3f(x, 4.0f, z);
            box.halfExtents = Vector3f(0.5f, 0.5f, 0.5f);
            box.dynamic     = true;
            const PhysicsBodyId id = phys.createBox(box);
            for (int i = 0; i < 180; ++i)
                phys.step(1.0f / 60.0f);
            Vector3f   pos;
            Quaternion rot;
            phys.getBodyPose(id, pos, rot);
            phys.destroyBody(id);
            return pos.y;
        }
    };
} // namespace

TEST(TerrainCollision, HolesCoverCellsUnderTilesOnly)
{
    const HeightMap coarse = flatMap(9, 4.0f, 1.0f, Vector3f(0.0f, 0.0f, 0.0f));
    const HeightMap tile   = flatMap(33, 0.5f, 0.0f, Vector3f(0.0f, 0.0f, 0.0f));
    const std::vector<uint8_t> holes = terrainHolesUnderTiles(coarse, { TerrainCollisionTile{ 1u, &tile } });
    ASSERT_EQ(holes.size(), 64u);
    int count = 0;
    for (uint32_t z = 0; z < 8; ++z)
    {
        for (uint32_t x = 0; x < 8; ++x)
        {
            const bool inside = x < 4 && z < 4;
            EXPECT_EQ(holes[z * 8 + x] != 0, inside) << x << "," << z;
            count += holes[z * 8 + x] != 0 ? 1 : 0;
        }
    }
    EXPECT_EQ(count, 16);
}

TEST(TerrainCollision, PropsRestOnResidentFineTile)
{
    Scene s;
    ASSERT_TRUE(s.build());
    EXPECT_NEAR(s.dropBoxY(8.0f, 8.0f), 1.5f, 0.05f); // coarse only

    EXPECT_TRUE(s.ground.sync(s.phys, s.coarse, { TerrainCollisionTile{ 7u, &s.tile } }));
    EXPECT_EQ(s.ground.coarseBody(), s.coarseBody);
    EXPECT_EQ(s.ground.tileCount(), 1u);
    EXPECT_NEAR(s.dropBoxY(8.0f, 8.0f), 0.5f, 0.05f);   // on the fine tile, not the coarse
    EXPECT_NEAR(s.dropBoxY(24.0f, 24.0f), 1.5f, 0.05f); // outside the tile: coarse

    EXPECT_FALSE(s.ground.sync(s.phys, s.coarse, { TerrainCollisionTile{ 7u, &s.tile } }));
}

TEST(TerrainCollision, EvictedTileRestoresCoarse)
{
    Scene s;
    ASSERT_TRUE(s.build());
    ASSERT_TRUE(s.ground.sync(s.phys, s.coarse, { TerrainCollisionTile{ 7u, &s.tile } }));
    ASSERT_TRUE(s.ground.sync(s.phys, s.coarse, {}));
    EXPECT_EQ(s.ground.tileCount(), 0u);
    EXPECT_EQ(s.ground.coarseBody(), s.coarseBody);
    EXPECT_NEAR(s.dropBoxY(8.0f, 8.0f), 1.5f, 0.05f);
}

TEST(TerrainCollision, IgnoringGroundIgnoresTiles)
{
    Scene s;
    ASSERT_TRUE(s.build());
    ASSERT_TRUE(s.ground.sync(s.phys, s.coarse, { TerrainCollisionTile{ 7u, &s.tile } }));

    PhysicsWorld::GroundProbe probe;
    probe.from       = Vector3f(8.0f, 3.0f, 8.0f);
    probe.radius     = 0.3f;
    probe.maxDrop    = 6.0f;
    probe.staticOnly = true;
    float y          = 0.0f;
    ASSERT_TRUE(s.phys.probeGround(probe, y));
    EXPECT_NEAR(y, 0.0f, 0.05f);
    probe.ignore2 = s.coarseBody;
    EXPECT_FALSE(s.phys.probeGround(probe, y));

    PhysicsWorld::RayQuery ray;
    ray.origin      = Vector3f(8.0f, 3.0f, 8.0f);
    ray.direction   = Vector3f(0.0f, -1.0f, 0.0f);
    ray.maxDistance = 6.0f;
    ray.ignore2     = s.coarseBody;
    PhysicsWorld::RayHit hit;
    EXPECT_FALSE(s.phys.castRay(ray, hit));
}

TEST(TerrainCollision, ClearDestroysEverything)
{
    Scene s;
    ASSERT_TRUE(s.build());
    ASSERT_TRUE(s.ground.sync(s.phys, s.coarse, { TerrainCollisionTile{ 7u, &s.tile } }));
    s.ground.clear(s.phys);
    EXPECT_FALSE(s.phys.bodyValid(s.coarseBody));
    EXPECT_EQ(s.ground.coarseBody(), kNullPhysicsBody);
    EXPECT_EQ(s.ground.tileCount(), 0u);
}
