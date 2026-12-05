#pragma once

#include "Physics/PhysicsIds.h"

namespace Dark
{
    struct PlayerGroundQuery;

    namespace Physics
    {
        class PhysicsWorld;
        class TerrainCollision;
    }

    namespace Terrain
    {
        class HeightMap;
        class TerrainGrid;
    }

    // Height-field body for a coarse terrain map. Friction is 0.8. A null id means the map or the
    // world could not produce one; the caller decides whether to log that and whether to stand in a flat box.
    Physics::PhysicsBodyId bindHeightFieldGround(Physics::PhysicsWorld& physics, const Terrain::HeightMap& coarse, const char* logTag);

    // Coarse height field owned by `collision`, so resident fine tiles can be added by
    // syncTerrainGround. The returned id stays valid across syncs.
    Physics::PhysicsBodyId bindTerrainGround(Physics::PhysicsWorld& physics, Physics::TerrainCollision& collision, const Terrain::HeightMap& coarse, const char* logTag);
    // Gives each resident fine tile of `grid` its own height field. Call before stepping.
    void syncTerrainGround(Physics::PhysicsWorld& physics, Physics::TerrainCollision& collision, const Terrain::TerrainGrid& grid);

    // Terrain height, raised when a static body sits above it. The physics ground body is ignored so the
    // height field does not report itself as a raised surface. An invalid world returns terrainY.
    float raisedGroundY(const Physics::PhysicsWorld& physics, Physics::PhysicsBodyId ignore, Physics::PhysicsBodyId groundBody, float terrainY, float x, float z, float probeY);

    struct PlayWallProbe
    {
        const Physics::PhysicsWorld* physics = nullptr;
        Physics::PhysicsBodyId       ignore  = Physics::kNullPhysicsBody;
        Physics::PhysicsBodyId       ground  = Physics::kNullPhysicsBody;
    };
    void bindWallProbe(PlayerGroundQuery& query, const PlayWallProbe& probe);

} // namespace Dark
