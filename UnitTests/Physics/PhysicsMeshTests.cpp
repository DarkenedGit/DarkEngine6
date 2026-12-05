#include <gtest/gtest.h>

#include "ECS/Components.h"
#include "ECS/World.h"
#include "Math/Quaternion.h"
#include "Math/Vector3f.h"
#include "Physics/CollisionShape.h"
#include "Physics/PhysicsWorld.h"

#include <limits>

using Dark::Entity;
using Dark::PhysicsBodyMode;
using Dark::TransformComponent;
using Dark::World;
using Dark::Math::Quaternion;
using Dark::Math::Vector3f;
using Dark::Physics::CollisionGeom;
using Dark::Physics::CollisionPart;
using Dark::Physics::CollisionShape;
using Dark::Physics::PhysicsBodyDesc;
using Dark::Physics::PhysicsBodyId;
using Dark::Physics::PhysicsBoxDesc;
using Dark::Physics::PhysicsWorld;
using Dark::Physics::PhysicsWorldDesc;
using Dark::Physics::kNullPhysicsBody;

namespace
{
    constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
    constexpr float kDt  = 1.0f / 60.0f;

    PhysicsWorld makeWorld()
    {
        PhysicsWorld     phys;
        PhysicsWorldDesc desc;
        desc.enabled = true;
        EXPECT_TRUE(phys.create(desc));
        return phys;
    }

    // Two triangles in XZ, y=0, covering [-2,2] x [-2,2].
    CollisionPart floorMesh()
    {
        CollisionPart part;
        part.geom          = CollisionGeom::Mesh;
        part.meshPositions = {
            Vector3f(-2.0f, 0.0f, -2.0f),
            Vector3f(2.0f, 0.0f, -2.0f),
            Vector3f(2.0f, 0.0f, 2.0f),
            Vector3f(-2.0f, 0.0f, 2.0f),
        };
        part.meshIndices = { 0, 2, 1, 0, 3, 2 }; // winding faces +Y
        return part;
    }

    Entity bindMesh(PhysicsWorld& phys, World& ecs, const CollisionPart& part, PhysicsBodyMode mode, const Vector3f& pos)
    {
        Entity             e = ecs.createEntity();
        TransformComponent xf;
        xf.position = pos;
        ecs.emplace<TransformComponent>(e, xf);
        CollisionShape shape;
        shape.addPart(part);
        PhysicsBodyDesc desc;
        desc.mode  = mode;
        desc.shape = &shape;
        if (!phys.createBody(ecs, e, desc))
            return {};
        return e;
    }

    float bodyY(const PhysicsWorld& phys, PhysicsBodyId id)
    {
        Vector3f   p;
        Quaternion q;
        return phys.getBodyPose(id, p, q) ? p.y : kNan;
    }
} // namespace

TEST(PhysicsMesh, StaticMeshCatchesAFallingBox)
{
    PhysicsWorld phys = makeWorld();
    World        ecs;
    const Entity floor = bindMesh(phys, ecs, floorMesh(), PhysicsBodyMode::Static, Vector3f(0.0f, 0.0f, 0.0f));
    ASSERT_TRUE(floor.valid());

    PhysicsBoxDesc box;
    box.position    = Vector3f(0.0f, 3.0f, 0.0f);
    box.halfExtents = Vector3f(0.5f, 0.5f, 0.5f);
    box.dynamic     = true;
    const PhysicsBodyId id = phys.createBox(box);
    ASSERT_NE(id, kNullPhysicsBody);
    for (int i = 0; i < 180; ++i)
        ASSERT_TRUE(phys.step(kDt));
    EXPECT_NEAR(bodyY(phys, id), 0.5f, 0.1f);
}

TEST(PhysicsMesh, StaticMeshRayHits)
{
    PhysicsWorld phys = makeWorld();
    World        ecs;
    ASSERT_TRUE(bindMesh(phys, ecs, floorMesh(), PhysicsBodyMode::Static, Vector3f(0.0f, 0.0f, 0.0f)).valid());
    PhysicsWorld::RayQuery ray;
    ray.origin      = Vector3f(0.0f, 5.0f, 0.0f);
    ray.direction   = Vector3f(0.0f, -1.0f, 0.0f);
    ray.maxDistance = 20.0f;
    PhysicsWorld::RayHit hit;
    EXPECT_TRUE(phys.castRay(ray, hit));
    EXPECT_NEAR(hit.point.y, 0.0f, 0.05f);
}

