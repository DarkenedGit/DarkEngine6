#include <gtest/gtest.h>

#include "ECS/Components.h"
#include "ECS/World.h"
#include "Math/Vector3f.h"
#include "Physics/PhysicsBind.h"
#include "Physics/PhysicsComponent.h"
#include "Physics/PhysicsFile.h"
#include "Physics/PhysicsLimits.h"
#include "Physics/PhysicsWorld.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

using Dark::Entity;
using Dark::PhysicsBodyMode;
using Dark::PhysicsComponent;
using Dark::PhysicsShapeKind;
using Dark::TransformComponent;
using Dark::World;
using Dark::Math::Quaternion;
using Dark::Math::Vector3f;
using Dark::Physics::PhysicsBoxDesc;
using Dark::Physics::PhysicsWorld;
using Dark::Physics::PhysicsWorldDesc;
using Dark::Physics::bindPhysicsEntity;
using Dark::Physics::parsePhysicsSettings;

namespace
{
    // Drops a unit sphere from `startY` and returns the highest y it reaches after its first impact.
    float maxYAfterBounce(const PhysicsComponent& settings, float startY, float* finalY = nullptr)
    {
        PhysicsWorld     phys;
        PhysicsWorldDesc desc;
        desc.enabled = true;
        if (!phys.create(desc))
            return -1.0f;
        PhysicsBoxDesc floor;
        floor.position    = Vector3f(0.0f, -1.0f, 0.0f);
        floor.halfExtents = Vector3f(50.0f, 1.0f, 50.0f);
        phys.createBox(floor);

        World ecs;
        Entity e = ecs.createEntity();
        TransformComponent xf;
        xf.position = Vector3f(0.0f, startY, 0.0f);
        ecs.emplace<TransformComponent>(e, xf);
        ecs.emplace<PhysicsComponent>(e, settings);
        if (!bindPhysicsEntity(phys, ecs, e))
            return -1.0f;

        float best      = 0.0f;
        bool  landed    = false;
        float prevY     = startY;
        float y         = startY;
        for (int i = 0; i < 600; ++i)
        {
            phys.step(1.0f / 60.0f);
            Vector3f   pos;
            Quaternion rot;
            phys.getBodyPose(phys.bodyOf(e), pos, rot);
            y = pos.y;
            if (y > prevY && y < startY * 0.9f + 0.6f && prevY < 0.7f)
                landed = true;
            if (landed)
                best = std::max(best, y);
            prevY = y;
        }
        if (finalY)
            *finalY = y;
        return best;
    }

    PhysicsComponent dynamicBall()
    {
        PhysicsComponent s;
        s.enabled = true;
        s.mode    = PhysicsBodyMode::Dynamic;
        s.shape   = PhysicsShapeKind::Sphere;
        return s;
    }
} // namespace

TEST(PhysicsRange, ParseClampsToLimits)
{
    PhysicsComponent s;
    ASSERT_TRUE(parsePhysicsSettings(
        R"({"version":1,"body":"dynamic","restitution":5,"density":0,"friction":900,"linearDamping":1e7,"angularDamping":1e7,"gravityScale":1e5})", s));
    EXPECT_FLOAT_EQ(s.restitution, 1.0f);
    EXPECT_FLOAT_EQ(s.density, Dark::Physics::kMinDensity);
    EXPECT_FLOAT_EQ(s.friction, Dark::Physics::kMaxFriction);
    EXPECT_FLOAT_EQ(s.linearDamping, Dark::Physics::kMaxDamping);
    EXPECT_FLOAT_EQ(s.angularDamping, Dark::Physics::kMaxDamping);
    EXPECT_FLOAT_EQ(s.gravityScale, Dark::Physics::kMaxGravityScale);
}

TEST(PhysicsRange, InRangeValuesUnchanged)
{
    PhysicsComponent s;
    ASSERT_TRUE(parsePhysicsSettings(R"({"version":1,"restitution":0.5,"density":2.5,"friction":0.4,"gravityScale":-1})", s));
    EXPECT_FLOAT_EQ(s.restitution, 0.5f);
    EXPECT_FLOAT_EQ(s.density, 2.5f);
    EXPECT_FLOAT_EQ(s.gravityScale, -1.0f);
}

TEST(PhysicsRange, HugeVersionRejectedWithoutOverflow)
{
    PhysicsComponent s;
    EXPECT_FALSE(parsePhysicsSettings(R"({"version":1e300})", s));
    EXPECT_FALSE(parsePhysicsSettings(R"({"version":-1e300})", s));
    EXPECT_TRUE(parsePhysicsSettings(R"({"version":1})", s));
}

TEST(PhysicsRange, WorldClampsRestitutionSetOnTheComponent)
{
    // A component built in code, not parsed, still cannot add energy on bounce.
    PhysicsComponent s = dynamicBall();
    s.restitution      = 5.0f;
    EXPECT_LT(maxYAfterBounce(s, 2.0f), 2.6f);
}

TEST(PhysicsRange, ZeroDensityDynamicBodyStillFalls)
{
    PhysicsComponent s = dynamicBall();
    s.density          = 0.0f;
    float finalY       = 100.0f;
    maxYAfterBounce(s, 3.0f, &finalY);
    EXPECT_LT(finalY, 1.0f);
}
