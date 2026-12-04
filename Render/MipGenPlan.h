#pragma once

#include "Render/TextureMips.h"

#include <cstdint>
#include <vector>

namespace Dark
{

    // Compute kernel (MipGen.hlsl permutation) that gives the same levels as buildMipChain.
    enum class MipGenKernel : uint8_t
    {
        None = 0,
        Unorm,  // RGBA8 byte average
        Srgb,   // RGBA8: RGB averaged in linear light, alpha as bytes
        Normal, // RGBA8 tangent-space normal, renormalized
        Float,  // RGBA16F channel average
    };

    MipGenKernel mipGenKernel(MipFilter filter);

    // Threads per group on each axis, one thread per destination texel.
    inline constexpr uint32_t kMipGenGroupSize = 8;

    // One dispatch: reads srcMip and writes srcMip + 1.
    struct MipGenStep
    {
        uint32_t srcMip    = 0;
        uint32_t srcWidth  = 0;
        uint32_t srcHeight = 0;
        uint32_t dstWidth  = 0;
        uint32_t dstHeight = 0;
        uint32_t groupsX   = 0;
        uint32_t groupsY   = 0;
    };

    // Steps for mips 1 to textureMipCount - 1. Empty for one level or a filter with no kernel.
    std::vector<MipGenStep> planMipGen(uint32_t width, uint32_t height, MipFilter filter);

    // Integer form of buildMipChain's byte rounding (sum / count + 0.5, truncated). MipGen.hlsl
    // AverageByte must stay the same. count is 1 to 9.
    constexpr uint32_t mipAverageByte(uint32_t sum, uint32_t count)
    {
        const uint32_t v = (2u * sum + count) / (2u * count);
        return v > 255u ? 255u : v;
    }

    // Where a texture's lower mips come from.
    enum class MipSourcePath : uint8_t
    {
        Single, // one level (MipFilter::None or a 1x1 image)
        Cpu,    // buildMipChain, uploaded with mip 0
        Gpu,    // mip 0 uploaded, lower mips built by MipGen.hlsl
    };

    // gpuReady: the generator's pipelines exist. typedUavStore: the view format supports typed UAV
    // stores on this device. Without either, the CPU chain is used.
    MipSourcePath chooseMipPath(MipFilter filter, uint32_t width, uint32_t height, bool gpuReady, bool typedUavStore);

} // namespace Dark
