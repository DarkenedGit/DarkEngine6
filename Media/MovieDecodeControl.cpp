#include "Media/MovieDecodeControl.h"

#include "Media/MovieFrameQueue.h"

#include <utility>

namespace Dark
{

    MovieDecodeControl::MovieDecodeControl(MovieFrameQueue& wake) : m_wake(wake)
    {
    }

    void MovieDecodeControl::syncFlags()
    {
        m_commandCount.store(m_commands.size(), std::memory_order_release);
    }

    void MovieDecodeControl::push(Command cmd)
    {
        if (cmd.kind == CommandKind::Open)
        {
            for (auto it = m_commands.begin(); it != m_commands.end();)
            {
                if (it->kind == CommandKind::Seek)
                    it = m_commands.erase(it);
                else
                    ++it;
            }
        }
        if (cmd.kind == CommandKind::Seek)
        {
            for (Command& queued : m_commands)
            {
                if (queued.kind == CommandKind::Seek)
                {
                    queued = std::move(cmd);
                    return;
                }
            }
        }
        if (m_commands.size() >= kCommandCap && cmd.kind != CommandKind::Open && cmd.kind != CommandKind::Shutdown)
        {
            for (auto it = m_commands.begin(); it != m_commands.end(); ++it)
            {
                if (it->kind == CommandKind::Seek)
                {
                    m_commands.erase(it);
                    break;
                }
            }
        }
        if (m_commands.size() >= kCommandCap && cmd.kind != CommandKind::Open && cmd.kind != CommandKind::Shutdown)
            return;
        m_commands.push_back(std::move(cmd));
    }

    void MovieDecodeControl::startOpen(Command cmd)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_liveGeneration.store(cmd.generation, std::memory_order_release);
            m_openPosted = false;
            m_dropReader.store(false, std::memory_order_release);
            cmd.kind = CommandKind::Open;
            push(std::move(cmd));
            syncFlags();
        }
        m_cv.notify_all();
        m_wake.notify();
    }

    void MovieDecodeControl::startSeek(Command cmd)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_seekSerial.store(cmd.seekSerial, std::memory_order_release);
            cmd.kind = CommandKind::Seek;
            push(std::move(cmd));
            syncFlags();
        }
        m_cv.notify_all();
        m_wake.notify();
    }

    MovieDecodeControl::OpenWait MovieDecodeControl::waitOpen(uint64_t generation, std::chrono::steady_clock::duration timeout, OpenResult& out)
    {
        OpenWait result = OpenWait::Posted;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            const bool posted = m_cv.wait_for(lock, timeout, [&] {
                return (m_openPosted && m_openGeneration == generation) || m_shutdown.load(std::memory_order_acquire);
            });
            if (m_shutdown.load(std::memory_order_acquire))
                return OpenWait::Shutdown;
            if (!posted)
            {
                m_liveGeneration.store(0, std::memory_order_release);
                result = OpenWait::TimedOut;
            }
            else
            {
                out          = m_open;
                m_open       = OpenResult{};
                m_openPosted = false;
            }
        }
        m_cv.notify_all();
        m_wake.notify();
        return result;
    }

    void MovieDecodeControl::dropReader()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_dropReader.store(true, std::memory_order_release);
            m_liveGeneration.store(0, std::memory_order_release);
        }
        m_cv.notify_all();
        m_wake.notify();
    }

    void MovieDecodeControl::requestShutdown()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_shutdown.store(true, std::memory_order_release);
            m_liveGeneration.store(0, std::memory_order_release);
            m_openPosted = false;
            Command cmd;
            cmd.kind = CommandKind::Shutdown;
            push(std::move(cmd));
            syncFlags();
        }
        m_cv.notify_all();
        m_wake.notify();
    }

    void MovieDecodeControl::resetAfterJoin()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_shutdown.store(false, std::memory_order_release);
        m_commands.clear();
        m_events.clear();
        m_openPosted = false;
        m_open       = OpenResult{};
        syncFlags();
    }

    std::deque<MovieDecodeControl::Event> MovieDecodeControl::takeEvents()
    {
        std::deque<Event> events;
        std::lock_guard<std::mutex> lock(m_mutex);
        events.swap(m_events);
        return events;
    }

    bool MovieDecodeControl::next(Command& out)
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_cv.wait(lock, [&] { return m_shutdown.load(std::memory_order_acquire) || !m_commands.empty(); });
        if (m_commands.empty())
            return false;
        out = std::move(m_commands.front());
        m_commands.pop_front();
        syncFlags();
        return out.kind != CommandKind::Shutdown;
    }

    bool MovieDecodeControl::publishOpen(uint64_t generation, OpenResult result)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_liveGeneration.load(std::memory_order_acquire) != generation || m_shutdown.load(std::memory_order_acquire))
                return false;
            m_openGeneration = generation;
            m_open           = std::move(result);
            m_openPosted     = true;
        }
        m_cv.notify_all();
        return true;
    }

    void MovieDecodeControl::waitOpenAck(uint64_t generation)
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_cv.wait(lock, [&] {
            return !m_openPosted || m_liveGeneration.load(std::memory_order_acquire) != generation || m_shutdown.load(std::memory_order_acquire)
                || m_dropReader.load(std::memory_order_acquire);
        });
    }

    bool MovieDecodeControl::takeAbandon(uint64_t generation)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const bool abandon = m_liveGeneration.load(std::memory_order_acquire) != generation || m_shutdown.load(std::memory_order_acquire)
            || m_dropReader.load(std::memory_order_acquire);
        if (abandon)
            m_dropReader.store(false, std::memory_order_release);
        return abandon;
    }

    void MovieDecodeControl::clearDropReader()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_dropReader.store(false, std::memory_order_release);
    }

    void MovieDecodeControl::postSeekResult(uint64_t generation, uint64_t serial, double pts, bool failed)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_liveGeneration.load(std::memory_order_acquire) != generation || m_seekSerial.load(std::memory_order_acquire) != serial
            || m_shutdown.load(std::memory_order_acquire))
            return;
        Event event;
        event.kind   = failed ? EventKind::SeekFailed : EventKind::SeekDone;
        event.serial = serial;
        event.pts    = pts;
        m_events.push_back(event);
    }

    void MovieDecodeControl::postPlayFailed()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        Event event;
        event.kind = EventKind::PlayFailed;
        m_events.push_back(event);
    }

    bool MovieDecodeControl::live(uint64_t generation) const
    {
        return !m_shutdown.load(std::memory_order_acquire) && m_liveGeneration.load(std::memory_order_acquire) == generation;
    }

    bool MovieDecodeControl::seekLive(uint64_t generation, uint64_t serial) const
    {
        return live(generation) && m_seekSerial.load(std::memory_order_acquire) == serial;
    }

    bool MovieDecodeControl::stopped(uint64_t generation) const
    {
        return m_shutdown.load(std::memory_order_acquire) || m_dropReader.load(std::memory_order_acquire)
            || m_liveGeneration.load(std::memory_order_acquire) != generation;
    }

    bool MovieDecodeControl::commandsPending() const
    {
        return m_commandCount.load(std::memory_order_acquire) != 0;
    }

    uint64_t MovieDecodeControl::seekSerial() const
    {
        return m_seekSerial.load(std::memory_order_acquire);
    }

    bool MovieDecodeControl::shuttingDown() const
    {
        return m_shutdown.load(std::memory_order_acquire);
    }

} // namespace Dark
