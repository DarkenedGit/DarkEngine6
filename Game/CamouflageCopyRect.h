#pragma once

#include "Math/AABox3f.h"
#include "Math/Matrix4f.h"

#include <cstdint>

namespace Dark
{

    struct MeshData;
    struct AnimPose;
    class Model;

    // UV footprint of Camouflage.hlsl. Must match PSMain and the constants CamouflagePipeline writes:
    // offset = n.xy * (distort * (0.35 + 0.85 * (1 - ndotv))) + wobble, then the red channel
    // scales that by 1.12. |n.xy| is at most 1 per axis.
    inline constexpr float kCamouflageDistort         = 0.028f;
    inline constexpr float kCamouflageWobble          = 0.0035f;
    inline constexpr float kCamouflageDistortScale    = 1.2f;  // 0.35 + 0.85
    inline constexpr float kCamouflageRefractMaxScale = 1.12f; // uvR

    enum class CamouflageCopyKind : uint8_t
    {
        Empty  = 0, // no overlap with the viewport: skip the copy
        Region = 1, // CopyTextureRegion of [x, x + width) x [y, y + height)
        Full   = 2, // CopyResource: the bounds cannot be computed
    };

    struct CamouflageCopyRect
    {
        CamouflageCopyKind kind   = CamouflageCopyKind::Empty;
        uint32_t           x      = 0;
        uint32_t           y      = 0;
        uint32_t           width  = 0;
        uint32_t           height = 0;
    };

    struct CamouflageBodyBounds
    {
        Math::AABox3f  local;
        Math::Matrix4f world;
    };

    // Ceil of the shader's maximum UV offset in pixels along one axis, plus one texel for
    // bilinear filtering (SampleLevel, linear). viewportExtent is width for X and height for Y.
    uint32_t camouflageSamplePadPixels(uint32_t viewportExtent, float distort = kCamouflageDistort);

    // Union of the bodies' projected AABBs, padded by camouflageSamplePadPixels and clamped to
    // the viewport. Full when the viewport is empty, a body has an invalid box, or any corner
    // has clip.w <= 0 (behind the camera or crossing the near plane). Empty when count is 0 or
    // every body projects off-screen.
    CamouflageCopyRect camouflageCopyRect(const CamouflageBodyBounds* bodies, uint32_t count, const Math::Matrix4f& viewProj, uint32_t viewportWidth, uint32_t viewportHeight,
                                          float distort = kCamouflageDistort);

    // A skinned body whose pose may leave the inflated bind-pose AABB copies the whole target.
    // Otherwise this is camouflageCopyRect. viewProj is this frame's camera projection.
    CamouflageCopyRect camouflageBodyCopyRect(const CamouflageBodyBounds* bodies, uint32_t count, bool skinned, const Math::Matrix4f& viewProj, uint32_t viewportWidth, uint32_t viewportHeight,
                                              float distort = kCamouflageDistort);

    // Posed AABB in Model::bounds space (after localToRoot, before the entity matrix).
    // False when the pose or joint weights cannot be bounded; the caller copies the whole target.
    // Per-joint bind boxes are cached for a few recent meshes, keyed by address and vertex count.
    bool camouflageSkinnedBounds(const MeshData& mesh, const AnimPose* pose, const Math::Matrix4f& localToRoot, Math::AABox3f& outModelSpace);

    // Union of opaque and translucent parts in that space. A rigid part, or a skinned part with
    // empty jointPacked, uses its bind positions. False when the pose is missing, a skinned part
    // with joint data cannot be bounded, or no part contributes a box.
    bool camouflagePosedBodyBounds(const Model& model, const AnimPose* pose, Math::AABox3f& outModelSpace);

} // namespace Dark
