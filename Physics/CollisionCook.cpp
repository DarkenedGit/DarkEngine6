#include "Physics/CollisionCook.h"
#include "Assets/AssetManager.h"
#include "Assets/Model.h"
#include "Core/Json.h"
#include "Core/Log.h"
#include "Math/MathHelper.h"
#include "Math/Vector4f.h"
#include "Physics/MeshWinding.h"
#include "Physics/PhysicsMath.h"

#include "third_party/nlohmann/json.hpp"

#include <box3d/box3d.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdint>
#include <cmath>

namespace Dark::Physics
{
    namespace
    {
        using json = nlohmann::json;

        constexpr std::uintmax_t kMaxJsonBytes   = 256u * 1024u;

        // path::string() throws on MSVC when a component is not representable in the active code page.
        std::string pathUtf8(const std::filesystem::path& path)
        {
            const std::u8string u8 = path.generic_u8string();
            return std::string(u8.begin(), u8.end());
        }
        constexpr uint32_t       kMaxHullPoints  = 4096;
        constexpr int            kMaxHullVerts   = 64;
        constexpr float          kPointEps       = 1.0e-5f;

        bool jsonToFloat(const json& v, float& out)
        {
            if (const auto* f = v.get_ptr<const json::number_float_t*>())
            {
                out = static_cast<float>(*f);
                return true;
            }
            if (const auto* i = v.get_ptr<const json::number_integer_t*>())
            {
                out = static_cast<float>(*i);
                return true;
            }
            if (const auto* u = v.get_ptr<const json::number_unsigned_t*>())
            {
                out = static_cast<float>(*u);
                return true;
            }
            return false;
        }

        bool jsonToInt(const json& v, int& out)
        {
            if (const auto* i = v.get_ptr<const json::number_integer_t*>())
            {
                out = static_cast<int>(*i);
                return true;
            }
            if (const auto* u = v.get_ptr<const json::number_unsigned_t*>())
            {
                if (*u > static_cast<json::number_unsigned_t>(INT_MAX))
                    return false;
                out = static_cast<int>(*u);
                return true;
            }
            return false;
        }

        bool readString(const json& obj, const char* key, std::string& out)
        {
            const auto it = obj.find(key);
            if (it == obj.end() || !it->is_string())
                return false;
            if (const auto* s = it->get_ptr<const json::string_t*>())
            {
                out = *s;
                return true;
            }
            return false;
        }

        bool readBool(const json& obj, const char* key, bool& out)
        {
            const auto it = obj.find(key);
            if (it == obj.end() || !it->is_boolean())
                return false;
            if (const auto* b = it->get_ptr<const json::boolean_t*>())
            {
                out = *b;
                return true;
            }
            return false;
        }

        bool readInt(const json& obj, const char* key, int& out)
        {
            const auto it = obj.find(key);
            if (it == obj.end())
                return false;
            return jsonToInt(*it, out);
        }

        Math::Vector3f transformPoint(const Math::Matrix4f& m, const Math::Vector3f& p)
        {
            const Math::Vector4f wp = m * Math::Vector4f(p.x, p.y, p.z, 1.0f);
            return Math::Vector3f(wp.x, wp.y, wp.z);
        }

        Math::Vector3f scalePoint(const Math::Vector3f& p, const Math::Vector3f& scale)
        {
            return Math::Vector3f(p.x * scale.x, p.y * scale.y, p.z * scale.z);
        }

        bool nearPoint(const Math::Vector3f& a, const Math::Vector3f& b)
        {
            return std::fabs(a.x - b.x) <= kPointEps && std::fabs(a.y - b.y) <= kPointEps && std::fabs(a.z - b.z) <= kPointEps;
        }

