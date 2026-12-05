#pragma once

#include "Render/MipGenPlan.h"

#include <cstdint>
#include <vector>

#include <d3d12.h>
#include <wrl/client.h>

namespace Dark
{

    using Microsoft::WRL::ComPtr;

    // Compute pipelines for MipGen.hlsl, one per MipGenKernel. Records the dispatches only; the
    // caller owns the command list and keeps the descriptor heap alive until the GPU is done.
    class MipGenerator
    {
    public:
        // False (logged) leaves the generator unusable; uploads then use the CPU chain.
        bool init(ID3D12Device* device);
        bool ready() const
        {
            return m_root != nullptr;
        }

        // viewFormat is the per-mip SRV and UAV format (typed, never _SRGB). Cached per format.
        bool typedUavStoreSupported(ID3D12Device* device, DXGI_FORMAT viewFormat);

        // Every subresource of texture is in PIXEL_SHADER_RESOURCE before and after. texture has
        // ALLOW_UNORDERED_ACCESS and at least steps.back().srcMip + 2 levels. heapOut gets the
        // shader-visible heap the dispatches use. False records nothing.
        bool record(ID3D12Device* device, ID3D12GraphicsCommandList* cmd, ID3D12Resource* texture, DXGI_FORMAT viewFormat, MipGenKernel kernel,
                    const std::vector<MipGenStep>& steps, ComPtr<ID3D12DescriptorHeap>& heapOut);

    private:
        static constexpr uint32_t kKernelCount = 5;

        struct FormatSupport
        {
            DXGI_FORMAT format    = DXGI_FORMAT_UNKNOWN;
            bool        supported = false;
        };

        ComPtr<ID3D12RootSignature> m_root;
        ComPtr<ID3D12PipelineState> m_pso[kKernelCount];
        FormatSupport               m_support[4]{};
        uint32_t                    m_supportCount = 0;
    };

} // namespace Dark
