#pragma once

#include <cstdint>
#include <vector>

// Sub-allocation bookkeeping for the RmlUi upload heap. No RmlUi or D3D12 dependency: the render
// interface owns one mapped upload buffer per page and asks this class where each upload goes.
namespace Dark::Ui
{
    struct UploadSpan
    {
        static constexpr uint32_t kNoPage = 0xFFFFFFFFu;

        uint32_t page   = kNoPage;
        uint64_t offset = 0;
        uint64_t size   = 0;

        bool valid() const { return page != kNoPage && size != 0; }
    };

    class UploadPool
    {
    public:
        // 1 MiB pages hold a few thousand typical glyph or box geometries.
        static constexpr uint64_t kDefaultPageBytes = 1ull << 20;
        // Matches Renderer::deferRelease: a released span is reused only after this many beginFrame
        // calls, so no frame still in flight on the GPU reads it.
        static constexpr uint32_t kDefaultRetireFrames = 3;
        // Empty shared pages kept for reuse. Further empty pages, and every empty dedicated page, are freed.
        static constexpr uint32_t kDefaultIdlePages = 2;
        // Largest supported alignment (D3D12 constant buffer placement).
        static constexpr uint64_t kMaxAlign = 256;
        // D3D12 buffer views take UINT sizes.
        static constexpr uint64_t kMaxSpanBytes = 0xFFFFFFFFull;

        explicit UploadPool(uint64_t pageBytes = kDefaultPageBytes, uint32_t retireFrames = kDefaultRetireFrames,
                            uint32_t idlePages = kDefaultIdlePages);

        // align is a power of two up to kMaxAlign; size is 1..kMaxSpanBytes. A request larger than a page
        // gets a dedicated page of exactly that size. newPage is true when out.page has no backing
        // yet: the caller creates pageBytes(out.page) bytes for it, or calls dropPage on failure.
        bool allocate(uint64_t size, uint64_t align, UploadSpan& out, bool& newPage);

        // The span stays reserved until kDefaultRetireFrames more beginFrame calls.
        void retire(const UploadSpan& span);

        // Called once per rendered frame before any draw. Reclaims spans whose retire time has
        // passed. freedPages receives pages that are now empty and released; the caller frees their
        // backing (through deferred release).
        void beginFrame(std::vector<uint32_t>& freedPages);

        // Backing creation failed: forget the page and every span in it.
        void dropPage(uint32_t page);

        // Forget everything, live spans included. For device teardown only.
        void reset();

        uint64_t pageBytes(uint32_t page) const;
        uint32_t livePages() const;
        uint64_t bytesInUse() const { return m_inUse; }
        uint64_t frame() const { return m_frame; }

    private:
        struct Range
        {
            uint64_t offset = 0;
            uint64_t size   = 0;
        };
        struct Page
        {
            bool               live      = false;
            bool               dedicated = false;
            uint64_t           bytes     = 0;
            uint64_t           used      = 0;
            std::vector<Range> free; // sorted by offset, never adjacent
        };
        struct Retired
        {
            UploadSpan span;
            uint64_t   frame = 0;
        };

        bool     fit(Page& page, uint64_t size, uint64_t align, uint64_t& offset);
        void     release(Page& page, uint64_t offset, uint64_t size);
        uint32_t newPageSlot(uint64_t bytes, bool dedicated);

        uint64_t             m_pageBytes;
        uint32_t             m_retireFrames;
        uint32_t             m_idlePages;
        uint64_t             m_frame = 0;
        uint64_t             m_inUse = 0;
        std::vector<Page>    m_pages;
        std::vector<Retired> m_retired;
    };
} // namespace Dark::Ui