        // Sorted on a kPointEps grid, so dedupe is O(n log n).
        std::vector<Math::Vector3f> uniquePoints(const std::vector<Math::Vector3f>& pts)
        {
            struct Keyed
            {
                int64_t        x, y, z;
                Math::Vector3f p;
            };
            std::vector<Keyed> keyed;
            keyed.reserve(pts.size());
            for (const Math::Vector3f& p : pts)
            {
                if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                    continue;
                keyed.push_back({std::llround(p.x / kPointEps), std::llround(p.y / kPointEps), std::llround(p.z / kPointEps), p});
            }
            std::sort(keyed.begin(), keyed.end(), [](const Keyed& a, const Keyed& b) {
                if (a.x != b.x)
                    return a.x < b.x;
                if (a.y != b.y)
                    return a.y < b.y;
                return a.z < b.z;
            });
            std::vector<Math::Vector3f> out;
            out.reserve(keyed.size());
            for (size_t i = 0; i < keyed.size(); ++i)
            {
                if (i > 0 && keyed[i].x == keyed[i - 1].x && keyed[i].y == keyed[i - 1].y && keyed[i].z == keyed[i - 1].z)
                    continue;
                if (!out.empty() && nearPoint(out.back(), keyed[i].p))
                    continue;
                out.push_back(keyed[i].p);
            }
            return out;
        }

        // Above kMaxHullPoints: the six axis extremes plus an even stride over the rest, so the
        // sample spans the whole cloud rather than its first points.
        std::vector<Math::Vector3f> capHullPoints(std::vector<Math::Vector3f> pts)
        {
            if (pts.size() <= kMaxHullPoints)
                return pts;
            size_t ext[6] = {0, 0, 0, 0, 0, 0};
            for (size_t i = 1; i < pts.size(); ++i)
            {
                const Math::Vector3f& p = pts[i];
                if (p.x < pts[ext[0]].x) ext[0] = i;
                if (p.x > pts[ext[1]].x) ext[1] = i;
                if (p.y < pts[ext[2]].y) ext[2] = i;
                if (p.y > pts[ext[3]].y) ext[3] = i;
                if (p.z < pts[ext[4]].z) ext[4] = i;
                if (p.z > pts[ext[5]].z) ext[5] = i;
            }
            std::vector<Math::Vector3f> out;
            out.reserve(kMaxHullPoints);
            for (size_t i : ext)
                out.push_back(pts[i]);
            const size_t room = kMaxHullPoints - 6;
            for (size_t k = 0; k < room; ++k)
                out.push_back(pts[k * pts.size() / room]);
            return out;
        }

        Math::AABox3f aabbOf(const std::vector<Math::Vector3f>& pts)
        {
            Math::AABox3f box = Math::AABox3f::Empty();
            for (const Math::Vector3f& p : pts)
                box.ExpandToInclude(p);
            return box;
        }

        std::vector<Math::Vector3f> partPointsRoot(const Model::Part& part, const Math::Vector3f& scale)
        {
            std::vector<Math::Vector3f> pts;
            pts.reserve(part.mesh.positions.size());
            for (const Math::Vector3f& p : part.mesh.positions)
                pts.push_back(scalePoint(transformPoint(part.localToRoot, p), scale));
            return pts;
        }

        CollisionGeom geomFromString(std::string_view s)
        {
            if (s == "box")
                return CollisionGeom::Box;
            if (s == "sphere")
                return CollisionGeom::Sphere;
            if (s == "capsule")
                return CollisionGeom::Capsule;
            if (s == "hull")
                return CollisionGeom::Hull;
            if (s == "mesh")
                return CollisionGeom::Mesh;
            return CollisionGeom::None;
        }

        CollisionGeom classifyFromName(std::string_view name)
        {
            std::string lower(name);
            for (char& c : lower)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            auto has = [&](const char* tok) { return lower.find(tok) != std::string::npos; };
            if (has("_colcapsule"))
                return CollisionGeom::Capsule;
            if (has("_colsphere"))
                return CollisionGeom::Sphere;
            if (has("_colbox"))
                return CollisionGeom::Box;
            if (has("_colmesh") || has("_trimesh"))
                return CollisionGeom::Mesh;
            if (has("_colconv") || has("_hull"))
                return CollisionGeom::Hull;
            return CollisionGeom::Hull;
        }

