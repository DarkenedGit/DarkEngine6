#include "Game/CamouflageCopyRect.h"

#include "Math/MathHelper.h"
#include "Math/Vector4f.h"

#include <cmath>
#include <cstdint>

namespace Dark
{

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

} // namespace Dark
