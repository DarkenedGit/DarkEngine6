#include <gtest/gtest.h>

#include "ECS/Components.h"
#include "ECS/World.h"
#include "Math/MathHelper.h"
#include "Physics/PhysicsBind.h"
#include "Physics/PhysicsComponent.h"
#include "Physics/PhysicsFile.h"
#include "Physics/PhysicsBodyComponent.h"
#include "Physics/PhysicsWorld.h"
#include "Core/Log.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using Dark::Entity;
using Dark::PhysicsBodyMode;
using Dark::PhysicsBodyComponent;
using Dark::PhysicsComponent;
using Dark::PhysicsShapeKind;
using Dark::TransformComponent;
using Dark::World;
using Dark::Math::NearEqual;
using Dark::Math::Vector3f;
using Dark::Physics::PhysicsWorld;
using Dark::Physics::PhysicsWorldDesc;
using Dark::Physics::bindPhysicsEntity;
using Dark::Physics::kNullPhysicsBody;
using Dark::Physics::loadPhysicsSettingsFile;
using Dark::Physics::parsePhysicsSettings;
using Dark::Physics::physicsSidecarRelative;
using Dark::Physics::savePhysicsSettingsFile;
using Dark::Physics::writePhysicsSettings;

TEST(PhysicsSettings, SidecarRelativeToContent)
{
    const std::filesystem::path rel = physicsSidecarRelative("E:/DarkDev/DarkEngine6/content/models/human.gltf");
    EXPECT_EQ(rel.generic_string(), "models/human.physics.json");
    EXPECT_EQ(physicsSidecarRelative("human.gltf").generic_string(), "human.physics.json");
}

TEST(PhysicsSettings, ParseRoundTrip)
{
    const char* text = R"({
        "version": 1,
        "enabled": true,
        "body": "Dynamic",
        "shape": "sphere",
        "density": 2.5,
        "friction": 0.4,
        "restitution": 0.2,
        "linearDamping": 0.1,
        "angularDamping": 0.3,
        "gravityScale": 0.5,
        "sensor": false,
        "fixedRotation": true,
        "surface": "wood"
    })";
    PhysicsComponent settings;
    settings.density = 99.0f;
    ASSERT_TRUE(parsePhysicsSettings(text, settings));
    EXPECT_TRUE(settings.enabled);
    EXPECT_EQ(settings.mode, PhysicsBodyMode::Dynamic);
    EXPECT_EQ(settings.shape, PhysicsShapeKind::Sphere);
    EXPECT_TRUE(NearEqual(settings.density, 2.5f));
    EXPECT_TRUE(NearEqual(settings.friction, 0.4f));
    EXPECT_TRUE(NearEqual(settings.restitution, 0.2f));
    EXPECT_TRUE(NearEqual(settings.gravityScale, 0.5f));
    EXPECT_TRUE(settings.fixedRotation);
    EXPECT_EQ(settings.surface, "wood");

    PhysicsComponent again;
    ASSERT_TRUE(parsePhysicsSettings(writePhysicsSettings(settings), again));
    EXPECT_EQ(again.mode, settings.mode);
    EXPECT_EQ(again.shape, settings.shape);
    EXPECT_TRUE(NearEqual(again.density, settings.density));
    EXPECT_EQ(again.surface, settings.surface);
    EXPECT_EQ(again.fixedRotation, settings.fixedRotation);
}

TEST(PhysicsSettings, BadJsonLeavesComponent)
{
    PhysicsComponent settings;
    settings.density = 4.0f;
    settings.surface = "keep";
    EXPECT_FALSE(parsePhysicsSettings("{ not json", settings));
    EXPECT_TRUE(NearEqual(settings.density, 4.0f));
    EXPECT_EQ(settings.surface, "keep");
    EXPECT_FALSE(parsePhysicsSettings("{\"version\":1,\"body\":\"ragdoll\"}", settings));
    EXPECT_EQ(settings.surface, "keep");
}