        CollisionBodyHint bodyHintFromString(std::string_view s)
        {
            if (s == "dynamic")
                return CollisionBodyHint::Dynamic;
            if (s == "kinematic")
                return CollisionBodyHint::Kinematic;
            return CollisionBodyHint::Static;
        }

        uint64_t categoryFromString(std::string_view s)
        {
            if (s == "World")
                return static_cast<uint64_t>(PhysicsLayer::World);
            if (s == "Player")
                return static_cast<uint64_t>(PhysicsLayer::Player);
            if (s == "Npc")
                return static_cast<uint64_t>(PhysicsLayer::Npc);
            if (s == "Projectile")
                return static_cast<uint64_t>(PhysicsLayer::Projectile);
            if (s == "Trigger")
                return static_cast<uint64_t>(PhysicsLayer::Trigger);
            if (s == "Debris")
                return static_cast<uint64_t>(PhysicsLayer::Debris);
            if (s == "Pickup")
                return static_cast<uint64_t>(PhysicsLayer::Pickup);
            return 0;
        }

        uint32_t resolveSurface(const PhysicsSurfaceCatalog* cat, std::string_view name)
        {
            if (!cat)
                return kNullPhysicsSurfaceId;
            if (!name.empty())
            {
                if (const PhysicsSurface* s = cat->find(name))
                    return s->internId;
                DE_LOG_WARN(LogCategory::Collision, "CollisionCook: unknown surface '{}'; using default", name);
            }
            return cat->getDefault().internId;
        }

        bool nodeMatches(std::string_view partName, std::string_view node)
        {
            if (node.empty())
                return false;
            if (partName == node)
                return true;
            const size_t slash = partName.find(" / ");
            const std::string_view stem = (slash == std::string_view::npos) ? partName : partName.substr(0, slash);
            return stem == node;
        }

        const Model::Part* findNode(const Model& model, std::string_view node)
        {
            auto search = [&](const std::vector<Model::Part>& parts) -> const Model::Part* {
                for (const Model::Part& p : parts)
                {
                    if (nodeMatches(p.name, node))
                        return &p;
                }
                return nullptr;
            };
            if (const Model::Part* p = search(model.collisionParts()))
                return p;
            if (const Model::Part* p = search(model.opaque()))
                return p;
            return search(model.translucent());
        }

        CollisionPart makeBoxFromAabb(const Math::AABox3f& box)
        {
            CollisionPart part;
            part.geom        = CollisionGeom::Box;
            part.localPos    = box.Center();
            part.halfExtents = box.Extents();
            if (part.halfExtents.x < 1.0e-4f)
                part.halfExtents.x = 1.0e-4f;
            if (part.halfExtents.y < 1.0e-4f)
                part.halfExtents.y = 1.0e-4f;
            if (part.halfExtents.z < 1.0e-4f)
                part.halfExtents.z = 1.0e-4f;
            return part;
        }

        CollisionPart makeSphereFromAabb(const Math::AABox3f& box)
        {
            CollisionPart part;
            part.geom     = CollisionGeom::Sphere;
            part.localPos = box.Center();
            const Math::Vector3f e = box.Extents();
            part.radius = Math::Max(Math::Max(e.x, e.y), e.z);
            if (part.radius < 1.0e-4f)
                part.radius = 1.0e-4f;
            return part;
        }

        CollisionPart makeCapsuleFromAabb(const Math::AABox3f& box)
        {
            CollisionPart part;
            part.geom     = CollisionGeom::Capsule;
            part.localPos = box.Center();
            const Math::Vector3f e = box.Extents();
            part.radius            = Math::Max(e.x, e.z);
            if (part.radius < 1.0e-4f)
                part.radius = 1.0e-4f;
            float halfSeg = e.y - part.radius;
            if (halfSeg < 0.0f)
                halfSeg = 0.0f;
            part.capsuleA = Math::Vector3f(0.0f, -halfSeg, 0.0f);
            part.capsuleB = Math::Vector3f(0.0f, halfSeg, 0.0f);
            return part;
        }

