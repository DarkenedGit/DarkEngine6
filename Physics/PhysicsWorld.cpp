#include "Physics/PhysicsWorld.h"
#include "Physics/CollisionShape.h"
#include "Physics/PhysicsLimits.h"
#include "Physics/PhysicsMath.h"
#include "Core/FixedStep.h"
#include "Core/Log.h"
#include "ECS/Components.h"
#include "ECS/World.h"
#include "Math/AABox3f.h"

#include <box3d/box3d.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace Dark::Physics
{
    void installAssertHook();
    void attachPhysicsDebugCallbacks(b3WorldDef& def);
    void debugDrawPhysicsWorld(b3WorldId worldId, LineMeshData& out);

    namespace
    {
        static_assert(sizeof(PhysicsWorldId) == sizeof(uint32_t));
        static_assert(sizeof(PhysicsBodyId) == sizeof(uint64_t));
        static_assert(sizeof(PhysicsShapeId) == sizeof(uint64_t));
        static_assert(sizeof(b3WorldId) == sizeof(uint32_t));
        static_assert(sizeof(b3BodyId) == sizeof(uint64_t));
        static_assert(sizeof(b3ShapeId) == sizeof(uint64_t));

        bool finite3(const Math::Vector3f& v)
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }

        bool finiteQuat(const Math::Quaternion& q)
        {
            return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w);
        }

        bool finiteScalars(float a, float b, float c)
        {
            return std::isfinite(a) && std::isfinite(b) && std::isfinite(c);
        }

        // Density, friction and the damping terms reach the mass data, the contact solver and the
        // integrator, and a NaN there ends up in the body transform and the broadphase.
        bool finiteBodyScalars(const PhysicsBodyDesc& desc)
        {
            return finiteScalars(desc.density, desc.friction, desc.restitution) && finiteScalars(desc.linearDamping, desc.angularDamping, desc.gravityScale);
        }

        // The size tests below use `<= 0`, which is false for NaN, so a part is checked as a whole first.
        bool finitePart(const CollisionPart& part)
        {
            if (!finite3(part.localPos) || !finiteQuat(part.localRot))
                return false;
            switch (part.geom)
            {
            case CollisionGeom::Box:
                return finite3(part.halfExtents);
            case CollisionGeom::Sphere:
                return std::isfinite(part.radius);
            case CollisionGeom::Capsule:
                return std::isfinite(part.radius) && finite3(part.capsuleA) && finite3(part.capsuleB);
            case CollisionGeom::Hull:
                for (const Math::Vector3f& p : part.hullPoints)
                {
                    if (!finite3(p))
                        return false;
                }
                return true;
            case CollisionGeom::Mesh:
                for (const Math::Vector3f& p : part.meshPositions)
                {
                    if (!finite3(p))
                        return false;
                }
                return true;
            default:
                return true;
            }
        }

        // One NaN in Box3D poisons the broadphase for every body, so non-finite input is
        // rejected at this boundary. Logs once per call site.
        bool rejectNonFinite(bool& warned, const char* what)
        {
            if (!warned)
            {
                warned = true;
                DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: non-finite {} rejected (logs once)", what);
            }
            return false;
        }

        Math::Vector3f fromB3(const b3Vec3& v)
        {
            return Math::Vector3f(v.x, v.y, v.z);
        }

        b3Vec3 toB3(const Math::Vector3f& v)
        {
            return b3Vec3{v.x, v.y, v.z};
        }

        b3Quat toB3(const Math::Quaternion& q)
        {
            return b3Quat{{q.x, q.y, q.z}, q.w};
        }

        Math::Quaternion fromB3(const b3Quat& q)
        {
            return Math::Quaternion(q.s, q.v.x, q.v.y, q.v.z);
        }

        Math::Vector3f fromB3Pos(const b3Pos& p)
        {
            return Math::Vector3f(static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z));
        }

        b3Pos toB3Pos(const Math::Vector3f& v)
        {
            return b3Pos{v.x, v.y, v.z};
        }

        b3WorldId loadWorld(PhysicsWorldId id)
        {
            return b3LoadWorldId(id);
        }

        b3BodyId loadBody(PhysicsBodyId id)
        {
            return b3LoadBodyId(id);
        }

        b3BodyType bodyTypeFromMode(PhysicsBodyMode mode)
        {
            switch (mode)
            {
            case PhysicsBodyMode::Dynamic:
                return b3_dynamicBody;
            case PhysicsBodyMode::Kinematic:
            case PhysicsBodyMode::Mover:
                return b3_kinematicBody;
            case PhysicsBodyMode::Static:
            default:
                return b3_staticBody;
            }
        }

        PhysicsBodyMode modeFromHint(CollisionBodyHint hint)
        {
            switch (hint)
            {
            case CollisionBodyHint::Dynamic:
                return PhysicsBodyMode::Dynamic;
            case CollisionBodyHint::Kinematic:
                return PhysicsBodyMode::Kinematic;
            default:
                return PhysicsBodyMode::Static;
            }
        }

        void fillShapeDef(b3ShapeDef& shapeDef, const CollisionPart& part, const PhysicsBodyDesc& desc, bool dynamic,
                          const PhysicsSurfaceCatalog* catalog)
        {
            shapeDef = b3DefaultShapeDef();
            const bool sensor = part.sensor || desc.sensor;
            const uint32_t surfaceId = part.surfaceId != 0 ? part.surfaceId : desc.surfaceId;
            float density     = desc.density;
            float friction    = desc.friction;
            float restitution = desc.restitution;
            PhysicsSurfaceCatalog::applyCatalogMaterial(catalog, surfaceId, density, friction, restitution);
            PhysicsSurfaceCatalog::clampMaterial(density, friction, restitution);
            shapeDef.isSensor = sensor;
            shapeDef.density  = (dynamic && !sensor) ? density : 0.0f;
            shapeDef.baseMaterial.friction       = friction;
            shapeDef.baseMaterial.restitution    = restitution;
            shapeDef.baseMaterial.userMaterialId = surfaceId;
            if (part.categoryBits != 0)
                shapeDef.filter.categoryBits = part.categoryBits;
            if (part.maskBits != 0)
                shapeDef.filter.maskBits = part.maskBits;
        }

        bool createBoxOnBody(b3BodyId bodyId, const CollisionPart& part, const b3ShapeDef& shapeDef)
        {
            const Math::Vector3f hx = part.halfExtents;
            if (!(hx.x > 0.0f) || !(hx.y > 0.0f) || !(hx.z > 0.0f))
                return false;
            b3Transform xf;
            xf.p                  = toB3(part.localPos);
            xf.q                  = toB3(part.localRot);
            const b3BoxHull hull  = b3MakeTransformedBoxHull(hx.x, hx.y, hx.z, xf);
            const b3ShapeId sid   = b3CreateHullShape(bodyId, &shapeDef, &hull.base);
            return b3Shape_IsValid(sid);
        }

        bool createSphereOnBody(b3BodyId bodyId, const CollisionPart& part, const b3ShapeDef& shapeDef)
        {
            if (!(part.radius > 0.0f))
                return false;
            b3Sphere sphere;
            sphere.center       = toB3(part.localPos);
            sphere.radius       = part.radius;
            const b3ShapeId sid = b3CreateSphereShape(bodyId, &shapeDef, &sphere);
            return b3Shape_IsValid(sid);
        }

        bool createCapsuleOnBody(b3BodyId bodyId, const CollisionPart& part, const b3ShapeDef& shapeDef)
        {
            if (!(part.radius > 0.0f))
                return false;
            Math::Quaternion rot = part.localRot;
            rot.Normalize();
            const Math::Vector3f a = part.localPos + rot.Rotate(part.capsuleA);
            const Math::Vector3f b = part.localPos + rot.Rotate(part.capsuleB);
            b3Capsule cap;
            cap.center1         = toB3(a);
            cap.center2         = toB3(b);
            cap.radius          = part.radius;
            const b3ShapeId sid = b3CreateCapsuleShape(bodyId, &shapeDef, &cap);
            return b3Shape_IsValid(sid);
        }

        bool createHullOnBody(b3BodyId bodyId, const CollisionPart& part, const b3ShapeDef& shapeDef)
        {
            if (part.hullPoints.size() < 4)
                return false;
            std::vector<b3Vec3> pts;
            pts.reserve(part.hullPoints.size());
            for (const Math::Vector3f& p : part.hullPoints)
                pts.push_back(toB3(p));
            int maxVerts = part.maxHullVerts;
            if (maxVerts < 4)
                maxVerts = 4;
            b3HullData* hull = b3CreateHull(pts.data(), static_cast<int>(pts.size()), maxVerts);
            if (!hull)
                return false;
            const b3ShapeId sid = b3CreateHullShape(bodyId, &shapeDef, hull);
            b3DestroyHull(hull);
            return b3Shape_IsValid(sid);
        }

        bool createAabbBoxFallback(b3BodyId bodyId, const std::vector<Math::Vector3f>& pts, const b3ShapeDef& shapeDef)
        {
            Math::AABox3f box = Math::AABox3f::Empty();
            for (const Math::Vector3f& p : pts)
                box.ExpandToInclude(p);
            if (!box.IsValid())
                return false;
            CollisionPart fallback;
            fallback.geom        = CollisionGeom::Box;
            fallback.localPos    = box.Center();
            fallback.halfExtents = box.Extents();
            if (fallback.halfExtents.x < 1.0e-4f)
                fallback.halfExtents.x = 1.0e-4f;
            if (fallback.halfExtents.y < 1.0e-4f)
                fallback.halfExtents.y = 1.0e-4f;
            if (fallback.halfExtents.z < 1.0e-4f)
                fallback.halfExtents.z = 1.0e-4f;
            return createBoxOnBody(bodyId, fallback, shapeDef);
        }

        // Mesh collision only generates contacts on static bodies. The mesh data is owned by the
        // caller and must outlive the shape.
        bool createMeshOnBody(b3BodyId bodyId, const CollisionPart& part, const b3ShapeDef& shapeDef, bool staticBody, std::vector<b3MeshData*>& outMeshes)
        {
            if (!staticBody)
            {
                DE_LOG_WARN(LogCategory::Collision, "PhysicsWorld: mesh parts are static only");
                return false;
            }
            const size_t vertCount = part.meshPositions.size();
            const size_t indexCount = part.meshIndices.size();
            if (vertCount < 3 || indexCount < 3 || indexCount % 3 != 0)
                return false;
            if (vertCount > static_cast<size_t>(INT32_MAX) || (indexCount / 3) > static_cast<size_t>(INT32_MAX))
                return false;
            std::vector<b3Vec3>  verts(vertCount);
            std::vector<int32_t> indices;
            indices.reserve(indexCount);
            for (size_t i = 0; i < vertCount; ++i)
                verts[i] = toB3(part.meshPositions[i]);
            for (uint32_t ix : part.meshIndices)
            {
                if (ix >= vertCount)
                    return false;
                indices.push_back(static_cast<int32_t>(ix));
            }

            b3MeshDef def{};
            def.vertices      = verts.data();
            def.indices       = indices.data();
            def.vertexCount   = static_cast<int>(vertCount);
            def.triangleCount = static_cast<int>(indexCount / 3);
            def.weldVertices  = true;
            def.weldTolerance = 1.0e-4f;
            def.identifyEdges = true;
            b3MeshData* mesh  = b3CreateMesh(&def, nullptr, 0);
            if (!mesh)
            {
                DE_LOG_WARN(LogCategory::Collision, "PhysicsWorld: b3CreateMesh failed");
                return false;
            }
            const b3ShapeId sid = b3CreateMeshShape(bodyId, &shapeDef, mesh, b3Vec3{ 1.0f, 1.0f, 1.0f });
            if (!b3Shape_IsValid(sid))
            {
                b3DestroyMesh(mesh);
                return false;
            }
            outMeshes.push_back(mesh);
            return true;
        }

        bool attachPart(b3BodyId bodyId, const CollisionPart& part, const PhysicsBodyDesc& desc, bool dynamic,
                        const PhysicsSurfaceCatalog* catalog, bool staticBody, std::vector<b3MeshData*>& outMeshes)
        {
            if (!finitePart(part))
            {
                DE_LOG_WARN(LogCategory::Collision, "PhysicsWorld: skipping collision part with non-finite geometry");
                return false;
            }
            b3ShapeDef shapeDef;
            fillShapeDef(shapeDef, part, desc, dynamic, catalog);
            switch (part.geom)
            {
            case CollisionGeom::Box:
                return createBoxOnBody(bodyId, part, shapeDef);
            case CollisionGeom::Sphere:
                return createSphereOnBody(bodyId, part, shapeDef);
            case CollisionGeom::Capsule:
                return createCapsuleOnBody(bodyId, part, shapeDef);
            case CollisionGeom::Hull:
                if (createHullOnBody(bodyId, part, shapeDef))
                    return true;
                DE_LOG_WARN(LogCategory::Collision, "PhysicsWorld: hull create failed; falling back to AABB box");
                return createAabbBoxFallback(bodyId, part.hullPoints, shapeDef);
            case CollisionGeom::Mesh:
                return createMeshOnBody(bodyId, part, shapeDef, staticBody, outMeshes);
            case CollisionGeom::HeightField:
            case CollisionGeom::Compound:
            case CollisionGeom::None:
            default:
                DE_LOG_WARN(LogCategory::Collision, "PhysicsWorld: skipping unsupported collision geom {}", static_cast<unsigned>(part.geom));
                return false;
            }
        }
    } // namespace

    PhysicsWorld::~PhysicsWorld()
    {
        destroy();
    }

    PhysicsWorld::PhysicsWorld(PhysicsWorld&& other) noexcept
        : m_id(other.m_id)
        , m_desc(other.m_desc)
        , m_accum(other.m_accum)
        , m_droppedStepWarned(other.m_droppedStepWarned)
        , m_surfaces(other.m_surfaces == &other.m_ownedSurfaces ? nullptr : other.m_surfaces)
        , m_ownedSurfaces(std::move(other.m_ownedSurfaces))
        , m_bound(std::move(other.m_bound))
        , m_boundByEntity(std::move(other.m_boundByEntity))
        , m_boundByBody(std::move(other.m_boundByBody))
        , m_heightFields(std::move(other.m_heightFields))
        , m_meshes(std::move(other.m_meshes))
    {
        other.resetState();
    }

    PhysicsWorld& PhysicsWorld::operator=(PhysicsWorld&& other) noexcept
    {
        if (this == &other)
            return *this;
        destroy();
        m_id                 = other.m_id;
        m_desc               = other.m_desc;
        m_accum              = other.m_accum;
        m_droppedStepWarned  = other.m_droppedStepWarned;
        m_surfaces           = other.m_surfaces == &other.m_ownedSurfaces ? nullptr : other.m_surfaces;
        m_ownedSurfaces      = std::move(other.m_ownedSurfaces);
        m_bound              = std::move(other.m_bound);
        m_boundByEntity      = std::move(other.m_boundByEntity);
        m_boundByBody        = std::move(other.m_boundByBody);
        m_heightFields       = std::move(other.m_heightFields);
        m_meshes             = std::move(other.m_meshes);
        other.resetState();
        return *this;
    }

    void PhysicsWorld::resetState()
    {
        m_id                  = kNullPhysicsWorld;
        m_desc                = {};
        m_accum               = 0.0f;
        m_droppedStepWarned   = false;
        m_surfaces            = nullptr;
        m_ownedSurfaces.clear();
        m_bound.clear();
        m_boundByEntity.clear();
        m_boundByBody.clear();
        m_heightFields.clear();
        m_meshes.clear();
    }

    bool PhysicsWorld::create(const PhysicsWorldDesc& desc)
    {
        installAssertHook();
        destroy();

        if (!(desc.timeStep > 0.0f) || !std::isfinite(desc.timeStep) || desc.subSteps < 1 || desc.maxSteps < 1)
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: invalid step settings (dt={}, sub={}, max={})", desc.timeStep, desc.subSteps, desc.maxSteps);
            return false;
        }
        if (!std::isfinite(desc.gravity))
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: gravity must be finite");
            return false;
        }

        b3WorldDef def       = b3DefaultWorldDef();
        def.gravity          = {0.0f, -desc.gravity, 0.0f};
        def.workerCount      = 1;
        def.enableSleep      = desc.enableSleep;
        def.enableContinuous = true;
        attachPhysicsDebugCallbacks(def);

        const b3WorldId worldId = b3CreateWorld(&def);
        if (!b3World_IsValid(worldId))
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: b3CreateWorld failed");
            return false;
        }

        m_id    = b3StoreWorldId(worldId);
        m_desc  = desc;
        m_accum = 0.0f;
        if (!m_surfaces)
            m_ownedSurfaces.loadFromContent();
        DE_LOG_INFO(LogCategory::Collision, "PhysicsWorld: created (enabled={}, gravity={})", desc.enabled, desc.gravity);
        return true;
    }

    void PhysicsWorld::destroy()
    {
        if (m_id == kNullPhysicsWorld)
            return;
        const b3WorldId worldId = loadWorld(m_id);
        if (b3World_IsValid(worldId))
            b3DestroyWorld(worldId);
        for (HeightFieldSlot& slot : m_heightFields)
            b3DestroyHeightField(static_cast<b3HeightFieldData*>(slot.data));
        for (MeshSlot& slot : m_meshes)
            b3DestroyMesh(static_cast<b3MeshData*>(slot.data));
        resetState();
    }

    bool PhysicsWorld::valid() const
    {
        if (m_id == kNullPhysicsWorld)
            return false;
        return b3World_IsValid(loadWorld(m_id));
    }

    bool PhysicsWorld::enabled() const
    {
        return m_desc.enabled;
    }

    bool PhysicsWorld::step(float dt)
    {
        if (!m_desc.enabled)
            return true;
        if (!valid())
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: step on invalid world");
            return false;
        }
        if (dt <= 0.0f)
            return true;

        FixedStepAccumulator fixed{ m_accum };
        const int            steps = fixed.advance(dt, m_desc.timeStep, m_desc.maxSteps);
        for (int i = 0; i < steps; ++i)
        {
            b3World_Step(loadWorld(m_id), m_desc.timeStep, m_desc.subSteps);
            captureBoundPoses(false);
        }
        m_accum = fixed.accum;
        if (fixed.lastDropped && !m_droppedStepWarned)
        {
            m_droppedStepWarned = true;
            DE_LOG_WARN(LogCategory::Collision, "PhysicsWorld: a {:.3f}s step needed more than {} fixed steps; the rest was dropped (warns once)", dt, m_desc.maxSteps);
        }
        return true;
    }

    bool PhysicsWorld::step(float dt, World& world)
    {
        unbindDead(world);
        return step(dt);
    }

    PhysicsBodyId PhysicsWorld::createBox(const PhysicsBoxDesc& desc)
    {
        if (!valid())
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: createBox on invalid world");
            return kNullPhysicsBody;
        }

        if (!finite3(desc.position) || !finiteQuat(desc.rotation))
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: createBox pose must be finite");
            return kNullPhysicsBody;
        }
        if (!finiteScalars(desc.density, desc.friction, 0.0f))
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: createBox density and friction must be finite");
            return kNullPhysicsBody;
        }
        const Math::Vector3f hx = bakeBoxHalfExtents(desc.halfExtents, desc.scale);
        if (!(hx.x > 0.0f) || !(hx.y > 0.0f) || !(hx.z > 0.0f) || !finite3(hx))
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: createBox half-extents must be positive ({}, {}, {})", hx.x, hx.y, hx.z);
            return kNullPhysicsBody;
        }

        Math::Quaternion rot = desc.rotation;
        rot.Normalize();

        b3BodyDef bodyDef = b3DefaultBodyDef();
        bodyDef.type      = desc.dynamic ? b3_dynamicBody : b3_staticBody;
        bodyDef.position  = toB3Pos(desc.position);
        bodyDef.rotation  = toB3(rot);

        const b3BodyId bodyId = b3CreateBody(loadWorld(m_id), &bodyDef);
        if (!b3Body_IsValid(bodyId))
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: b3CreateBody failed");
            return kNullPhysicsBody;
        }

        b3BoxHull  hull     = b3MakeBoxHull(hx.x, hx.y, hx.z);
        b3ShapeDef shapeDef = b3DefaultShapeDef();
        shapeDef.density    = desc.dynamic ? desc.density : 0.0f;
        shapeDef.baseMaterial.friction = desc.friction;
        // Default bits include Terrain. A query that skips the height field would then miss this box.
        shapeDef.filter.categoryBits = static_cast<uint64_t>(PhysicsLayer::World);

        const b3ShapeId shapeId = b3CreateHullShape(bodyId, &shapeDef, &hull.base);
        if (!b3Shape_IsValid(shapeId))
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: b3CreateHullShape failed");
            b3DestroyBody(bodyId);
            return kNullPhysicsBody;
        }

        return b3StoreBodyId(bodyId);
    }

    namespace
    {
        b3HeightFieldData* buildHeightFieldData(const PhysicsHeightFieldDesc& desc)
        {
            if (!desc.heights || desc.countX < 2 || desc.countZ < 2)
            {
                DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: createHeightField needs at least 2x2 heights");
                return nullptr;
            }
            if (!(desc.cellSize > 0.0f) || !(desc.heightScale > 0.0f) || !std::isfinite(desc.cellSize) || !std::isfinite(desc.heightScale))
            {
                DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: createHeightField cellSize/heightScale must be positive and finite");
                return nullptr;
            }
            if (!finite3(desc.origin) || !std::isfinite(desc.friction))
            {
                DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: createHeightField origin and friction must be finite");
                return nullptr;
            }

            // The min and max set Box3D's 16-bit quantization range, so one NaN breaks the whole
            // field. Non-finite samples take the lowest finite height.
            const size_t       count = static_cast<size_t>(desc.countX) * desc.countZ;
            std::vector<float> heights(desc.heights, desc.heights + count);
            float              minH       = 0.0f;
            float              maxH       = 0.0f;
            size_t             finiteSeen = 0;
            for (float h : heights)
            {
                if (!std::isfinite(h))
                    continue;
                minH = finiteSeen == 0 ? h : std::min(minH, h);
                maxH = finiteSeen == 0 ? h : std::max(maxH, h);
                ++finiteSeen;
            }
            if (finiteSeen == 0)
            {
                DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: createHeightField has no finite heights");
                return nullptr;
            }
            if (finiteSeen < count)
            {
                for (float& h : heights)
                {
                    if (!std::isfinite(h))
                        h = minH;
                }
                DE_LOG_WARN(LogCategory::Collision, "PhysicsWorld: createHeightField replaced {} non-finite heights with {}", count - finiteSeen, minH);
            }

            std::vector<uint8_t> materials;
            if (desc.holes)
            {
                const size_t cells = static_cast<size_t>(desc.countX - 1) * (desc.countZ - 1);
                materials.resize(cells, 0);
                for (size_t i = 0; i < cells; ++i)
                {
                    if (desc.holes[i] != 0)
                        materials[i] = B3_HEIGHT_FIELD_HOLE;
                }
            }

            b3HeightFieldDef hfDef{};
            hfDef.heights             = heights.data();
            hfDef.materialIndices     = materials.empty() ? nullptr : materials.data();
            hfDef.scale               = { desc.cellSize, desc.heightScale, desc.cellSize };
            hfDef.countX              = static_cast<int>(desc.countX);
            hfDef.countZ              = static_cast<int>(desc.countZ);
            hfDef.globalMinimumHeight = minH;
            hfDef.globalMaximumHeight = maxH;
            hfDef.clockwiseWinding    = false;

            b3HeightFieldData* hfData = b3CreateHeightField(&hfDef);
            if (!hfData)
                DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: b3CreateHeightField failed");
            return hfData;
        }

        bool attachHeightFieldShape(b3BodyId bodyId, const b3HeightFieldData* hfData, float friction)
        {
            b3ShapeDef shapeDef            = b3DefaultShapeDef();
            shapeDef.density               = 0.0f; // static: no mass
            shapeDef.baseMaterial.friction = friction;
            shapeDef.filter.categoryBits   = static_cast<uint64_t>(PhysicsLayer::World) | static_cast<uint64_t>(PhysicsLayer::Terrain);
            const b3ShapeId shapeId        = b3CreateHeightFieldShape(bodyId, &shapeDef, hfData);
            if (!b3Shape_IsValid(shapeId))
            {
                DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: b3CreateHeightFieldShape failed");
                return false;
            }
            return true;
        }
    } // namespace

    PhysicsBodyId PhysicsWorld::createHeightField(const PhysicsHeightFieldDesc& desc)
    {
        if (!valid())
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: createHeightField on invalid world");
            return kNullPhysicsBody;
        }
        b3HeightFieldData* hfData = buildHeightFieldData(desc);
        if (!hfData)
            return kNullPhysicsBody;

        b3BodyDef bodyDef = b3DefaultBodyDef();
        bodyDef.type      = b3_staticBody;
        bodyDef.position  = toB3Pos(desc.origin);

        const b3BodyId bodyId = b3CreateBody(loadWorld(m_id), &bodyDef);
        if (!b3Body_IsValid(bodyId))
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: b3CreateBody failed (height field)");
            b3DestroyHeightField(hfData);
            return kNullPhysicsBody;
        }
        if (!attachHeightFieldShape(bodyId, hfData, desc.friction))
        {
            b3DestroyBody(bodyId);
            b3DestroyHeightField(hfData);
            return kNullPhysicsBody;
        }

        const PhysicsBodyId id = b3StoreBodyId(bodyId);
        m_heightFields.push_back({ id, hfData });
        return id;
    }

    bool PhysicsWorld::replaceHeightField(PhysicsBodyId id, const PhysicsHeightFieldDesc& desc)
    {
        if (!bodyValid(id))
            return false;
        HeightFieldSlot* slot = nullptr;
        for (HeightFieldSlot& s : m_heightFields)
        {
            if (s.body == id)
                slot = &s;
        }
        if (!slot)
            return false;
        b3HeightFieldData* hfData = buildHeightFieldData(desc);
        if (!hfData)
            return false;

        // The old shape borrows the old data, so it goes first.
        const b3BodyId bodyId = loadBody(id);
        std::vector<b3ShapeId> shapes(static_cast<size_t>(b3Body_GetShapeCount(bodyId)));
        if (!shapes.empty())
            b3Body_GetShapes(bodyId, shapes.data(), static_cast<int>(shapes.size()));
        for (b3ShapeId shape : shapes)
            b3DestroyShape(shape, false);
        b3DestroyHeightField(static_cast<b3HeightFieldData*>(slot->data));
        slot->data = hfData;

        b3Body_SetTransform(bodyId, toB3Pos(desc.origin), b3Quat_identity);
        return attachHeightFieldShape(bodyId, hfData, desc.friction);
    }

    bool PhysicsWorld::isTerrainBody(PhysicsBodyId id) const
    {
        if (id == kNullPhysicsBody)
            return false;
        for (const HeightFieldSlot& slot : m_heightFields)
        {
            if (slot.body == id)
                return true;
        }
        return false;
    }

    bool PhysicsWorld::createBody(World& world, Entity e, const PhysicsBodyDesc& requested)
    {
        PhysicsBodyDesc desc   = requested;
        desc.density           = clampLimit(desc.density, kMinDensity, kMaxDensity);
        desc.friction          = clampLimit(desc.friction, 0.0f, kMaxFriction);
        desc.restitution       = clampLimit(desc.restitution, 0.0f, 1.0f);
        desc.linearDamping     = clampLimit(desc.linearDamping, 0.0f, kMaxDamping);
        desc.angularDamping    = clampLimit(desc.angularDamping, 0.0f, kMaxDamping);
        desc.gravityScale      = clampLimit(desc.gravityScale, kMinGravityScale, kMaxGravityScale);

        if (!valid())
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: createBody on invalid world");
            return false;
        }
        if (!world.alive(e))
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: createBody on dead entity");
            return false;
        }
        const TransformComponent* xf = world.get<TransformComponent>(e);
        if (!xf)
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: createBody requires TransformComponent");
            return false;
        }
        if (!finite3(xf->position) || !finiteQuat(xf->rotation) || !finite3(xf->scale))
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: createBody transform must be finite");
            return false;
        }
        if (!desc.shape || !desc.shape->valid())
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: createBody missing CollisionShape");
            return false;
        }

        if (!finiteBodyScalars(desc))
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: createBody density, friction, restitution, damping and gravity scale must be finite");
            return false;
        }

        if (isBound(e))
            destroyBody(world, e);

        PhysicsBodyMode mode = desc.mode;
        if (mode == PhysicsBodyMode::None)
            mode = modeFromHint(desc.shape->bodyHint());

        Math::Quaternion rot = xf->rotation;
        rot.Normalize();

        b3BodyDef bodyDef = b3DefaultBodyDef();
        bodyDef.type           = bodyTypeFromMode(mode);
        bodyDef.position       = toB3Pos(xf->position);
        bodyDef.rotation       = toB3(rot);
        bodyDef.linearDamping  = desc.linearDamping;
        bodyDef.angularDamping = desc.angularDamping;
        bodyDef.gravityScale   = desc.gravityScale;
        bodyDef.userData       = reinterpret_cast<void*>(static_cast<uintptr_t>(e.id()));
        if (desc.fixedRotation)
        {
            bodyDef.motionLocks.angularX = true;
            bodyDef.motionLocks.angularY = true;
            bodyDef.motionLocks.angularZ = true;
        }

        const b3BodyId bodyId = b3CreateBody(loadWorld(m_id), &bodyDef);
        if (!b3Body_IsValid(bodyId))
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: b3CreateBody failed");
            return false;
        }

        const bool dynamic    = bodyDef.type == b3_dynamicBody;
        const bool staticBody = bodyDef.type == b3_staticBody;
        int                    attached = 0;
        std::vector<b3MeshData*> meshes;
        for (const CollisionPart& part : desc.shape->parts())
        {
            if (attachPart(bodyId, part, desc, dynamic, surfaceCatalog(), staticBody, meshes))
                ++attached;
        }
        if (attached == 0)
        {
            DE_LOG_ERROR(LogCategory::Collision, "PhysicsWorld: createBody attached no shapes");
            b3DestroyBody(bodyId);
            for (b3MeshData* mesh : meshes)
                b3DestroyMesh(mesh);
            return false;
        }

        const PhysicsBodyId stored = b3StoreBodyId(bodyId);
        for (b3MeshData* mesh : meshes)
            m_meshes.push_back({ stored, mesh });
        PhysicsBodyComponent comp;
        comp.mode       = mode;
        comp.body       = stored;
        comp.shapeAsset = desc.shapeAsset;
        comp.surfaceId  = desc.surfaceId;
        comp.sensor     = desc.sensor;
        comp.valid      = true;
        world.emplace<PhysicsBodyComponent>(e, comp);

        BoundBody bound;
        bound.entity = e;
        bound.body   = stored;
        m_bound.push_back(bound);
        registerBound(m_bound.size() - 1);
        captureBoundPose(m_bound.back(), true);
        return true;
    }

    void PhysicsWorld::destroyBody(PhysicsBodyId id)
    {
        if (!bodyValid(id))
            return;
        b3DestroyBody(loadBody(id));
        releaseOwnedData(id);
        const int bound = findBoundBody(id);
        if (bound >= 0)
            removeBoundAt(static_cast<size_t>(bound));
    }

    void PhysicsWorld::destroyBody(World& world, PhysicsBodyId id)
    {
        Entity e{};
        const int bound = findBoundBody(id);
        if (bound >= 0)
            e = m_bound[static_cast<size_t>(bound)].entity;
        destroyBody(id);
        if (!e.valid() || !world.alive(e))
            return;
        if (PhysicsBodyComponent* c = world.get<PhysicsBodyComponent>(e))
        {
            if (c->body == id)
            {
                c->body  = kNullPhysicsBody;
                c->valid = false;
            }
        }
    }

    void PhysicsWorld::destroyBody(Entity e)
    {
        const int idx = findBound(e);
        if (idx < 0)
            return;
        unbindIndex(static_cast<size_t>(idx));
    }

    void PhysicsWorld::destroyBody(World& world, Entity e)
    {
        destroyBody(e);
        if (!world.alive(e))
            return;
        if (PhysicsBodyComponent* c = world.get<PhysicsBodyComponent>(e))
        {
            c->body  = kNullPhysicsBody;
            c->valid = false;
        }
    }

    bool PhysicsWorld::bodyValid(PhysicsBodyId id) const
    {
        if (id == kNullPhysicsBody || !valid())
            return false;
        return b3Body_IsValid(loadBody(id));
    }

    bool PhysicsWorld::isBound(Entity e) const
    {
        return findBound(e) >= 0;
    }

    PhysicsBodyId PhysicsWorld::bodyOf(Entity e) const
    {
        const int idx = findBound(e);
        if (idx < 0)
            return kNullPhysicsBody;
        return m_bound[static_cast<size_t>(idx)].body;
    }

    bool PhysicsWorld::getBodyPose(PhysicsBodyId id, Math::Vector3f& position, Math::Quaternion& rotation) const
    {
        if (!bodyValid(id))
            return false;
        const b3BodyId bodyId = loadBody(id);
        position              = fromB3Pos(b3Body_GetPosition(bodyId));
        rotation              = fromB3(b3Body_GetRotation(bodyId));
        return true;
    }

    bool PhysicsWorld::setBodyPose(PhysicsBodyId id, const Math::Vector3f& position, const Math::Quaternion& rotation)
    {
        if (!bodyValid(id))
            return false;
        static bool s_warned = false;
        if (!finite3(position) || !finiteQuat(rotation))
            return rejectNonFinite(s_warned, "setBodyPose pose");
        Math::Quaternion rot = rotation;
        const float      mag = rot.x * rot.x + rot.y * rot.y + rot.z * rot.z + rot.w * rot.w;
        if (mag < 1.0e-8f)
            rot = Math::Quaternion(1.0f, 0.0f, 0.0f, 0.0f);
        else
            rot.Normalize();
        b3Body_SetTransform(loadBody(id), toB3Pos(position), toB3(rot));
        snapTeleportedPose(id);
        return true;
    }

    void PhysicsWorld::clearBodyVelocity(PhysicsBodyId id)
    {
        if (!bodyValid(id))
            return;
        const b3BodyId body = loadBody(id);
        b3Body_SetLinearVelocity(body, b3Vec3{0.0f, 0.0f, 0.0f});
        b3Body_SetAngularVelocity(body, b3Vec3{0.0f, 0.0f, 0.0f});
    }

    bool PhysicsWorld::bodyAwake(PhysicsBodyId id) const
    {
        return bodyValid(id) && b3Body_IsAwake(loadBody(id));
    }

    bool PhysicsWorld::getBodyVelocity(PhysicsBodyId id, Math::Vector3f& linear, Math::Vector3f& angular) const
    {
        if (!bodyValid(id))
            return false;
        const b3BodyId body = loadBody(id);
        linear              = fromB3(b3Body_GetLinearVelocity(body));
        angular             = fromB3(b3Body_GetAngularVelocity(body));
        return true;
    }

    bool PhysicsWorld::setBodyVelocity(PhysicsBodyId id, const Math::Vector3f& linear, const Math::Vector3f& angular)
    {
        if (!bodyValid(id))
            return false;
        static bool s_warned = false;
        if (!finite3(linear) || !finite3(angular))
            return rejectNonFinite(s_warned, "setBodyVelocity velocity");
        const b3BodyId body = loadBody(id);
        if (b3Body_GetType(body) != b3_dynamicBody)
            return false;
        b3Body_SetLinearVelocity(body, toB3(linear));
        b3Body_SetAngularVelocity(body, toB3(angular));
        return true;
    }

    bool PhysicsWorld::moveKinematicTo(PhysicsBodyId id, const Math::Vector3f& position, const Math::Quaternion& rotation, float dt)
    {
        if (!bodyValid(id) || !(dt > 1.0e-6f) || !std::isfinite(dt))
            return false;
        static bool s_warned = false;
        if (!finite3(position) || !finiteQuat(rotation))
            return rejectNonFinite(s_warned, "moveKinematicTo target");
        const b3BodyId body = loadBody(id);
        if (b3Body_GetType(body) != b3_kinematicBody)
            return false;

        Math::Quaternion rot = rotation;
        const float      mag = rot.x * rot.x + rot.y * rot.y + rot.z * rot.z + rot.w * rot.w;
        if (mag < 1.0e-8f)
            rot = Math::Quaternion(1.0f, 0.0f, 0.0f, 0.0f);
        else
            rot.Normalize();

        b3WorldTransform target;
        target.p = toB3Pos(position);
        target.q = toB3(rot);
        b3Body_SetTargetTransform(body, target, dt, true);
        return true;
    }

    float PhysicsWorld::pendingStepTime(float frameDt) const
    {
        if (!m_desc.enabled || !valid())
            return 0.0f;
        FixedStepAccumulator fixed{ m_accum };
        return static_cast<float>(fixed.advance(frameDt, m_desc.timeStep, m_desc.maxSteps)) * m_desc.timeStep;
    }

    bool PhysicsWorld::driveKinematic(PhysicsBodyId id, const Math::Vector3f& position, const Math::Quaternion& rotation, float frameDt)
    {
        if (!bodyValid(id))
            return false;
        const b3BodyId body = loadBody(id);
        if (b3Body_GetType(body) != b3_kinematicBody)
            return setBodyPose(id, position, rotation);
        const float simDt = pendingStepTime(frameDt);
        if (simDt <= 0.0f)
            return true;
        const Math::Vector3f current = fromB3Pos(b3Body_GetPosition(body));
        const Math::Vector3f delta   = position - current;
        const float          limit   = kKinematicTeleportSpeed * simDt;
        if (delta.x * delta.x + delta.y * delta.y + delta.z * delta.z > limit * limit)
        {
            if (!setBodyPose(id, position, rotation))
                return false;
            clearBodyVelocity(id);
            return true;
        }
        return moveKinematicTo(id, position, rotation, simDt);
    }

    namespace
    {
        struct MoverIgnore
        {
            PhysicsBodyId id         = kNullPhysicsBody;
            PhysicsBodyId id2        = kNullPhysicsBody;
            bool          staticOnly = false;
            bool          terrain    = false; // id or id2 is a terrain height field
        };

        bool isTerrainShape(b3ShapeId shape)
        {
            return (b3Shape_GetFilter(shape).categoryBits & static_cast<uint64_t>(PhysicsLayer::Terrain)) != 0;
        }

        bool acceptMoverShape(b3ShapeId shape, void* context)
        {
            if (!b3Shape_IsValid(shape) || b3Shape_IsSensor(shape))
                return false;
            // Dynamics are pushed by the kinematic player sweep. Stopping on them
            // keeps the player from ever touching the body.
            const b3BodyType type = b3Body_GetType(b3Shape_GetBody(shape));
            if (type == b3_dynamicBody)
                return false;
            const auto* ignore = static_cast<const MoverIgnore*>(context);
            if (!ignore)
                return true;
            if (ignore->staticOnly && type != b3_staticBody)
                return false;
            if (ignore->terrain && isTerrainShape(shape))
                return false;
            const PhysicsBodyId bodyId = b3StoreBodyId(b3Shape_GetBody(shape));
            return bodyId != ignore->id && bodyId != ignore->id2;
        }

        struct RayClip
        {
            PhysicsBodyId  ignore  = kNullPhysicsBody;
            PhysicsBodyId  ignore2 = kNullPhysicsBody;
            bool           terrain = false; // ignore or ignore2 is a terrain height field
            bool           hit     = false;
            float          fraction = 1.0f;
            Math::Vector3f point{ 0.0f, 0.0f, 0.0f };
            Math::Vector3f normal{ 0.0f, 1.0f, 0.0f };
        };

        float acceptCameraRay(b3ShapeId shapeId, b3Pos point, b3Vec3 normal, float fraction, uint64_t, int, int, void* context)
        {
            if (fraction <= 0.0f)
                return -1.0f;
            if (!b3Shape_IsValid(shapeId) || b3Shape_IsSensor(shapeId))
                return -1.0f;
            auto* clip = static_cast<RayClip*>(context);
            if (!clip)
                return -1.0f;
            const PhysicsBodyId bodyId = b3StoreBodyId(b3Shape_GetBody(shapeId));
            if ((clip->ignore != kNullPhysicsBody && bodyId == clip->ignore) || (clip->ignore2 != kNullPhysicsBody && bodyId == clip->ignore2))
                return -1.0f;
            if (clip->terrain && isTerrainShape(shapeId))
                return -1.0f;
            clip->hit      = true;
            clip->fraction = fraction;
            clip->point    = fromB3Pos(point);
            clip->normal   = fromB3(normal);
            return fraction;
        }

        struct MoverShapeClip
        {
            MoverIgnore    ignore;
            float          length     = 0.0f;
            float          maxTravel  = 0.0f;
            float          best       = 1.0f;
            bool           sawOverlap = false;
            bool           separated  = false;
            Math::Vector3f normal{ 0.0f, 0.0f, 0.0f };
        };

        // -1 keeps walking. 0 would stop on whichever shape the tree visits first.
        float acceptMoverNormal(b3ShapeId shapeId, b3Pos, b3Vec3 normal, float fraction, uint64_t, int, int, void* context)
        {
            auto* clip = static_cast<MoverShapeClip*>(context);
            if (!clip || !acceptMoverShape(shapeId, &clip->ignore))
                return -1.0f;
            if (!std::isfinite(fraction) || fraction > 1.0f)
                return -1.0f;
            if (!(fraction > 0.0f))
            {
                clip->sawOverlap = true;
                return -1.0f;
            }
            if (fraction * clip->length > clip->maxTravel)
                return -1.0f;
            if (clip->separated && !(fraction < clip->best))
                return -1.0f;

            clip->separated = true;
            clip->best      = fraction;
            clip->normal    = fromB3(normal);
            return fraction;
        }
    }

    float PhysicsWorld::clipMover(const MoverCast& cast) const
    {
        if (!valid())
            return 1.0f;
        if (cast.radius <= 1.0e-4f)
            return 1.0f;
        const float lenSq = cast.translation.x * cast.translation.x + cast.translation.y * cast.translation.y + cast.translation.z * cast.translation.z;
        if (lenSq < 1.0e-10f)
            return 1.0f;

        float bottom = cast.bottom;
        float top    = cast.top;
        if (top < bottom)
        {
            const float swap = bottom;
            bottom           = top;
            top              = swap;
        }
        const float minSpan = bottom + 2.0f * cast.radius;
        if (top < minSpan)
            top = minSpan;

        b3Capsule capsule;
        capsule.center1 = b3Vec3{0.0f, bottom + cast.radius, 0.0f};
        capsule.center2 = b3Vec3{0.0f, top - cast.radius, 0.0f};
        capsule.radius  = cast.radius;

        MoverIgnore ignore;
        ignore.id         = cast.ignore;
        ignore.id2        = cast.ignore2;
        ignore.staticOnly = cast.staticOnly;
        ignore.terrain    = isTerrainBody(cast.ignore) || isTerrainBody(cast.ignore2);
        const float fraction = b3World_CastMover(loadWorld(m_id), toB3Pos(cast.origin), &capsule, toB3(cast.translation), b3DefaultQueryFilter(),
                                                 &acceptMoverShape, &ignore);
        if (fraction < 0.0f)
            return 0.0f;
        if (fraction > 1.0f)
            return 1.0f;
        return fraction;
    }

    PhysicsWorld::MoverHit PhysicsWorld::clipMoverHit(const MoverCast& cast) const
    {
        MoverHit hit;
        hit.fraction = clipMover(cast);
        if (hit.fraction >= 1.0f)
            return hit;

        float bottom = cast.bottom;
        float top    = cast.top;
        if (top < bottom)
        {
            const float swap = bottom;
            bottom           = top;
            top              = swap;
        }
        const float minSpan = bottom + 2.0f * cast.radius;
        if (top < minSpan)
            top = minSpan;

        // b3ShapeProxy::points is borrowed for the cast.
        b3Vec3 centers[2];
        centers[0] = b3Vec3{ 0.0f, bottom + cast.radius, 0.0f };
        centers[1] = b3Vec3{ 0.0f, top - cast.radius, 0.0f };

        b3ShapeProxy proxy;
        proxy.points = centers;
        proxy.count  = 2;
        proxy.radius = cast.radius;

        const float length = std::sqrt(cast.translation.x * cast.translation.x + cast.translation.y * cast.translation.y + cast.translation.z * cast.translation.z);

        MoverShapeClip clip;
        clip.ignore.id         = cast.ignore;
        clip.ignore.id2        = cast.ignore2;
        clip.ignore.staticOnly = cast.staticOnly;
        clip.ignore.terrain    = isTerrainBody(cast.ignore) || isTerrainBody(cast.ignore2);
        clip.length            = length;
        clip.maxTravel         = hit.fraction * length + kMoverNormalPadMetres;

        b3World_CastShape(loadWorld(m_id), toB3Pos(cast.origin), &proxy, toB3(cast.translation), b3DefaultQueryFilter(), &acceptMoverNormal, &clip);

        if (clip.sawOverlap || !clip.separated)
            return hit;

        const Math::Vector3f& n = clip.normal;
        if (!std::isfinite(n.x) || !std::isfinite(n.y) || !std::isfinite(n.z))
            return hit;
        const float normalLen = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
        if (!(normalLen > 1.0e-4f))
            return hit;
        if (!(cast.translation.Dot(n) < 0.0f))
            return hit;

        hit.hasNormal = true;
        hit.normal    = n;
        return hit;
    }

    bool PhysicsWorld::probeGround(const GroundProbe& probe, float& outSurfaceY) const
    {
        if (!valid() || probe.radius <= 1.0e-4f || probe.maxDrop <= 0.0f)
            return false;

        b3Capsule ball;
        ball.center1 = b3Vec3{0.0f, 0.0f, 0.0f};
        ball.center2 = b3Vec3{0.0f, 0.01f, 0.0f};
        ball.radius  = probe.radius;

        MoverIgnore ignore;
        ignore.id         = probe.ignore;
        ignore.id2        = probe.ignore2;
        ignore.staticOnly = probe.staticOnly;
        ignore.terrain    = isTerrainBody(probe.ignore) || isTerrainBody(probe.ignore2);

        const Math::Vector3f down{0.0f, -probe.maxDrop, 0.0f};
        const float fraction = b3World_CastMover(loadWorld(m_id), toB3Pos(probe.from), &ball, toB3(down), b3DefaultQueryFilter(),
                                                 &acceptMoverShape, &ignore);
        if (fraction >= 1.0f)
            return false;

        outSurfaceY = probe.from.y - std::max(fraction, 0.0f) * probe.maxDrop - probe.radius;
        return true;
    }

    bool PhysicsWorld::castRay(const RayQuery& query, RayHit& out) const
    {
        out = {};
        if (!valid() || !(query.maxDistance > 1.0e-4f) || !std::isfinite(query.maxDistance) || !finite3(query.origin) || !finite3(query.direction))
            return false;
        const float lenSq = query.direction.x * query.direction.x + query.direction.y * query.direction.y + query.direction.z * query.direction.z;
        if (lenSq < 1.0e-10f)
            return false;
        const float          invLen = 1.0f / std::sqrt(lenSq);
        const Math::Vector3f dir{ query.direction.x * invLen, query.direction.y * invLen, query.direction.z * invLen };

        RayClip clip;
        clip.ignore  = query.ignore;
        clip.ignore2 = query.ignore2;
        clip.terrain = isTerrainBody(query.ignore) || isTerrainBody(query.ignore2);
        b3World_CastRay(loadWorld(m_id), toB3Pos(query.origin), toB3(dir * query.maxDistance), b3DefaultQueryFilter(), &acceptCameraRay, &clip);
        if (!clip.hit)
            return false;
        out.hit      = true;
        out.distance = clip.fraction * query.maxDistance;
        out.point    = clip.point;
        out.normal   = clip.normal;
        return true;
    }

    void PhysicsWorld::pushPoses(World& world, bool includeDynamic, Entity skip, float frameDt)
    {
        if (!valid())
            return;
        for (const BoundBody& bound : m_bound)
        {
            if (!world.alive(bound.entity))
                continue;
            if (skip.valid() && bound.entity.id() == skip.id())
                continue;
            const PhysicsBodyComponent* body = world.get<PhysicsBodyComponent>(bound.entity);
            const TransformComponent*   xf   = world.get<TransformComponent>(bound.entity);
            if (!body || !body->valid || !xf)
                continue;
            const bool dynamic = body->mode == PhysicsBodyMode::Dynamic;
            if (dynamic && !includeDynamic)
                continue;
            if (frameDt > 0.0f && body->mode != PhysicsBodyMode::Static && !dynamic)
            {
                driveKinematic(bound.body, xf->position, xf->rotation, frameDt);
                continue;
            }
            if (!setBodyPose(bound.body, xf->position, xf->rotation))
                continue;
            const b3BodyId id = loadBody(bound.body);
            b3Body_SetLinearVelocity(id, b3Vec3{0.0f, 0.0f, 0.0f});
            b3Body_SetAngularVelocity(id, b3Vec3{0.0f, 0.0f, 0.0f});
            if (dynamic)
                b3Body_SetAwake(id, true);
        }
    }

    void PhysicsWorld::writeDynamicPoses(World& world) const
    {
        if (!valid())
            return;
        for (const BoundBody& bound : m_bound)
        {
            if (!world.alive(bound.entity))
                continue;
            const PhysicsBodyComponent* body = world.get<PhysicsBodyComponent>(bound.entity);
            if (!body || !body->valid || body->mode != PhysicsBodyMode::Dynamic)
                continue;
            TransformComponent* xf = world.get<TransformComponent>(bound.entity);
            if (!xf)
                continue;
            float alpha = 0.0f;
            if (m_desc.timeStep > 0.0f && std::isfinite(m_accum) && std::isfinite(m_desc.timeStep))
            {
                alpha = m_accum / m_desc.timeStep;
                if (alpha < 0.0f)
                    alpha = 0.0f;
                if (alpha > 1.0f)
                    alpha = 1.0f;
            }
            Math::Vector3f   pos;
            Math::Quaternion rot;
            if (bound.hasPose)
            {
                const float one = 1.0f - alpha;
                pos             = bound.prev.position * one + bound.curr.position * alpha;
                rot             = Math::Quaternion::Slerp(bound.prev.rotation, bound.curr.rotation, alpha);
            }
            else if (!getBodyPose(bound.body, pos, rot))
                continue;
            xf->position = pos;
            xf->rotation = rot;
        }
    }

    Math::Vector3f PhysicsWorld::gravity() const
    {
        if (!valid())
            return Math::Vector3f(0.0f, -m_desc.gravity, 0.0f);
        return fromB3(b3World_GetGravity(loadWorld(m_id)));
    }

    void PhysicsWorld::setSurfaceCatalog(const PhysicsSurfaceCatalog* catalog)
    {
        m_surfaces = catalog;
    }

    const PhysicsSurfaceCatalog* PhysicsWorld::surfaceCatalog() const
    {
        return m_surfaces ? m_surfaces : &m_ownedSurfaces;
    }

    void PhysicsWorld::debugDraw(LineMeshData& out) const
    {
        out.positions.clear();
        out.indices.clear();
        if (!valid())
            return;
        debugDrawPhysicsWorld(loadWorld(m_id), out);
    }

    void PhysicsWorld::unbindDead(World& world)
    {
        for (size_t i = m_bound.size(); i > 0; --i)
        {
            if (!world.alive(m_bound[i - 1].entity))
                unbindIndex(i - 1);
        }
    }

    void PhysicsWorld::unbindIndex(size_t index)
    {
        if (index >= m_bound.size())
            return;
        const PhysicsBodyId id = m_bound[index].body;
        if (bodyValid(id))
            b3DestroyBody(loadBody(id));
        releaseOwnedData(id);
        removeBoundAt(index);
    }

    void PhysicsWorld::releaseOwnedData(PhysicsBodyId id)
    {
        for (size_t i = m_heightFields.size(); i > 0; --i)
        {
            if (m_heightFields[i - 1].body != id)
                continue;
            b3DestroyHeightField(static_cast<b3HeightFieldData*>(m_heightFields[i - 1].data));
            m_heightFields[i - 1] = m_heightFields.back();
            m_heightFields.pop_back();
        }
        for (size_t i = m_meshes.size(); i > 0; --i)
        {
            if (m_meshes[i - 1].body != id)
                continue;
            b3DestroyMesh(static_cast<b3MeshData*>(m_meshes[i - 1].data));
            m_meshes[i - 1] = m_meshes.back();
            m_meshes.pop_back();
        }
    }

    int PhysicsWorld::findBound(Entity e) const
    {
        if (!e.valid())
            return -1;
        const auto it = m_boundByEntity.find(e.id());
        if (it == m_boundByEntity.end())
            return -1;
        return static_cast<int>(it->second);
    }

    int PhysicsWorld::findBoundBody(PhysicsBodyId id) const
    {
        const auto it = m_boundByBody.find(id);
        if (it == m_boundByBody.end())
            return -1;
        return static_cast<int>(it->second);
    }

    void PhysicsWorld::registerBound(size_t index)
    {
        const BoundBody& bound = m_bound[index];
        if (bound.entity.valid())
            m_boundByEntity[bound.entity.id()] = index;
        if (bound.body != kNullPhysicsBody)
            m_boundByBody[bound.body] = index;
    }

    void PhysicsWorld::removeBoundAt(size_t index)
    {
        if (index >= m_bound.size())
            return;
        const BoundBody& leaving = m_bound[index];
        if (leaving.entity.valid())
            m_boundByEntity.erase(leaving.entity.id());
        m_boundByBody.erase(leaving.body);
        if (index + 1 != m_bound.size())
        {
            m_bound[index] = m_bound.back();
            registerBound(index);
        }
        m_bound.pop_back();
    }

    void PhysicsWorld::captureBoundPose(BoundBody& bound, bool teleport)
    {
        BoundPose pose;
        if (!getBodyPose(bound.body, pose.position, pose.rotation))
            return;
        if (teleport || !bound.hasPose)
        {
            bound.prev    = pose;
            bound.curr    = pose;
            bound.hasPose = true;
            return;
        }
        bound.prev = bound.curr;
        bound.curr = pose;
    }

    void PhysicsWorld::captureBoundPoses(bool teleport)
    {
        for (BoundBody& bound : m_bound)
            captureBoundPose(bound, teleport);
    }

    void PhysicsWorld::snapTeleportedPose(PhysicsBodyId id)
    {
        const int idx = findBoundBody(id);
        if (idx < 0)
            return;
        captureBoundPose(m_bound[static_cast<size_t>(idx)], true);
    }
} // namespace Dark::Physics
