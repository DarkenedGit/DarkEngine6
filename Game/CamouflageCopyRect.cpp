#include "Game/CamouflageCopyRect.h"

#include "Animation/Pose.h"
#include "Assets/MeshData.h"
#include "Assets/Model.h"
#include "Math/MathHelper.h"
#include "Math/Vector4f.h"

#include <cmath>
#include <cstdint>

namespace Dark
{
    namespace
    {

        // A few slots, so a model with several skinned parts keeps every part's bind boxes.
        // End vertices are part of the key so a recycled address is not treated as the same mesh.
        struct BindCache
        {
            const MeshData*       mesh         = nullptr;
            const Math::Vector3f* positionData = nullptr;
            size_t                vertexCount  = 0;
            Math::Vector3f        first{};
            Math::Vector3f        last{};
            uint32_t              firstPacked = 0;
            uint32_t              lastPacked  = 0;
            Math::Vector4f        firstWeight{};
            bool                  ready   = false;
            bool                  invalid = false;
            uint8_t               used[AnimPose::kMaxBones]{};
            Math::AABox3f         boxes[AnimPose::kMaxBones]{};
        };

        // Enough for the player parts queried in one frame, plus a second body.
        constexpr uint32_t kBindCacheSlots = 8;

        struct BindCacheSet
        {
            BindCache slots[kBindCacheSlots]{};
            uint32_t  next = 0;
        };

        BindCacheSet& skinnedBindCache()
        {
            static BindCacheSet cache;
            return cache;
        }

        bool exactVec3(const Math::Vector3f& a, const Math::Vector3f& b)
        {
            return a.x == b.x && a.y == b.y && a.z == b.z;
        }

        bool exactVec4(const Math::Vector4f& a, const Math::Vector4f& b)
        {
            return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w;
        }

        bool sameBindMesh(const BindCache& cache, const MeshData& mesh)
        {
            if (!cache.ready || cache.mesh != &mesh || cache.vertexCount != mesh.positions.size())
                return false;
            if (mesh.positions.empty() || mesh.jointPacked.empty() || mesh.weights.empty())
                return false;
            return cache.positionData == mesh.positions.data() && exactVec3(cache.first, mesh.positions.front()) && exactVec3(cache.last, mesh.positions.back())
                && cache.firstPacked == mesh.jointPacked.front() && cache.lastPacked == mesh.jointPacked.back() && exactVec4(cache.firstWeight, mesh.weights.front());
        }

        void rebuildBind(BindCache& cache, const MeshData& mesh)
        {
            cache.mesh         = &mesh;
            cache.positionData = mesh.positions.data();
            cache.vertexCount  = mesh.positions.size();
            cache.first        = mesh.positions.front();
            cache.last         = mesh.positions.back();
            cache.firstPacked  = mesh.jointPacked.front();
            cache.lastPacked   = mesh.jointPacked.back();
            cache.firstWeight  = mesh.weights.front();
            cache.ready        = true;
            cache.invalid      = false;
            for (uint32_t j = 0; j < AnimPose::kMaxBones; ++j)
                cache.used[j] = 0;

            const size_t n = mesh.positions.size();
            for (size_t v = 0; v < n; ++v)
            {
                const Math::Vector4f weight = mesh.weights[v];
                const float          w[4]   = { weight.x, weight.y, weight.z, weight.w };
                const uint32_t       packed = mesh.jointPacked[v];
                bool                 any    = false;
                for (uint32_t k = 0; k < 4u; ++k)
                {
                    if (!(w[k] > 0.0f))
                        continue;
                    any                  = true;
                    const uint32_t joint = (packed >> (k * 8u)) & 255u;
                    if (joint >= AnimPose::kMaxBones)
                    {
                        cache.invalid = true;
                        return;
                    }
                    if (cache.used[joint] == 0)
                    {
                        cache.used[joint]  = 1;
                        cache.boxes[joint] = Math::AABox3f::Empty();
                    }
                    cache.boxes[joint].ExpandToInclude(mesh.positions[v]);
                }
                if (!any)
                {
                    cache.invalid = true;
                    return;
                }
            }
        }

