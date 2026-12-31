#ifndef LIVEPROVIDER_H__
#define LIVEPROVIDER_H__

#define ETCS_DLL_EXPORTS
// A board that is followed keeps an Inputs open for every tab watching, and each
// holds a worker (core/ETCS_API.h, HOW MANY WORKERS A POOL HAS):
// LiveBoard::kGuests, and four spare. A pool of this module's own, so that the
// tabs take nothing from the pool that serves pages. In a browser the followers
// are few and a worker is dear.
#if defined(__EMSCRIPTEN__)
#define DEFAULT_THREAD_POOL_THREADS 12
#else
#define DEFAULT_THREAD_POOL_THREADS 36
#endif
#include "../../core_defs.h"
#include "../../ontology.h"
#include "Contract_LiveProvider.h"

// ── LiveBoard ────────────────────────────────────────────────────────────────
// A board of life that a server keeps and every tab follows. See LiveBoard.h.

// Create <cols> <rows> -- 0 0 for the usual size.
DEFINE_WORK_FUNC_TYPED(LiveBoard, Create, (int, cols), (int, rows)) { (void)ctx; self.Create(cols, rows); }
// Open <lively> -- this one is a board others follow. 1 for a server's.
DEFINE_WORK_FUNC_TYPED(LiveBoard, Open,   (int, lively)) { (void)ctx; self.Open(lively != 0); }
// Guest: this one is a tab's copy, to be followed and pressed.
DEFINE_WORK_FUNC(LiveBoard, Guest)   { (void)ctx; const bool ok = self.Guest(); data.reset(); data << ok; }
// Host <name> and Join <name> <host> -- what a page's share button says (session.js).
DEFINE_WORK_FUNC(LiveBoard, Host)    { (void)self; (void)ctx; data.reset(); data << true; }
DEFINE_WORK_FUNC(LiveBoard, Join)    { (void)ctx; const bool ok = self.Join(); data.reset(); data << ok; }
// Press <x> <y> -- the tool in hand, at a cell. Stamp <x> <y> <tool> names one.
DEFINE_WORK_FUNC_TYPED(LiveBoard, Press, (int, x), (int, y)) { (void)ctx; self.PressHere(x, y); }
DEFINE_WORK_FUNC_TYPED(LiveBoard, Stamp, (int, x), (int, y), (std::string, tool)) { (void)ctx; self.Press(x, y, LiveBoard::toolOf(tool)); }
DEFINE_WORK_FUNC_TYPED(LiveBoard, Tool,  (std::string, name)) { (void)ctx; self.UseTool(name); }
DEFINE_WORK_FUNC(LiveBoard, Wipe)    { (void)ctx; (void)data; self.Put(LiveBoard::Wipe); }
DEFINE_WORK_FUNC(LiveBoard, Scatter) { (void)ctx; (void)data; self.Put(LiveBoard::Scatter); }
DEFINE_WORK_FUNC(LiveBoard, Step)    { (void)ctx; (void)data; self.Step(); }
// Pace <ms> -- a generation every so often on this runtime's frames; 0 holds still.
DEFINE_WORK_FUNC_TYPED(LiveBoard, Pace, (int, ms)) { (void)ctx; self.Pace(ms); }

// A pause the kernel keeps: over by its time, or by a raise on ctx, which ends
// the timeout like any other op.
inline bool live_pause(int ms, const ETCS::SignalContext& ctx)
{
#if !defined(__EMSCRIPTEN__) && !defined(_WIN32)
    const ETCS::CancelHeld held;   // `over` is on this stack
    ETCS::IOWait over;
    ETCS::IOSubmission sub{};
    sub.op         = ETCS::IOOp::Timeout;
    sub.fd         = -1;
    sub.priority   = static_cast<int>(ETCS::Priority::Medium);
    sub.timeout_ns = static_cast<uint64_t>(ms) * 1000000ull;
    sub.ctx        = ctx;
    sub.callback   = [&over](ETCS::IOCompletion done) { over.end(done.result); };
    if (!ETCS::ThreadPool::getInstance().submit(std::move(sub))) return false;
    over.sleep();
#else
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
#endif
    return !(ctx.isInterrupted() || ctx.isTerminated());
}
// Beat <ms> -- a generation every `ms` for as long as this runs, when anybody
// follows. A server's clock: the thread that says it stays here (live_beat.etcs).
DEFINE_WORK_FUNC_TYPED(LiveBoard, Beat, (int, ms))
{
    while (live_pause(std::max(ms, 100), ctx))
        if (self.Watched()) self.Step();
}

