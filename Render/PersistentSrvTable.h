#pragma once

#include "Render/DescriptorRing.h"

#include <cstdint>
#include <d3d12.h>

namespace Dark
{

    class DescriptorRingHeap;
    class Renderer;

    // A persistent range on the renderer descriptor ring. Copy and move are exclusive: the
    // destructor defers the free until the graphics fence that is current at release.
    class PersistentSrvTable
    {
    public:
        PersistentSrvTable() = default;
        ~PersistentSrvTable();

        PersistentSrvTable(const PersistentSrvTable&)            = delete;
        PersistentSrvTable& operator=(const PersistentSrvTable&) = delete;
        PersistentSrvTable(PersistentSrvTable&& other) noexcept;
        PersistentSrvTable& operator=(PersistentSrvTable&& other) noexcept;

        // Releases any previous range, then copies `count` CPU-only sources. False when the ring
        // is missing or the persistent region is full (logged).
        bool allocate(Renderer& renderer, const D3D12_CPU_DESCRIPTOR_HANDLE* sources, uint32_t count);
        void release();
        // In-place write. The GPU must not be reading this table, or the table must be new.
        void writeSlot(uint32_t slot, D3D12_CPU_DESCRIPTOR_HANDLE src);

        // Root table only. The ring heap is already bound on `cmd`.
        void bind(ID3D12GraphicsCommandList* cmd, UINT rootParameterIndex) const;

        bool valid() const
        {
            return m_ring != nullptr && m_offset != DescriptorRing::kInvalid && m_count > 0;
        }
        D3D12_GPU_DESCRIPTOR_HANDLE gpu() const;
        ID3D12DescriptorHeap*       heap() const;
        DescriptorRingHeap*         ring() const { return m_ring; }
        uint32_t                    offset() const { return m_offset; }
        uint32_t                    count() const { return m_count; }

    private:
        void clear();

        DescriptorRingHeap* m_ring   = nullptr;
        Renderer*           m_owner  = nullptr;
        uint32_t            m_offset = DescriptorRing::kInvalid;
        uint32_t            m_count  = 0;
    };

} // namespace Dark
