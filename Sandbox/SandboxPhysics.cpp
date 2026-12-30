#include "SandboxApp.h"

#include "Assets/Model.h"
#include "Core/Log.h"
#include "ECS/Components.h"
#include "Math/AABox3f.h"
#include "Physics/PhysicsBind.h"
#include "Physics/PhysicsComponent.h"
#include "Physics/PhysicsFile.h"
#include "Physics/PhysicsWorld.h"
#include "Play/PhysicsGround.h"
#include "Play/TerrainStream.h"
#include "Scene/EntityMaster.h"
#include "Terrain/HeightMap.h"
#include "Terrain/TerrainGround.h"

#include <filesystem>
#include <string>
#include <utility>

using namespace Dark;
using namespace Math;
using namespace Terrain;

void SandboxApp::syncTerrainLod()
{
    const Entity body = possessedBody();
    const TransformComponent* anchor = body.valid() ? world().get<TransformComponent>(body) : nullptr;
    updatePinnedTerrainStream(m_sceneWorld.terrain, m_sceneWorld.camera.GetPosition(), renderer(), m_frame.terrainMaterial(), !body.valid(), anchor);
    if (m_sceneWorld.terrain.heightTexture().valid())
        renderer().setHeightSrv(m_sceneWorld.terrain.heightTexture().cpuHandle());
    if (!flushDirtyWater(m_sceneWorld.water, renderer()))
        DE_LOG_ERROR("SandboxApp: water upload failed");
}

void SandboxApp::createPhysicsWorld()
{
    Physics::PhysicsWorldDesc desc;
    desc.enabled = true;
    desc.gravity = 24.0f;
    if (!m_sceneWorld.physics.create(desc))
    {
        DE_LOG_ERROR(LogCategory::Collision, "SandboxApp: physics world create failed");
        return;
    }

    const HeightMap& coarse = m_sceneWorld.terrain.coarse();
    if (!coarse.valid())
    {
        DE_LOG_WARN(LogCategory::Collision, "SandboxApp: no terrain height map; physics has no ground");
        return;
    }

    m_sceneWorld.physicsGround = bindTerrainGround(m_sceneWorld.physics, m_sceneWorld.terrainCollision, coarse, "SandboxApp");
    if (m_sceneWorld.physicsGround == Physics::kNullPhysicsBody)
        DE_LOG_WARN(LogCategory::Collision, "SandboxApp: terrain height field failed");
}

void SandboxApp::addChaseObstaclesToPhysics()
{
    if (!m_sceneWorld.physics.valid())
        return;

    for (const AABox3f& box : m_chase.cubes())
    {
        Physics::PhysicsBoxDesc desc;
        desc.position    = box.Center();
        desc.halfExtents = box.Extents();
        desc.dynamic     = false;
        desc.friction    = 0.6f;
        if (m_sceneWorld.physics.createBox(desc) == Physics::kNullPhysicsBody)
            DE_LOG_WARN(LogCategory::Collision, "SandboxApp: chase obstacle body failed");
    }
}

void SandboxApp::bindEntityPhysics(Entity e, const char* entityType)
{
    if (!m_sceneWorld.physics.valid() || !e.valid() || !world().alive(e))
        return;

    if (!world().has<PhysicsComponent>(e))
    {
        const EntityMaster master = loadEntityMasterType(entityType);
        if (master.physics.empty())
        {
            DE_LOG_WARN(LogCategory::Collision, "SandboxApp: '{}' has no physics card", entityType);
            return;
        }

        const std::filesystem::path file = resolveContentFile(master.physics);
        PhysicsComponent settings;
        if (file.empty() || !Physics::loadPhysicsSettingsFile(file, settings))
        {
            DE_LOG_WARN(LogCategory::Collision, "SandboxApp: physics card '{}' for '{}' missing or invalid", master.physics, entityType);
            return;
        }
        world().emplace<PhysicsComponent>(e, std::move(settings));
    }

    const Model* model = nullptr;
    if (const ModelComponent* mc = world().get<ModelComponent>(e))
        model = assets().find<Model>(mc->modelAssetID);
    if (!Physics::bindPhysicsEntity(m_sceneWorld.physics, world(), e, model))
        DE_LOG_WARN(LogCategory::Collision, "SandboxApp: physics bind failed for '{}' #{}", entityType, e.id());
}

void SandboxApp::bindCharacterPhysics()
{
    bindEntityPhysics(m_chase.walker(), "player");
    for (int i = 0; i < m_chase.hunterCount(); ++i)
    {
        const Entity e = m_chase.hunterEntity(i);
        if (!world().has<PhysicsComponent>(e))
        {
            DE_LOG_WARN(LogCategory::Collision, "Sandbox: actor #{} has no physics card", e.id());
            continue;
        }
        bindEntityPhysics(e, "actor");
    }
}

float SandboxApp::playerGroundHeight(float x, float z) const
{
    return raisedGroundY(m_sceneWorld.physics, m_sceneWorld.groundIgnore, m_sceneWorld.physicsGround, m_sceneWorld.terrain.heightAtWorld(x, z), x, z, m_play.runtime().groundProbeY);
}

Terrain::GroundContact SandboxApp::groundContactAt(float x, float z) const
{
    return Terrain::groundContactAt(m_sceneWorld.ground, &m_sceneWorld.terrain, x, z);
}