        CollisionPart makeHullOrFallback(std::vector<Math::Vector3f> pts, std::string_view name, int maxVerts)
        {
            if (maxVerts < 4)
                maxVerts = 4;
            if (maxVerts > kMaxHullVerts)
                maxVerts = kMaxHullVerts;
            std::vector<Math::Vector3f> unique = cookHullPoints(pts, maxVerts);
            if (unique.size() < 4)
            {
                DE_LOG_WARN(LogCategory::Collision, "CollisionCook: hull degenerate on '{}'; falling back to AABB box", name);
                const Math::AABox3f box = pts.empty() ? aabbOf(unique) : aabbOf(pts);
                CollisionPart part      = makeBoxFromAabb(box.IsValid() ? box : Math::AABox3f(Math::Vector3f(-0.5f, -0.5f, -0.5f), Math::Vector3f(0.5f, 0.5f, 0.5f)));
                part.nodeName           = std::string(name);
                part.maxHullVerts       = maxVerts;
                return part;
            }
            CollisionPart part;
            part.geom         = CollisionGeom::Hull;
            part.hullPoints   = std::move(unique);
            part.maxHullVerts = maxVerts;
            part.nodeName     = std::string(name);
            return part;
        }

        CollisionPart makeMesh(const Model::Part& src, const Math::Vector3f& scale)
        {
            CollisionPart part;
            part.geom     = CollisionGeom::Mesh;
            part.nodeName = src.name;
            part.meshPositions.reserve(src.mesh.positions.size());
            for (const Math::Vector3f& p : src.mesh.positions)
                part.meshPositions.push_back(scalePoint(transformPoint(src.localToRoot, p), scale));
            part.meshIndices = src.mesh.indices;
            // The bake mirrors the mesh when the transform and scale together have a negative determinant.
            const Math::Vector3f o  = transformPoint(src.localToRoot, Math::Vector3f(0.0f, 0.0f, 0.0f));
            const Math::Vector3f ax = scalePoint(transformPoint(src.localToRoot, Math::Vector3f(1.0f, 0.0f, 0.0f)) - o, scale);
            const Math::Vector3f ay = scalePoint(transformPoint(src.localToRoot, Math::Vector3f(0.0f, 1.0f, 0.0f)) - o, scale);
            const Math::Vector3f az = scalePoint(transformPoint(src.localToRoot, Math::Vector3f(0.0f, 0.0f, 1.0f)) - o, scale);
            const bool           mirrored = ax.Cross(ay).Dot(az) < 0.0f;
            orientMeshOutward(src.mesh.positions, src.mesh.normals, part.meshIndices, mirrored);
            return part;
        }

        CollisionPart cookNamedPart(const Model::Part& src, CollisionGeom geom, const Math::Vector3f& scale, int maxVerts)
        {
            const std::vector<Math::Vector3f> pts = partPointsRoot(src, scale);
            const Math::AABox3f               box = aabbOf(pts);
            CollisionPart                     part;
            switch (geom)
            {
            case CollisionGeom::Box:
                part = makeBoxFromAabb(box);
                break;
            case CollisionGeom::Sphere:
                part = makeSphereFromAabb(box);
                break;
            case CollisionGeom::Capsule:
                part = makeCapsuleFromAabb(box);
                break;
            case CollisionGeom::Mesh:
                part = makeMesh(src, scale);
                break;
            case CollisionGeom::Hull:
            default:
                part = makeHullOrFallback(pts, src.name, maxVerts);
                break;
            }
            part.nodeName = src.name;
            return part;
        }

        void applySurfaceSensorCategory(CollisionPart& part, const CollisionCookDesc& desc, std::string_view surface, bool sensor, uint64_t categoryBits)
        {
            part.surfaceId    = resolveSurface(desc.surfaces, surface.empty() ? desc.surfaceName : std::string(surface));
            part.sensor       = sensor || desc.sensor;
            part.categoryBits = categoryBits;
        }

