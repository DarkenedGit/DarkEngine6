#include "Sandbox2DGame/Sandbox2DSim.h"
#include "Sandbox2DGame/Sandbox2DCamera.h"

#include "Audio/AudioSystem.h"
#include "Collision/StaticCollision.h"
#include "ContentDb/ContentDb.h"
#include "ContentDb/SceneObjectSpawn.h"
#include "Core/EntityPins.h"
#include "Core/Log.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Gameplay/Coin.h"
#include "Math/MathHelper.h"
#include "Math/Quaternion.h"
#include "Math/Vector3f.h"
#include "Network/NetworkSystem.h"
#include "Network/Replication.h"
#include "Play/SpawnHost.h"
#include "Scene/SceneTypes.h"

#include <cmath>
#include <vector>

namespace Dark
{

    using namespace Math;
    using namespace Collision;

    namespace
    {

        AABox2f playerBounds(const Vector2f& pos, const Vector2f& half)
        {
            return AABox2f::FromCenterExtents(pos, half);
        }

        Quaternion rotationFromFacing(float facing)
        {
            return Quaternion::FromAxisAngle(Vector3f::Y_AXIS, facing < 0.0f ? Pi : 0.0f);
        }

        uint32_t coinCount(World& world)
        {
            uint32_t n = 0;
            world.each<CoinComponent>([&](Entity, CoinComponent&) { ++n; });
            return n;
        }

        Entity spawnCoin(World& world, const Vector2f& pos)
        {
            Entity e = world.createEntity();
            TransformComponent xf{};
            xf.position = Vector3f(pos.x, pos.y, 0.0f);
            xf.scale    = Vector3f(0.45f, 0.45f, 1.0f);
            world.emplace<TagComponent>(e, "Coin");
            world.emplace<TransformComponent>(e, xf);
            CoinComponent c{};
            c.pos = pos;
            world.emplace<CoinComponent>(e, c);
            return e;
        }

        void clearCoins(World& world, NetworkSystem& network, AssetPinTable& pins)
        {
            std::vector<Entity> coins;
            world.each<CoinComponent>([&](Entity e, CoinComponent&) { coins.push_back(e); });
            for (Entity e : coins)
            {
                if (!world.alive(e))
                    continue;
                if (world.has<NetworkedComponent>(e))
                    network.unregisterEntity(world, e);
                else
                {
                    onEntityRemoved(world, e, &pins);
                    world.destroyEntity(e);
                }
            }
        }

        void createPlatformBodies(Sandbox2DSim& sim)
        {
            if (!b2World_IsValid(sim.physWorld))
                return;
            for (Sandbox2DPlatform& p : sim.platforms)
                sandbox2dAddPlatformBody(sim, p);
        }

        bool createPlayerBody(Sandbox2DSim& sim)
        {
            if (!b2World_IsValid(sim.physWorld))
                return false;

            b2BodyDef bodyDef             = b2DefaultBodyDef();
            bodyDef.type                  = b2_dynamicBody;
            bodyDef.position              = { sim.spawn.x, sim.spawn.y };
            bodyDef.motionLocks.angularZ  = true;
            bodyDef.enableSleep           = false;
            bodyDef.isAwake               = true;
            sim.playerBody                = b2CreateBody(sim.physWorld, &bodyDef);
            if (!b2Body_IsValid(sim.playerBody))
            {
                DE_LOG_ERROR("Sandbox2D: player body create failed");
                sim.playerBody = b2_nullBodyId;
                return false;
            }

            // Slightly rounded box so the player slides off platform corners instead of catching.
            constexpr float kRadius = 0.06f;
            const float hw = Max(sim.player.half.x - kRadius, 0.08f);
            const float hh = Max(sim.player.half.y - kRadius, 0.08f);

            b2ShapeDef shapeDef           = b2DefaultShapeDef();
            shapeDef.density              = 1.0f;
            shapeDef.material.friction    = 0.0f;
            shapeDef.material.restitution = 0.0f;
            shapeDef.enableContactEvents  = true;

            const b2Polygon hull = b2MakeRoundedBox(hw, hh, kRadius);
            sim.playerShape      = b2CreatePolygonShape(sim.playerBody, &shapeDef, &hull);
            if (!b2Shape_IsValid(sim.playerShape))
            {
                DE_LOG_ERROR("Sandbox2D: player shape create failed");
                sim.playerShape = b2_nullShapeId;
                return false;
            }
            return true;
        }