TEST(PhysicsSettings, FileRoundTrip)
{
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::temp_directory_path(ec);
    ASSERT_FALSE(ec);
    const std::filesystem::path path = dir / "darkengine-physics-settings.physics.json";

    PhysicsComponent settings;
    settings.enabled     = true;
    settings.mode        = PhysicsBodyMode::Kinematic;
    settings.shape       = PhysicsShapeKind::Capsule;
    settings.density     = 3.0f;
    settings.friction    = 0.2f;
    settings.surface     = "metal";
    settings.gravityScale = 0.0f;
    ASSERT_TRUE(savePhysicsSettingsFile(path, settings));

    PhysicsComponent loaded;
    ASSERT_TRUE(loadPhysicsSettingsFile(path, loaded));
    EXPECT_EQ(loaded.mode, PhysicsBodyMode::Kinematic);
    EXPECT_EQ(loaded.shape, PhysicsShapeKind::Capsule);
    EXPECT_TRUE(NearEqual(loaded.density, 3.0f));
    EXPECT_EQ(loaded.surface, "metal");
    EXPECT_TRUE(NearEqual(loaded.gravityScale, 0.0f));
    std::filesystem::remove(path, ec);
}

TEST(PhysicsSettings, DynamicBodyFalls)
{
    PhysicsWorld phys;
    PhysicsWorldDesc desc;
    desc.enabled = true;
    desc.gravity = 24.0f;
    ASSERT_TRUE(phys.create(desc));

    World ecs;
    Entity e = ecs.createEntity();
    TransformComponent xf;
    xf.position = Vector3f(0.0f, 5.0f, 0.0f);
    ecs.emplace<TransformComponent>(e, xf);

    PhysicsComponent settings;
    settings.enabled = true;
    settings.mode    = PhysicsBodyMode::Dynamic;
    settings.shape   = PhysicsShapeKind::Box;
    settings.density = 1.0f;
    ecs.emplace<PhysicsComponent>(e, settings);
    ASSERT_TRUE(bindPhysicsEntity(phys, ecs, e));

    Vector3f start{};
    Dark::Math::Quaternion rot{};
    ASSERT_TRUE(phys.getBodyPose(phys.bodyOf(e), start, rot));
    for (int i = 0; i < 20; ++i)
        ASSERT_TRUE(phys.step(1.0f / 60.0f, ecs));
    phys.writeDynamicPoses(ecs);
    const TransformComponent* moved = ecs.get<TransformComponent>(e);
    ASSERT_NE(moved, nullptr);
    EXPECT_LT(moved->position.y, start.y - 0.5f);
}

TEST(PhysicsSettings, MoverStopsAtBoxAndSlidesOnGround)
{
    PhysicsWorld phys;
    PhysicsWorldDesc desc;
    desc.enabled = true;
    ASSERT_TRUE(phys.create(desc));

    Dark::Physics::PhysicsBoxDesc ground;
    ground.position    = Vector3f(0.0f, -1.0f, 0.0f);
    ground.halfExtents = Vector3f(20.0f, 1.0f, 20.0f);
    ASSERT_NE(phys.createBox(ground), Dark::Physics::kNullPhysicsBody);

    Dark::Physics::PhysicsBoxDesc box;
    box.position    = Vector3f(3.0f, 0.5f, 0.0f);
    box.halfExtents = Vector3f(0.5f, 0.5f, 0.5f);
    ASSERT_NE(phys.createBox(box), Dark::Physics::kNullPhysicsBody);

    PhysicsWorld::MoverCast cast;
    cast.origin      = Vector3f(0.0f, 0.5f, 0.0f);
    cast.radius      = 0.45f;
    cast.bottom      = -0.45f;
    cast.top         = 1.35f;
    cast.translation = Vector3f(5.0f, 0.0f, 0.0f);
    const float blocked = phys.clipMover(cast);
    EXPECT_GT(blocked, 0.15f);
    EXPECT_LT(blocked, 0.55f);

    cast.translation = Vector3f(0.0f, 0.0f, 3.0f);
    EXPECT_GT(phys.clipMover(cast), 0.99f);
}

