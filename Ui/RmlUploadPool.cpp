#include "Ui/RmlUploadPool.h"

#include <algorithm>

namespace Dark::Ui
{
    namespace
    {
        bool alignUp(uint64_t value, uint64_t align, uint64_t& out)
        {
            const uint64_t mask = align - 1;
            if (value > UINT64_MAX - mask)
                return false;
            out = (value + mask) & ~mask;
            return true;
        }
    } // namespace

    UploadPool::UploadPool(uint64_t pageBytes, uint32_t retireFrames, uint32_t idlePages)
        : m_pageBytes(pageBytes < kMaxAlign ? kMaxAlign : pageBytes)
        , m_retireFrames(retireFrames)
        , m_idlePages(idlePages)
    {
    }

    bool UploadPool::fit(Page& page, uint64_t size, uint64_t align, uint64_t& offset)
    {
        for (size_t i = 0; i < page.free.size(); ++i)
        {
            const Range range = page.free[i];
            uint64_t    start = 0;
            if (!alignUp(range.offset, align, start))
                continue;
            const uint64_t end = range.offset + range.size;
            if (start > end || end - start < size)
                continue;
            page.free.erase(page.free.begin() + static_cast<std::ptrdiff_t>(i));
            size_t at = i;
            if (start > range.offset)
                page.free.insert(page.free.begin() + static_cast<std::ptrdiff_t>(at++), Range{ range.offset, start - range.offset });
            if (end > start + size)
                page.free.insert(page.free.begin() + static_cast<std::ptrdiff_t>(at), Range{ start + size, end - (start + size) });
            offset = start;
            page.used += size;
            return true;
        }
        return false;
    }

    void UploadPool::release(Page& page, uint64_t offset, uint64_t size)
    {
        auto it = std::lower_bound(page.free.begin(), page.free.end(), offset, [](const Range& r, uint64_t o) { return r.offset < o; });
        it      = page.free.insert(it, Range{ offset, size });
        if (it + 1 != page.free.end() && it->offset + it->size == (it + 1)->offset)
        {
            it->size += (it + 1)->size;
            page.free.erase(it + 1);
        }
        if (it != page.free.begin() && (it - 1)->offset + (it - 1)->size == it->offset)
        {
            (it - 1)->size += it->size;
            page.free.erase(it);
        }
        page.used -= size;
    }

    uint32_t UploadPool::newPageSlot(uint64_t bytes, bool dedicated)
    {
        uint32_t slot = 0;
        while (slot < m_pages.size() && m_pages[slot].live)
            ++slot;
        if (slot == m_pages.size())
            m_pages.emplace_back();
        Page& page     = m_pages[slot];
        page           = Page{};
        page.live      = true;
        page.dedicated = dedicated;
        page.bytes     = bytes;
        page.free.push_back(Range{ 0, bytes });
        return slot;
    }

    bool UploadPool::allocate(uint64_t size, uint64_t align, UploadSpan& out, bool& newPage)
    {
        out     = UploadSpan{};
        newPage = false;
        if (size == 0 || size > kMaxSpanBytes || align == 0 || align > kMaxAlign || (align & (align - 1)) != 0)
            return false;
        if (size <= m_pageBytes)
        {
            for (uint32_t i = 0; i < m_pages.size(); ++i)
            {
                Page& page = m_pages[i];
                if (!page.live || page.dedicated)
                    continue;
                uint64_t offset = 0;
                if (fit(page, size, align, offset))
                {
                    out     = UploadSpan{ i, offset, size };
                    m_inUse += size;
                    return true;
                }
            }
        }
        const bool     dedicated = size > m_pageBytes;
        const uint32_t slot      = newPageSlot(dedicated ? size : m_pageBytes, dedicated);
        uint64_t       offset    = 0;
        if (!fit(m_pages[slot], size, align, offset))
        {
            m_pages[slot] = Page{};
            return false;
        }
        out     = UploadSpan{ slot, offset, size };
        newPage = true;
        m_inUse += size;
        return true;
    }

    void UploadPool::retire(const UploadSpan& span)
    {
        if (!span.valid() || span.page >= m_pages.size() || !m_pages[span.page].live)
            return;
        m_retired.push_back(Retired{ span, m_frame });
    }

    void UploadPool::beginFrame(std::vector<uint32_t>& freedPages)
    {
        freedPages.clear();
        ++m_frame;
        for (size_t i = 0; i < m_retired.size();)
        {
            if (m_frame - m_retired[i].frame < m_retireFrames)
            {
                ++i;
                continue;
            }
            const UploadSpan span = m_retired[i].span;
            m_retired[i]          = m_retired.back();
            m_retired.pop_back();
            if (span.page >= m_pages.size() || !m_pages[span.page].live)
                continue;
            release(m_pages[span.page], span.offset, span.size);
            m_inUse -= span.size;
        }

        uint32_t idle = 0;
        for (uint32_t i = 0; i < m_pages.size(); ++i)
        {
            Page& page = m_pages[i];
            // used still counts retired spans, so a page with spans in their retire window is not empty.
            if (!page.live || page.used != 0)
                continue;
            if (!page.dedicated && idle < m_idlePages)
            {
                ++idle;
                continue;
            }
            page = Page{};
            freedPages.push_back(i);
        }
    }

    void UploadPool::dropPage(uint32_t page)
    {
        if (page >= m_pages.size() || !m_pages[page].live)
            return;
        m_inUse -= m_pages[page].used;
        m_pages[page] = Page{};
        m_retired.erase(std::remove_if(m_retired.begin(), m_retired.end(), [page](const Retired& r) { return r.span.page == page; }), m_retired.end());
    }

    void UploadPool::reset()
    {
        m_pages.clear();
        m_retired.clear();
        m_inUse = 0;
    }

    uint64_t UploadPool::pageBytes(uint32_t page) const
    {
        return page < m_pages.size() && m_pages[page].live ? m_pages[page].bytes : 0;
    }

    uint32_t UploadPool::livePages() const
    {
        uint32_t count = 0;
        for (const Page& page : m_pages)
            count += page.live ? 1u : 0u;
        return count;
    }
} // namespace Dark::Ui
