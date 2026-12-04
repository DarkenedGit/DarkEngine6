#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

namespace Dark
{

    namespace Audio
    {
        class AudioSystem;
    }

    // Handoff between the decode worker and the present side: three video slots, the audio
    // packet queue, the stream sink, and the end-of-stream flags of the current epoch.
    // Frames and packets carry the epoch they were decoded in. A fill for an older epoch is refused.
    // The lock is a leaf: nothing calls out, takes another lock, or touches the audio system under it.
    class MovieFrameQueue
    {
    public:
        static constexpr uint32_t kVideoSlots = 3;
        static constexpr size_t   kAudioCap   = 8;

        enum class SlotState : uint8_t
        {
            Free = 0,
            Queued,
            HeldByMain,
        };

        struct VideoSlot
        {
            SlotState            state          = SlotState::Free;
            uint64_t             epoch          = 0;
            double               pts            = 0.0;
            uint32_t             surface        = 0;
            uint64_t             decodeFence    = 0;
            uint64_t             convertFence   = 0;
            bool                 waitingConvert = false;
            bool                 hardware       = false;
            std::vector<uint8_t> bgra;
        };

        struct AudioPacket
        {
            std::vector<int16_t> pcm;
            uint64_t             epoch = 0;
            bool                 end   = false;
        };

        // Guarded by the queue lock. Reach it only through with() and the waits.
        struct State
        {
            VideoSlot               slot[kVideoSlots]{};
            std::deque<AudioPacket> audio;
            uint64_t                epoch         = 0;
            bool                    videoEos      = false;
            bool                    audioEos      = false;
            bool                    eosSubmitted  = false;
            bool                    hasAudio      = false;
            bool                    streamDropped = false; // The voice for this epoch will not take PCM.
            Audio::AudioSystem*     sink          = nullptr;
            uint32_t                stream        = 0;
            uint64_t                framesDecoded = 0;
            float                   decodeMsAvg   = 0.0f;

            int      findFreeSlot() const;
            bool     queuedVideo() const;
            bool     queuedAhead(double targetPts) const;
            bool     audioQueued() const;
            bool     audioQueuedPcm() const;
            uint32_t videoDepth() const;
            uint32_t audioDepth() const;
            // Drops queued frames and packets. A slot the present side holds stays held.
            void     clearQueued();
            // Pops packets from older epochs. True if any were dropped.
            bool     dropStaleAudio();
        };

        struct Taken
        {
            int                  index       = -1;
            bool                 ahead       = false;
            uint32_t             dropped     = 0;
            bool                 hardware    = false;
            uint64_t             decodeFence = 0;
            uint32_t             surface     = 0;
            double               pts         = 0.0;
            uint64_t             epoch       = 0;
            std::vector<uint8_t> bgra;
        };

        MovieFrameQueue()                                  = default;
        MovieFrameQueue(const MovieFrameQueue&)            = delete;
        MovieFrameQueue& operator=(const MovieFrameQueue&) = delete;
        MovieFrameQueue(MovieFrameQueue&&)                 = delete;
        MovieFrameQueue& operator=(MovieFrameQueue&&)      = delete;

        template <class F>
        decltype(auto) with(F&& f)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return f(m_state);
        }

        template <class F>
        decltype(auto) with(F&& f) const
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return f(static_cast<const State&>(m_state));
        }

        // Wakes the decode worker. Call after any change it may wait on, here or in MovieDecodeControl.
        void notify();

        template <class P>
        void wait(P&& ready)
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [&] { return ready(static_cast<const State&>(m_state)); });
        }

        template <class P>
        void waitFor(int milliseconds, P&& ready)
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait_for(lock, std::chrono::milliseconds(milliseconds), [&] { return ready(static_cast<const State&>(m_state)); });
        }

        // Present side. Starts an epoch: queued frames and packets and the end-of-stream flags go.
        void beginEpoch(uint64_t epoch);
        uint64_t epoch() const;

        // Decode worker. Free -> Queued, only into a free slot and only for the current epoch.
        bool fillVideo(uint32_t surface, uint64_t epoch, double pts, uint64_t decodeFence, bool hardware, std::vector<uint8_t>&& bgra);

        // Present side. Picks the frame for targetPts with selectMovieFrame, frees the frames it skips,
        // and moves the pick to HeldByMain. index < 0 when nothing is due.
        Taken take(double targetPts, double frameDuration, bool havePresented);
        // HeldByMain -> Queued (decode fence not reached yet). Ignored if the epoch moved on.
        bool requeue(int index, uint64_t epoch);
        // HeldByMain -> HeldByMain until the texture-update fence reaches convertFence.
        bool markConverting(int index, uint64_t epoch, uint64_t convertFence);
        // -> Free, if the slot still belongs to epoch.
        void release(int index, uint64_t epoch);
        // Frees converting slots whose fence is done. True if any were freed.
        bool reclaim(uint64_t completedFence);

        // Present side. Stream id and sink the decode worker submits PCM to.
        void setSink(Audio::AudioSystem* sink);
        void setStream(uint32_t stream, bool dropped);

        // Close: every slot, packet, flag and counter.
        void reset();

    private:
        mutable std::mutex      m_mutex;
        std::condition_variable m_cv;
        State                   m_state;
    };

} // namespace Dark
