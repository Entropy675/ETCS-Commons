#ifndef WINDOWPROVIDER_WINDOWTYPES_H__
#define WINDOWPROVIDER_WINDOWTYPES_H__

#include "../../../core_defs.h"
#include <cstdint>
#include <cstring>
#include <atomic>

/*
 * WHAT A WINDOW IS MADE OF, AS THIS PROVIDER'S OWN TYPES.
 *
 * The window, its input source, its pointer and its resizing are not causal
 * structure: they are what one windowing provider needs to do its job, so
 * they live with it and are no ontology families. What another provider
 * may know about a window is what the ontology says of it -- a View (where it
 * stands, how big its image is), a Gate (is it up), a Lifecycle, an
 * Observable -- plus this provider's verbs and streams (WindowProvider.h).
 * Nothing here is included by another provider.
 */

#define NUM_KEYS 1024

// for verbose input logging, define this before compiling
// #define ETCS_VERBOSE_INPUT_EVENTS

struct WindowPosition
{
    int32_t x;
    int32_t y;
};

struct WindowSize
{
    uint32_t width;
    uint32_t height;
};

/*
 * The platform's own name for the window, for whoever builds a device surface
 * on it. Answered by the NativeSurface verb, as bytes in the call's buffer:
 * it is computed here, against the one GLFW copy that called glfwInit, and
 * the asker rebuilds the same struct on its side (two pointers' worth and a
 * platform byte, no more).
 */
enum class NativeSurfacePlatform : uint8_t { None, X11, Win32 };

struct NativeSurfaceHandle
{
    NativeSurfacePlatform platform = NativeSurfacePlatform::None;
    union
    {
        struct { void* display; unsigned long window; } x11;   // Display*, XID
        struct { void* hinstance; void* hwnd; }        win32;  // HINSTANCE, HWND
    };
};

/*
 * ONE INPUT EVENT, AND THE WIRE FORMAT OF BOTH INPUT STREAMS.
 *
 * ProduceEvents and ProducePointer write exactly these eight bytes per slot.
 * A consumer in another provider declares the same layout for itself; the
 * stream is the contract, not this header.
 *
 *   key      the key for a key event, the button for a button event, else 0
 *   action   one of the INPUT_* values below
 *   buttons  which buttons are down as of this event, bit (1 << button).
 *            INPUT_BUTTONS_STATED says the platform reported them; without
 *            it the mask is only what this window saw pressed itself.
 *   x, y     the pointer in the window's content area, in pixels. A position,
 *            never a delta -- except for INPUT_SCROLL, where they are the
 *            scroll offset.
 */
struct InputEvent
{
    uint16_t key;
    uint8_t  action;
    uint8_t  buttons;
    int16_t  x;
    int16_t  y;
};

static constexpr uint8_t INPUT_BUTTONS_STATED = 0x80;
static constexpr uint8_t INPUT_BUTTONS_MASK   = 0x7F;

static inline uint8_t input_button_bit(uint16_t button)
{ return (button < 7) ? static_cast<uint8_t>(1u << button) : 0u; }

static constexpr uint8_t INPUT_UP          = 0;
static constexpr uint8_t INPUT_DOWN        = 1;
static constexpr uint8_t INPUT_MOTION      = 2;
static constexpr uint8_t INPUT_BUTTON_DOWN = 3;   // pointer ring, carries its own x/y
static constexpr uint8_t INPUT_BUTTON_UP   = 4;
static constexpr uint8_t INPUT_SCROLL      = 5;   // pointer ring, x/y are the offset

static constexpr uint32_t INPUT_SLOT_SIZE = sizeof(InputEvent);

static constexpr uint8_t INPUT_MAX_OBSERVERS    = 16;
static constexpr uint8_t INPUT_INVALID_OBSERVER = 0xFF;

// The keyboard as held state, for a reader that asks rather than listens.
struct InputState
{
    bool keys[NUM_KEYS]    = {};
    bool pressed[NUM_KEYS] = {};
    int  mapKeys[NUM_KEYS] = {};

    bool getHeld(int key)    const { return (key >= 0 && key < NUM_KEYS) ? keys[key]    : false; }
    bool getPressed(int key) const { return (key >= 0 && key < NUM_KEYS) ? pressed[key] : false; }

    bool getPressedOnce(int key, bool (&ctx)[NUM_KEYS]) const
    {
        if (key < 0 || key >= NUM_KEYS) return false;
        if (!pressed[key])  { ctx[key] = false; return false; }
        if (ctx[key])       { return false; }
        ctx[key] = true;
        return true;
    }

