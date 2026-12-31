#ifndef WINDOWPROVIDER_H__
#define WINDOWPROVIDER_H__

#define ETCS_DLL_EXPORTS
#include "../../core_defs.h"
#include "../../ontology.h"
#include "Contract_WindowProvider.h"

#include <vector>
#include <sstream>
#include <chrono>
#include <thread>

// ONE place decides what closing a window means, because there are four ways
// to arrive here -- the cross (seen by PollEvents or by Run), an explicit
// Close(), and a failed create -- and they did not agree. Only the two poll
// paths signalled at all, and what they raised was `*ctx.interrupt`, which is
// this CALL's scope flag (Scope::registerContext, Bundles.h): it dies with
// the call, so nothing the script detached ever heard it. Close() signalled
// nothing whatsoever, which is why a script could close its window and then
// delete entities a detached frame edge was still presenting through.
//
// A window closing ends the closure that opened it -- every RID that closure
// granted stops being valid together -- so the raise goes to the closure, not
// to the frame. run_script drains on it before the next line (CommandExecutor.h).
template <typename W>
static void window_closed(W& self, const ETCS::SignalContext& ctx, const char* why)
{
    ETCS_LOG("Window", why << " -- ending the closure that opened it.");
    if (!ctx.raiseClosureInterrupt())
        ETCS_LOG("Window", "nothing on the active chain holds interrupt authority -- "
                 "the close was not observable by anything outside this call.");
    self.CloseWindow();
}

// Simple position setter
DEFINE_WORK_FUNC_TYPED(Window, SetPosition, (int32_t, x), (int32_t, y))
{
    (void)ctx;
    ETCS_LOG("SetPosition", "Setting window position: (" << x << ", " << y << ")");
    self.SetPosition(x, y);
}

// Move by offset (uses GetPosition internally)
DEFINE_WORK_FUNC_TYPED(Window, MoveBy, (int32_t, dx), (int32_t, dy))
{
    (void)ctx;
    auto pos = self.GetPosition();
    int32_t new_x = pos.x + dx;
    int32_t new_y = pos.y + dy;
    ETCS_LOG("MoveBy", "Moving window by (" << dx << ", " << dy 
             << ") to (" << new_x << ", " << new_y << ")");
    self.SetPosition(new_x, new_y);
}

// Center on primary monitor
DEFINE_WORK_FUNC(Window, CenterOnMonitor)
{
    (void)data;
    (void)ctx;
    
    if (!self.GetHandle()) return;
    
    GLFWmonitor* monitor = glfwGetPrimaryMonitor();
    if (!monitor) return;
    
    const GLFWvidmode* mode = glfwGetVideoMode(monitor);
    int monitor_x, monitor_y;
    glfwGetMonitorPos(monitor, &monitor_x, &monitor_y);
    
    auto size = self.GetSize();
    
    int32_t x = monitor_x + (mode->width - static_cast<int>(size.width)) / 2;
    int32_t y = monitor_y + (mode->height - static_cast<int>(size.height)) / 2;
    
    ETCS_LOG("CenterOnMonitor", "Centering window at: " << x << ", " << y);
    self.SetPosition(x, y);
}

DEFINE_WORK_FUNC_TYPED(Window, Create, (uint32_t, x), (uint32_t, y), (std::string, word))
{
    if (!x || !y) return;
    ETCS_LOG("Create", "Window.Create got size: (" << x << "," << y << ") " << word);
    if (!self.CreateWindow(ctx, word.c_str(), x, y))
    {
        ETCS_LOG("Create", "Window creation failed.");
        ctx.raiseClosureInterrupt();
    }
}