TEST(PhysicsMesh, DynamicAndKinematicMeshPartsRejected)
{
    PhysicsWorld phys = makeWorld();
    World        ecs;
    EXPECT_FALSE(bindMesh(phys, ecs, floorMesh(), PhysicsBodyMode::Dynamic, Vector3f(0.0f, 1.0f, 0.0f)).valid());
    EXPECT_FALSE(bindMesh(phys, ecs, floorMesh(), PhysicsBodyMode::Kinematic, Vector3f(0.0f, 1.0f, 0.0f)).valid());
}

TEST(PhysicsMesh, DegenerateAndNanMeshesRejected)
{
    PhysicsWorld phys = makeWorld();
    World        ecs;
    CollisionPart empty;
    empty.geom = CollisionGeom::Mesh;
    EXPECT_FALSE(bindMesh(phys, ecs, empty, PhysicsBodyMode::Static, Vector3f(0.0f, 0.0f, 0.0f)).valid());

    CollisionPart badIndex = floorMesh();
    badIndex.meshIndices   = { 0, 1, 99 };
    EXPECT_FALSE(bindMesh(phys, ecs, badIndex, PhysicsBodyMode::Static, Vector3f(0.0f, 0.0f, 0.0f)).valid());

    CollisionPart nanVert = floorMesh();
    nanVert.meshPositions[1].y = kNan;
    EXPECT_FALSE(bindMesh(phys, ecs, nanVert, PhysicsBodyMode::Static, Vector3f(0.0f, 0.0f, 0.0f)).valid());
}

TEST(PhysicsMesh, RejectedMeshDoesNotPoisonBroadphase)
{
    PhysicsWorld phys = makeWorld();
    World        ecs;
    PhysicsBoxDesc other;
    other.position    = Vector3f(5.0f, 0.5f, 0.0f);
    other.halfExtents = Vector3f(0.5f, 0.5f, 0.5f);
    const PhysicsBodyId id = phys.createBox(other);
    ASSERT_NE(id, kNullPhysicsBody);

    CollisionPart nanVert = floorMesh();
    nanVert.meshPositions[0].x = kNan;
    EXPECT_FALSE(bindMesh(phys, ecs, nanVert, PhysicsBodyMode::Static, Vector3f(0.0f, 0.0f, 0.0f)).valid());
    EXPECT_FALSE(bindMesh(phys, ecs, floorMesh(), PhysicsBodyMode::Dynamic, Vector3f(0.0f, 1.0f, 0.0f)).valid());

    ASSERT_TRUE(phys.step(kDt));
    PhysicsWorld::RayQuery ray;
    ray.origin      = Vector3f(5.0f, 10.0f, 0.0f);
    ray.direction   = Vector3f(0.0f, -1.0f, 0.0f);
    ray.maxDistance = 20.0f;
    PhysicsWorld::RayHit hit;
    EXPECT_TRUE(phys.castRay(ray, hit));
    EXPECT_NEAR(hit.point.y, 1.0f, 0.05f);
}

TEST(PhysicsMesh, DestroyReleasesTheMesh)
{
    PhysicsWorld phys = makeWorld();
    World        ecs;
    const Entity floor = bindMesh(phys, ecs, floorMesh(), PhysicsBodyMode::Static, Vector3f(0.0f, 0.0f, 0.0f));
    ASSERT_TRUE(floor.valid());
    phys.destroyBody(ecs, floor);
    PhysicsWorld::RayQuery ray;
    ray.origin      = Vector3f(0.0f, 5.0f, 0.0f);
    ray.direction   = Vector3f(0.0f, -1.0f, 0.0f);
    ray.maxDistance = 20.0f;
    PhysicsWorld::RayHit hit;
    EXPECT_FALSE(phys.castRay(ray, hit));
}
