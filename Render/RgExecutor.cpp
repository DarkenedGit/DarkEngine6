#include "Render/RgExecutor.h"

#include "Core/Log.h"
#include "Render/DescriptorRingHeap.h"
#include "Render/Profile.h"

namespace Dark
{

    RgExecutor::RgExecutor() :
        RgExecutor(MarkerOps{ &profileGpuSuspend, &profileGpuResume })
    {
    }

    RgExecutor::RgExecutor(const MarkerOps& markers) :
        m_markers(markers)
    {
    }

    void RgExecutor::beginFrame(FrameQueues& queues, const Rg::RenderGraph& graph)
    {
        m_queues = &queues;
        m_graph  = &graph;
        m_ok     = true;
        m_unsafe = 0;
        for (std::vector<uint64_t>& fences : m_fenceOf)
            fences.clear();
        resetSplits();
    }

    ID3D12GraphicsCommandList* RgExecutor::commandList(Rg::Queue queue) const
    {
        if (!m_queues)
            return nullptr;
        return queue == Rg::Queue::Graphics ? m_queues->graphicsList() : m_queues->computeList();
    }

    void RgExecutor::fail(uint32_t what, const char* message)
    {
        m_ok = false;
        if (m_logged & (1u << what))
            return;
        m_logged |= 1u << what;
        DE_LOG_ERROR(LogCategory::Render, "RgExecutor: {} (logs once)", message);
    }

    void RgExecutor::failUnsafe(uint32_t what, const char* message)
    {
        ++m_unsafe;
        fail(what, message);
    }

    ID3D12Resource* RgExecutor::resolve(const void* context, uint16_t resource)
    {
        return static_cast<const Rg::RenderGraph*>(context)->nativeResource(resource);
    }

    void RgExecutor::recordBarriers(const Rg::BarrierBatch& batch, const Rg::BarrierRec* records)
    {
        ID3D12GraphicsCommandList* cmd = commandList(batch.queue);
        if (!cmd || !m_graph)
        {
            failUnsafe(0, "a barrier batch without its queue's list");
            return;
        }
        m_emitter.record(cmd, records, batch.count, &RgExecutor::resolve, m_graph, m_graph->options().validate);
    }

    void RgExecutor::passBegin(const Rg::PassContext& ctx)
    {
        // Compute passes are compiled only when the compute queue exists (FrameComposer).
        if (ctx.queue() != Rg::Queue::Graphics && !ctx.cmd())
            failUnsafe(1, "a pass on the async compute queue without the compute list");
        // A compute pass gets its own profiler range (the graphics list's ranges come from the host
        // scopes around execute), so its time is not folded into the enclosing graphics range.
        if (ctx.scopeName() && ctx.queue() != Rg::Queue::Graphics)
            profileCpuBegin(ctx.scopeName(), ctx.scopeColor());
        if (ctx.scopeName())
            profileGpuBegin(ctx.cmd(), ctx.scopeName(), ctx.scopeColor());
        // Opaque passes may leave any heap bound; a converted pass binds nothing itself.
        if (!ctx.ownBarriers() && ctx.cmd())
        {
            if (DescriptorRingHeap* ring = m_queues ? m_queues->frameDescriptorRing() : nullptr)
                ring->bind(ctx.cmd());
            else
                fail(5, "a converted pass without the descriptor ring");
        }
    }

    uint64_t RgExecutor::descriptorTable(const uint64_t* cpu, uint32_t count)
    {
        DescriptorRingHeap* ring = m_queues ? m_queues->frameDescriptorRing() : nullptr;
        if (!ring || !cpu || count == 0 || count > 32)
            return 0;
        D3D12_CPU_DESCRIPTOR_HANDLE handles[32];
        for (uint32_t i = 0; i < count; ++i)
            handles[i].ptr = static_cast<SIZE_T>(cpu[i]);
        return ring->frameTable(handles, count).ptr;
    }

    void RgExecutor::passEnd(const Rg::PassContext& ctx)
    {
        if (ctx.scopeName())
            profileGpuEnd(ctx.cmd());
        if (ctx.scopeName() && ctx.queue() != Rg::Queue::Graphics)
            profileCpuEnd();
    }

    void RgExecutor::unbindTargets(Rg::Queue queue)
    {
        if (queue != Rg::Queue::Graphics)
            return;
        if (ID3D12GraphicsCommandList* cmd = commandList(queue))
            cmd->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
    }

    bool RgExecutor::submitList(Rg::Queue queue)
    {
        if (!m_queues)
        {
            fail(2, "a part submit without the frame queues");
            return false;
        }
        if (queue != Rg::Queue::Graphics)
        {
            // Pass scopes end in passEnd, before any signal or wait: nothing is open on a compute
            // part, and its list reopens only when the next compute pass records.
            const bool ok = m_queues->submitComputePart();
            if (!ok)
                fail(2, "a compute part submit failed; the rest of the frame records on");
            return ok;
        }
        // Marker events must begin and end on one list: the frame scope (and any host scope) open on
        // the main list is closed before it closes and begun again on the list that continues.
        ID3D12GraphicsCommandList* const before = m_queues->graphicsList();
        if (before && m_markers.suspend)
            m_markers.suspend(before);
        const bool                       ok    = m_queues->submitGraphicsPart();
        ID3D12GraphicsCommandList* const after = m_queues->graphicsList();
        if (before && after && m_markers.resume)
            m_markers.resume(before, after);
        if (!ok)
            fail(2, "a graphics part submit failed; the rest of the frame records on");
        return ok;
    }

    void RgExecutor::queueSignal(Rg::Queue queue, uint32_t value)
    {
        const uint64_t fence = m_queues ? m_queues->signalQueue(queue) : 0;
        if (fence == 0)
        {
            fail(3, "a cross-queue signal failed");
            return;
        }
        std::vector<uint64_t>& fences = m_fenceOf[static_cast<uint32_t>(queue)];
        if (fences.size() <= value)
            fences.resize(value + 1, 0);
        fences[value] = fence;
    }

    void RgExecutor::queueWait(Rg::Queue waitQueue, Rg::Queue signalQueue, uint32_t value)
    {
        // The compiler orders every wait after the signal it names (the producer runs first).
        const std::vector<uint64_t>& fences = m_fenceOf[static_cast<uint32_t>(signalQueue)];
        const uint64_t               fence  = value < fences.size() ? fences[value] : 0;
        if (fence == 0 || !m_queues || !m_queues->waitQueue(waitQueue, signalQueue, fence))
            failUnsafe(4, "a cross-queue wait without its signal");
    }

} // namespace Dark