        BindCache& bindSlot(BindCacheSet& cache, const MeshData& mesh)
        {
            for (BindCache& slot : cache.slots)
            {
                if (sameBindMesh(slot, mesh))
                    return slot;
            }
            BindCache& slot = cache.slots[cache.next];
            cache.next      = (cache.next + 1u) % kBindCacheSlots;
            rebuildBind(slot, mesh);
            return slot;
        }

        bool addCamouflagePart(const Model::Part& part, const AnimPose* pose, Math::AABox3f& unionBox)
        {
            if (part.skinned && !part.mesh.jointPacked.empty())
            {
                Math::AABox3f partBox = Math::AABox3f::Empty();
                if (!camouflageSkinnedBounds(part.mesh, pose, part.localToRoot, partBox))
                    return false;
                unionBox.ExpandToInclude(partBox);
                return true;
            }

            Math::AABox3f bind = Math::AABox3f::Empty();
            for (const Math::Vector3f& p : part.mesh.positions)
                bind.ExpandToInclude(p);
            if (!bind.IsValid())
                return true;
            unionBox.ExpandToInclude(bind.Transformed(part.localToRoot));
            return true;
        }

    } // namespace

    uint32_t camouflageSamplePadPixels(uint32_t viewportExtent, float distort)
    {
        // One texel is always needed for the bilinear footprint, even when distort is 0.
        if (viewportExtent == 0)
            return 1;
        const float uv = (distort * kCamouflageDistortScale + kCamouflageWobble) * kCamouflageRefractMaxScale;
        const float px = uv * static_cast<float>(viewportExtent);
        if (px <= 0.0f)
            return 1;
        const float ceiled = ceilf(px);
        if (ceiled >= static_cast<float>(UINT32_MAX - 1u))
            return UINT32_MAX;
        return static_cast<uint32_t>(ceiled) + 1u;
    }

    CamouflageCopyRect camouflageCopyRect(const CamouflageBodyBounds* bodies, uint32_t count, const Math::Matrix4f& viewProj, uint32_t viewportWidth, uint32_t viewportHeight, float distort)
    {
        CamouflageCopyRect out{};
        if (viewportWidth == 0 || viewportHeight == 0)
        {
            out.kind = CamouflageCopyKind::Full;
            return out;
        }
        if (!bodies || count == 0)
            return out;

        const float vw = static_cast<float>(viewportWidth);
        const float vh = static_cast<float>(viewportHeight);

        float minX = 0.0f;
        float minY = 0.0f;
        float maxX = 0.0f;
        float maxY = 0.0f;
        bool  any  = false;

        for (uint32_t i = 0; i < count; ++i)
        {
            const CamouflageBodyBounds& body = bodies[i];
            if (!body.local.IsValid())
            {
                out.kind = CamouflageCopyKind::Full;
                return out;
            }

            Math::Vector3f corners[8];
            body.local.GetCorners(corners);
            for (const Math::Vector3f& local : corners)
            {
                const Math::Vector4f world = body.world * Math::Vector4f(local, 1.0f);
                const Math::Vector4f clip  = viewProj * world;
                if (clip.w <= 0.0f)
                {
                    out.kind = CamouflageCopyKind::Full;
                    return out;
                }
                const float invW = 1.0f / clip.w;
                const float ndcX = clip.x * invW;
                const float ndcY = clip.y * invW;
                const float sx   = (ndcX * 0.5f + 0.5f) * vw;
                const float sy   = (1.0f - (ndcY * 0.5f + 0.5f)) * vh;
                if (!any)
                {
                    minX = maxX = sx;
                    minY = maxY = sy;
                    any         = true;
                    continue;
                }
                minX = Math::Min(minX, sx);
                minY = Math::Min(minY, sy);
                maxX = Math::Max(maxX, sx);
                maxY = Math::Max(maxY, sy);
            }
        }
        if (!any)
            return out;

        const int32_t padX   = static_cast<int32_t>(camouflageSamplePadPixels(viewportWidth, distort));
        const int32_t padY   = static_cast<int32_t>(camouflageSamplePadPixels(viewportHeight, distort));
        const int32_t vwI    = static_cast<int32_t>(viewportWidth);
        const int32_t vhI    = static_cast<int32_t>(viewportHeight);
        int32_t       left   = static_cast<int32_t>(floorf(minX));
        int32_t       top    = static_cast<int32_t>(floorf(minY));
        int32_t       right  = static_cast<int32_t>(ceilf(maxX));
        int32_t       bottom = static_cast<int32_t>(ceilf(maxY));
        if (right <= left)
            right = left + 1;
        if (bottom <= top)
            bottom = top + 1;
        left -= padX;
        top -= padY;
        right += padX;
        bottom += padY;
        left   = Math::Clamp(left, 0, vwI);
        top    = Math::Clamp(top, 0, vhI);
        right  = Math::Clamp(right, 0, vwI);
        bottom = Math::Clamp(bottom, 0, vhI);
        if (left >= right || top >= bottom)
            return out;

        out.kind   = CamouflageCopyKind::Region;
        out.x      = static_cast<uint32_t>(left);
        out.y      = static_cast<uint32_t>(top);
        out.width  = static_cast<uint32_t>(right - left);
        out.height = static_cast<uint32_t>(bottom - top);
        return out;
    }

