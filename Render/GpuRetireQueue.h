#pragma once

#include <cstdint>
#include <d3d12.h>
#include <unknwn.h>
#include <vector>
#include <wrl/client.h>

#include "Render/GpuAllocator.h"

namespace Dark
{

    // COM objects held until one fence reaches the value given at retire. All values passed to
    // retire and collect must come from the same fence. Not thread safe: one owner thread.
    class GpuRetireQueue
    {
    public:
        // Takes a reference; a null obj is ignored.
        void retire(IUnknown* obj, uint64_t fenceValue);
        // Takes the resource, its allocation, its pool and its allocator reference as one entry; an
        // empty resource is ignored. Leaves r empty. When the entry is dropped it releases them in
        // GpuResource::reset order.
        void retire(GpuResource&& r, uint64_t fenceValue);
        // Drops every object whose value is <= completed. Objects past completed stay held.
        void collect(uint64_t completed);
        // Drops everything. Only after the fence has drained or the device is gone.
        void clear();
        // Drops every reference without Release: the GPU may still be using these objects.
        void detachAll();
        size_t size() const
        {
            return m_entries.size();
        }

    private:
        struct Entry
        {
            Microsoft::WRL::ComPtr<IUnknown> obj;
            GpuResource                      resource;
            uint64_t                         fenceValue = 0;
        };
        std::vector<Entry> m_entries;
    };

    // Recycles allocator/list pairs for one queue type. A slot is reusable only after the
    // fence value it was retired with has completed. Holds at most kMaxSlots pairs; a caller
    // that gets kNone records on a one-off pair instead.
    class UploadListPool
    {
    public:
        static constexpr size_t kMaxSlots = 8;
        static constexpr size_t kNone     = static_cast<size_t>(-1);

        struct Slot
        {
            Microsoft::WRL::ComPtr<ID3D12CommandAllocator>    alloc;
            Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> list;
            uint64_t                                          fenceValue = 0;
            bool                                              ready      = false; // alloc and list exist; set by the caller that made them
            bool                                              busy       = false;
            bool                                              lost       = false; // executed with no fence value; never reused
        };

        // An idle ready slot whose fence value is <= completed (the caller resets its pair), else a
        // new slot that is not ready while under kMaxSlots (the caller creates the pair and sets
        // ready), else kNone.
        // The returned slot is busy until submitted, abandoned, discarded or lost.
        size_t acquire(uint64_t completed);
        // Current index of the slot holding `list`, or kNone. A slot index taken at acquire can move
        // when discard, or abandon of a slot that is not ready, erases a lower slot.
        size_t indexOfList(const ID3D12GraphicsCommandList* list) const;
        // The pair was executed and fenceValue was signaled after it on the slot's fence.
        void submitted(size_t index, uint64_t fenceValue);
        // Nothing was executed. The pair keeps its previous fence value. A slot that is not ready is dropped.
        void abandon(size_t index);
        // The pair will not be executed (Reset or Close failed). The GPU never saw it: Release the
        // objects and drop the slot so it does not count toward kMaxSlots.
        void discard(size_t index);
        // Executed but no fence value was signaled: the GPU may use the pair for an unknown time.
        void lost(size_t index);
        Slot& slot(size_t index)
        {
            return m_slots[index];
        }
        size_t size() const
        {
            return m_slots.size();
        }
        void clear()
        {
            m_slots.clear();
        }
        // Drops every pair without Release: the GPU may still be using them.
        void detachAll();

    private:
        std::vector<Slot> m_slots;
    };

} // namespace Dark
