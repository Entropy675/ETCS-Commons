#ifndef RENDERPROVIDER_FRAMETIMES_H__
#define RENDERPROVIDER_FRAMETIMES_H__

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>

// ---------------------------------------------------------------------------
// FrameTimes -- what a surface's last frames took, for a label to show
// (TextLabel::BindFps). Two lengths of each frame, because either alone
// misleads:
//
//   gap   from one present to the next. All of it is in here, waits too, so
//         under a paced clock every build that keeps up reads the same.
//   work  the part spent making the picture: the walk, the copies, the draw
//         commands. Not the waits for the device, the display or the page's
//         thread, and not what other threads do, a game's own step among them.
//         Elapsed time, so a core taken away in the middle of it counts.
//
// A frame that never reached the screen leaves its work on the next one.
//
// The thread that presents writes; the answers may be read on any.
// ---------------------------------------------------------------------------
class FrameTimes
{
public:
    static constexpr uint32_t kFrames = 120;   // two seconds at 60

    void Start() { m_since = Clock::now(); }
    void Stop()  { m_work += micros(Clock::now() - m_since); }
    void Add(double ms) { m_work += static_cast<uint32_t>(ms * 1000.0); }

    void Presented()
    {
        const Clock::time_point now = Clock::now();
        // The first present has no gap, and its work is the setup's.
        if (m_last != Clock::time_point{})
        {
            m_ring[m_count++ % kFrames] = { micros(now - m_last), m_work };
            say();
        }
        m_last = now;
        m_work = 0;
    }

    // All in tenths, over the last kFrames: pictures a second, then
    // milliseconds.
    uint32_t Fps() const       { return m_fps; }
    uint32_t Work() const      { return m_meanWork; }
    uint32_t WorstWork() const { return m_worstWork; }
    uint32_t WorstGap() const  { return m_worstGap; }

    // What draws the frame's 3D scene: the GPU, or the host. The surface says
    // so before the frame's labels are drawn, so a label tells of its own frame.
    void DrawnOnGpu(bool on) { m_gpu = on; }
    bool OnGpu() const       { return m_gpu; }

private:
    using Clock = ::std::chrono::steady_clock;
    struct Frame { uint32_t gap = 0, work = 0; };

    static uint32_t micros(Clock::duration d)
    {
        const int64_t us = ::std::chrono::duration_cast<::std::chrono::microseconds>(d).count();
        return static_cast<uint32_t>(::std::min<int64_t>(us, UINT32_MAX));
    }
    static uint32_t tenths(uint64_t us) { return static_cast<uint32_t>((us + 50) / 100); }

    void say()
    {
        const uint32_t n = static_cast<uint32_t>(::std::min<uint64_t>(m_count, kFrames));
        uint64_t gaps = 0, works = 0;
        Frame worst;
        for (uint32_t i = 0; i < n; ++i)
        {
            gaps  += m_ring[i].gap;
            works += m_ring[i].work;
            worst.gap  = ::std::max(worst.gap,  m_ring[i].gap);
            worst.work = ::std::max(worst.work, m_ring[i].work);
        }
        // Frames over the time they took. The mean of their rates is more
        // than that when they are uneven, so a stutter would raise it.
        m_fps       = gaps ? static_cast<uint32_t>((n * 10000000ull + gaps / 2) / gaps) : 0;
        m_meanWork  = tenths(works / n);
        m_worstWork = tenths(worst.work);
        m_worstGap  = tenths(worst.gap);
    }

    ::std::array<Frame, kFrames> m_ring{};
    uint64_t          m_count = 0;
    uint32_t          m_work  = 0;
    Clock::time_point m_since{};
    Clock::time_point m_last{};

    ::std::atomic<uint32_t> m_fps{0};
    ::std::atomic<uint32_t> m_meanWork{0};
    ::std::atomic<uint32_t> m_worstWork{0};
    ::std::atomic<uint32_t> m_worstGap{0};
    ::std::atomic<bool>     m_gpu{false};
};

#endif // RENDERPROVIDER_FRAMETIMES_H__