        void syncPlayerFromBody(Sandbox2DSim& sim)
        {
            if (!b2Body_IsValid(sim.playerBody))
                return;
            const b2Vec2 p = b2Body_GetPosition(sim.playerBody);
            const b2Vec2 v = b2Body_GetLinearVelocity(sim.playerBody);
            sim.player.pos = Vector2f(p.x, p.y);
            sim.player.vel = Vector2f(v.x, v.y);
        }

        bool playerGrounded(const Sandbox2DSim& sim)
        {
            if (!b2Body_IsValid(sim.playerBody))
                return false;

            const int capacity = b2Body_GetContactCapacity(sim.playerBody);
            if (capacity <= 0)
                return false;

            b2ContactData contacts[8];
            const int n = b2Body_GetContactData(sim.playerBody, contacts, 8);
            for (int i = 0; i < n; ++i)
            {
                if (contacts[i].manifold.pointCount <= 0)
                    continue;

                b2Vec2 nrm = contacts[i].manifold.normal;
                if (B2_ID_EQUALS(contacts[i].shapeIdA, sim.playerShape))
                {
                    nrm.x = -nrm.x;
                    nrm.y = -nrm.y;
                }
                // Normal from platform to player. Up-facing contact is ground.
                if (nrm.y > 0.55f)
                    return true;
            }
            return false;
        }

        void applyAxisControl(float& vel, float move, float dt, float accel, float friction, float maxSpeed, bool brake)
        {
            if (std::fabs(move) > 0.05f)
                vel += move * accel * dt;
            else if (brake)
            {
                if (vel > 0.0f)
                    vel = Max(0.0f, vel - friction * dt);
                else
                    vel = Min(0.0f, vel + friction * dt);
            }
            vel = Clamp(vel, -maxSpeed, maxSpeed);
        }

        void applyPlayerControl(Sandbox2DSim& sim, float dt, const Sandbox2DTickIn& in)
        {
            if (!b2Body_IsValid(sim.playerBody))
                return;

            const float move = in.move;
            if (std::fabs(move) > 0.15f)
                sim.player.facing = (move > 0.0f) ? 1.0f : -1.0f;

            constexpr float kMaxRun   = 8.5f;
            constexpr float kAccel    = 48.0f;
            constexpr float kFriction = 36.0f;
            constexpr float kJumpVel  = 14.0f;
            constexpr float kCoyote   = 0.10f;
            constexpr float kBuffer   = 0.10f;
            constexpr float kMaxFall  = -22.0f;

            b2Vec2 vel = b2Body_GetLinearVelocity(sim.playerBody);
            const bool flying = scene2dForwardScroll(sim.scroll);

            applyAxisControl(vel.x, move, dt, kAccel, kFriction, kMaxRun, flying || sim.player.grounded);
            if (flying)
            {
                applyAxisControl(vel.y, in.moveY, dt, kAccel, kFriction, kMaxRun, true);
                sim.player.jumpBuffer = 0.0f;
                sim.player.coyote     = 0.0f;
            }
            else
            {
                if (vel.y < kMaxFall)
                    vel.y = kMaxFall;

                if (in.jump)
                    sim.player.jumpBuffer = kBuffer;

                if (sim.player.grounded)
                    sim.player.coyote = kCoyote;

                if (sim.player.jumpBuffer > 0.0f && sim.player.coyote > 0.0f)
                {
                    vel.y                  = kJumpVel;
                    sim.player.grounded    = false;
                    sim.player.coyote      = 0.0f;
                    sim.player.jumpBuffer  = 0.0f;
                    if (in.audio)
                        in.audio->play2D(in.jumpClip, 0.7f);
                }

                sim.player.jumpBuffer = Max(0.0f, sim.player.jumpBuffer - dt);
                sim.player.coyote     = Max(0.0f, sim.player.coyote - dt);
            }

            // Client PawnState is rejected above kNetPawnMaxSpeed; hypot(run, fall -22) exceeds it.
            // 0.9 leaves slack for 20 Hz wall-clock jitter on the host (early packet → dist/dt > 20).
            if (in.network && in.network->role() == NetRole::Client)
            {
                constexpr float kSendSpeed = kNetPawnMaxSpeed * 0.9f;
                const float     spd        = std::sqrt(vel.x * vel.x + vel.y * vel.y);
                if (spd > kSendSpeed && spd > 0.0f)
                {
                    const float s = kSendSpeed / spd;
                    vel.x *= s;
                    vel.y *= s;
                }
            }

            b2Body_SetLinearVelocity(sim.playerBody, vel);
        }