    void map(int from, int to) { if (from >= 0 && from < NUM_KEYS) mapKeys[from] = to; }
    void unmap(int key)        { if (key  >= 0 && key  < NUM_KEYS) mapKeys[key]  = 0; }

    void applyDown(int key)
    {
        if (key >= 0 && key < NUM_KEYS && mapKeys[key] != 0) key = mapKeys[key];
        if (key < 0 || key >= NUM_KEYS) return;
        if (!keys[key]) pressed[key] = true;
        keys[key] = true;
    }

    void applyUp(int key)
    {
        if (key >= 0 && key < NUM_KEYS && mapKeys[key] != 0) key = mapKeys[key];
        if (key < 0 || key >= NUM_KEYS) return;
        keys[key]    = false;
        pressed[key] = false;
    }
};

/*
 * One ring per channel: a pointer reports hundreds of times a second and a
 * keyboard a few, and sharing a ring would make each wait behind the other.
 *
 * Single producer, up to INPUT_MAX_OBSERVERS readers, each with its own tail.
 * Head and tails count EVENTS, not slots, so `head - tail` is the true backlog
 * at any distance and empty / readable / lapped cannot be confused. The writer
 * never waits on a reader: one that falls a ring behind finds out on its own
 * read and registers again. An event is a crossing, and wakes the reader.
 */
template <uint32_t CAP>
struct InputRing
{
    static_assert(CAP >= 2, "a ring needs a slot and a margin");

    InputRing()
    {
        for (uint8_t i = 0; i < INPUT_MAX_OBSERVERS; ++i)
        {
            tails[i].store(0, ::std::memory_order_relaxed);
            active[i] = false;
        }
    }

    // A new observer starts at the current head: what happens next, never a
    // replay of what it missed.
    uint8_t attach()
    {
        for (uint8_t i = 0; i < INPUT_MAX_OBSERVERS; ++i)
            if (!active[i])
            {
                tails[i].store(head.load(::std::memory_order_acquire), ::std::memory_order_release);
                active[i] = true;
                return i;
            }
        return INPUT_INVALID_OBSERVER;
    }

    void detach(uint8_t id) { if (id < INPUT_MAX_OBSERVERS) active[id] = false; }

    bool read(uint8_t id, InputEvent& out)
    {
        if (id >= INPUT_MAX_OBSERVERS || !active[id]) return false;
        const uint32_t t = tails[id].load(::std::memory_order_acquire);
        const uint32_t backlog = head.load(::std::memory_order_acquire) - t;
        if (backlog == 0) return false;
        if (backlog > CAP - 1) { active[id] = false; return false; }   // lapped
        out = slots[t % CAP];
        tails[id].store(t + 1, ::std::memory_order_release);
        return true;
    }

    void write(const InputEvent& ev)
    {
        const uint32_t h = head.load(::std::memory_order_relaxed);
        slots[h % CAP] = ev;
        head.store(h + 1, ::std::memory_order_release);
        ETCS::Cross();   // what sleeps on the word is the reader (until_crossing)
    }

    InputEvent              slots[CAP] = {};
    ::std::atomic<uint32_t> head{ 0 };
    ::std::atomic<uint32_t> tails[INPUT_MAX_OBSERVERS];
    bool                    active[INPUT_MAX_OBSERVERS] = {};
};

/*
 * The two rings and what feeds them. A plain base of the window, not an
 * entity and not a family: nothing outside this provider reaches it, and what
 * it holds leaves only as the slots the two streams write.
 *
 * Positions COALESCE and nothing else does. A position supersedes the one
 * before it, so the last of a run is all a reader could use; a key or a
 * button never supersedes anything. Record from inside the platform callback
 * (notePointerAt), flush once the queue is drained (flushPointerPosition),
 * both on the thread that pumps, so neither needs a lock.
 */
class WindowInput
{
public:
    uint8_t RegisterKeyObserver()                 { return m_keys.attach(); }
    uint8_t RegisterPointerObserver()             { return m_pointer.attach(); }
    void    UnregisterKeyObserver(uint8_t id)     { m_keys.detach(id); }
    void    UnregisterPointerObserver(uint8_t id) { m_pointer.detach(id); }

    // False when empty for this observer, or when it was lapped -- then its
    // id is no longer valid and the caller registers again.
    bool ReadNextKeyEvent(uint8_t id, ETCS::Buffer& out)     { return read_into(m_keys, id, out); }
    bool ReadNextPointerEvent(uint8_t id, ETCS::Buffer& out) { return read_into(m_pointer, id, out); }

