#pragma once

#include "Physics/PhysicsIds.h"
#include "Physics/PhysicsSurface.h"
#include "Physics/PhysicsBodyComponent.h"
#include "Physics/PhysicsDebugDraw.h"
#include "Assets/MeshData.h"
#include "ECS/Entity.h"
#include "Math/Quaternion.h"
#include "Math/Vector3f.h"

#include <unordered_map>
#include <vector>

namespace Dark
{
    class World;
}

namespace Dark::Physics
{
    class CollisionShape;

    struct PhysicsWorldDesc
    {
        bool  enabled     = false; // create/step/bind; pawn movers are host flags
        float gravity     = 24.0f; // magnitude m/s^2; world vector is (0, -gravity, 0)
        float timeStep    = 1.0f / 60.0f;
        int   subSteps    = 4;
        int   maxSteps    = 5;
        bool  enableSleep = true;
        bool  debugDraw   = false;
    };

    // Primitive box for tests and the hello-world stack.
    struct PhysicsBoxDesc
    {
        Math::Vector3f   position{0.0f, 0.0f, 0.0f};
        Math::Quaternion rotation{};
        Math::Vector3f   halfExtents{0.5f, 0.5f, 0.5f};
        Math::Vector3f   scale{1.0f, 1.0f, 1.0f};
        bool             dynamic  = false;
        float            density  = 1.0f;
        float            friction = 0.3f;
    };

    struct PhysicsBodyDesc
    {
        PhysicsBodyMode       mode       = PhysicsBodyMode::Static;
        const CollisionShape* shape      = nullptr;
        AssetID               shapeAsset = NULL_ASSET;
        uint32_t              surfaceId  = 0;
        bool                  sensor     = false;
        bool                  fixedRotation = false;
        float                 density        = 1.0f;
        float                 friction       = 0.6f;
        float                 restitution    = 0.0f;
        float                 linearDamping  = 0.0f;
        float                 angularDamping = 0.0f;
        float                 gravityScale   = 1.0f;
    };

    struct PhysicsHeightFieldDesc
    {
        const float*   heights     = nullptr;      // the grid of heights
        uint32_t       countX      = 0;            // grid points along X
        uint32_t       countZ      = 0;            // grid points along Z
        float          cellSize    = 1.0f;         // metres between grid points
        float          heightScale = 1.0f;         // multiply each height by this
        Math::Vector3f origin{ 0.0f, 0.0f, 0.0f }; // world position of grid point (0,0)
        float          friction = 0.8f;            // how grippy the ground is
        // Optional (countX-1)*(countZ-1) cells, row-major in Z; nonzero cells have no collision.
        const uint8_t* holes = nullptr;
    };

    class PhysicsWorld
    {
    public:
        PhysicsWorld() = default;
        ~PhysicsWorld();

        PhysicsWorld(const PhysicsWorld&)            = delete;
        PhysicsWorld& operator=(const PhysicsWorld&) = delete;
        PhysicsWorld(PhysicsWorld&& other) noexcept;
        PhysicsWorld& operator=(PhysicsWorld&& other) noexcept;

        bool create(const PhysicsWorldDesc& desc);
        void destroy();
        bool valid() const;
        bool enabled() const;

        // If !enabled, returns true without stepping. Hitch clamp matches Sandbox2D (accum = 0 at maxSteps).
        bool step(float dt);
        // Unbinds bodies whose entities are no longer alive, then step(dt).
        bool step(float dt, World& world);

        PhysicsBodyId createBox(const PhysicsBoxDesc& desc);
        PhysicsBodyId createHeightField(const PhysicsHeightFieldDesc& desc);
        bool          createBody(World& world, Entity e, const PhysicsBodyDesc& desc);
        void          destroyBody(PhysicsBodyId id);
        void          destroyBody(Entity e);
        void          destroyBody(World& world, Entity e);
        // Same as destroyBody(id), and clears PhysicsBodyComponent when the body is bound.
        void          destroyBody(World& world, PhysicsBodyId id);

