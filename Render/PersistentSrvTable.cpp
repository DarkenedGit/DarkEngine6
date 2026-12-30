#include "Render/PersistentSrvTable.h"

#include "Render/DescriptorRingHeap.h"
#include "Render/Renderer.h"
#include "Core/Log.h"

namespace Dark
{

    PersistentSrvTable::~PersistentSrvTable()
    {
        release();
    }

    PersistentSrvTable::PersistentSrvTable(PersistentSrvTable&& other) noexcept
        : m_ring(other.m_ring)
        , m_owner(other.m_owner)
        , m_offset(other.m_offset)
        , m_count(other.m_count)
    {
        other.clear();
    }

    PersistentSrvTable& PersistentSrvTable::operator=(PersistentSrvTable&& other) noexcept
    {
        if (this == &other)
            return *this;
        release();
        m_ring   = other.m_ring;
        m_owner  = other.m_owner;
        m_offset = other.m_offset;
        m_count  = other.m_count;
        other.clear();
        return *this;
    }

    void PersistentSrvTable::clear()
    {
        m_ring   = nullptr;
        m_owner  = nullptr;
        m_offset = DescriptorRing::kInvalid;
        m_count  = 0;
    }

    bool PersistentSrvTable::allocate(Renderer& renderer, const D3D12_CPU_DESCRIPTOR_HANDLE* sources, uint32_t count)
    {
        release();
        DescriptorRingHeap* ring = renderer.descriptorRing();
        if (!ring || !sources || count == 0)
        {
            DE_LOG_ERROR(LogCategory::Render, "PersistentSrvTable: no descriptor ring for {} slots", count);
            return false;
        }
        const uint32_t offset = ring->allocatePersistentLogged(count);
        if (offset == DescriptorRing::kInvalid)
            return false;
        ring->copySlots(offset, sources, count);
        m_ring   = ring;
        m_owner  = &renderer;
        m_offset = offset;
        m_count  = count;
        return true;
    }

    void PersistentSrvTable::release()
    {
        if (m_owner && m_ring && m_offset != DescriptorRing::kInvalid && m_count > 0)
            m_owner->deferFreeDescriptors(m_offset, m_count);
        clear();
    }

    void PersistentSrvTable::writeSlot(uint32_t slot, D3D12_CPU_DESCRIPTOR_HANDLE src)
    {
        if (!valid() || slot >= m_count || src.ptr == 0 || !m_ring)
            return;
        m_ring->copySlots(m_offset + slot, &src, 1);
    }

    void PersistentSrvTable::bind(ID3D12GraphicsCommandList* cmd, UINT rootParameterIndex) const
    {
        if (!cmd || !valid())
            return;
        const D3D12_GPU_DESCRIPTOR_HANDLE table = gpu();
        if (table.ptr == 0)
            return;
        cmd->SetGraphicsRootDescriptorTable(rootParameterIndex, table);
    }

    D3D12_GPU_DESCRIPTOR_HANDLE PersistentSrvTable::gpu() const
    {
        if (!valid() || !m_ring)
            return {};
        return m_ring->gpu(m_offset);
    }

    ID3D12DescriptorHeap* PersistentSrvTable::heap() const
    {
        if (!valid() || !m_ring)
            return nullptr;
        return m_ring->heap();
    }

} // namespace Dark
