#include "Physics/TerrainCollision.h"

#include "Core/Log.h"
#include "Physics/PhysicsWorld.h"
#include "Terrain/HeightMap.h"

#include <algorithm>

namespace Dark::Physics
{
    namespace
    {
        PhysicsHeightFieldDesc fieldFor(const Terrain::HeightMap& map, const uint8_t* holes)
        {
            PhysicsHeightFieldDesc hf;
            hf.heights     = map.samples();
            hf.countX      = map.width();
            hf.countZ      = map.height();
            hf.cellSize    = map.cellSize();
            hf.heightScale = map.heightScale();
            hf.origin      = map.origin();
            hf.holes       = holes;
            return hf;
        }

        bool sameTiles(const std::vector<TerrainCollisionTile>& a, const std::vector<TerrainCollisionTile>& b)
        {
            if (a.size() != b.size())
                return false;
            for (size_t i = 0; i < a.size(); ++i)
            {
                if (a[i].key != b[i].key || a[i].heights != b[i].heights)
                    return false;
            }
            return true;
        }
    } // namespace

    std::vector<uint8_t> terrainHolesUnderTiles(const Terrain::HeightMap& coarse, const std::vector<TerrainCollisionTile>& tiles)
    {
        const uint32_t       cellsX = coarse.width() > 1 ? coarse.width() - 1 : 0;
        const uint32_t       cellsZ = coarse.height() > 1 ? coarse.height() - 1 : 0;
        std::vector<uint8_t> holes(static_cast<size_t>(cellsX) * cellsZ, 0);
        if (tiles.empty() || holes.empty())
            return holes;

        struct Rect
        {
            float x0, z0, x1, z1;
        };
        std::vector<Rect> rects;
        rects.reserve(tiles.size());
        for (const TerrainCollisionTile& t : tiles)
        {
            if (!t.heights || !t.heights->valid())
                continue;
            const Terrain::HeightMap& m   = *t.heights;
            const float               eps = 1.0e-3f * std::min(m.cellSize(), coarse.cellSize());
            rects.push_back({ m.origin().x - eps, m.origin().z - eps, m.origin().x + static_cast<float>(m.width() - 1) * m.cellSize() + eps,
                              m.origin().z + static_cast<float>(m.height() - 1) * m.cellSize() + eps });
        }
        auto covered = [&](float x, float z) {
            for (const Rect& r : rects)
            {
                if (x >= r.x0 && x <= r.x1 && z >= r.z0 && z <= r.z1)
                    return true;
            }
            return false;
        };

        const float ox   = coarse.origin().x;
        const float oz   = coarse.origin().z;
        const float cell = coarse.cellSize();
        for (uint32_t z = 0; z < cellsZ; ++z)
        {
            const float z0 = oz + static_cast<float>(z) * cell;
            const float z1 = z0 + cell;
            for (uint32_t x = 0; x < cellsX; ++x)
            {
                const float x0 = ox + static_cast<float>(x) * cell;
                const float x1 = x0 + cell;
                if (covered(x0, z0) && covered(x1, z0) && covered(x0, z1) && covered(x1, z1))
                    holes[static_cast<size_t>(z) * cellsX + x] = 1;
            }
        }
        return holes;
    }

    PhysicsBodyId TerrainCollision::bind(PhysicsWorld& physics, const Terrain::HeightMap& coarse)
    {
        clear(physics);
        if (!physics.valid() || !coarse.valid())
            return kNullPhysicsBody;
        const PhysicsHeightFieldDesc hf = fieldFor(coarse, nullptr);
        m_coarse                        = physics.createHeightField(hf);
        return m_coarse;
    }

    bool TerrainCollision::rebuildCoarse(PhysicsWorld& physics, const Terrain::HeightMap& coarse)
    {
        std::vector<TerrainCollisionTile> resident;
        resident.reserve(m_tiles.size());
        for (const Tile& t : m_tiles)
        {
            if (t.body != kNullPhysicsBody)
                resident.push_back({ t.key, t.heights });
        }
        const std::vector<uint8_t> holes = terrainHolesUnderTiles(coarse, resident);
        return physics.replaceHeightField(m_coarse, fieldFor(coarse, holes.data()));
    }

    bool TerrainCollision::sync(PhysicsWorld& physics, const Terrain::HeightMap& coarse, const std::vector<TerrainCollisionTile>& resident)
    {
        if (m_coarse == kNullPhysicsBody || !physics.bodyValid(m_coarse))
            return false;

        std::vector<TerrainCollisionTile> wanted;
        wanted.reserve(resident.size());
        for (const TerrainCollisionTile& t : resident)
        {
            if (t.heights && t.heights->valid())
                wanted.push_back(t);
        }
        std::sort(wanted.begin(), wanted.end(), [](const TerrainCollisionTile& a, const TerrainCollisionTile& b) { return a.key < b.key; });

        std::vector<TerrainCollisionTile> have;
        have.reserve(m_tiles.size());
        for (const Tile& t : m_tiles)
            have.push_back({ t.key, t.heights });
        if (sameTiles(have, wanted))
            return false;

        std::vector<Tile> next;
        next.reserve(wanted.size());
        for (const TerrainCollisionTile& w : wanted)
        {
            auto it = std::find_if(m_tiles.begin(), m_tiles.end(), [&](const Tile& t) { return t.key == w.key && t.heights == w.heights; });
            if (it != m_tiles.end())
            {
                next.push_back(*it);
                it->body = kNullPhysicsBody;
                continue;
            }
            const PhysicsBodyId body = physics.createHeightField(fieldFor(*w.heights, nullptr));
            if (body == kNullPhysicsBody)
            {
                // Kept with no body so the next sync does not retry every frame.
                DE_LOG_WARN(LogCategory::Collision, "TerrainCollision: tile {} height field failed; coarse ground stays under it", w.key);
            }
            next.push_back({ w.key, w.heights, body });
        }
        for (const Tile& old : m_tiles)
        {
            if (old.body != kNullPhysicsBody)
                physics.destroyBody(old.body);
        }
        m_tiles = std::move(next);
        if (!rebuildCoarse(physics, coarse))
            DE_LOG_WARN(LogCategory::Collision, "TerrainCollision: coarse height field rebuild failed");
        return true;
    }

    void TerrainCollision::clear(PhysicsWorld& physics)
    {
        for (const Tile& t : m_tiles)
        {
            if (t.body != kNullPhysicsBody)
                physics.destroyBody(t.body);
        }
        if (m_coarse != kNullPhysicsBody)
            physics.destroyBody(m_coarse);
        forget();
    }

    void TerrainCollision::forget()
    {
        m_tiles.clear();
        m_coarse = kNullPhysicsBody;
    }

} // namespace Dark::Physics