DEFINE_WORK_FUNC_TYPED(Window, Run, (uint32_t, x), (uint32_t, y), (std::string, title))
{
    if (!x || !y) { ETCS_LOG("Run", "Invalid window size."); return; }

    ETCS_LOG("Run", "Creating window: " << title << " (" << x << "x" << y << ")");
    if (!self.CreateWindow(ctx, title.c_str(), x, y))
    {
        ETCS_LOG("Run", "Window creation failed.");
        ctx.raiseClosureInterrupt();
        return;
    }

    ETCS_LOG("Run", "Window active, blocking execution thread."); 

    /*
     * THE WINDOW'S EVENT PUMP, for as long as the window is up: input, a resize
     * and the cross all arrive here, and nowhere else. It is the thread that made
     * the window that has to stand here, since a platform hands a window's events
     * to its maker and to nobody else (Win32 calls a window hung whose maker
     * doesn't ask, macOS wants the first thread). A script gets that by detaching
     * the one with its Run first: the thread that reaches a detach goes on with
     * the detached script.
     *
     * NOTHING HERE WAITS ON A CONSUMER. What a poll brings goes into the rings
     * (OS/WindowTypes.h), and the two input edges sleep until it does.
     */
    while (self.IsActive())
    {
        if (ctx.isInterrupted() || ctx.isTerminated()) break;

        self.PollEvents();
        if (self.ShouldClose())
        {
            window_closed(self, ctx, "Run: window close requested");
            break;
        }
        // In the browser this can be the page's thread, where there is NO way to
        // hold it and still receive the events that would end the loop. So Run is
        // not usable from a browser script; boot.etcs spawns and Creates instead,
        // and leaves the navigator on the main thread. Said out loud once rather
        // than spun on.
        if (!etcs_cooperative_pause_ms(1))
        {
            ETCS_LOG("Run", "cannot idle on the browser's main thread -- Run holds "
                     "the thread that delivers window events. Returning; drive the "
                     "window from a detached pump instead (window_events.etcs).");
            break;
        }
    }

    self.CloseWindow();
    ETCS_LOG("Run", "Window closed, execution resumed.");
}

/*
 * Until something crosses: what was pressed, a window that opened or closed, a
 * raise, a stream that ended. False on the browser's own thread, which can't wait.
 *
 * `seen` is read before the look it stands for, so what lands in between is not
 * slept through. In the browser the pause stands in for it, because the page has
 * no Run and the key edge is what goes round there.
 */
static bool until_crossing([[maybe_unused]] uint32_t seen)
{
#if defined(__EMSCRIPTEN__)
    return etcs_cooperative_pause_ms(1);
#else
    ETCS::WaitCrossing(seen);
    return true;
#endif
}

/*
 * KEYS ONLY. Pointer traffic has its own ring and its own edge
 * (ProducePointer), so a keystroke never waits behind a burst of positions.
 */
DEFINE_STREAM_FUNC_PRODUCE(Window, ProduceEvents, InputEvent)
{
    (void)data;

    uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
    while (!self.IsActive())
    {
        if (ctx.isInterrupted() || ctx.isTerminated() || !stream.isOpen()) return;
        if (!until_crossing(seen))
        {
            // Only reachable if this producer was NOT detached: IsActive() flips
            // from a DOM callback, so waiting for it on the thread that delivers
            // that callback cannot terminate. Returning is the honest move --
            // the edge is simply not established, and the log says why.
            ETCS_LOG("ProduceEvents", "on the browser's main thread -- detach this pump "
                     "(detach window_events.etcs) so the wait happens off the "
                     "event loop. Not establishing the edge.");
            return;
        }
        seen = ETCS::Crossings().load(std::memory_order_acquire);
    }

    uint8_t id = self.RegisterKeyObserver();
    ETCS_LOG("ProduceEvents", "key edge open, observer " << (int)id);
    if (id == INPUT_INVALID_OBSERVER) return;

    ETCS::Buffer slot;
    bool stream_alive = true;

    while (self.IsActive() && stream_alive && stream.isOpen())
    {
        if (ctx.isInterrupted() || ctx.isTerminated()) break;

#if defined(__EMSCRIPTEN__)
        // The page delivers its events by itself, and has no Run: what follows a
        // poll (GLFWWindow::afterPoll) and the close are looked at here.
        self.PollEvents();
        if (self.ShouldClose())
        {
            window_closed(self, ctx, "ProduceEvents: window close requested");
            break;
        }
#endif

        bool emitted = false;
        uint32_t budget = 128;
        while (budget-- && self.ReadNextKeyEvent(id, slot))
        {
            if (!stream.writeRaw(slot)) { stream_alive = false; break; }
            emitted = true;
        }

        if (id == INPUT_INVALID_OBSERVER) id = self.RegisterKeyObserver();

        // On the browser's main thread there is no wait to take, and spinning
        // would starve the very loop that drains the consumer -- so the producer
        // ends instead of burning it.
        if (!emitted && !until_crossing(seen)) return;
        seen = ETCS::Crossings().load(std::memory_order_acquire);
    }

    if (stream.isOpen()) stream.closeWrite();
    self.UnregisterKeyObserver(id);
}