        void syncLocalPawn(Sandbox2DSim& sim, World& world, NetworkSystem& network, Entity localPawn, float dt)
        {
            Entity pawn = localPawn.valid() ? localPawn : network.localPawn();
            if (!pawn.valid())
                return;
            TransformComponent* xf = world.get<TransformComponent>(pawn);
            if (!xf)
                return;

            const Vector3f target(sim.player.pos.x, sim.player.pos.y, 0.0f);
            if (network.role() == NetRole::Client && dt > 0.0f)
            {
                const Vector3f delta   = target - xf->position;
                const float    dist    = delta.Magnitude();
                const float    maxStep = kNetPawnMaxSpeed * 0.9f * dt;
                if (dist > maxStep && maxStep > 0.0f)
                    xf->position += delta * (maxStep / dist);
                else
                    xf->position = target;
            }
            else
                xf->position = target;
            xf->rotation = rotationFromFacing(sim.player.facing);
        }

        void collectCoins(Sandbox2DSim& sim, World& world, const Sandbox2DTickIn& in)
        {
            const NetRole role = in.network ? in.network->role() : NetRole::Idle;
            if (role == NetRole::Client)
                return;

            auto overlaps = [&](const Vector2f& pos) {
                const AABox2f hit = playerBounds(pos, sim.player.half);
                std::vector<Entity> eaten;
                world.each<CoinComponent>([&](Entity e, CoinComponent& c) {
                    if (c.collected)
                        return;
                    const AABox2f coinBox = AABox2f::FromCenterExtents(c.pos, Vector2f(0.28f, 0.28f));
                    if (!Intersects(hit, coinBox))
                        return;
                    ++sim.score;
                    if (in.audio)
                        in.audio->play3D(in.coinClip, Vector3f(c.pos.x, c.pos.y, 0.0f), 0.8f);
                    DE_LOG_INFO("Sandbox2D: coin +1  score {}", sim.score);
                    if (role == NetRole::Host && e.valid())
                        eaten.push_back(e);
                    else
                        c.collected = true;
                });
                for (Entity e : eaten)
                    in.network->unregisterEntity(world, e);
            };

            overlaps(sim.player.pos);
            if (role != NetRole::Host)
                return;
            for (Entity remote : in.remotePawns)
            {
                const TransformComponent* xf = world.get<TransformComponent>(remote);
                if (xf)
                    overlaps(Vector2f(xf->position.x, xf->position.y));
            }
        }

    } // namespace

