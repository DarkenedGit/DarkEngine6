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

    // The compute list's frame state (Renderer). Recording ends only when Close and the submit
    // succeed: a list whose Close failed stays open, fails the frame, and is closed again before its
    // slot's allocator resets. The graphics queue must wait for the last compute signal of the frame
    // before the frame fence; a failed compute submit or signal leaves work the frame fence does not
    // cover, so the frame fails and the GPU is drained. A failed allocator reset turns async compute
    // off without releasing the queue or the fences: frames in flight still wait on them.
    class ComputeFrameState
    {
    public:
        void beginFrame()
        {
            m_unsignalled    = false;
            m_failed         = false;
            m_signalled      = 0;
            m_graphicsWaited = 0;
        }
        bool listOpen() const
        {
            return m_open;
        }
        // The slot's list may record: opened this frame and not failed.
        bool listUsable() const
        {
            return m_open && !m_failed && !m_disabled;
        }
        void listOpened()
        {
            m_open = true;
        }
        // Close + ExecuteCommandLists of a compute part.
        void partSubmitted(bool ok)
        {
            if (ok)
            {
                m_open        = false;
                m_unsignalled = true;
            }
            else
                m_failed = true;
        }
        // beginFrame closing a list left open by a failed frame.
        void staleListClosed(bool ok)
        {
            if (ok)
                m_open = false;
        }
        void signalled(bool ok, uint64_t value)
        {
            if (!ok)
            {
                m_failed = true;
                return;
            }
            m_signalled   = value;
            m_unsignalled = false;
        }
        void graphicsWaited(uint64_t value)
        {
            if (value > m_graphicsWaited)
                m_graphicsWaited = value;
        }
        bool needsSignal() const
        {
            return m_unsignalled;
        }
        // The compute value the graphics queue still has to wait for this frame; 0 for none.
        uint64_t graphicsWaitNeeded() const
        {
            return m_signalled > m_graphicsWaited ? m_signalled : 0;
        }
        bool frameFailed() const
        {
            return m_failed;
        }
        void disable()
        {
            m_disabled = true;
        }
        bool disabled() const
        {
            return m_disabled;
        }

    private:
        uint64_t m_signalled      = 0;
        uint64_t m_graphicsWaited = 0;
        bool     m_open           = false;
        bool     m_unsignalled    = false;
        bool     m_failed         = false;
        bool     m_disabled       = false;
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