        bool          bodyValid(PhysicsBodyId id) const;
        // Swaps the height field on a body from createHeightField, keeping the body id so
        // hosts holding it as the ground stay valid. The body moves to `desc.origin`.
        bool          replaceHeightField(PhysicsBodyId id, const PhysicsHeightFieldDesc& desc);
        // True for bodies made by createHeightField. A query that ignores one of them through
        // `ignore`/`ignore2` ignores every terrain height field.
        bool          isTerrainBody(PhysicsBodyId id) const;
        bool          isBound(Entity e) const;
        PhysicsBodyId bodyOf(Entity e) const;
        uint32_t      boundCount() const { return static_cast<uint32_t>(m_bound.size()); }
        bool          getBodyPose(PhysicsBodyId id, Math::Vector3f& position, Math::Quaternion& rotation) const;
        bool          setBodyPose(PhysicsBodyId id, const Math::Vector3f& position, const Math::Quaternion& rotation);
        void          clearBodyVelocity(PhysicsBodyId id);
        bool          bodyAwake(PhysicsBodyId id) const; // false for invalid ids
        bool          getBodyVelocity(PhysicsBodyId id, Math::Vector3f& linear, Math::Vector3f& angular) const;
        bool          setBodyVelocity(PhysicsBodyId id, const Math::Vector3f& linear, const Math::Vector3f& angular);
        // Kinematic bodies only. Sets the velocity that reaches `position` over `dt` so the
        // next step sweeps into dynamic bodies and pushes them. A teleport does not.
        bool          moveKinematicTo(PhysicsBodyId id, const Math::Vector3f& position, const Math::Quaternion& rotation, float dt);
        // Moves a kinematic body for the fixed steps that `step(frameDt)` will run, so it pushes
        // dynamic bodies. With no step due the body holds its pose, because a teleport between
        // steps would skip the push. A jump faster than kKinematicTeleportSpeed teleports.
        // Non-kinematic bodies teleport.
        bool          driveKinematic(PhysicsBodyId id, const Math::Vector3f& position, const Math::Quaternion& rotation, float frameDt);
        static constexpr float kKinematicTeleportSpeed = 50.0f;
        // Simulated time `step(frameDt)` will run: whole fixed steps, capped at maxSteps.
        float         pendingStepTime(float frameDt) const;

        // Capsule is relative to `origin`. `bottom` and `top` are local Y of the outer ends.
        // Returns the fraction of `translation` before a static or kinematic shape. Dynamic
        // bodies, sensors, and `ignore` are skipped so the kinematic sweep can push them.
        struct MoverCast
        {
            Math::Vector3f origin{0.0f, 0.0f, 0.0f};
            float          radius      = 0.45f;
            float          bottom      = 0.0f;
            float          top         = 1.8f;
            Math::Vector3f translation{0.0f, 0.0f, 0.0f};
            PhysicsBodyId  ignore      = kNullPhysicsBody;
            PhysicsBodyId  ignore2     = kNullPhysicsBody;
            bool           staticOnly  = false;
        };
        float clipMover(const MoverCast& cast) const;

        static inline constexpr float kMoverNormalPadMetres = 0.005f; // one B3_LINEAR_SLOP at 1 unit per metre

        struct MoverHit
        {
            float          fraction  = 1.0f;
            bool           hasNormal = false;
            Math::Vector3f normal{ 0.0f, 0.0f, 0.0f };
        };

        MoverHit clipMoverHit(const MoverCast& cast) const;

        // Closest solid shape along origin + direction * maxDistance. Direction is normalized
        // here. Sensors, shapes the ray starts inside, and the ignore ids are skipped.
        struct RayQuery
        {
            Math::Vector3f origin{ 0.0f, 0.0f, 0.0f };
            Math::Vector3f direction{ 0.0f, 0.0f, 1.0f };
            float          maxDistance = 0.0f;
            PhysicsBodyId  ignore      = kNullPhysicsBody;
            PhysicsBodyId  ignore2     = kNullPhysicsBody;
        };
        struct RayHit
        {
            bool           hit      = false;
            float          distance = 0.0f;
            Math::Vector3f point{ 0.0f, 0.0f, 0.0f };
            Math::Vector3f normal{ 0.0f, 1.0f, 0.0f };
        };
        bool castRay(const RayQuery& query, RayHit& out) const;

