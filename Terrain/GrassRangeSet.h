#pragma once

#include <cstdint>

namespace Dark::Terrain
{
    struct GrassBladeRange
    {
        uint32_t begin = 0;
        uint32_t count = 0;
    };

    // Sorted, disjoint blade ranges with a fixed capacity and no heap use.
    // Touching or overlapping ranges merge. When full, the two closest ranges merge, so the set
    // may cover blades that never changed, but it never drops one that did.
    class GrassRangeSet
    {
    public:
        static constexpr uint32_t kCapacity = 32;

        bool                   empty() const { return m_count == 0; }
        uint32_t               size() const { return m_count; }
        const GrassBladeRange* data() const { return m_ranges; }
        void                   clear() { m_count = 0; }

        uint64_t blades() const
        {
            uint64_t total = 0;
            for (uint32_t i = 0; i < m_count; ++i)
                total += m_ranges[i].count;
            return total;
        }

        void add(uint32_t begin, uint32_t count)
        {
            if (count == 0)
                return;
            uint64_t end = static_cast<uint64_t>(begin) + count;
            if (end > UINT32_MAX)
                end = UINT32_MAX;
            uint32_t lo = begin;
            uint32_t hi = static_cast<uint32_t>(end);

            // First range that ends at or after lo can merge or follows.
            uint32_t first = 0;
            while (first < m_count && endOf(m_ranges[first]) < lo)
                ++first;
            uint32_t last = first;
            while (last < m_count && m_ranges[last].begin <= hi)
            {
                if (m_ranges[last].begin < lo)
                    lo = m_ranges[last].begin;
                if (endOf(m_ranges[last]) > hi)
                    hi = endOf(m_ranges[last]);
                ++last;
            }
            const uint32_t merged = last - first;
            if (merged == 0 && m_count == kCapacity)
            {
                insertAt(first, lo, hi - lo, true);
                return;
            }
            if (merged == 0)
            {
                insertAt(first, lo, hi - lo, false);
                return;
            }
            m_ranges[first] = GrassBladeRange{ lo, hi - lo };
            const uint32_t drop = merged - 1;
            for (uint32_t i = first + 1; i + drop < m_count; ++i)
                m_ranges[i] = m_ranges[i + drop];
            m_count -= drop;
        }

        // Drops everything at or past limit.
        void clampTo(uint32_t limit)
        {
            uint32_t keep = 0;
            for (uint32_t i = 0; i < m_count; ++i)
            {
                GrassBladeRange r = m_ranges[i];
                if (r.begin >= limit)
                    continue;
                if (endOf(r) > limit)
                    r.count = limit - r.begin;
                m_ranges[keep++] = r;
            }
            m_count = keep;
        }

        // Removes up to maxCount blades from the front of the first range.
        bool popFront(uint32_t maxCount, GrassBladeRange& out)
        {
            if (m_count == 0 || maxCount == 0)
                return false;
            GrassBladeRange& r = m_ranges[0];
            out.begin          = r.begin;
            out.count          = r.count < maxCount ? r.count : maxCount;
            r.begin += out.count;
            r.count -= out.count;
            if (r.count == 0)
            {
                for (uint32_t i = 1; i < m_count; ++i)
                    m_ranges[i - 1] = m_ranges[i];
                --m_count;
            }
            return true;
        }

        bool overlaps(uint32_t begin, uint32_t count) const
        {
            if (count == 0)
                return false;
            const uint64_t end = static_cast<uint64_t>(begin) + count;
            for (uint32_t i = 0; i < m_count; ++i)
            {
                if (m_ranges[i].begin >= end)
                    return false;
                if (endOf(m_ranges[i]) > begin)
                    return true;
            }
            return false;
        }

    private:
        static uint32_t endOf(const GrassBladeRange& r) { return r.begin + r.count; }

        void insertAt(uint32_t at, uint32_t begin, uint32_t count, bool full)
        {
            if (!full)
            {
                for (uint32_t i = m_count; i > at; --i)
                    m_ranges[i] = m_ranges[i - 1];
                m_ranges[at] = GrassBladeRange{ begin, count };
                ++m_count;
                return;
            }
            // Full: fold the new range in, then merge the closest neighbours so one slot frees.
            GrassBladeRange tmp[kCapacity + 1];
            for (uint32_t i = 0; i < at; ++i)
                tmp[i] = m_ranges[i];
            tmp[at] = GrassBladeRange{ begin, count };
            for (uint32_t i = at; i < m_count; ++i)
                tmp[i + 1] = m_ranges[i];
            uint32_t best    = 0;
            uint64_t bestGap = UINT64_MAX;
            for (uint32_t i = 0; i + 1 < kCapacity + 1; ++i)
            {
                const uint64_t gap = static_cast<uint64_t>(tmp[i + 1].begin) - endOf(tmp[i]);
                if (gap < bestGap)
                {
                    bestGap = gap;
                    best    = i;
                }
            }
            tmp[best].count = endOf(tmp[best + 1]) - tmp[best].begin;
            uint32_t out    = 0;
            for (uint32_t i = 0; i < kCapacity + 1; ++i)
            {
                if (i == best + 1)
                    continue;
                m_ranges[out++] = tmp[i];
            }
            m_count = kCapacity;
        }

        GrassBladeRange m_ranges[kCapacity]{};
        uint32_t        m_count = 0;
    };

} // namespace Dark::Terrain