TEST(PhysicsSettings, MoverHitNormalOnlyWhenSeparated)
{
    PhysicsWorld phys;
    PhysicsWorldDesc desc;
    desc.enabled = true;
    ASSERT_TRUE(phys.create(desc));

    Dark::Physics::PhysicsBoxDesc ground;
    ground.position    = Vector3f(0.0f, -1.0f, 0.0f);
    ground.halfExtents = Vector3f(20.0f, 1.0f, 20.0f);
    ASSERT_NE(phys.createBox(ground), Dark::Physics::kNullPhysicsBody);

    Dark::Physics::PhysicsBoxDesc box;
    box.position    = Vector3f(3.0f, 0.5f, 0.0f);
    box.halfExtents = Vector3f(0.5f, 0.5f, 0.5f);
    const auto nearId = phys.createBox(box);
    ASSERT_NE(nearId, Dark::Physics::kNullPhysicsBody);

    PhysicsWorld::MoverCast cast;
    cast.origin      = Vector3f(0.0f, 0.5f, 0.0f);
    cast.radius      = 0.45f;
    cast.bottom      = -0.45f;
    cast.top         = 1.35f;
    cast.translation = Vector3f(5.0f, 0.0f, 0.0f);

    const float blocked = phys.clipMover(cast);
    const PhysicsWorld::MoverHit into = phys.clipMoverHit(cast);
    EXPECT_FLOAT_EQ(into.fraction, blocked);
    EXPECT_GT(into.fraction, 0.15f);
    EXPECT_LT(into.fraction, 0.55f);
    EXPECT_TRUE(into.hasNormal);
    EXPECT_LT(into.normal.x, 0.0f);

    cast.translation = Vector3f(0.0f, 0.0f, 3.0f);
    const PhysicsWorld::MoverHit beside = phys.clipMoverHit(cast);
    EXPECT_GT(beside.fraction, 0.99f);
    EXPECT_FLOAT_EQ(beside.fraction, phys.clipMover(cast));
    EXPECT_FALSE(beside.hasNormal);

    // Closest hit keeps the near face. Ignoring that body reports the rotated neighbor.
    cast.translation = Vector3f(5.0f, 0.0f, 0.0f);
    const float faceX = box.position.x - box.halfExtents.x;
    const float past  = PhysicsWorld::kMoverNormalPadMetres + 0.03f;
    Dark::Physics::PhysicsBoxDesc other;
    other.position    = Vector3f(faceX + past + 0.36f, 0.5f, 0.55f);
    other.halfExtents = Vector3f(0.25f, 1.0f, 0.25f);
    other.rotation    = Dark::Math::Quaternion::FromAxisAngle(Vector3f(0.0f, 1.0f, 0.0f), 45.0f * Dark::Math::DegToRad);
    ASSERT_NE(phys.createBox(other), Dark::Physics::kNullPhysicsBody);

    const PhysicsWorld::MoverHit both = phys.clipMoverHit(cast);
    EXPECT_FLOAT_EQ(both.fraction, blocked);
    EXPECT_TRUE(both.hasNormal);
    EXPECT_LT(both.normal.x, -0.85f);
    EXPECT_NEAR(both.normal.z, into.normal.z, 0.15f);

    cast.ignore = nearId;
    const PhysicsWorld::MoverHit farther = phys.clipMoverHit(cast);
    EXPECT_LT(farther.fraction, 1.0f);
    EXPECT_TRUE(farther.hasNormal);
    EXPECT_GT(farther.fraction, both.fraction);
    const float normalGap = farther.normal.z - both.normal.z;
    EXPECT_TRUE(normalGap > 0.2f || normalGap < -0.2f);
}

