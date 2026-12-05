#include "Play/PhysicsGround.h"

#include "Character/PlayerMotor.h"
#include "Core/Log.h"
#include "Physics/PhysicsWorld.h"
#include "Physics/TerrainCollision.h"
#include "Terrain/HeightMap.h"
#include "Terrain/TerrainGrid.h"

#include <vector>

namespace Dark
{

    Physics::PhysicsBodyId bindHeightFieldGround(Physics::PhysicsWorld& physics, const Terrain::HeightMap& coarse, const char* logTag)
    {
        const char* tag = (logTag && logTag[0]) ? logTag : "Play";
        if (!physics.valid() || !coarse.valid())
            return Physics::kNullPhysicsBody;

        Physics::PhysicsHeightFieldDesc hf;
        hf.heights     = coarse.samples();
        hf.countX      = coarse.width();
        hf.countZ      = coarse.height();
        hf.cellSize    = coarse.cellSize();
        hf.heightScale = coarse.heightScale();
        hf.origin = coarse.origin();

        const Physics::PhysicsBodyId body = physics.createHeightField(hf);
        if (body != Physics::kNullPhysicsBody)
            DE_LOG_INFO(LogCategory::Collision, "{}: physics ground = terrain height field {}x{} (cell {:.2f} m)", tag, hf.countX, hf.countZ, hf.cellSize);
        return body;
    }

    Physics::PhysicsBodyId bindTerrainGround(Physics::PhysicsWorld& physics, Physics::TerrainCollision& collision, const Terrain::HeightMap& coarse, const char* logTag)
    {
        const char*                  tag  = (logTag && logTag[0]) ? logTag : "Play";
        const Physics::PhysicsBodyId body = collision.bind(physics, coarse);
        if (body != Physics::kNullPhysicsBody)
            DE_LOG_INFO(LogCategory::Collision, "{}: physics ground = terrain height field {}x{} (cell {:.2f} m) plus resident fine tiles", tag, coarse.width(), coarse.height(), coarse.cellSize());
        return body;
    }

    void syncTerrainGround(Physics::PhysicsWorld& physics, Physics::TerrainCollision& collision, const Terrain::TerrainGrid& grid)
    {
        if (collision.coarseBody() == Physics::kNullPhysicsBody || !grid.valid())
            return;
        std::vector<Physics::TerrainCollisionTile> resident;
        for (uint32_t tz = 0; tz < grid.tilesZ(); ++tz)
        {
            for (uint32_t tx = 0; tx < grid.tilesX(); ++tx)
            {
                if (const Terrain::HeightMap* hm = grid.residentHeight(static_cast<int>(tx), static_cast<int>(tz)))
                    resident.push_back({ tz * grid.tilesX() + tx, hm });
            }
        }
        collision.sync(physics, grid.coarse(), resident);
    }

    float raisedGroundY(const Physics::PhysicsWorld& physics, Physics::PhysicsBodyId ignore, Physics::PhysicsBodyId groundBody, float terrainY, float x, float z, float probeY)
    {
        if (!physics.valid())
            return terrainY;

        Physics::PhysicsWorld::GroundProbe probe;
        probe.from       = Math::Vector3f(x, probeY, z);
        probe.radius     = 0.3f;
        probe.maxDrop    = (probeY - terrainY) + 1.0f;
        probe.ignore     = ignore;
        probe.ignore2    = groundBody;
        probe.staticOnly = true;

        float surfaceY = 0.0f;
        if (probe.maxDrop > 0.0f && physics.probeGround(probe, surfaceY) && surfaceY > terrainY)
            return surfaceY;
        return terrainY;
    }

    void bindWallProbe(PlayerGroundQuery& query, const PlayWallProbe& probe)
    {
        if (!probe.physics || !probe.physics->valid())
            return;
        query.wallUser = const_cast<PlayWallProbe*>(&probe);
        query.wallAt   = [](void* user, const Math::Vector3f& from, const Math::Vector3f& dir, float maxDist, float& outDist) {
            const PlayWallProbe&                 p = *static_cast<const PlayWallProbe*>(user);
            Physics::PhysicsWorld::MoverCast cast;
            cast.origin      = from;
            cast.radius      = 0.3f;
            cast.bottom      = -0.1f;
            cast.top         = 1.1f;
            cast.translation = dir * maxDist;
            cast.ignore      = p.ignore;
            cast.ignore2     = p.ground;
            cast.staticOnly  = true;
            const float t    = p.physics->clipMover(cast);
            if (t >= 1.0f)
                return false;
            outDist = t * maxDist;
            return true;
        };
        query.ledgeAt = [](void* user, float x, float z, float fromY, float& outTopY) {
            const PlayWallProbe&               p = *static_cast<const PlayWallProbe*>(user);
            Physics::PhysicsWorld::GroundProbe probeDown;
            probeDown.from       = Math::Vector3f(x, fromY, z);
            probeDown.radius     = 0.2f;
            probeDown.maxDrop    = 4.0f;
            probeDown.ignore     = p.ignore;
            probeDown.ignore2    = p.ground;
            probeDown.staticOnly = true;
            return p.physics->probeGround(probeDown, outTopY);
        };
    }

} // namespace Dark
