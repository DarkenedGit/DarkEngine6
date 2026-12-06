#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace Dark
{

    // Integer slots held until one fence reaches the value given at retire. All values passed to retire and collect
    // must come from the same fence. Not thread safe: one owner thread.
    class FenceSlotRetire
    {
    public:
        void retire(int slot, uint64_t fenceValue)
        {
            m_entries.push_back(Entry{ slot, fenceValue });
        }

        // Calls release(slot) once for every slot whose value is <= completed. Slots past completed stay held.
        template <class Release>
        void collect(uint64_t completed, Release&& release)
        {
            for (size_t i = 0; i < m_entries.size();)
            {
                if (m_entries[i].fenceValue > completed)
                {
                    ++i;
                    continue;
                }
                const int slot = m_entries[i].slot;
                m_entries[i]   = m_entries.back();
                m_entries.pop_back();
                release(slot);
            }
        }

        // Forgets every slot without releasing it.
        void clear()
        {
            m_entries.clear();
        }

        size_t size() const
        {
            return m_entries.size();
        }

    private:
        struct Entry
        {
            int      slot       = -1;
            uint64_t fenceValue = 0;
        };
        std::vector<Entry> m_entries;
    };

} // namespace Dark