TEST(PhysicsSettings, MoverHitEncroachDropsFartherNormal)
{
    PhysicsWorld phys;
    PhysicsWorldDesc desc;
    desc.enabled = true;
    ASSERT_TRUE(phys.create(desc));

    const float radius = 0.45f;
    // 1 cm into the face: shape cast overlaps, mover cast still reports a fraction.
    const float faceX = radius - 0.01f;
    Dark::Physics::PhysicsBoxDesc nearBox;
    nearBox.position    = Vector3f(faceX + 0.05f, 1.0f, 0.0f);
    nearBox.halfExtents = Vector3f(0.05f, 2.0f, 2.0f);
    const auto nearId = phys.createBox(nearBox);
    ASSERT_NE(nearId, Dark::Physics::kNullPhysicsBody);

    PhysicsWorld::MoverCast cast;
    cast.origin      = Vector3f(0.0f, 1.0f, 0.0f);
    cast.radius      = radius;
    cast.bottom      = -radius;
    cast.top         = 1.35f;
    cast.translation = Vector3f(2.0f, 0.0f, 0.0f);

    const float encroaching = phys.clipMover(cast);
    const PhysicsWorld::MoverHit overlapped = phys.clipMoverHit(cast);
    EXPECT_FLOAT_EQ(overlapped.fraction, encroaching);
    EXPECT_GT(overlapped.fraction, 0.0f);
    EXPECT_LT(overlapped.fraction * cast.translation.x, 0.02f);
    EXPECT_FALSE(overlapped.hasNormal);

    // Inside the mover distance plus pad, so a missing overlap flag would keep this normal.
    const float farFace = radius + 0.001f;
    Dark::Physics::PhysicsBoxDesc farBox;
    farBox.position    = Vector3f(farFace + 0.5f, 1.0f, 0.0f);
    farBox.halfExtents = Vector3f(0.5f, 2.0f, 2.0f);
    ASSERT_NE(phys.createBox(farBox), Dark::Physics::kNullPhysicsBody);

    const float withFar = phys.clipMover(cast);
    const PhysicsWorld::MoverHit blocked = phys.clipMoverHit(cast);
    EXPECT_FLOAT_EQ(blocked.fraction, withFar);
    EXPECT_GT(blocked.fraction, 0.0f);
    EXPECT_LT(blocked.fraction * cast.translation.x, 0.02f);
    EXPECT_FALSE(blocked.hasNormal);

    cast.ignore = nearId;
    const PhysicsWorld::MoverHit onlyFar = phys.clipMoverHit(cast);
    EXPECT_LT(onlyFar.fraction, 1.0f);
    EXPECT_TRUE(onlyFar.hasNormal);
    EXPECT_LT(onlyFar.normal.x, 0.0f);
    EXPECT_GT(onlyFar.fraction, blocked.fraction);
}

TEST(PhysicsSettings, MoverHitEarlyOutHasNoNormal)
{
    PhysicsWorld phys;
    PhysicsWorld::MoverCast cast;
    cast.origin      = Vector3f(0.0f, 0.5f, 0.0f);
    cast.radius      = 0.45f;
    cast.bottom      = -0.45f;
    cast.top         = 1.35f;
    cast.translation = Vector3f(1.0f, 0.0f, 0.0f);
    PhysicsWorld::MoverHit hit = phys.clipMoverHit(cast);
    EXPECT_FLOAT_EQ(hit.fraction, 1.0f);
    EXPECT_FLOAT_EQ(hit.fraction, phys.clipMover(cast));
    EXPECT_FALSE(hit.hasNormal);

    PhysicsWorldDesc desc;
    desc.enabled = true;
    ASSERT_TRUE(phys.create(desc));

    Dark::Physics::PhysicsBoxDesc box;
    box.position    = Vector3f(1.5f, 0.5f, 0.0f);
    box.halfExtents = Vector3f(0.5f, 0.5f, 0.5f);
    ASSERT_NE(phys.createBox(box), Dark::Physics::kNullPhysicsBody);

    cast.translation = Vector3f(1.0e-6f, 0.0f, 0.0f);
    hit = phys.clipMoverHit(cast);
    EXPECT_FLOAT_EQ(hit.fraction, 1.0f);
    EXPECT_FALSE(hit.hasNormal);

    cast.radius      = 1.0e-5f;
    cast.translation = Vector3f(2.0f, 0.0f, 0.0f);
    hit = phys.clipMoverHit(cast);
    EXPECT_FLOAT_EQ(hit.fraction, 1.0f);
    EXPECT_FLOAT_EQ(hit.fraction, phys.clipMover(cast));
    EXPECT_FALSE(hit.hasNormal);
}

