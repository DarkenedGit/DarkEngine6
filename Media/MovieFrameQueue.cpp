#include "Media/MovieFrameQueue.h"

#include "Media/MovieClock.h"

#include <utility>

namespace Dark
{

    int MovieFrameQueue::State::findFreeSlot() const
    {
        for (uint32_t i = 0; i < kVideoSlots; ++i)
        {
            if (slot[i].state == SlotState::Free)
                return static_cast<int>(i);
        }
        return -1;
    }

    bool MovieFrameQueue::State::queuedVideo() const
    {
        for (const VideoSlot& s : slot)
        {
            if (s.state == SlotState::Queued && s.epoch == epoch)
                return true;
        }
        return false;
    }

    bool MovieFrameQueue::State::queuedAhead(double targetPts) const
    {
        for (const VideoSlot& s : slot)
        {
            if (s.state == SlotState::Queued && s.epoch == epoch && s.pts > targetPts)
                return true;
        }
        return false;
    }

    bool MovieFrameQueue::State::audioQueued() const
    {
        for (const AudioPacket& packet : audio)
        {
            if (packet.epoch == epoch)
                return true;
        }
        return false;
    }

    bool MovieFrameQueue::State::audioQueuedPcm() const
    {
        for (const AudioPacket& packet : audio)
        {
            if (packet.epoch == epoch && packet.pcm.size() >= 2)
                return true;
        }
        return false;
    }

    uint32_t MovieFrameQueue::State::videoDepth() const
    {
        uint32_t depth = 0;
        for (const VideoSlot& s : slot)
        {
            if (s.state == SlotState::Queued && s.epoch == epoch)
                ++depth;
        }
        return depth;
    }

    uint32_t MovieFrameQueue::State::audioDepth() const
    {
        uint32_t depth = 0;
        for (const AudioPacket& packet : audio)
        {
            if (packet.epoch == epoch)
                ++depth;
        }
        return depth;
    }

    void MovieFrameQueue::State::clearQueued()
    {
        for (VideoSlot& s : slot)
        {
            if (s.state != SlotState::HeldByMain)
                s = VideoSlot{};
        }
        audio.clear();
    }

    bool MovieFrameQueue::State::dropStaleAudio()
    {
        bool dropped = false;
        while (!audio.empty() && audio.front().epoch != epoch)
        {
            audio.pop_front();
            dropped = true;
        }
        return dropped;
    }

    void MovieFrameQueue::notify()
    {
        {
            // Empty critical section: a waiter that checked its predicate before the change is asleep by now.
            std::lock_guard<std::mutex> lock(m_mutex);
        }
        m_cv.notify_all();
    }

    void MovieFrameQueue::beginEpoch(uint64_t epoch)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_state.epoch         = epoch;
            m_state.videoEos      = false;
            m_state.audioEos      = false;
            m_state.eosSubmitted  = false;
            m_state.streamDropped = false;
            m_state.stream        = 0;
            m_state.clearQueued();
        }
        m_cv.notify_all();
    }

    uint64_t MovieFrameQueue::epoch() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_state.epoch;
    }

    bool MovieFrameQueue::fillVideo(uint32_t surface, uint64_t epoch, double pts, uint64_t decodeFence, bool hardware, std::vector<uint8_t>&& bgra)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (epoch != m_state.epoch || surface >= kVideoSlots || m_state.slot[surface].state != SlotState::Free)
            return false;
        VideoSlot& s     = m_state.slot[surface];
        s.state          = SlotState::Queued;
        s.epoch          = epoch;
        s.pts            = pts;
        s.surface        = surface;
        s.decodeFence    = decodeFence;
        s.hardware       = hardware;
        s.bgra           = std::move(bgra);
        s.waitingConvert = false;
        ++m_state.framesDecoded;
        return true;
    }

    MovieFrameQueue::Taken MovieFrameQueue::take(double targetPts, double frameDuration, bool havePresented)
    {
        Taken out;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            MovieQueuedFrame frames[kVideoSlots];
            int              count = 0;
            for (uint32_t i = 0; i < kVideoSlots; ++i)
            {
                if (m_state.slot[i].state == SlotState::Queued && m_state.slot[i].epoch == m_state.epoch)
                {
                    frames[count].pts   = m_state.slot[i].pts;
                    frames[count].index = static_cast<int>(i);
                    ++count;
                }
            }
            const MovieFrameChoice choice = selectMovieFrame(frames, count, targetPts, frameDuration, havePresented);
            for (int d = 0; d < choice.dropCount && d < 8; ++d)
            {
                const int index = choice.droppedIndex[d];
                if (index < 0 || static_cast<uint32_t>(index) >= kVideoSlots || index == choice.presentIndex)
                    continue;
                VideoSlot& s = m_state.slot[index];
                if (s.state == SlotState::Queued && s.epoch == m_state.epoch)
                {
                    s = VideoSlot{};
                    ++out.dropped;
                }
            }
            out.ahead = m_state.queuedAhead(targetPts);
            if (choice.presentIndex >= 0)
            {
                VideoSlot& s    = m_state.slot[choice.presentIndex];
                s.state         = SlotState::HeldByMain;
                out.index       = choice.presentIndex;
                out.hardware    = s.hardware;
                out.decodeFence = s.decodeFence;
                out.surface     = s.surface;
                out.pts         = s.pts;
                out.epoch       = s.epoch;
                out.bgra        = std::move(s.bgra);
            }
        }
        m_cv.notify_all();
        return out;
    }

    bool MovieFrameQueue::requeue(int index, uint64_t epoch)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (index < 0 || static_cast<uint32_t>(index) >= kVideoSlots)
            return false;
        VideoSlot& s = m_state.slot[index];
        if (s.state != SlotState::HeldByMain || s.epoch != epoch)
            return false;
        s.state = SlotState::Queued;
        return true;
    }

    bool MovieFrameQueue::markConverting(int index, uint64_t epoch, uint64_t convertFence)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (index < 0 || static_cast<uint32_t>(index) >= kVideoSlots)
            return false;
        VideoSlot& s = m_state.slot[index];
        if (s.state != SlotState::HeldByMain || s.epoch != epoch)
            return false;
        s.waitingConvert = true;
        s.convertFence   = convertFence;
        return true;
    }

    void MovieFrameQueue::release(int index, uint64_t epoch)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (index < 0 || static_cast<uint32_t>(index) >= kVideoSlots || m_state.slot[index].epoch != epoch)
                return;
            m_state.slot[index] = VideoSlot{};
        }
        m_cv.notify_all();
    }

    bool MovieFrameQueue::reclaim(uint64_t completedFence)
    {
        bool freed = false;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (VideoSlot& s : m_state.slot)
            {
                if (s.state == SlotState::HeldByMain && s.waitingConvert && completedFence >= s.convertFence)
                {
                    s     = VideoSlot{};
                    freed = true;
                }
            }
        }
        if (freed)
            m_cv.notify_all();
        return freed;
    }

    void MovieFrameQueue::setSink(Audio::AudioSystem* sink)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state.sink = sink;
    }

    void MovieFrameQueue::setStream(uint32_t stream, bool dropped)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_state.stream        = stream;
            m_state.streamDropped = dropped;
        }
        // Decode may be waiting to submit preroll that arrived before the voice existed.
        m_cv.notify_all();
    }

    void MovieFrameQueue::reset()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            Audio::AudioSystem* sink = m_state.sink;
            m_state                  = State{};
            m_state.sink             = sink;
        }
        m_cv.notify_all();
    }

} // namespace Dark
