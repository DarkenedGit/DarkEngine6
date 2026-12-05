#pragma once

#include "Render/EnhancedBarrierEmitter.h"
#include "Render/FrameQueues.h"
#include "Render/RenderGraph.h"

#include <cstdint>
#include <vector>

namespace Dark
{

    // The D3D12 frame-graph executor (render-graph plan Phases 4, 6 and 10): runs the compiled passes
    // on the frame's queues (FrameQueues, implemented by Renderer). It follows SplitExecutor's rule of
    // one list per cross-queue segment: before a signal or wait the queue's recorded work is
    // submitted as a part. Without a pass on the async compute queue there is no signal, wait or
    // part, and the main list is closed and submitted by Renderer::endFrame (after the shadow
    // list) as before. Barrier batches go through the EnhancedBarrierEmitter, which takes the
    // before-state of tracked resources from the frame ResourceStateTracker (Phase 6). A pass with a
    // GPU scope gets a profiler scope around its execute; marker scopes open on a list that is
    // submitted as a part are ended before it closes and begun again on the list that continues.
    // A converted pass (no OwnBarriers) starts with the descriptor ring bound and gets its tables
    // from it; opaque passes keep binding their own heaps. unbindTargets clears the output merger
    // before a barrier batch that follows a pass which may have bound targets (SplitExecutor).
    class RgExecutor final : public Rg::SplitExecutor
    {
    public:
        // How open marker scopes cross a part submit (profileGpuSuspend / profileGpuResume).
        struct MarkerOps
        {
            void (*suspend)(ID3D12GraphicsCommandList* cmd)                                = nullptr;
            void (*resume)(ID3D12GraphicsCommandList* from, ID3D12GraphicsCommandList* to) = nullptr;
        };

        RgExecutor();
        explicit RgExecutor(const MarkerOps& markers);

        void                       beginFrame(FrameQueues& queues, const Rg::RenderGraph& graph);
        ID3D12GraphicsCommandList* commandList(Rg::Queue queue) const override;
        // False when this frame asked for something the executor could not do (logged once each).
        bool ok() const
        {
            return m_ok;
        }
        uint32_t unsafeCount() const override
        {
            return m_unsafe;
        }
        // Barriers recorded and rg.validate layout mismatches, since the start (Phase 6 exit gate).
        uint32_t barriersEmitted() const
        {
            return m_emitter.emitted();
        }
        uint32_t validateMismatches() const
        {
            return m_emitter.mismatches();
        }

        uint64_t descriptorTable(const uint64_t* cpu, uint32_t count) override;

    protected:
        void recordBarriers(const Rg::BarrierBatch& batch, const Rg::BarrierRec* records) override;
        void passBegin(const Rg::PassContext& ctx) override;
        void passEnd(const Rg::PassContext& ctx) override;
        void unbindTargets(Rg::Queue queue) override;
        bool submitList(Rg::Queue queue) override;
        void queueSignal(Rg::Queue queue, uint32_t value) override;
        void queueWait(Rg::Queue waitQueue, Rg::Queue signalQueue, uint32_t value) override;

    private:
        void fail(uint32_t what, const char* message);
        // fail() for a problem that makes the pass body unsafe to record (see Executor::unsafeCount).
        void failUnsafe(uint32_t what, const char* message);

        static ID3D12Resource* resolve(const void* context, uint16_t resource);

        FrameQueues*           m_queues = nullptr;
        const Rg::RenderGraph* m_graph  = nullptr;
        MarkerOps              m_markers;
        EnhancedBarrierEmitter m_emitter;
        // The fence value each graph signal value (1-based, per queue, per frame) was signalled with.
        std::vector<uint64_t> m_fenceOf[Rg::kQueueCount];
        bool                  m_ok     = true;
        uint32_t              m_unsafe = 0;
        uint32_t              m_logged = 0; // one bit per failure kind
    };

} // namespace Dark
