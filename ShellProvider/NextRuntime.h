#ifndef SHELLPROVIDER_NEXT_RUNTIME_H__
#define SHELLPROVIDER_NEXT_RUNTIME_H__
#include "../../ontology.h"
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <set>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

/*
 * NextRuntime -- the way between two runtimes of one page.
 *
 * A runtime has a document to itself, so two of them are two frames of one page
 * (scripts/www/swap/). They share that page's thread and none of their memory:
 * what one says is copied out of its own and into the other's.
 *
 * THE PAGE THEY ARE BOTH IN HOLDS WHO LEADS, `parent.etcsRun`: the runtime a
 * visitor is at, and the one that follows it, if any. Each has one function the
 * other calls, etcsHear(kind, bytes). Hearing a word is a crossing, so whoever
 * waits for one waits on the crossing word like for anything else.
 *
 * EVERY END OF ONE REACHES THE OTHER. A leader ends when it hears that the
 * follower's picture is up. A follower that ends before that says so, and the
 * leader goes on: when it isn't the same, when its script stops with an error,
 * and, for one that is no longer able to speak, the page says it.
 *
 * ENDING IS THE RUNTIME'S OWN, etcsLeave(): its threads leave first
 * (etcs_web_end, loaders/etcs.cc), then its frame, and the page hears
 * `etcsgone`. A frame taken away with threads asleep in it can leave a browser
 * holding its memory.
 *
 * What the words mean is the Shell's (Lead, Follow, Front in ShellProvider.h).
 * Outside a browser nobody leads and nobody follows.
 */