        bool cookCube(const CollisionCookDesc& desc, CollisionShape& out)
        {
            CollisionPart part;
            part.geom        = CollisionGeom::Box;
            part.halfExtents = bakeBoxHalfExtents(Math::Vector3f(0.5f, 0.5f, 0.5f), desc.scale);
            applySurfaceSensorCategory(part, desc, desc.surfaceName, desc.sensor, static_cast<uint64_t>(PhysicsLayer::World));
            out.addPart(std::move(part));
            return true;
        }

        bool cookSphere(const CollisionCookDesc& desc, CollisionShape& out)
        {
            CollisionPart part;
            part.geom   = CollisionGeom::Sphere;
            part.radius = bakeSphereRadius(0.5f, desc.scale);
            applySurfaceSensorCategory(part, desc, desc.surfaceName, desc.sensor, static_cast<uint64_t>(PhysicsLayer::World));
            out.addPart(std::move(part));
            return true;
        }

        bool cookPawn(const CollisionCookDesc& desc, CollisionShape& out)
        {
            CollisionPart part;
            part.geom   = CollisionGeom::Capsule;
            part.radius = kPawnCapsuleRadius;
            // Endpoints sit a radius in from each end so the capsule solid covers [y0, y1].
            float y0 = 0.0f;
            float y1 = kPawnDefaultHeight;
            float cx = 0.0f;
            float cz = 0.0f;
            if (desc.bounds.IsValid())
            {
                y0 = desc.bounds.Min.y;
                y1 = desc.bounds.Max.y;
                cx = desc.bounds.Center().x;
                cz = desc.bounds.Center().z;
                if (y1 < y0)
                {
                    const float t = y0;
                    y0 = y1;
                    y1 = t;
                }
            }
            float a = y0 + kPawnCapsuleRadius;
            float b = y1 - kPawnCapsuleRadius;
            if (b < a)
            {
                const float mid = 0.5f * (y0 + y1);
                a = mid;
                b = mid;
            }
            part.localPos = Math::Vector3f(cx, 0.0f, cz);
            part.capsuleA = Math::Vector3f(0.0f, a, 0.0f);
            part.capsuleB = Math::Vector3f(0.0f, b, 0.0f);
            applySurfaceSensorCategory(part, desc, desc.surfaceName, desc.sensor, static_cast<uint64_t>(PhysicsLayer::Player));
            out.addPart(std::move(part));
            return true;
        }

        bool parseSidecarInto(std::string_view jsonText, CollisionSidecar& parsed)
        {
            parsed = CollisionSidecar{};
            if (jsonText.empty() || jsonText.size() > kMaxJsonBytes)
            {
                DE_LOG_ERROR(LogCategory::Collision, "CollisionCook: empty or oversized sidecar json");
                return false;
            }
            const json root = json::parse(jsonText.begin(), jsonText.end(), nullptr, false);
            if (root.is_discarded() || !root.is_object())
            {
                DE_LOG_ERROR(LogCategory::Collision, "CollisionCook: discarded or non-object sidecar json");
                return false;
            }
            const auto verIt = root.find("version");
            if (verIt != root.end())
            {
                float ver = 0.0f;
                if (!jsonToFloat(*verIt, ver) || ver != 1.0f)
                {
                    DE_LOG_ERROR(LogCategory::Collision, "CollisionCook: unsupported sidecar version");
                    return false;
                }
                parsed.version = 1;
            }
            const json* rootObj = &root;
            const auto  rootIt  = root.find("root");
            if (rootIt != root.end() && rootIt->is_object())
                rootObj = &*rootIt;
            readString(*rootObj, "body", parsed.body);
            const auto partsIt = rootObj->find("parts");
            if (partsIt == rootObj->end() || !partsIt->is_array())
            {
                DE_LOG_ERROR(LogCategory::Collision, "CollisionCook: sidecar missing parts array");
                return false;
            }
            for (const json& item : *partsIt)
            {
                if (!item.is_object())
                {
                    DE_LOG_WARN(LogCategory::Collision, "CollisionCook: skipping non-object sidecar part");
                    continue;
                }
                CollisionSidecarPart p;
                if (!readString(item, "node", p.node) || p.node.empty())
                {
                    DE_LOG_WARN(LogCategory::Collision, "CollisionCook: sidecar part missing node");
                    continue;
                }
                readString(item, "geom", p.geom);
                readString(item, "surface", p.surface);
                readString(item, "category", p.category);
                readBool(item, "sensor", p.sensor);
                readInt(item, "maxVerts", p.maxVerts);
                if (p.maxVerts <= 0)
                    p.maxVerts = kDefaultMaxHullVerts;
                parsed.parts.push_back(std::move(p));
            }
            return true;
        }