/*
 * The pointer's own edge. Positions only, and it does NOT pump -- Run owns the
 * poll loop (ProduceEvents in the browser), because two threads calling into the
 * platform's event queue is undefined on every backend worth supporting.
 *
 * A consumer that wants both channels binds both. That is the cost of not
 * making a keystroke queue behind a thousand positions, and it is the right
 * trade: correlation between the two is needed only where a press means
 * "at the current position", and an absolute position answers that from the
 * last sample without any ordering guarantee at all.
 */
DEFINE_STREAM_FUNC_PRODUCE(Window, ProducePointer, InputEvent)
{
    (void)data;

    uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
    while (!self.IsActive())
    {
        if (ctx.isInterrupted() || ctx.isTerminated() || !stream.isOpen()) return;
        if (!until_crossing(seen))
        {
            // Only reachable if this producer was NOT detached: IsActive() flips
            // from a DOM callback, so waiting for it on the thread that delivers
            // that callback cannot terminate. Returning is the honest move --
            // the edge is simply not established, and the log says why.
            ETCS_LOG("ProducePointer", "on the browser's main thread -- detach this pump "
                     "(detach window_events.etcs) so the wait happens off the "
                     "event loop. Not establishing the edge.");
            return;
        }
        seen = ETCS::Crossings().load(std::memory_order_acquire);
    }

    uint8_t id = self.RegisterPointerObserver();
    ETCS_LOG("ProducePointer", "pointer edge open, observer " << (int)id);
    if (id == INPUT_INVALID_OBSERVER) return;

    ETCS::Buffer slot;
    bool stream_alive = true;

    while (self.IsActive() && stream_alive && stream.isOpen())
    {
        if (ctx.isInterrupted() || ctx.isTerminated()) break;

        bool emitted = false;
        uint32_t budget = 16;
        while (budget-- && self.ReadNextPointerEvent(id, slot))
        {
            if (!stream.writeRaw(slot)) { stream_alive = false; break; }
            emitted = true;
        }

        if (id == INPUT_INVALID_OBSERVER) id = self.RegisterPointerObserver();
        // See ProduceEvents.
        if (!emitted && !until_crossing(seen)) return;
        seen = ETCS::Crossings().load(std::memory_order_acquire);
    }

    if (stream.isOpen()) stream.closeWrite();
    self.UnregisterPointerObserver(id);
}

// Demo consumers. Keys are printed per event because a keyboard is slow enough
// to read; positions are counted and sampled because a pointer is not, and
// per-event formatted I/O on that channel makes the reader the bottleneck.
DEFINE_STREAM_FUNC_CONSUME(Window, ConsumeEvents, InputEvent)
{
    (void)data; (void)self;

    while (stream.isOpen())
    {
        if (ctx.isInterrupted() || ctx.isTerminated()) break;

        ETCS::Buffer slot;
        if (!stream.readRaw(slot)) break;

        InputEvent ev{};
        slot.readRaw(&ev, sizeof(InputEvent));
        if (ev.key == 0) continue;

        ETCS_LOG("ConsumeEvents", (ev.action == INPUT_DOWN ? "KEY DOWN: " : "KEY UP:   ")
                 << ev.key << " (" << (char)ev.key << ")");
    }

    ETCS_LOG("ConsumeEvents", "key edge closed.");
}

