#include "Sky/CloudVolumeGpuList.h"
#include "Render/GpuAllocator.h"
#include "Core/HrCheck.h"
#include "Core/Log.h"

#include <cstring>

namespace Dark
{


    bool CloudVolumeGpuList::create(ID3D12Device* device)
    {
        m_volumes.reset();
        m_dummy.reset();
        m_mappedVolumes = nullptr;
        m_mappedDummy   = nullptr;
        m_volumesGpu    = 0;
        m_dummyGpu      = 0;
        m_slot          = 0;
        m_count         = 0;

        if (!device)
        {
            DE_LOG_ERROR(LogCategory::Render, "CloudVolumeGpuList::create: null device");
            return false;
        }

        GpuAllocator* allocator = GpuAllocator::fromDevice(device);
        if (!allocator)
        {
            DE_LOG_ERROR(LogCategory::Render, "CloudVolumeGpuList::create: no GpuAllocator");
            return false;
        }
        if (!allocator->createBuffer(kStride * kFrameCount, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, L"DE.CloudVolumes", m_volumes)
            || !allocator->createBuffer(sizeof(GpuCloudVolume), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, L"DE.CloudVolumes.Dummy", m_dummy))
        {
            m_volumes.reset();
            m_dummy.reset();
            return false;
        }

        if (FailedHr(m_volumes->Map(0, nullptr, reinterpret_cast<void**>(&m_mappedVolumes)), "Map cloud volumes")
            || FailedHr(m_dummy->Map(0, nullptr, reinterpret_cast<void**>(&m_mappedDummy)), "Map cloud dummy"))
        {
            m_volumes.reset();
            m_dummy.reset();
            m_mappedVolumes = nullptr;
            m_mappedDummy   = nullptr;
            return false;
        }

        std::memset(m_mappedVolumes, 0, static_cast<size_t>(kStride * kFrameCount));
        std::memset(m_mappedDummy, 0, sizeof(GpuCloudVolume));

        m_volumesGpu = m_volumes->GetGPUVirtualAddress();
        m_dummyGpu   = m_dummy->GetGPUVirtualAddress();

        DE_LOG_INFO(LogCategory::Render, "CloudVolumeGpuList: ready ({} volumes x {} frames)", kMaxCloudVolumes, kFrameCount);
        return true;
    }

    void CloudVolumeGpuList::upload(uint32_t frameIndex, const CloudVolumeDrawList& lists)
    {
        if (!isValid())
            return;
        m_slot  = frameIndex % kFrameCount;
        m_count = lists.count > kMaxCloudVolumes ? kMaxCloudVolumes : lists.count;
        if (m_count == 0)
            return;
        std::memcpy(m_mappedVolumes + static_cast<size_t>(m_slot) * kStride, lists.volumes, static_cast<size_t>(m_count) * sizeof(GpuCloudVolume));
    }

    D3D12_GPU_VIRTUAL_ADDRESS CloudVolumeGpuList::volumesGpuVa() const
    {
        if (!isValid() || m_count == 0)
            return m_dummyGpu;
        return m_volumesGpu + static_cast<UINT64>(m_slot) * kStride;
    }

    D3D12_GPU_VIRTUAL_ADDRESS CloudVolumeGpuList::dummyGpuVa() const
    {
        return m_dummyGpu;
    }

} // namespace Dark