namespace next_runtime {

enum class Says : uint8_t
{
    Asks  = 1,   // follower: begin, from the first input
    Frame,       // leader:   one frame of the run (ontology/RecordStream.h)
    At,          // leader:   that was all there is; the place, and what is there
    Same,        // follower: I am there, and it is the same
    Other,       // follower: I end, and don't take over
    Done,        // leader:   nothing came after the last At
    Shown        // follower: my picture is up
};

struct Word { Says says; ETCS::Buffer bytes; };

inline std::mutex       g_heard_mu;
inline std::deque<Word> g_heard;

inline bool heard(Word& w)
{
    std::lock_guard<std::mutex> lock(g_heard_mu);
    if (g_heard.empty()) return false;
    w = g_heard.front();
    g_heard.pop_front();
    return true;
}

#if defined(__EMSCRIPTEN__)
inline void hear(int says, const char* bytes, int size)
{
    Word w{ static_cast<Says>(says), ETCS::Buffer() };
    if (size > 0) w.bytes.writeRaw(bytes, static_cast<size_t>(size));
    {
        std::lock_guard<std::mutex> lock(g_heard_mu);
        g_heard.push_back(w);
    }
    ETCS::Cross();
}

inline void open_ear()
{
    MAIN_THREAD_EM_ASM({
        window.etcsHear = function (says, bytes) {
            const n = bytes ? bytes.length : 0;
            const at = n ? _malloc(n) : 0;
            if (n) HEAPU8.set(bytes, at);
            getWasmTableEntry($0)(says, at, n);
            if (n) _free(at);
        };
        window.etcsLeave = function () {
            const f = window.frameElement;
            const page = f && f.parentNode;
            const run = window.parent.etcsRun;
            if (!page) return;
            if (run && run.next === window) run.at.etcsHear($1);
            window.addEventListener('etcsended', function () {
                f.remove();
                page.dispatchEvent(new f.ownerDocument.defaultView.Event('etcsgone'));
            });
            _etcs_web_end();
        };
        window.addEventListener('etcsstopped', function () {
            const run = window.parent.etcsRun;
            if (run && run.next === window) window.etcsLeave();
        });
    }, &hear, static_cast<int>(Says::Other));
}

// This runtime is the one a visitor is at.
inline bool lead()
{
    open_ear();
    MAIN_THREAD_EM_ASM({
        const run = window.parent.etcsRun = {};
        run.at = window;
    });
    return true;
}

// Follow whoever leads. False when nobody does.
inline bool follow()
{
    open_ear();
    return MAIN_THREAD_EM_ASM_INT({
        let run = null;
        try { run = window.parent.etcsRun; } catch (e) {}
        if (!run || run.at === window || run.at.closed) return 0;
        run.next = window;
        run.at.etcsHear($0);
        return 1;
    }, static_cast<int>(Says::Asks)) != 0;
}

// To the other one, whichever of the two this is. False when it is gone.
inline bool say(Says says, const ETCS::Buffer& bytes = ETCS::Buffer())
{
    return MAIN_THREAD_EM_ASM_INT({
        const run = window.parent.etcsRun;
        const to = run && (run.at === window ? run.next : run.at);
        if (!to || to.closed) return 0;
        to.etcsHear($0, HEAPU8.slice($1, $1 + $2));
        return 1;
    }, static_cast<int>(says), bytes.buf, bytes.written) != 0;
}

// Whether this runtime's frame takes the visitor's pointer and keys.
inline void takes_input(bool on)
{
    MAIN_THREAD_EM_ASM({ const f = window.frameElement; if (f) f.inert = !$0; }, on ? 1 : 0);
}

// The page shows this frame, over the one that led.
inline void front()
{
    MAIN_THREAD_EM_ASM({
        const f = window.frameElement;
        if (!f) return;
        f.hidden = false;
        window.focus();
    });
    say(Says::Shown);
}

// This one ends.
inline void leave()
{
    MAIN_THREAD_ASYNC_EM_ASM({ window.etcsLeave(); });
}
#else
inline bool lead()                                                   { return false; }
inline bool follow()                                                 { return false; }
inline bool say(Says, const ETCS::Buffer& = ETCS::Buffer())          { return false; }
inline void takes_input(bool)                                        {}
inline void front()                                                  {}
inline void leave()                                                  {}
#endif

/*
 * What is down at a place in the run: the buttons and keys that were pressed in
 * the inputs up to there and not let go. A stroke is a stretch of the pointer's
 * pipe, from a press to its release, so a place where nothing is down is one
 * that no stroke lies across.
 *
 * READ FROM THE RUN'S OWN INPUTS, in their one order, and from the first, so a
 * button that is down was seen going down. What takes a window's pipe keeps the
 * slot as it came at the front of each input; the slot is the window's contract
 * with whoever reads its streams (WindowProvider/OS/WindowTypes.h), and these
 * are its first four bytes.
 *
 * Every pointer event states which buttons are down, so a release that never
 * came is made up for by the next move. A key's is made by the window when it
 * loses the focus. Neither: it stays down.
 */
struct Pressed
{
    uint8_t            buttons = 0;
    std::set<uint16_t> keys;

    bool none() const { return buttons == 0 && keys.empty(); }

    void take(const ETCS::Buffer& input)
    {
        struct { uint16_t key; uint8_t action; uint8_t buttons; } slot;
        if (input.written < 8) return;
        std::memcpy(&slot, input.buf, sizeof slot);
        const uint8_t bit = slot.key < 7 ? static_cast<uint8_t>(1u << slot.key) : 0;
        switch (slot.action)
        {
        case 0: keys.erase(slot.key);  return;   // a key up, and down
        case 1: keys.insert(slot.key); return;
        case 3: buttons |= bit;                          break;
        case 4: buttons = static_cast<uint8_t>(buttons & ~bit); break;
        default: break;
        }
        if (slot.buttons & 0x80) buttons = slot.buttons & 0x7F;
    }
};

// The run's frames, said to the follower: what etcs_run_say writes to.
struct Frames
{
    bool writeRaw(ETCS::Buffer& frame) { return say(Says::Frame, frame); }
};

} // namespace next_runtime

#endif // SHELLPROVIDER_NEXT_RUNTIME_H__