TEST(PhysicsSettings, MoverDoesNotBlockDynamic)
{
    PhysicsWorld phys;
    PhysicsWorldDesc desc;
    desc.enabled = true;
    ASSERT_TRUE(phys.create(desc));

    Dark::Physics::PhysicsBoxDesc box;
    box.position    = Vector3f(1.2f, 0.5f, 0.0f);
    box.halfExtents = Vector3f(0.5f, 0.5f, 0.5f);
    box.dynamic     = true;
    ASSERT_NE(phys.createBox(box), Dark::Physics::kNullPhysicsBody);

    PhysicsWorld::MoverCast cast;
    cast.origin      = Vector3f(0.0f, 0.5f, 0.0f);
    cast.radius      = 0.45f;
    cast.bottom      = -0.45f;
    cast.top         = 1.35f;
    cast.translation = Vector3f(2.0f, 0.0f, 0.0f);
    EXPECT_GT(phys.clipMover(cast), 0.99f);
    const PhysicsWorld::MoverHit hit = phys.clipMoverHit(cast);
    EXPECT_GT(hit.fraction, 0.99f);
    EXPECT_FLOAT_EQ(hit.fraction, phys.clipMover(cast));
    EXPECT_FALSE(hit.hasNormal);
}

TEST(PhysicsSettings, KinematicSweepsDynamicBox)
{
    PhysicsWorld phys;
    PhysicsWorldDesc desc;
    desc.enabled = true;
    ASSERT_TRUE(phys.create(desc));

    Dark::Physics::PhysicsBoxDesc floor;
    floor.position    = Vector3f(0.0f, -1.0f, 0.0f);
    floor.halfExtents = Vector3f(20.0f, 1.0f, 20.0f);
    ASSERT_NE(phys.createBox(floor), Dark::Physics::kNullPhysicsBody);

    Dark::Physics::PhysicsBoxDesc box;
    box.position    = Vector3f(1.2f, 0.5f, 0.0f);
    box.halfExtents = Vector3f(0.5f, 0.5f, 0.5f);
    box.dynamic     = true;
    box.density     = 1.0f;
    box.friction    = 0.2f;
    const auto boxId = phys.createBox(box);
    ASSERT_NE(boxId, Dark::Physics::kNullPhysicsBody);

    World ecs;
    Entity e = ecs.createEntity();
    TransformComponent xf;
    xf.position = Vector3f(0.0f, 0.5f, 0.0f);
    ecs.emplace<TransformComponent>(e, xf);
    PhysicsComponent settings;
    settings.enabled       = true;
    settings.mode          = PhysicsBodyMode::Kinematic;
    settings.shape         = PhysicsShapeKind::Capsule;
    settings.fixedRotation = true;
    ecs.emplace<PhysicsComponent>(e, settings);
    ASSERT_TRUE(bindPhysicsEntity(phys, ecs, e));
    const auto body = phys.bodyOf(e);

    const Dark::Math::Quaternion rot(1.0f, 0.0f, 0.0f, 0.0f);
    Vector3f                     start = xf.position;
    for (int i = 0; i < 20; ++i)
    {
        const Vector3f target = start + Vector3f(0.08f * static_cast<float>(i + 1), 0.0f, 0.0f);
        ASSERT_TRUE(phys.moveKinematicTo(body, target, rot, 1.0f / 60.0f));
        ASSERT_TRUE(phys.step(1.0f / 60.0f));
    }

    Vector3f boxPos;
    Dark::Math::Quaternion boxRot;
    ASSERT_TRUE(phys.getBodyPose(boxId, boxPos, boxRot));
    EXPECT_GT(boxPos.x, 1.35f);
}