        bool loadSidecarFile(const std::filesystem::path& path, CollisionSidecar& out)
        {
            std::string text;
            switch (readTextFileCapped(path, kMaxJsonBytes, text))
            {
            case TextFileStatus::Ok:
                return parseCollisionSidecar(text, out);
            case TextFileStatus::NotAFile:
                return false;
            case TextFileStatus::TooLarge:
            case TextFileStatus::ReadFailed:
                break;
            }
            DE_LOG_ERROR(LogCategory::Collision, "CollisionCook: sidecar unreadable or too large '{}'", pathUtf8(path));
            return false;
        }

        bool cookFromSidecar(const CollisionCookDesc& desc, const CollisionSidecar& sidecar, CollisionShape& out)
        {
            out.setBodyHint(bodyHintFromString(sidecar.body));
            for (const CollisionSidecarPart& sp : sidecar.parts)
            {
                const Model::Part* node = findNode(*desc.model, sp.node);
                if (!node)
                {
                    DE_LOG_WARN(LogCategory::Collision, "CollisionCook: sidecar node '{}' not found", sp.node);
                    continue;
                }
                CollisionGeom geom = geomFromString(sp.geom);
                if (geom == CollisionGeom::None)
                    geom = classifyFromName(node->name);
                CollisionPart part = cookNamedPart(*node, geom, desc.scale, sp.maxVerts);
                applySurfaceSensorCategory(part, desc, sp.surface, sp.sensor, categoryFromString(sp.category));
                out.addPart(std::move(part));
            }
            return out.valid();
        }

        bool cookFromCollisionParts(const CollisionCookDesc& desc, CollisionShape& out)
        {
            for (const Model::Part& src : desc.model->collisionParts())
            {
                const CollisionGeom geom = classifyFromName(src.name);
                CollisionPart       part = cookNamedPart(src, geom, desc.scale, kDefaultMaxHullVerts);
                applySurfaceSensorCategory(part, desc, desc.surfaceName, desc.sensor, static_cast<uint64_t>(PhysicsLayer::World));
                out.addPart(std::move(part));
            }
            return out.valid();
        }

        bool cookModel(const CollisionCookDesc& desc, CollisionShape& out)
        {
            if (!desc.model)
            {
                DE_LOG_ERROR(LogCategory::Collision, "CollisionCook: Model cook missing model");
                return false;
            }
            out.setSourcePath(desc.model->sourcePath());

            CollisionSidecar sidecar;
            bool             haveSidecar = false;
            if (!desc.sidecarJson.empty())
            {
                haveSidecar = parseCollisionSidecar(desc.sidecarJson, sidecar);
                if (!haveSidecar)
                    DE_LOG_WARN(LogCategory::Collision, "CollisionCook: sidecar json failed; falling back to named _col parts");
            }
            else if (desc.loadSidecarFile && !desc.model->sourcePath().empty())
            {
                const std::filesystem::path path = desc.model->sourcePath().parent_path() / (desc.model->sourcePath().stem().string() + ".collision.json");
                std::error_code             ec;
                if (std::filesystem::is_regular_file(path, ec) && !ec)
                {
                    haveSidecar = loadSidecarFile(path, sidecar);
                    if (!haveSidecar)
                        DE_LOG_WARN(LogCategory::Collision, "CollisionCook: sidecar file '{}' failed; falling back to named _col parts", path.string());
                }
            }

            if (haveSidecar)
            {
                if (cookFromSidecar(desc, sidecar, out))
                    return true;
                DE_LOG_WARN(LogCategory::Collision, "CollisionCook: sidecar produced no parts; falling back to named _col parts");
                out.clear();
                out.setSourcePath(desc.model->sourcePath());
            }

            if (cookFromCollisionParts(desc, out))
                return true;

            DE_LOG_INFO(LogCategory::Collision, "CollisionCook: model has no _col parts or sidecar; opt-in skipped");
            return false;
        }
    } // namespace

