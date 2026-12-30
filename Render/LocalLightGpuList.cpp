#include "Render/LocalLightGpuList.h"
#include "Render/GpuAllocator.h"
#include "Core/HrCheck.h"
#include "Core/Log.h"

#include <cstring>

namespace Dark
{


    bool LocalLightGpuList::create(ID3D12Device* device)
    {
        m_lights.reset();
        m_volumeWorld.reset();
        m_dummy.reset();
        m_mappedLights = nullptr;
        m_mappedWorld  = nullptr;
        m_mappedDummy  = nullptr;
        m_lightsGpu    = 0;
        m_worldGpu     = 0;
        m_dummyGpu     = 0;
        m_slot         = 0;
        m_count        = 0;

        if (!device)
        {
            DE_LOG_ERROR(LogCategory::Render, "LocalLightGpuList::create: null device");
            return false;
        }

        static_assert(sizeof(GpuLocalLight) == 336, "light stride");
        static_assert(sizeof(Math::Matrix4f) == 64, "volumeWorld stride");

        GpuAllocator* allocator = GpuAllocator::fromDevice(device);
        if (!allocator)
        {
            DE_LOG_ERROR(LogCategory::Render, "LocalLightGpuList::create: no GpuAllocator");
            return false;
        }
        if (!allocator->createBuffer(kLightStride * kFrameCount, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, L"DE.LocalLights", m_lights)
            || !allocator->createBuffer(kWorldStride * kFrameCount, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, L"DE.LocalLights.VolumeWorld", m_volumeWorld)
            || !allocator->createBuffer(64, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, L"DE.LocalLights.Dummy", m_dummy))
        {
            m_lights.reset();
            m_volumeWorld.reset();
            m_dummy.reset();
            return false;
        }

        if (FailedHr(m_lights->Map(0, nullptr, reinterpret_cast<void**>(&m_mappedLights)), "Map local lights")
            || FailedHr(m_volumeWorld->Map(0, nullptr, reinterpret_cast<void**>(&m_mappedWorld)), "Map local volumeWorld")
            || FailedHr(m_dummy->Map(0, nullptr, reinterpret_cast<void**>(&m_mappedDummy)), "Map local light dummy"))
        {
            m_lights.reset();
            m_volumeWorld.reset();
            m_dummy.reset();
            m_mappedLights = nullptr;
            m_mappedWorld  = nullptr;
            m_mappedDummy  = nullptr;
            return false;
        }

        std::memset(m_mappedLights, 0, static_cast<size_t>(kLightStride * kFrameCount));
        std::memset(m_mappedWorld, 0, static_cast<size_t>(kWorldStride * kFrameCount));
        std::memset(m_mappedDummy, 0, 64);

        m_lightsGpu = m_lights->GetGPUVirtualAddress();
        m_worldGpu  = m_volumeWorld->GetGPUVirtualAddress();
        m_dummyGpu  = m_dummy->GetGPUVirtualAddress();

        DE_LOG_INFO(LogCategory::Render, "LocalLightGpuList: ready ({} lights x {} frames)", kMaxLocalLights, kFrameCount);
        return true;
    }

    void LocalLightGpuList::upload(uint32_t frameIndex, const LocalLightDrawLists& lists)
    {
        if (!isValid())
            return;
        m_slot  = frameIndex % kFrameCount;
        m_count = lists.count > kMaxLocalLights ? kMaxLocalLights : lists.count;
        if (m_count == 0)
            return;
        std::memcpy(m_mappedLights + static_cast<size_t>(m_slot) * kLightStride, lists.lights, static_cast<size_t>(m_count) * sizeof(GpuLocalLight));
        std::memcpy(m_mappedWorld + static_cast<size_t>(m_slot) * kWorldStride, lists.volumeWorld, static_cast<size_t>(m_count) * sizeof(Math::Matrix4f));
    }

    D3D12_GPU_VIRTUAL_ADDRESS LocalLightGpuList::lightsGpuVa() const
    {
        if (!isValid())
            return m_dummyGpu;
        return m_lightsGpu + static_cast<UINT64>(m_slot) * kLightStride;
    }

    D3D12_GPU_VIRTUAL_ADDRESS LocalLightGpuList::volumeWorldGpuVa() const
    {
        if (!isValid())
            return m_dummyGpu;
        return m_worldGpu + static_cast<UINT64>(m_slot) * kWorldStride;
    }

    D3D12_GPU_VIRTUAL_ADDRESS LocalLightGpuList::dummyGpuVa() const
    {
        return m_dummyGpu;
    }

} // namespace Dark