    CamouflageCopyRect camouflageBodyCopyRect(const CamouflageBodyBounds* bodies, uint32_t count, bool skinned, const Math::Matrix4f& viewProj, uint32_t viewportWidth, uint32_t viewportHeight,
                                              float distort)
    {
        if (skinned)
        {
            CamouflageCopyRect out{};
            out.kind = CamouflageCopyKind::Full;
            return out;
        }
        return camouflageCopyRect(bodies, count, viewProj, viewportWidth, viewportHeight, distort);
    }

    bool camouflageSkinnedBounds(const MeshData& mesh, const AnimPose* pose, const Math::Matrix4f& localToRoot, Math::AABox3f& outModelSpace)
    {
        if (!pose || pose->boneCount == 0)
            return false;
        if (mesh.positions.empty() || mesh.jointPacked.size() != mesh.positions.size() || mesh.weights.size() != mesh.positions.size())
            return false;

        const BindCache& cache = bindSlot(skinnedBindCache(), mesh);
        if (cache.invalid)
            return false;

        // Union of posed joint boxes contains any blend of those vertices. Morphs are ignored.
        Math::AABox3f posed = Math::AABox3f::Empty();
        for (uint32_t j = 0; j < AnimPose::kMaxBones; ++j)
        {
            if (cache.used[j] == 0)
                continue;
            if (j >= pose->boneCount)
                return false;
            Math::Vector3f corners[8];
            cache.boxes[j].GetCorners(corners);
            for (const Math::Vector3f& corner : corners)
            {
                const Math::Vector4f skinned = pose->palette[j] * Math::Vector4f(corner, 1.0f);
                const Math::Vector4f model   = localToRoot * skinned;
                posed.ExpandToInclude(model.xyz());
            }
        }
        if (!posed.IsValid())
            return false;
        outModelSpace = posed;
        return true;
    }

    bool camouflagePosedBodyBounds(const Model& model, const AnimPose* pose, Math::AABox3f& outModelSpace)
    {
        if (!pose)
            return false;

        Math::AABox3f unionBox = Math::AABox3f::Empty();
        for (const Model::Part& part : model.opaque())
        {
            if (!addCamouflagePart(part, pose, unionBox))
                return false;
        }
        for (const Model::Part& part : model.translucent())
        {
            if (!addCamouflagePart(part, pose, unionBox))
                return false;
        }
        if (!unionBox.IsValid())
            return false;
        outModelSpace = unionBox;
        return true;
    }

} // namespace Dark