    const InputState& ViewInput() const { return m_inputSnapshot; }

protected:
    void pushKeyDown(int key) { pushKey({ static_cast<uint16_t>(key), INPUT_DOWN, 0, 0, 0 }); }
    void pushKeyUp  (int key) { pushKey({ static_cast<uint16_t>(key), INPUT_UP,   0, 0, 0 }); }

    // A button, with the position it happened at. Any pending position is
    // flushed first so a click cannot overtake the movement before it.
    void pushButton(int button, bool down, int x, int y)
    {
        const uint8_t bit = input_button_bit(static_cast<uint16_t>(button));
        flushPointerPosition();
        if (down) m_buttons |= bit;
        else      m_buttons = static_cast<uint8_t>(m_buttons & ~bit);
        m_pointer.write({ static_cast<uint16_t>(button),
                          down ? INPUT_BUTTON_DOWN : INPUT_BUTTON_UP,
                          m_buttons, clamp16(x), clamp16(y) });
    }

    // What the platform says is down right now, for a backend that can ask.
    // One that cannot never calls this, and the mask is then only the presses
    // this window saw itself (INPUT_BUTTONS_STATED stays clear).
    void noteButtonMask(uint8_t mask)
    { m_buttons = static_cast<uint8_t>((mask & INPUT_BUTTONS_MASK) | INPUT_BUTTONS_STATED); }

    uint8_t buttonMask() const { return m_buttons; }

    void pushScroll(float dx, float dy)
    {
        flushPointerPosition();
        m_scroll_x += dx;
        m_scroll_y += dy;
        m_pointer.write({ 0, INPUT_SCROLL, m_buttons,
                          clamp16(static_cast<int>(dx)), clamp16(static_cast<int>(dy)) });
    }

    // Scroll since the last read. Reading consumes it.
    float takeScrollX() { const float v = m_scroll_x; m_scroll_x = 0.0f; return v; }
    float takeScrollY() { const float v = m_scroll_y; m_scroll_y = 0.0f; return v; }

    int32_t currentPointerX() const { return m_pendingX; }
    int32_t currentPointerY() const { return m_pendingY; }

    void notePointerAt(int x, int y)
    {
        m_pendingX = x;
        m_pendingY = y;
        m_pendingMotion = true;
    }

    void flushPointerPosition()
    {
        if (!m_pendingMotion) return;
        m_pointer.write({ 0, INPUT_MOTION, m_buttons,
                          clamp16(m_pendingX), clamp16(m_pendingY) });
        m_pendingMotion = false;
    }

private:
    InputState m_inputSnapshot;

    // Pointer: one position per pump pass and each supersedes the last, so a
    // lapped reader loses only staleness. Keys: nothing supersedes anything,
    // so deep enough for a fast typist against a reader stalled a frame or two.
    InputRing<16>  m_pointer;
    InputRing<128> m_keys;

    // Pump-thread only.
    int     m_pendingX = 0;
    int     m_pendingY = 0;
    bool    m_pendingMotion = false;
    float   m_scroll_x = 0.0f;
    float   m_scroll_y = 0.0f;
    uint8_t m_buttons = 0;

    void pushKey(InputEvent ev)
    {
        m_keys.write(ev);
        // The snapshot is a keyboard view, so only key events reach it.
        if      (ev.action == INPUT_DOWN) m_inputSnapshot.applyDown(ev.key);
        else if (ev.action == INPUT_UP)   m_inputSnapshot.applyUp(ev.key);
    }

    template <uint32_t CAP>
    static bool read_into(InputRing<CAP>& ring, uint8_t id, ETCS::Buffer& out)
    {
        InputEvent ev{};
        if (!ring.read(id, ev)) return false;
        ::std::memcpy(out.buf, &ev, INPUT_SLOT_SIZE);
        out.written = INPUT_SLOT_SIZE;
        out.read_offset = 0;
        return true;
    }

    static int16_t clamp16(int v)
    {
        if (v >  32767) return  32767;
        if (v < -32768) return -32768;
        return static_cast<int16_t>(v);
    }
};

// Where the pointer is and what is held, as one value. Scroll is the offset
// since the last read.
struct PointerState
{
    int32_t  x;
    int32_t  y;
    uint32_t buttons;
    float    scroll_x;
    float    scroll_y;
};

// How many pump passes of quiet before a resize counts as settled and the
// window's followers are woken. A drag is then one wake, not sixty.
static constexpr int RESIZE_SETTLE_PASSES = 3;

#endif // WINDOWPROVIDER_WINDOWTYPES_H__
