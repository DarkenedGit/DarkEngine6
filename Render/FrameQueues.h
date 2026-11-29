#pragma once

#include "Render/RenderGraphTypes.h"

#include <cstdint>

struct ID3D12CommandList;
struct ID3D12GraphicsCommandList;

namespace Dark
{

    class DescriptorRingHeap;

    // What the frame-graph executor needs from the queues (render-graph plan Phase 10). Renderer
    // implements it. The graphics list is always open during the frame; the compute list exists only
    // when the compute queue was created, and opens on first use. A part submit closes the queue's
    // list, submits it and continues on a fresh one (graphics) or on the next use (compute). Fence
    // values are monotonic per queue; 0 means the operation failed.
    class FrameQueues
    {
    public:
        virtual ID3D12GraphicsCommandList* graphicsList()                                                        = 0;
        virtual ID3D12GraphicsCommandList* computeList()                                                         = 0;
        virtual bool                       submitGraphicsPart()                                                  = 0;
        virtual bool                       submitComputePart()                                                   = 0;
        virtual uint64_t                   signalQueue(Rg::Queue queue)                                          = 0;
        virtual bool                       waitQueue(Rg::Queue waitQueue, Rg::Queue signalQueue, uint64_t value) = 0;
        virtual DescriptorRingHeap*        frameDescriptorRing()                                                 = 0;

    protected:
        ~FrameQueues() = default;
    };

    // Submission order of one frame's graphics parts. The shadow worker's closed list goes once, in
    // front of the first part submitted after it is ready: the host joins the worker before the first
    // part, so that is the first part, and the passes after the split may read the shadow maps it
    // draws. Without a split the frame is one part, [shadow, main], as before Phase 10.
    class FrameSubmitOrder
    {
    public:
        void beginFrame()
        {
            m_parts      = 0;
            m_shadowSent = false;
        }
        // `shadow`: the worker's closed list, or null when it recorded nothing (yet) this frame.
        uint32_t lists(ID3D12CommandList* shadow, ID3D12CommandList* main, ID3D12CommandList* (&out)[2])
        {
            uint32_t n = 0;
            if (shadow && !m_shadowSent)
            {
                out[n++]     = shadow;
                m_shadowSent = true;
            }
            out[n++] = main;
            ++m_parts;
            return n;
        }
        uint32_t partsSubmitted() const
        {
            return m_parts;
        }

    private:
        uint32_t m_parts      = 0;
        bool     m_shadowSent = false;
    };

} // namespace Dark
