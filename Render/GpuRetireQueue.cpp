#include "Render/GpuRetireQueue.h"

#include <cstddef>
#include <utility>

namespace Dark
{

    void GpuRetireQueue::retire(IUnknown* obj, uint64_t fenceValue)
    {
        if (!obj)
            return;
        Entry e;
        e.obj        = obj;
        e.fenceValue = fenceValue;
        m_entries.push_back(std::move(e));
    }

    void GpuRetireQueue::retire(GpuResource&& r, uint64_t fenceValue)
    {
        // Placement memory has no resource of its own, so emptiness is "no resource and no allocation".
        if (!r && !r.allocation())
            return;
        Entry e;
        e.resource   = std::move(r);
        e.fenceValue = fenceValue;
        m_entries.push_back(std::move(e));
    }

    void GpuRetireQueue::collect(uint64_t completed)
    {
        std::erase_if(m_entries, [completed](const Entry& e) { return e.fenceValue <= completed; });
    }

    void GpuRetireQueue::clear()
    {
        m_entries.clear();
    }

    void GpuRetireQueue::detachAll()
    {
        for (Entry& e : m_entries)
        {
            e.obj.Detach();
            e.resource.detachWithoutRelease();
        }
        m_entries.clear();
    }

    void UploadListPool::detachAll()
    {
        for (Slot& s : m_slots)
        {
            s.alloc.Detach();
            s.list.Detach();
        }
        m_slots.clear();
    }

    size_t UploadListPool::acquire(uint64_t completed)
    {
        for (size_t i = 0; i < m_slots.size(); ++i)
        {
            Slot& s = m_slots[i];
            if (s.ready && !s.busy && !s.lost && s.fenceValue <= completed)
            {
                s.busy = true;
                return i;
            }
        }
        if (m_slots.size() >= kMaxSlots)
            return kNone;
        Slot fresh;
        fresh.busy = true;
        m_slots.push_back(std::move(fresh));
        return m_slots.size() - 1;
    }

    size_t UploadListPool::indexOfList(const ID3D12GraphicsCommandList* list) const
    {
        if (!list)
            return kNone;
        for (size_t i = 0; i < m_slots.size(); ++i)
        {
            if (m_slots[i].list.Get() == list)
                return i;
        }
        return kNone;
    }

    void UploadListPool::submitted(size_t index, uint64_t fenceValue)
    {
        if (index >= m_slots.size())
            return;
        Slot& s      = m_slots[index];
        s.busy       = false;
        s.fenceValue = fenceValue;
    }

    void UploadListPool::abandon(size_t index)
    {
        if (index >= m_slots.size())
            return;
        Slot& s = m_slots[index];
        s.busy  = false;
        if (!s.ready)
            m_slots.erase(m_slots.begin() + static_cast<std::ptrdiff_t>(index));
    }

    void UploadListPool::discard(size_t index)
    {
        if (index >= m_slots.size())
            return;
        m_slots[index].alloc.Reset();
        m_slots[index].list.Reset();
        m_slots.erase(m_slots.begin() + static_cast<std::ptrdiff_t>(index));
    }

    void UploadListPool::lost(size_t index)
    {
        if (index >= m_slots.size())
            return;
        Slot& s = m_slots[index];
        s.busy  = false;
        s.lost  = true;
    }

} // namespace Dark