    bool sandbox2dApplyLevel(Sandbox2DSim& sim, World& world, NetworkSystem& network, AssetPinTable& pins, const SceneFileData& data)
    {
        if (data.mode != SceneMode::Scene2D)
            return false;

        sim.platforms.clear();
        clearCoins(world, network, pins);
        sim.worldMin = data.worldMin;
        sim.worldMax = data.worldMax;
        sim.scroll   = data.scroll;
        clampScene2DScroll(sim.scroll);

        bool haveSpawn = false;
        for (const SceneObjectData& o : data.objects)
        {
            bool spawned = false;
            if (sceneIsDataDriven(o))
            {
                SpawnServices services;
                services.world = &world;
                const ArchetypeSpawnHost host = makeSpawnHost(services);
                ContentError err;
                const Entity e = instantiateSceneObject(host, o, &err);
                if (!e.valid())
                {
                    DE_LOG_WARN("Sandbox2D: instantiate failed for '{}'", sceneArchetypeId(o));
                    continue;
                }
                spawned = true;
                if (world.has<PlatformMarkerComponent>(e))
                {
                    const TransformComponent* xf = world.get<TransformComponent>(e);
                    const Vector3f pos   = xf ? xf->position : o.position;
                    const Vector3f scale = xf ? xf->scale : o.scale;
                    Sandbox2DPlatform p;
                    p.box = AABox2f::FromCenterExtents(
                        Vector2f(pos.x, pos.y),
                        Vector2f(0.5f * std::fabs(scale.x), 0.5f * std::fabs(scale.y)));
                    sim.platforms.push_back(p);
                    onEntityRemoved(world, e, &pins);
                    world.destroyEntity(e);
                }
                else if (world.has<CoinComponent>(e))
                {
                    if (TransformComponent* xf = world.get<TransformComponent>(e))
                        xf->scale = Vector3f(0.45f, 0.45f, 1.0f);
                    if (CoinComponent* coin = world.get<CoinComponent>(e))
                        coin->pos = Vector2f(o.position.x, o.position.y);
                }
                else if (world.has<SpawnPointComponent>(e))
                {
                    if (!haveSpawn)
                    {
                        sim.spawn = Vector2f(o.position.x, o.position.y);
                        haveSpawn = true;
                    }
                    onEntityRemoved(world, e, &pins);
                    world.destroyEntity(e);
                }
            }
            if (spawned)
                continue;
            if (!sceneIsPlaceholder(o))
                DE_LOG_WARN("Sandbox2D: skipped '{}'", o.archetype);
        }

        if (sim.platforms.empty())
            return false;

        DE_LOG_INFO("Sandbox2D: loaded {} platforms, {} coins", sim.platforms.size(), coinCount(world));
        return true;
    }

    bool sandbox2dCreatePhysics(Sandbox2DSim& sim)
    {
        sandbox2dDestroyPhysics(sim);

        b2WorldDef worldDef = b2DefaultWorldDef();
        worldDef.gravity    = scene2dForwardScroll(sim.scroll) ? b2Vec2{ 0.0f, 0.0f } : b2Vec2{ 0.0f, -38.0f };
        sim.physWorld       = b2CreateWorld(&worldDef);
        if (!b2World_IsValid(sim.physWorld))
        {
            DE_LOG_ERROR("Sandbox2D: Box2D world create failed");
            sim.physWorld = b2_nullWorldId;
            return false;
        }

        createPlatformBodies(sim);
        if (!createPlayerBody(sim))
        {
            sandbox2dDestroyPhysics(sim);
            return false;
        }

        DE_LOG_INFO("Sandbox2D: Box2D world ready ({} platforms)", sim.platforms.size());
        return true;
    }

    void sandbox2dClearLevel(Sandbox2DSim& sim, World& world, NetworkSystem& network, AssetPinTable& pins)
    {
        for (Sandbox2DPlatform& p : sim.platforms)
        {
            if (p.entity.valid() && world.alive(p.entity))
            {
                if (world.has<NetworkedComponent>(p.entity))
                    network.unregisterEntity(world, p.entity);
                else
                {
                    onEntityRemoved(world, p.entity, &pins);
                    world.destroyEntity(p.entity);
                }
            }
            p.entity = {};
            p.body   = b2_nullBodyId;
        }
        sim.platforms.clear();
        clearCoins(world, network, pins);
        sandbox2dDestroyPhysics(sim);
    }

