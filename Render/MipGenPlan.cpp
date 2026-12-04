#include "Render/MipGenPlan.h"

namespace Dark
{

    MipGenKernel mipGenKernel(MipFilter filter)
    {
        switch (filter)
        {
        case MipFilter::LinearUnorm:
            return MipGenKernel::Unorm;
        case MipFilter::SrgbColor:
            return MipGenKernel::Srgb;
        case MipFilter::NormalTangent:
            return MipGenKernel::Normal;
        case MipFilter::LinearFloat:
            return MipGenKernel::Float;
        case MipFilter::None:
            break;
        }
        return MipGenKernel::None;
    }

    std::vector<MipGenStep> planMipGen(uint32_t width, uint32_t height, MipFilter filter)
    {
        std::vector<MipGenStep> steps;
        const uint32_t          count = textureMipCount(width, height);
        if (mipGenKernel(filter) == MipGenKernel::None || count < 2)
            return steps;
        steps.reserve(count - 1);
        uint32_t w = width;
        uint32_t h = height;
        for (uint32_t mip = 0; mip + 1 < count; ++mip)
        {
            MipGenStep s;
            s.srcMip    = mip;
            s.srcWidth  = w;
            s.srcHeight = h;
            s.dstWidth  = w > 1 ? (w >> 1u) : 1u;
            s.dstHeight = h > 1 ? (h >> 1u) : 1u;
            s.groupsX   = (s.dstWidth + kMipGenGroupSize - 1u) / kMipGenGroupSize;
            s.groupsY   = (s.dstHeight + kMipGenGroupSize - 1u) / kMipGenGroupSize;
            steps.push_back(s);
            w = s.dstWidth;
            h = s.dstHeight;
        }
        return steps;
    }

    MipSourcePath chooseMipPath(MipFilter filter, uint32_t width, uint32_t height, bool gpuReady, bool typedUavStore)
    {
        if (filter == MipFilter::None || textureMipCount(width, height) < 2)
            return MipSourcePath::Single;
        if (gpuReady && typedUavStore && mipGenKernel(filter) != MipGenKernel::None)
            return MipSourcePath::Gpu;
        return MipSourcePath::Cpu;
    }

} // namespace Dark