    bool parseCollisionSidecar(std::string_view jsonText, CollisionSidecar& out)
    {
        CollisionSidecar parsed;
        if (!parseSidecarInto(jsonText, parsed))
            return false;
        out = std::move(parsed);
        return true;
    }

    std::vector<Math::Vector3f> cookHullPoints(const std::vector<Math::Vector3f>& points, int maxVerts)
    {
        if (maxVerts < 4)
            maxVerts = 4;
        if (maxVerts > kMaxHullVerts)
            maxVerts = kMaxHullVerts;
        const std::vector<Math::Vector3f> sample = capHullPoints(uniquePoints(points));
        if (sample.size() < 4)
            return {};
        std::vector<b3Vec3> b3pts;
        b3pts.reserve(sample.size());
        for (const Math::Vector3f& p : sample)
            b3pts.push_back(b3Vec3{p.x, p.y, p.z});
        // Box3D caps a hull at 255 half-edges, about 44 vertices on a round shape, and returns
        // null above that. Retry with fewer vertices instead of dropping the hull.
        b3HullData* hull = b3CreateHull(b3pts.data(), static_cast<int>(b3pts.size()), maxVerts);
        for (int retry : {40, 32, 24})
        {
            if (hull || retry >= maxVerts)
                continue;
            hull = b3CreateHull(b3pts.data(), static_cast<int>(b3pts.size()), retry);
        }
        if (!hull)
            return {};
        std::vector<Math::Vector3f> out;
        const b3Vec3*               hp = b3GetHullPoints(hull);
        if (hp)
        {
            out.reserve(static_cast<size_t>(hull->vertexCount));
            for (int i = 0; i < hull->vertexCount; ++i)
                out.emplace_back(hp[i].x, hp[i].y, hp[i].z);
        }
        b3DestroyHull(hull);
        if (out.size() < 4)
            out.clear();
        return out;
    }

    bool cookCollisionShape(const CollisionCookDesc& desc, CollisionShape& out)
    {
        out.clear();
        bool ok = false;
        switch (desc.kind)
        {
        case CollisionCookKind::Cube:
            ok = cookCube(desc, out);
            break;
        case CollisionCookKind::Sphere:
            ok = cookSphere(desc, out);
            break;
        case CollisionCookKind::Pawn:
            ok = cookPawn(desc, out);
            break;
        case CollisionCookKind::Model:
            ok = cookModel(desc, out);
            break;
        }
        if (!ok)
        {
            out.clear();
            return false;
        }
        return out.valid();
    }

    AssetRef<CollisionShape> internCollisionShape(AssetManager& assets, AssetRef<CollisionShape> shape, const std::string& cacheKey)
    {
        if (!shape || !shape->valid())
        {
            DE_LOG_ERROR(LogCategory::Collision, "CollisionCook: intern of empty CollisionShape");
            return {};
        }
        if (assets.registerAsset(shape, cacheKey) == NULL_ASSET)
        {
            DE_LOG_ERROR(LogCategory::Collision, "CollisionCook: registerAsset failed");
            return {};
        }
        return shape;
    }
} // namespace Dark::Physics