// Grid <node> <left> <top> <px> -- where the cells are drawn (LiveBoard.h).
DEFINE_WORK_FUNC_TYPED(LiveBoard, Grid, (ETCS::RID, node), (int, left), (int, top), (int, px)) { (void)ctx; self.Grid(node, left, top, px); }
// Bind <sheet> -- a kept compositor the boxes and wires are drawn into.
DEFINE_WORK_FUNC_TYPED(LiveBoard, Bind,       (ETCS::RID, rid)) { (void)ctx; self.Bind(rid); }
DEFINE_WORK_FUNC_TYPED(LiveBoard, BindCount,  (ETCS::RID, rid)) { (void)ctx; self.BindCount(rid); }
DEFINE_WORK_FUNC_TYPED(LiveBoard, BindMatch,  (ETCS::RID, rid)) { (void)ctx; self.BindMatch(rid); }
DEFINE_WORK_FUNC_TYPED(LiveBoard, BindServer, (ETCS::RID, rid)) { (void)ctx; self.BindServer(rid); }
// Frame <ms> -- said by the surface before each frame (Surface.BeforeFrame).
DEFINE_WORK_FUNC_TYPED(LiveBoard, Frame, (double, ms)) { (void)ctx; self.Frame(ms); }
DEFINE_WORK_FUNC(LiveBoard, Hash)    { (void)ctx; data.reset(); data.writeString(self.Hash().c_str()); }
DEFINE_WORK_FUNC(LiveBoard, Here)    { (void)ctx; data.reset(); data << self.Here(); }
DEFINE_WORK_FUNC(LiveBoard, Delete)  { (void)ctx; (void)data; self.DeleteConcrete(); }

// ── its streams ──────────────────────────────────────────────────────────────
//
// One word to a slot. A stream with nothing to say sleeps on the crossing word.

template <class Stream>
inline bool live_say(Stream& stream, const std::string& word)
{
    ETCS::Buffer b;
    b.writeString(word.c_str());
    return stream.writeRaw(b);
}
template <class Stream>
inline bool live_hear(Stream& stream, std::string& word)
{
    ETCS::Buffer b;
    if (!stream.readRaw(b)) return false;
    word = b.toString();
    return true;
}
inline bool live_told(const ETCS::SignalContext& ctx) { return ctx.isInterrupted() || ctx.isTerminated(); }

// host.Inputs() -> tab.Follow()
DEFINE_STREAM_FUNC_PRODUCE(LiveBoard, Inputs, LiveWord)
{
    (void)data;
    if (!self.Watch()) { live_say(stream, "full"); return; }
    struct Seen { LiveBoard& b; ~Seen() { b.Unwatch(); } } seen_out{ self };
    LiveBoard::Told told;
    std::vector<std::string> words;
    while (stream.isOpen() && !live_told(ctx))
    {
        const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
        words.clear();
        self.Say(told, words);
        if (words.empty()) { ETCS::WaitCrossing(seen); continue; }
        for (const std::string& w : words) if (!live_say(stream, w)) return;
    }
}
DEFINE_STREAM_FUNC_CONSUME(LiveBoard, Follow, LiveWord)
{
    (void)data;
    self.Guest();
    std::string word;
    while (!live_told(ctx) && live_hear(stream, word))
    {
        if (word == "full") { self.Full(); break; }
        self.Hear(word);
    }
    self.Unlinked();
}
// tab.Emit() -> host.Take()
DEFINE_STREAM_FUNC_PRODUCE(LiveBoard, Emit, LiveWord)
{
    (void)data;
    self.Guest();
    std::string word;
    while (stream.isOpen() && !live_told(ctx))
    {
        const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
        if (!self.NextWord(word)) return;
        if (word.empty()) { ETCS::WaitCrossing(seen); continue; }
        if (!live_say(stream, word)) return;
    }
}
DEFINE_STREAM_FUNC_CONSUME(LiveBoard, Take, LiveWord)
{
    (void)data;
    std::string word, seat;
    if (!live_hear(stream, word) || !self.Sit(word, seat)) return;
    while (!live_told(ctx) && live_hear(stream, word)) self.Heard(seat, word);
    self.Rise();
}
// board.ProducePixels() -> <node>.ConsumePixels() -- the cells, as they change.
DEFINE_STREAM_FUNC_PRODUCE(LiveBoard, ProducePixels, PXF1)
{
    (void)data;
    LiveBoard::Sent sent;
    std::vector<LiveBoard::Patch> patches;
    while (stream.isOpen() && !live_told(ctx))
    {
        const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
        if (!self.Picture(sent, patches))
        {
#if defined(__EMSCRIPTEN__)
            if (emscripten_is_main_browser_thread()) return;   // it cannot wait
#endif
            ETCS::etcs_wait_word(ETCS::Crossings(), seen, ctx);
            continue;
        }
        ETCS::Buffer slot;
        for (const LiveBoard::Patch& p : patches)
        {
            slot.reset();
            slot.writeRaw(&p.head, sizeof(p.head));
            if (!stream.writeRaw(slot)) return;
            for (size_t at = 0; at < p.rgba.size(); at += 240)
            {
                slot.reset();
                slot.writeRaw(p.rgba.data() + at, std::min<size_t>(240, p.rgba.size() - at));
                if (!stream.writeRaw(slot)) return;
            }
        }
    }
}
// window.ProducePointer() -> board.ConsumePointer()
DEFINE_STREAM_FUNC_CONSUME(LiveBoard, ConsumePointer, InputEvent)
{
    (void)data;
    while (stream.isOpen() && !live_told(ctx))
    {
        ETCS::Buffer slot;
        if (!stream.readRaw(slot)) break;
        InputEvent ev{};
        slot.readRaw(&ev, sizeof(InputEvent));
        self.Pointer(ev);
    }
}

#endif // LIVEPROVIDER_H__