    bool sandbox2dTick(Sandbox2DSim& sim, World& world, float dt, const Sandbox2DTickIn& in)
    {
        if (!b2World_IsValid(sim.physWorld) || !b2Body_IsValid(sim.playerBody))
            return false;

        constexpr float kStep     = 1.0f / 60.0f;
        constexpr int   kSubStep  = 4;
        constexpr int   kMaxSteps = 5;

        applyPlayerControl(sim, dt, in);

        sim.physAccum += dt;
        int steps = 0;
        while (sim.physAccum >= kStep && steps < kMaxSteps)
        {
            b2World_Step(sim.physWorld, kStep, kSubStep);
            sim.physAccum -= kStep;
            ++steps;
        }
        if (steps == kMaxSteps)
            sim.physAccum = 0.0f;

        syncPlayerFromBody(sim);
        sim.player.grounded = playerGrounded(sim);
        if (in.network)
            syncLocalPawn(sim, world, *in.network, in.localPawn, dt);
        collectCoins(sim, world, in);

        if (!scene2dForwardScroll(sim.scroll) && sim.player.pos.y < -6.0f)
        {
            DE_LOG_INFO("Sandbox2D: fell — respawn");
            if (in.audio)
                in.audio->play2D(in.resetClip, 0.55f);
            sandbox2dResetPlayer(sim, world, in.network, in.localPawn);
            return true;
        }
        return false;
    }

    void sandbox2dKeepPlayerInView(Sandbox2DSim& sim, World& world, NetworkSystem* network, Entity localPawn, const Vector2f& cam, float halfW, float halfH)
    {
        if (!scene2dForwardScroll(sim.scroll) || !b2Body_IsValid(sim.playerBody))
            return;

        Vector2f next = sandbox2dClampPlayerToCamera(sim.player.pos, sim.player.half, cam, halfW, halfH);
        next.x        = Clamp(next.x, sim.worldMin.x + sim.player.half.x, sim.worldMax.x - sim.player.half.x);
        next.y        = Clamp(next.y, sim.worldMin.y + sim.player.half.y, sim.worldMax.y - sim.player.half.y);
        if (next.x == sim.player.pos.x && next.y == sim.player.pos.y)
            return;

        b2Vec2 vel = b2Body_GetLinearVelocity(sim.playerBody);
        if (next.x != sim.player.pos.x)
            vel.x = 0.0f;
        if (next.y != sim.player.pos.y)
            vel.y = 0.0f;
        b2Body_SetTransform(sim.playerBody, b2Vec2{ next.x, next.y }, b2Rot_identity);
        b2Body_SetLinearVelocity(sim.playerBody, vel);
        sim.player.pos = next;
        sim.player.vel = Vector2f(vel.x, vel.y);
        if (network)
            syncLocalPawn(sim, world, *network, localPawn, 0.0f);
    }

    void sandbox2dBuildLevel(Sandbox2DSim& sim, World& world, NetworkSystem& network, AssetPinTable& pins)
    {
        sim.platforms.clear();
        clearCoins(world, network, pins);
        sim.scroll   = {};
        sim.worldMin = Vector2f(0.0f, 0.0f);
        sim.worldMax = Vector2f(96.0f, 22.0f);

        auto addPlat = [&](float x0, float y0, float x1, float y1) {
            Sandbox2DPlatform p;
            p.box = AABox2f(Vector2f(x0, y0), Vector2f(x1, y1));
            sim.platforms.push_back(p);
        };
        auto addCoin = [&](float x, float y) { spawnCoin(world, Vector2f(x, y)); };

        // Ground with a pit in the middle.
        addPlat(0.0f, 0.0f, 28.0f, 1.4f);
        addPlat(36.0f, 0.0f, 96.0f, 1.4f);

        // Starter ledges
        addPlat(7.0f, 3.6f, 12.0f, 4.1f);
        addPlat(14.5f, 5.8f, 19.0f, 6.3f);
        addPlat(21.0f, 4.4f, 26.5f, 4.9f);

        // Across the pit
        addPlat(30.0f, 3.2f, 34.5f, 3.7f);

        // Right-side climb
        addPlat(42.0f, 3.4f, 47.0f, 3.9f);
        addPlat(50.0f, 5.6f, 57.0f, 6.1f);
        addPlat(60.0f, 7.6f, 66.0f, 8.1f);
        addPlat(70.0f, 5.2f, 76.0f, 5.7f);
        addPlat(80.0f, 3.6f, 88.0f, 4.1f);
        addPlat(88.0f, 7.2f, 94.0f, 7.7f);

        addCoin(9.5f, 4.7f);
        addCoin(16.8f, 6.9f);
        addCoin(23.8f, 5.5f);
        addCoin(32.2f, 4.3f);
        addCoin(53.5f, 6.7f);
        addCoin(63.0f, 8.7f);
        addCoin(73.0f, 6.3f);
        addCoin(91.0f, 8.3f);
    }

