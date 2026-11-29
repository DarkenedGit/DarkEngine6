#pragma once

#include "Render/RenderTargetPool.h"
#include "Render/UavFormat.h"

#include <d3d12.h>
#include <memory>

namespace Dark
{
    class GpuAllocator;

    // The UAV of a target with desc.uav: mip 0 of every slice in uavFormat (else the resource format).
    // Format DXGI_FORMAT_UNKNOWN when that is typeless, sRGB, depth or compressed: no UAV is created.
    inline D3D12_UNORDERED_ACCESS_VIEW_DESC targetUavDesc(const Rg::TargetDesc& desc)
    {
        D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
        view.Format = uavViewFormat(static_cast<DXGI_FORMAT>(desc.uavFormat != 0 ? desc.uavFormat : desc.format));
        if (desc.arraySize <= 1)
        {
            view.ViewDimension      = D3D12_UAV_DIMENSION_TEXTURE2D;
            view.Texture2D.MipSlice = 0;
        }
        else
        {
            view.ViewDimension            = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
            view.Texture2DArray.MipSlice  = 0;
            view.Texture2DArray.ArraySize = desc.arraySize;
        }
        return view;
    }

    // D3D12 backend for the graph's persistent target registry. CPU RTV/DSV/SRV/UAV descriptor pages
    // belong to this backend; the shader-visible tables remain with the opaque pipelines until
    // Phase 6. Every texture is allocated through GpuAllocator (D3D12MA); there is no aliasing.
    class D3D12TargetBackend final : public Rg::TargetBackend
    {
    public:
        explicit D3D12TargetBackend(GpuAllocator& allocator);
        ~D3D12TargetBackend() override; // the caller must drain the GPU before destruction
        D3D12TargetBackend(const D3D12TargetBackend&)            = delete;
        D3D12TargetBackend& operator=(const D3D12TargetBackend&) = delete;

        std::unique_ptr<Rg::TargetStorage> create(const Rg::TargetDesc& desc, Rg::TargetExtent extent, const char* name) override;
        void                               retire(std::unique_ptr<Rg::TargetStorage> storage) override;

        // Before unregister/replacement, specify the last submitted graphics fence that could
        // reference the target. collect releases WHOLE targets (views, Allocation and resource)
        // only when that fence is complete. No waits or frame-count guesses in this backend.
        void     retireAfter(uint64_t lastSubmittedFence);
        void     collect(uint64_t completedFence);
        uint32_t retiredCount() const;

    private:
        struct Impl;
        std::unique_ptr<Impl> m_impl;
    };
} // namespace Dark
