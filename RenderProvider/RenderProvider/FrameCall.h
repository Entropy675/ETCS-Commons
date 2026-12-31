#ifndef RENDERPROVIDER_FRAMECALL_H__
#define RENDERPROVIDER_FRAMECALL_H__
#include "Contracts.h"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>

// ---------------------------------------------------------------------------
// FrameCall -- the one verb a surface says before each frame it draws, with the
// milliseconds since it last said it (Surface.BeforeFrame).
//
// What moves by time and is drawn has to move here, on the thread that draws and
// between two pictures. Moved anywhere else, a picture has the time of whatever
// tick came last, and a walk can meet half of what a tick moved.
//
// A stall is told as kMostMs: the rest of it is time nobody saw.
// ---------------------------------------------------------------------------
class FrameCall
{
public:
    static constexpr double kMostMs = 250.0;

    // 0 is nobody.
    void Bind(ETCS::RID who, const std::string& action)
    {
        std::lock_guard<std::mutex> g(m_mu);
        m_who    = action.empty() ? 0 : who;
        m_action = action;
        m_began  = false;
    }

    // By the thread that draws, with none of the surface's locks held.
    void Say()
    {
        ETCS::RID   who;
        std::string action;
        double      ms = 0.0;
        {
            std::lock_guard<std::mutex> g(m_mu);
            if (!m_who) return;
            who    = m_who;
            action = m_action;
            const Clock::time_point now = Clock::now();
            if (m_began) ms = std::min(kMostMs, std::chrono::duration<double, std::milli>(now - m_last).count());
            m_last  = now;
            m_began = true;
        }
        // Not under a hold: what it does may wait on the ordering thread, and the
        // call stands on whom it calls by itself.
        if (ETCS::Entity* to = render_any_entity(who))
        {
            ETCS::Buffer io(std::to_string(ms).c_str());
            render_call(to, action.c_str(), io);
            return;
        }
        std::lock_guard<std::mutex> g(m_mu);
        if (m_who == who) m_who = 0;
    }

private:
    using Clock = std::chrono::steady_clock;

    std::mutex        m_mu;      // a script binds, the frame thread says
    ETCS::RID         m_who = 0;
    std::string       m_action;
    Clock::time_point m_last{};
    bool              m_began = false;
};

#endif // RENDERPROVIDER_FRAMECALL_H__