        struct GroundProbe
        {
            Math::Vector3f from{0.0f, 0.0f, 0.0f};
            float          radius     = 0.3f;
            float          maxDrop    = 50.0f;
            PhysicsBodyId  ignore     = kNullPhysicsBody;
            PhysicsBodyId  ignore2    = kNullPhysicsBody;
            bool           staticOnly = false;
        };
        bool probeGround(const GroundProbe& probe, float& outSurfaceY) const;

        // Edit mode keeps every bound body on its Transform. Play pushes static and kinematic
        // bodies, steps, then copies dynamic poses back so the mesh follows the solver.
        // A positive `frameDt` drives kinematic bodies with driveKinematic so they push
        // dynamics; zero teleports them.
        void pushPoses(World& world, bool includeDynamic, Entity skip = {}, float frameDt = 0.0f);
        // Copies bound dynamic poses into Transform, blended from the previous and current
        // fixed-step poses by the leftover accumulator (alpha = m_accum / timeStep).
        void writeDynamicPoses(World& world) const;

        // Used by createBody to apply catalog friction, restitution and density. A null
        // argument reverts to the catalog loaded in create() from content.
        void setSurfaceCatalog(const PhysicsSurfaceCatalog* catalog);
        const PhysicsSurfaceCatalog* surfaceCatalog() const;

        Math::Vector3f gravity() const;

        bool debugOverlay() const { return m_desc.debugDraw; }
        void setDebugOverlay(bool on) { m_desc.debugDraw = on; }
        // Fills `out` with shape wireframes (and contacts). Hosts call this when the overlay is on.
        void debugDraw(LineMeshData& out) const;

    private:
        struct BoundPose
        {
            Math::Vector3f   position{};
            Math::Quaternion rotation{};
        };

        struct BoundBody
        {
            Entity        entity{};
            PhysicsBodyId body = kNullPhysicsBody;
            BoundPose     prev{};
            BoundPose     curr{};
            bool          hasPose = false;
        };

        struct HeightFieldSlot
        {
            PhysicsBodyId body = kNullPhysicsBody;
            void*         data = nullptr;
        };

        // Triangle meshes borrowed by Box3D until the body is destroyed.
        struct MeshSlot
        {
            PhysicsBodyId body = kNullPhysicsBody;
            void*         data = nullptr;
        };

        void resetState();
        void unbindDead(World& world);
        void unbindIndex(size_t index);
        int  findBound(Entity e) const;
        int  findBoundBody(PhysicsBodyId id) const;
        void registerBound(size_t index);
        void removeBoundAt(size_t index);
        void captureBoundPose(BoundBody& bound, bool teleport);
        void captureBoundPoses(bool teleport);
        void snapTeleportedPose(PhysicsBodyId id);
        void releaseOwnedData(PhysicsBodyId id);

        PhysicsWorldId   m_id      = kNullPhysicsWorld;
        PhysicsWorldDesc m_desc{};
        float            m_accum = 0.0f;
        bool             m_droppedStepWarned = false;
        const PhysicsSurfaceCatalog* m_surfaces = nullptr; // null: use m_ownedSurfaces
        PhysicsSurfaceCatalog        m_ownedSurfaces;
        std::vector<BoundBody> m_bound;
        std::unordered_map<EntityID, size_t>      m_boundByEntity;
        std::unordered_map<PhysicsBodyId, size_t> m_boundByBody;
        std::vector<HeightFieldSlot> m_heightFields;
        std::vector<MeshSlot>        m_meshes;
    };
} // namespace Dark::Physics
