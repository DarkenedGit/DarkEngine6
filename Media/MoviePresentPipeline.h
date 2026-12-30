#pragma once

#include <cstdint>
#include <d3d12.h>
#include <wrl/client.h>

namespace Dark
{

    class DescriptorRingHeap;
    using Microsoft::WRL::ComPtr;

    // Window UV rect (x0, y0, x1, y1), origin top-left, plus opacity. Eight root constants.
    struct MoviePresentConstants
    {
        float rect[4];
        float opacity;
        float pad[3];
    };

    static_assert(sizeof(MoviePresentConstants) == 8 * sizeof(float), "movie present root constant size");

    // Opaque fullscreen present of one B8G8R8A8_UNORM SRV. The caller supplies the rect.
    class MoviePresentPipeline
    {
    public:
        static constexpr UINT kRootConstants = 0;
        static constexpr UINT kRootFrameSrv  = 1;
        static constexpr UINT kConstantCount = 8;

        MoviePresentPipeline() = default;

        bool create(ID3D12Device* device);

        // Binds the ring, then the frame table. frameSrv must be a ring handle.
        void draw(ID3D12GraphicsCommandList* cmd, DescriptorRingHeap* ring, D3D12_GPU_DESCRIPTOR_HANDLE frameSrv, const float rect[4], float opacity) const;

        bool isValid() const
        {
            return m_pso != nullptr;
        }

    private:
        ComPtr<ID3D12RootSignature> m_rootSignature;
        ComPtr<ID3D12PipelineState> m_pso;
    };

} // namespace Dark
