#pragma once

#include "Assets/AssetHandle.h"
#include "Render/PersistentSrvTable.h"

#include <cstdint>
#include <d3d12.h>

namespace Dark
{

    class Texture2D;

    // D3D12 bind group for a mesh material: maps + shadow (last) in one persistent ring table.
    // bind() sets the root table. The ring heap is already bound on that command list.
    class GpuMaterial
    {
    public:
        static constexpr UINT kAlbedoSlot   = 0;
        static constexpr UINT kNormalSlot   = 1;
        static constexpr UINT kOrmSlot      = 2;
        static constexpr UINT kEmissiveSlot = 3;
        static constexpr UINT kUvSlot       = 4; // space1 t0. t4 in space0 stays free for instance buffers.
        static constexpr UINT kShadowSlot   = 5;
        static constexpr UINT kMapSrvCount  = 5; // G-buffer table (maps + UV, no shadow)
        static constexpr UINT kSrvCount     = 6; // forward table

        // Copies the five map SRVs into a persistent ring table. Shadow stays empty until setShadowSrv.
        // Re-pack defers the previous range. Null retire, or a renderer with no ring, fails after the SRV check.
        bool pack(ID3D12Device* device, const Texture2D& albedo, const Texture2D& normal, const Texture2D& orm, const Texture2D& emissive, const Texture2D& uv, Renderer* retire);
        void bind(ID3D12GraphicsCommandList* cmd, UINT albedoSrvRootIndex) const;
        // In-place write of the shadow slot. The caller drains when a submitted list may be reading it.
        void setShadowSrv(ID3D12Device* device, D3D12_CPU_DESCRIPTOR_HANDLE shadowCpu);
        // In-place write of the albedo slot (debug UNORM vs sRGB). Same drain rule as setShadowSrv.
        void setAlbedoSrv(D3D12_CPU_DESCRIPTOR_HANDLE albedoCpu);

        void           setPackedMapIds(AssetID albedo, AssetID normal, AssetID orm, AssetID emissive, AssetID uv);
        const AssetID* packedMapIds() const { return m_packedMapIds; }

        bool isValid() const { return m_table.valid(); }

    private:
        PersistentSrvTable              m_table;
        D3D12_CPU_DESCRIPTOR_HANDLE     m_sources[kSrvCount]{};
        AssetID                         m_packedMapIds[kMapSrvCount]{};
    };

    // G-buffer table: t0-t3 space0, then the UV mask at t0 space1. One root DWORD.
    inline void fillGBufferMapRanges(D3D12_DESCRIPTOR_RANGE out[2])
    {
        out[0]                                 = {};
        out[0].RangeType                       = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        out[0].NumDescriptors                  = GpuMaterial::kEmissiveSlot + 1u;
        out[0].BaseShaderRegister              = 0;
        out[0].RegisterSpace                   = 0;
        out[0].OffsetInDescriptorsFromTableStart = 0;

        out[1]                                 = {};
        out[1].RangeType                       = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        out[1].NumDescriptors                  = 1;
        out[1].BaseShaderRegister              = 0;
        out[1].RegisterSpace                   = 1;
        out[1].OffsetInDescriptorsFromTableStart = GpuMaterial::kUvSlot;
    }

    // Forward table appends the shadow map at t4 space0. SHADOW_T stays t4.
    inline void fillForwardMapRanges(D3D12_DESCRIPTOR_RANGE out[3])
    {
        D3D12_DESCRIPTOR_RANGE maps[2]{};
        fillGBufferMapRanges(maps);
        out[0] = maps[0];
        out[1] = maps[1];
        out[2]                                 = {};
        out[2].RangeType                       = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        out[2].NumDescriptors                  = 1;
        out[2].BaseShaderRegister              = 4;
        out[2].RegisterSpace                   = 0;
        out[2].OffsetInDescriptorsFromTableStart = GpuMaterial::kShadowSlot;
    }

} // namespace Dark