DEFINE_STREAM_FUNC_CONSUME(Window, ConsumePointer, InputEvent)
{
    (void)data; (void)self;

    uint64_t count = 0;
    int      last_x = 0, last_y = 0;
    auto     reported = std::chrono::steady_clock::now();

    while (stream.isOpen())
    {
        if (ctx.isInterrupted() || ctx.isTerminated()) break;

        ETCS::Buffer slot;
        if (!stream.readRaw(slot)) break;

        InputEvent ev{};
        slot.readRaw(&ev, sizeof(InputEvent));
        if (ev.action != INPUT_MOTION) continue;

#ifdef ETCS_VERBOSE_INPUT_EVENTS
        ETCS_LOG("ConsumePointer", "POINTER:  (" << ev.x << ", " << ev.y << ")");
#endif
        ++count; last_x = ev.x; last_y = ev.y;

        const auto now = std::chrono::steady_clock::now();
        if (now - reported >= std::chrono::seconds(1))
        {
            // The LAST position, not a sum: these are positions and the latest
            // supersedes the rest. The count says how hard the pointer reports.
            ETCS_LOG("ConsumePointer", count << " reports in the last second, now at ("
                     << last_x << ", " << last_y << ").");
            count = 0;
            reported = now;
        }
    }

    ETCS_LOG("ConsumePointer", "pointer edge closed.");
}

// CaptureMouse <0|1> -- hide the cursor and unbind it from the screen, so
// pointer deltas keep arriving however far the user moves. What a look control
// needs, and a mode rather than a per-event choice: the cursor either has a
// screen position or it does not.
DEFINE_WORK_FUNC_TYPED(Window, CaptureMouse, (int32_t, on))
{
    (void)ctx;
    self.SetMouseCapture(on != 0);   // logs the transition itself
}

DEFINE_WORK_FUNC(Window, PollEvents)
{
    (void)data;
    self.PollEvents();
    if (self.ShouldClose())
        window_closed(self, ctx, "PollEvents: window close requested");
}

DEFINE_WORK_FUNC(Window, Close)
{
    (void)data;
    window_closed(self, ctx, "Close: closed by the script");
}

DEFINE_WORK_FUNC(Window, Delete)
{
    (void)data;
    (void)ctx;
    self.DeleteConcrete();
}

/*
 * NativeSurface -- the platform's own name for this window, for a provider
 * that builds a device surface on it.
 *
 * Answered in the call's buffer, as the bytes of NativeSurfaceHandle
 * (WindowTypes.h): a platform byte and two pointers' worth, which is an
 * identity and not a flow of data. The asker declares the same struct on its
 * side. Empty when the window is not up.
 */
DEFINE_WORK_FUNC(Window, NativeSurface)
{
    (void)ctx;
    data.clear();
    if (!self.IsActive()) return;
    const NativeSurfaceHandle& h = self.GetNativeSurfaceHandle();
    data.writeRaw(reinterpret_cast<const char*>(&h), sizeof(NativeSurfaceHandle));
}

// ResizeTo <w> <h> -- ask the window manager for this size. A request, not a
// setting: the lens moves when the platform says the framebuffer did.
DEFINE_WORK_FUNC_TYPED(Window, ResizeTo, (uint32_t, w), (uint32_t, h))
{
    (void)ctx;
    if (!self.ResizeTo(WindowSize{ w, h }))
        ETCS_LOG("ResizeTo", "not asked: the window is not up, or a dimension is zero.");
}

// WakeOnResize <rid> -- call that entity's PollResize verb once this
// window's size has settled. See GLFWWindow::WakeOnResize for who needs it.
DEFINE_WORK_FUNC_TYPED(Window, WakeOnResize, (ETCS::RID, follower))
{
    (void)ctx;
    self.WakeOnResize(follower);
}

/*
** Legacy test functions preserved for reference — not compiled.
** All MirrorBuffer usage here predates the typed makePair interface.
** Do not uncomment without updating to makePair<Strategy, Page> form.
*/

#endif
