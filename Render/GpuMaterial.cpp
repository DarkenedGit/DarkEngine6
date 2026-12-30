#include "Render/GpuMaterial.h"
#include "Render/Renderer.h"
#include "Render/Texture2D.h"
#include "Core/Log.h"

namespace Dark
{

    bool GpuMaterial::pack(ID3D12Device* device, const Texture2D& albedo, const Texture2D& normal, const Texture2D& orm, const Texture2D& emissive, const Texture2D& uv, Renderer* retire)
    {
        (void)device;
        auto requireSrv = [](const Texture2D& tex, const char* name) -> bool {
            if (tex.valid() && tex.cpuHandle().ptr != 0)
                return true;
            DE_LOG_ERROR(LogCategory::Render, "GpuMaterial::pack: {} has no CPU SRV", name);
            return false;
        };
        if (!requireSrv(albedo, "albedo") || !requireSrv(normal, "normal") || !requireSrv(orm, "orm") || !requireSrv(emissive, "emissive") || !requireSrv(uv, "uv"))
            return false;
        if (!retire || !retire->descriptorRing())
        {
            DE_LOG_ERROR(LogCategory::Render, "GpuMaterial::pack: no descriptor ring");
            return false;
        }
        D3D12_CPU_DESCRIPTOR_HANDLE src[kSrvCount]{};
        src[kAlbedoSlot]   = albedo.cpuHandle();
        src[kNormalSlot]   = normal.cpuHandle();
        src[kOrmSlot]      = orm.cpuHandle();
        src[kEmissiveSlot] = emissive.cpuHandle();
        src[kUvSlot]       = uv.cpuHandle();
        // Shadow is the last slot, filled later by setShadowSrv.
        if (!m_table.allocate(*retire, src, kSrvCount))
            return false;
        for (UINT i = 0; i < kSrvCount; ++i)
            m_sources[i] = src[i];
        return true;
    }

    void GpuMaterial::setPackedMapIds(AssetID albedo, AssetID normal, AssetID orm, AssetID emissive, AssetID uv)
    {
        m_packedMapIds[kAlbedoSlot]   = albedo;
        m_packedMapIds[kNormalSlot]   = normal;
        m_packedMapIds[kOrmSlot]      = orm;
        m_packedMapIds[kEmissiveSlot] = emissive;
        m_packedMapIds[kUvSlot]       = uv;
    }

    void GpuMaterial::bind(ID3D12GraphicsCommandList* cmd, UINT albedoSrvRootIndex) const
    {
        m_table.bind(cmd, albedoSrvRootIndex);
    }

    void GpuMaterial::setShadowSrv(ID3D12Device* device, D3D12_CPU_DESCRIPTOR_HANDLE shadowCpu)
    {
        (void)device;
        m_sources[kShadowSlot] = shadowCpu;
        m_table.writeSlot(kShadowSlot, shadowCpu);
    }

    void GpuMaterial::setAlbedoSrv(D3D12_CPU_DESCRIPTOR_HANDLE albedoCpu)
    {
        m_sources[kAlbedoSlot] = albedoCpu;
        m_table.writeSlot(kAlbedoSlot, albedoCpu);
    }

} // namespace Dark