TEST(PhysicsSettings, MoverIgnoresOwnBody)
{
    PhysicsWorld phys;
    PhysicsWorldDesc desc;
    desc.enabled = true;
    ASSERT_TRUE(phys.create(desc));

    World ecs;
    Entity e = ecs.createEntity();
    TransformComponent xf;
    xf.position = Vector3f(0.0f, 0.5f, 0.0f);
    ecs.emplace<TransformComponent>(e, xf);
    PhysicsComponent settings;
    settings.enabled       = true;
    settings.mode          = PhysicsBodyMode::Kinematic;
    settings.shape         = PhysicsShapeKind::Capsule;
    settings.fixedRotation = true;
    ecs.emplace<PhysicsComponent>(e, settings);
    ASSERT_TRUE(bindPhysicsEntity(phys, ecs, e));

    PhysicsWorld::MoverCast cast;
    cast.origin      = xf.position;
    cast.radius      = 0.45f;
    cast.bottom      = -0.45f;
    cast.top         = 1.35f;
    cast.translation = Vector3f(1.0f, 0.0f, 0.0f);
    cast.ignore      = phys.bodyOf(e);
    EXPECT_GT(phys.clipMover(cast), 0.99f);
}

TEST(PhysicsSettings, CastRayHitsSolidsAndSkipsSelf)
{
    PhysicsWorld phys;
    PhysicsWorldDesc desc;
    desc.enabled = true;
    ASSERT_TRUE(phys.create(desc));

    Dark::Physics::PhysicsBoxDesc wall;
    wall.position    = Vector3f(2.0f, 0.0f, 0.0f);
    wall.halfExtents = Vector3f(0.5f, 0.5f, 0.5f);
    const auto wallId = phys.createBox(wall);
    ASSERT_NE(wallId, Dark::Physics::kNullPhysicsBody);

    PhysicsWorld::RayQuery query;
    query.origin      = Vector3f(0.0f, 0.0f, 0.0f);
    query.direction   = Vector3f(1.0f, 0.0f, 0.0f);
    query.maxDistance = 10.0f;
    PhysicsWorld::RayHit hit;
    ASSERT_TRUE(phys.castRay(query, hit));
    EXPECT_NEAR(hit.distance, 1.5f, 0.05f);

    query.ignore = wallId;
    EXPECT_FALSE(phys.castRay(query, hit));

    query.ignore = Dark::Physics::kNullPhysicsBody;
    query.origin = wall.position;
    EXPECT_FALSE(phys.castRay(query, hit));

    phys.destroyBody(wallId);
    wall.dynamic = true;
    const auto dynamicId = phys.createBox(wall);
    ASSERT_NE(dynamicId, Dark::Physics::kNullPhysicsBody);
    query.origin = Vector3f(0.0f, 0.0f, 0.0f);
    ASSERT_TRUE(phys.castRay(query, hit));
    EXPECT_NEAR(hit.distance, 1.5f, 0.05f);

    World ecs;
    Entity sensor = ecs.createEntity();
    TransformComponent sensorXf;
    sensorXf.position = Vector3f(1.0f, 0.0f, 0.0f);
    ecs.emplace<TransformComponent>(sensor, sensorXf);
    PhysicsComponent sensorBody;
    sensorBody.mode   = PhysicsBodyMode::Static;
    sensorBody.shape  = PhysicsShapeKind::Box;
    sensorBody.sensor = true;
    ecs.emplace<PhysicsComponent>(sensor, sensorBody);
    ASSERT_TRUE(bindPhysicsEntity(phys, ecs, sensor));
    ASSERT_TRUE(phys.castRay(query, hit));
    EXPECT_NEAR(hit.distance, 1.5f, 0.05f);
    phys.destroyBody(dynamicId);

    Entity npc = ecs.createEntity();
    TransformComponent npcXf;
    npcXf.position = Vector3f(4.0f, 0.0f, 0.0f);
    ecs.emplace<TransformComponent>(npc, npcXf);
    PhysicsComponent npcBody;
    npcBody.mode          = PhysicsBodyMode::Kinematic;
    npcBody.shape         = PhysicsShapeKind::Box;
    npcBody.fixedRotation = true;
    ecs.emplace<PhysicsComponent>(npc, npcBody);
    ASSERT_TRUE(bindPhysicsEntity(phys, ecs, npc));
    query.maxDistance = 3.2f;
    EXPECT_FALSE(phys.castRay(query, hit));
    query.maxDistance = 10.0f;
    ASSERT_TRUE(phys.castRay(query, hit));
    EXPECT_NEAR(hit.distance, 3.5f, 0.05f);
}

