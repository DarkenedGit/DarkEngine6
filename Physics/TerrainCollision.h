#pragma once

#include "Physics/PhysicsIds.h"

#include <cstdint>
#include <vector>

namespace Dark
{
    namespace Terrain
    {
        class HeightMap;
    }
} // namespace Dark

namespace Dark::Physics
{
    class PhysicsWorld;

    // One resident fine terrain tile. `key` must be stable while the tile stays resident.
    struct TerrainCollisionTile
    {
        uint32_t                  key     = 0;
        const Terrain::HeightMap* heights = nullptr;
    };

    // Physics ground that matches the rendered terrain: the coarse map as one height field,
    // plus a height field per resident fine tile. Coarse cells fully under resident tiles are
    // holes, so props rest on the fine surface the player and renderer use. The coarse body id
    // stays the same across syncs, so hosts can hold it as their ground body. Queries that
    // ignore that body ignore the tile bodies too (PhysicsWorld::isTerrainBody).
    class TerrainCollision
    {
    public:
        // Creates the coarse height field. Null when the world or the map is invalid.
        PhysicsBodyId bind(PhysicsWorld& physics, const Terrain::HeightMap& coarse);

        // Matches tile bodies to `resident` and re-punches the coarse holes when the set
        // changes. Cheap when nothing changed. Returns true when bodies were rebuilt.
        // Tiles are matched by key and pointer, so heights edited in place need clear + bind.
        bool sync(PhysicsWorld& physics, const Terrain::HeightMap& coarse, const std::vector<TerrainCollisionTile>& resident);

        // Destroys every body this owns.
        void clear(PhysicsWorld& physics);
        // Drops ids without touching Box3D, for when the world itself was destroyed.
        void forget();

        PhysicsBodyId coarseBody() const { return m_coarse; }
        size_t        tileCount() const { return m_tiles.size(); }

    private:
        struct Tile
        {
            uint32_t                  key     = 0;
            const Terrain::HeightMap* heights = nullptr;
            PhysicsBodyId             body    = kNullPhysicsBody;
        };

        bool rebuildCoarse(PhysicsWorld& physics, const Terrain::HeightMap& coarse);

        PhysicsBodyId     m_coarse = kNullPhysicsBody;
        std::vector<Tile> m_tiles;
    };

    // Coarse cells (row-major in Z) whose four corners lie inside some tile's extent.
    std::vector<uint8_t> terrainHolesUnderTiles(const Terrain::HeightMap& coarse, const std::vector<TerrainCollisionTile>& tiles);

} // namespace Dark::Physics