    void sandbox2dResetPlayer(Sandbox2DSim& sim, World& world, NetworkSystem* network, Entity localPawn)
    {
        sim.player.pos         = sim.spawn;
        sim.player.vel         = Vector2f(0.0f, 0.0f);
        sim.player.grounded    = false;
        sim.player.facing      = 1.0f;
        sim.player.coyote      = 0.0f;
        sim.player.jumpBuffer  = 0.0f;
        sim.player.wasGrounded = false;
        sim.physAccum          = 0.0f;

        if (b2Body_IsValid(sim.playerBody))
        {
            b2Body_SetTransform(sim.playerBody, b2Vec2{ sim.spawn.x, sim.spawn.y }, b2Rot_identity);
            b2Body_SetLinearVelocity(sim.playerBody, b2Vec2_zero);
            b2Body_SetAngularVelocity(sim.playerBody, 0.0f);
            b2Body_SetAwake(sim.playerBody, true);
        }
        // Client Transform is speed-clamped in the tick so a teleport is not rejected.
        if (network && network->role() != NetRole::Client)
            syncLocalPawn(sim, world, *network, localPawn, 0.0f);
    }

    void sandbox2dDestroyPhysics(Sandbox2DSim& sim)
    {
        if (B2_IS_NON_NULL(sim.physWorld))
            b2DestroyWorld(sim.physWorld);
        sim.physWorld   = b2_nullWorldId;
        sim.playerBody  = b2_nullBodyId;
        sim.playerShape = b2_nullShapeId;
        sim.physAccum   = 0.0f;
        for (Sandbox2DPlatform& p : sim.platforms)
            p.body = b2_nullBodyId;
    }

    void sandbox2dAddPlatformBody(Sandbox2DSim& sim, Sandbox2DPlatform& platform)
    {
        if (!b2World_IsValid(sim.physWorld) || b2Body_IsValid(platform.body))
            return;

        const Vector2f c = platform.box.Center();
        const Vector2f h = platform.box.Extents();
        if (h.x <= 0.0f || h.y <= 0.0f)
            return;

        b2ShapeDef shapeDef           = b2DefaultShapeDef();
        shapeDef.material.friction    = 0.6f;
        shapeDef.material.restitution = 0.0f;

        b2BodyDef bodyDef = b2DefaultBodyDef();
        bodyDef.type      = b2_staticBody;
        bodyDef.position  = { c.x, c.y };
        const b2BodyId body = b2CreateBody(sim.physWorld, &bodyDef);
        if (!b2Body_IsValid(body))
            return;

        const b2Polygon box = b2MakeBox(h.x, h.y);
        b2CreatePolygonShape(body, &shapeDef, &box);
        platform.body = body;
    }

    void sandbox2dDestroyPlatformBody(Sandbox2DSim& sim, Sandbox2DPlatform& platform)
    {
        if (b2Body_IsValid(platform.body) && b2World_IsValid(sim.physWorld))
            b2DestroyBody(platform.body);
        platform.body = b2_nullBodyId;
    }

    Sandbox2DSim::~Sandbox2DSim()
    {
        sandbox2dDestroyPhysics(*this);
    }

} // namespace Dark