TEST(PhysicsSettings, DisabledBindRemovesBody)
{
    PhysicsWorld phys;
    PhysicsWorldDesc desc;
    desc.enabled = true;
    ASSERT_TRUE(phys.create(desc));

    World ecs;
    Entity e = ecs.createEntity();
    TransformComponent xf;
    xf.position = Vector3f(0.0f, 2.0f, 0.0f);
    ecs.emplace<TransformComponent>(e, xf);
    PhysicsComponent settings;
    settings.enabled = true;
    settings.mode    = PhysicsBodyMode::Static;
    ecs.emplace<PhysicsComponent>(e, settings);
    ASSERT_TRUE(bindPhysicsEntity(phys, ecs, e));
    EXPECT_TRUE(phys.isBound(e));

    ecs.get<PhysicsComponent>(e)->enabled = false;
    ASSERT_TRUE(bindPhysicsEntity(phys, ecs, e));
    EXPECT_FALSE(phys.isBound(e));
}

TEST(PhysicsSettings, WriteDynamicPosesInterpolatesByAccumulator)
{
    // Zero gravity, constant vx so each fixed step moves the body by exactly 1 m.
    PhysicsWorld     phys;
    PhysicsWorldDesc desc;
    desc.enabled  = true;
    desc.gravity  = 0.0f;
    desc.timeStep = 1.0f / 60.0f;
    ASSERT_TRUE(phys.create(desc));

    World  ecs;
    Entity e = ecs.createEntity();
    TransformComponent xf;
    xf.position = Vector3f(0.0f, 1.0f, 0.0f);
    ecs.emplace<TransformComponent>(e, xf);
    PhysicsComponent settings;
    settings.enabled     = true;
    settings.mode        = PhysicsBodyMode::Dynamic;
    settings.shape       = PhysicsShapeKind::Box;
    settings.density     = 1.0f;
    settings.gravityScale = 0.0f;
    ecs.emplace<PhysicsComponent>(e, settings);
    ASSERT_TRUE(bindPhysicsEntity(phys, ecs, e));
    ASSERT_TRUE(phys.setBodyVelocity(phys.bodyOf(e), Vector3f(60.0f, 0.0f, 0.0f), Vector3f(0.0f, 0.0f, 0.0f)));

    const float dt = desc.timeStep;
    ASSERT_TRUE(phys.step(dt, ecs));
    ASSERT_TRUE(phys.step(dt, ecs));
    // After two exact steps the leftover is 0, so the written pose is the previous fixed pose (x = 1).
    phys.writeDynamicPoses(ecs);
    const TransformComponent* posed = ecs.get<TransformComponent>(e);
    ASSERT_NE(posed, nullptr);
    EXPECT_NEAR(posed->position.x, 1.0f, 0.05f);

    ASSERT_TRUE(phys.step(0.5f * dt, ecs));
    phys.writeDynamicPoses(ecs);
    posed = ecs.get<TransformComponent>(e);
    ASSERT_NE(posed, nullptr);
    EXPECT_NEAR(posed->position.x, 1.5f, 0.05f);
}

TEST(PhysicsSettings, DestroyBodyByIdClearsComponent)
{
    PhysicsWorld     phys;
    PhysicsWorldDesc desc;
    desc.enabled = true;
    ASSERT_TRUE(phys.create(desc));

    World  ecs;
    Entity e = ecs.createEntity();
    TransformComponent xf;
    xf.position = Vector3f(0.0f, 1.0f, 0.0f);
    ecs.emplace<TransformComponent>(e, xf);
    PhysicsComponent settings;
    settings.enabled = true;
    settings.mode    = PhysicsBodyMode::Dynamic;
    settings.shape   = PhysicsShapeKind::Box;
    ecs.emplace<PhysicsComponent>(e, settings);
    ASSERT_TRUE(bindPhysicsEntity(phys, ecs, e));
    const auto body = phys.bodyOf(e);
    ASSERT_NE(body, kNullPhysicsBody);

    Entity other = ecs.createEntity();
    TransformComponent xf2;
    xf2.position = Vector3f(3.0f, 1.0f, 0.0f);
    ecs.emplace<TransformComponent>(other, xf2);
    ecs.emplace<PhysicsComponent>(other, settings);
    ASSERT_TRUE(bindPhysicsEntity(phys, ecs, other));
    const auto otherBody = phys.bodyOf(other);

    phys.destroyBody(ecs, body);
    EXPECT_FALSE(phys.isBound(e));
    EXPECT_FALSE(phys.bodyValid(body));
    ASSERT_NE(ecs.get<PhysicsBodyComponent>(e), nullptr);
    EXPECT_FALSE(ecs.get<PhysicsBodyComponent>(e)->valid);
    EXPECT_EQ(ecs.get<PhysicsBodyComponent>(e)->body, kNullPhysicsBody);
    // The other binding survives the swap-remove.
    EXPECT_TRUE(phys.isBound(other));
    EXPECT_EQ(phys.bodyOf(other), otherBody);
}


// A settings file is read through one capped reader: a missing file, a directory and a file past 64 KiB all fail.

namespace
{
    std::vector<std::string>* g_logs = nullptr;

    void captureLog(Dark::LogLevel, Dark::LogCategory, const char* message)
    {
        if (g_logs != nullptr && message != nullptr)
            g_logs->push_back(message);
    }

    class LogCapture
    {
    public:
        explicit LogCapture(std::vector<std::string>& out) :
            m_out(out)
        {
            m_out.clear();
            g_logs = &m_out;
            Dark::Log::setCapture(&captureLog);
        }

        ~LogCapture()
        {
            Dark::Log::setCapture(nullptr);
            g_logs = nullptr;
        }

        LogCapture(const LogCapture&)            = delete;
        LogCapture& operator=(const LogCapture&) = delete;

    private:
        std::vector<std::string>& m_out;
    };

    bool logContains(const std::vector<std::string>& logs, const char* needle)
    {
        for (const std::string& line : logs)
        {
            if (line.find(needle) != std::string::npos)
                return true;
        }
        return false;
    }
} // namespace

TEST(PhysicsSettings, LoadFileRejectsMissingDirectoryAndOversizeFiles)
{
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::temp_directory_path(ec) / "darkengine-physics-cap";
    std::filesystem::remove_all(dir, ec);
    ASSERT_TRUE(std::filesystem::create_directories(dir, ec));

    PhysicsComponent out;
    EXPECT_FALSE(loadPhysicsSettingsFile(dir / "missing.physics.json", out));
    EXPECT_FALSE(loadPhysicsSettingsFile(dir, out));

    auto write = [&](const char* name, size_t pad) {
        const std::filesystem::path path = dir / name;
        std::ofstream               f(path, std::ios::binary);
        f << "{}" << std::string(pad, ' ');
        EXPECT_TRUE(f.good());
        f.close();
        EXPECT_TRUE(f.good());
        return path;
    };
    EXPECT_TRUE(loadPhysicsSettingsFile(write("at-cap.physics.json", 64u * 1024u - 2u), out));

    std::vector<std::string> logs;
    LogCapture               capture(logs);
    EXPECT_FALSE(loadPhysicsSettingsFile(write("past-cap.physics.json", 64u * 1024u - 1u), out));
    EXPECT_TRUE(logContains(logs, "unreadable or too large"));
    std::filesystem::remove_all(dir, ec);
}
