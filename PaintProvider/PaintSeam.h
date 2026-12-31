#ifndef PAINTPROVIDER_SEAM_H__
#define PAINTPROVIDER_SEAM_H__

// PaintSeam.h -- everything PaintProvider needs to meet another provider.
//
// Paint includes no other provider's header. It reaches the nodes it paints
// and places in three ways, and all three are here:
//
//   the ontology   a node's place and size are its View (pose row 0, lens),
//                  its children and whether it is shown are its Drawable
//   verbs          SetPosition, SetHidden and the like, by name, through the
//                  node's own call table
//   one stream     its images as they change, and what each node shows of them,
//                  PaintFeed.ProducePixels -> <node>.ConsumePixels, wired in
//                  the script
//
// The rest is what both sides must agree on: the input slot, the picture
// stream, the size of a letter.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// ── plain geometry ────────────────────────────────────────────────────────

struct Point2D { int32_t x; int32_t y; };

struct Rect2D { int32_t x; int32_t y; uint32_t w; uint32_t h; };

struct WindowSize { uint32_t width; uint32_t height; };

struct TextExtent { uint32_t width; uint32_t height; uint32_t baseline; };

// ── the window's input slot, as Paint reads it ────────────────────────────
//
// Eight bytes a slot on both input streams. The stream is the contract: the
// producer declares the same eight bytes for itself (WindowProvider).

struct InputEvent
{
    uint16_t key;
    uint8_t  action;
    uint8_t  buttons;
    int16_t  x;
    int16_t  y;
};

static constexpr uint8_t INPUT_BUTTONS_STATED = 0x80;

// Which of PaintInput's four stream edges an event came in on.
enum class PaintEdge : uint8_t { Keys, Pointer, RoutedKeys, RoutedPointer };

static inline uint8_t input_button_bit(uint16_t button)
{ return (button < 7) ? static_cast<uint8_t>(1u << button) : 0u; }

// 1 held, 0 released, -1 when the event does not state its buttons.
static inline int input_button_state(const InputEvent& ev, uint16_t button)
{
    if (!(ev.buttons & INPUT_BUTTONS_STATED)) return -1;
    return (ev.buttons & input_button_bit(button)) ? 1 : 0;
}

static constexpr uint8_t INPUT_UP          = 0;
static constexpr uint8_t INPUT_DOWN        = 1;
static constexpr uint8_t INPUT_MOTION      = 2;
static constexpr uint8_t INPUT_BUTTON_DOWN = 3;
static constexpr uint8_t INPUT_BUTTON_UP   = 4;
static constexpr uint8_t INPUT_SCROLL      = 5;

// A press believed only while it keeps being confirmed: each Held() spends
// one unit, each Confirm() refills, and a press nobody confirms runs out.
class HeldCharge
{
public:
    explicit HeldCharge(uint16_t capacity = 4) : m_capacity(capacity ? capacity : 1) {}

    void SetCapacity(uint16_t capacity)
    { m_capacity = capacity ? capacity : 1; if (m_charge > m_capacity) m_charge = m_capacity; }

    void Press()   { m_charge = m_capacity; }
    void Release() { m_charge = 0; }
    void Confirm() { if (m_charge != 0) m_charge = m_capacity; }

    bool Held()
    {
        if (m_charge == 0) return false;
        --m_charge;
        return true;
    }

    // What is left of it, for a Record (ontology/Record.h).
    uint16_t& Charge() { return m_charge; }

private:
    uint16_t m_capacity;
    uint16_t m_charge = 0;
};

// ── a layer's raster ──────────────────────────────────────────────────────
//
// RGBA8, straight alpha, rows top to bottom.

class PaintPixels
{
public:
    virtual ~PaintPixels() = default;
    uint32_t PixelWidth()  const { return m_pw; }
    uint32_t PixelHeight() const { return m_ph; }
    void Allocate(uint32_t w, uint32_t h)
    {
        if (w == m_pw && h == m_ph && !m_pixels.empty()) return;
        m_pw = w;
        m_ph = h;
        m_pixels.assign(static_cast<size_t>(w) * h * 4, 0);
    }
    uint8_t*        PixelData()             { return m_pixels.empty() ? nullptr : m_pixels.data(); }
    const uint8_t*  PixelData()       const { return m_pixels.empty() ? nullptr : m_pixels.data(); }
    size_t          PixelBytes()      const { return m_pixels.size(); }
protected:
    ::std::vector<uint8_t> m_pixels;
    uint32_t             m_pw    = 0;
    uint32_t             m_ph    = 0;
};

// Source-over of sw x sh RGBA8 at `sp` onto dstw x dsth at `dp`, its top left
// at (x, y). What a layer takes from another raster (a drop, an export).
static inline void paint_composite_over(uint8_t* dp, uint32_t dstw, uint32_t dsth,
                                        const uint8_t* sp, uint32_t sw, uint32_t sh,
                                        int32_t x, int32_t y, float opacity)
{
    if (!sp || !dp || sw == 0 || sh == 0 || opacity <= 0.0f) return;
    const float o = (opacity > 1.0f) ? 1.0f : opacity;
    const int64_t x0 = std::max<int64_t>(0, x);
    const int64_t y0 = std::max<int64_t>(0, y);
    const int64_t x1 = std::min<int64_t>(dstw, static_cast<int64_t>(x) + sw);
    const int64_t y1 = std::min<int64_t>(dsth, static_cast<int64_t>(y) + sh);
    for (int64_t dy = y0; dy < y1; ++dy)
    {
        const uint8_t* srow = sp + static_cast<size_t>(dy - y) * sw * 4;
        uint8_t*       drow = dp + static_cast<size_t>(dy) * dstw * 4;
        for (int64_t dx = x0; dx < x1; ++dx)
        {
            const uint8_t* s = srow + static_cast<size_t>(dx - x) * 4;
            const uint32_t sa = static_cast<uint32_t>(s[3] * o);
            if (sa == 0) continue;
            uint8_t* d = drow + static_cast<size_t>(dx) * 4;
            if (sa >= 255) { d[0]=s[0]; d[1]=s[1]; d[2]=s[2]; d[3]=255; continue; }
            const uint32_t inv = 255u - sa;
            const uint32_t da  = d[3];
            const uint32_t oa  = sa + (da * inv) / 255u;
            if (oa == 0) { d[0]=d[1]=d[2]=d[3]=0; continue; }
            d[0] = static_cast<uint8_t>((s[0] * sa + d[0] * da * inv / 255u) / oa);
            d[1] = static_cast<uint8_t>((s[1] * sa + d[1] * da * inv / 255u) / oa);
            d[2] = static_cast<uint8_t>((s[2] * sa + d[2] * da * inv / 255u) / oa);
            d[3] = static_cast<uint8_t>(oa);
        }
    }
}

// How big a run of text comes out. The face is the consumer's: cells of 5x8,
// one column apart, at a whole multiple of the 8 pixels.
static inline TextExtent paint_measure_text(const char* text, uint32_t size_px)
{
    const uint32_t scale = ::std::max(1u, size_px / 8);
    const uint32_t n = text ? static_cast<uint32_t>(::std::strlen(text)) : 0;
    return TextExtent{ n ? (n * 6 - 1) * scale : 0, 8 * scale, 7 * scale };
}

// ── another provider's node ───────────────────────────────────────────────
//
// Resolved by RID wherever it lives, and held while it is used. What Paint
// reads from it is what the ontology states: where it stands in its parent
// and how big it is (View), which children it shows and in what order
// (Drawable). What Paint tells it goes through the node's own verbs.

static inline ETCS::Entity* paint_node(ETCS::RID rid)
{
    return rid ? ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), rid) : nullptr;
}

static inline bool paint_node_rect(const ETCS::Entity* e, Rect2D& out)
{
    void* v = e ? e->getInterfacePointer(ETCS::Buffer("View")) : nullptr;
    if (!v) return false;
    const View_* view = static_cast<View_*>(v);
    const OrderVector& at   = view->Pose();
    const ViewLens&    lens = view->Lens();
    out = Rect2D{ static_cast<int32_t>(at.x.ToInt()), static_cast<int32_t>(at.y.ToInt()),
                  lens.width, lens.height };
    return true;
}

static inline Drawable_* paint_as_drawable(const ETCS::Entity* e)
{
    void* d = e ? e->getInterfacePointer(ETCS::Buffer("Drawable")) : nullptr;
    return d ? static_cast<Drawable_*>(d) : nullptr;
}

// What a point landed on: the deepest shown node under it, and the point in
// that node's own space.
struct Pick2D
{
    ETCS::Entity* node = nullptr;
    Point2D       local{ 0, 0 };
    explicit operator bool() const { return node != nullptr; }
};

// A node is its rectangle here: the test is against the View's size, so a
// shape inside that rectangle (a polygon) is hit anywhere in its bounds.
static inline Pick2D paint_pick(ETCS::Entity* e, Point2D local)
{
    Rect2D b{ 0, 0, 0, 0 };
    if (!paint_node_rect(e, b)) return {};
    if (local.x < 0 || local.y < 0
     || local.x >= static_cast<int32_t>(b.w) || local.y >= static_cast<int32_t>(b.h)) return {};
    Drawable_* me = paint_as_drawable(e);
    if (!me) return Pick2D{ e, local };
    if (me->Hidden()) return {};
    ::std::vector<Drawable_::ChildRef> ordered;
    me->collectDrawableChildren(ordered);
    for (size_t i = ordered.size(); i-- > 0; )
    {
        Drawable_* child = me->resolveChild(ordered[i]);
        if (!child || child->Hidden()) continue;
        Rect2D cb{ 0, 0, 0, 0 };
        if (!paint_node_rect(child, cb)) continue;
        if (Pick2D hit = paint_pick(child, Point2D{ local.x - cb.x, local.y - cb.y })) return hit;
    }
    return Pick2D{ e, local };
}

class PaintNode
{
public:
    explicit PaintNode(ETCS::RID rid) : m_e(paint_node(rid)), m_hold(m_e)
    { if (!m_hold) m_e = nullptr; }

    explicit operator bool() const { return m_e != nullptr; }
    ETCS::Entity* get() const      { return m_e; }
    PaintNode* operator->()        { return this; }
    const PaintNode* operator->() const { return this; }

    Rect2D Bounds() const
    { Rect2D r{ 0, 0, 0, 0 }; paint_node_rect(m_e, r); return r; }

    bool ContainsLocal(int32_t x, int32_t y) const
    {
        const Rect2D b = Bounds();
        return x >= 0 && y >= 0 && x < static_cast<int32_t>(b.w) && y < static_cast<int32_t>(b.h);
    }

    Pick2D PickAt(Point2D local) const { return paint_pick(m_e, local); }

    // Painter's order among its siblings, as the node's Orderable states it.
    int32_t Order() const
    {
        void* o = m_e ? m_e->getInterfacePointer(ETCS::Buffer("Orderable")) : nullptr;
        return o ? static_cast<Orderable_*>(o)->Order() : 0;
    }

private:
    ETCS::Entity*      m_e = nullptr;
    ETCS::LifetimeHold m_hold;
};

static inline bool paint_node_size(ETCS::RID rid, WindowSize& out)
{
    PaintNode n(rid);
    Rect2D r{ 0, 0, 0, 0 };
    if (!n || !paint_node_rect(n.get(), r)) return false;
    out = WindowSize{ r.w, r.h };
    return true;
}

// ── what Paint shows, and the stream it leaves on ────────────────────────
//
// Paint owns images: a layer, the pixels a carry has lifted, the mask of a
// selection, the colour wheel's disc. It draws none of them on another
// provider's node. It states, per node, a PaintPicture: which images, where,
// at what zoom, and the lines, boxes and words over them. PaintFeed sends the
// pictures, and the images they use as those change; the consumer draws.
//
// Each message is a head slot and then its bytes in order, PAINT_FRAME_CHUNK
// to a slot. The stream is the contract: the consumer declares the same layout
// for itself (RenderProvider/Pictures.h).

static constexpr uint32_t PAINT_PICTURE_MAGIC = 0x31434950u;   // "PIC1"
static constexpr uint32_t PAINT_FRAME_CHUNK   = 240;

enum class PaintSend : uint32_t { Image = 1, Picture = 2, Drop = 3, Show = 4 };

struct PaintPictureHead
{
    uint32_t magic;
    uint32_t kind;
    uint64_t id;            // whose image, or the node a picture is for
    uint32_t bytes;         // what follows
    uint32_t channels;      // an image's: 4 is RGBA8, 1 a mask
    uint32_t w, h;          // an image's whole size
    int32_t  x, y;          // the rectangle of it that follows
    uint32_t rw, rh;
    uint32_t draws;         // a picture's: how many come before the text
    uint32_t part;          // which of the owner's images
};

enum class PaintDrawKind : uint32_t { Fill = 1, Rect = 2, Image = 3, Thumb = 4, Outline = 5, Text = 6 };

struct PaintDraw
{
    uint32_t kind;
    uint8_t  rgba[4];
    int32_t  x, y;
    uint32_t w, h;
    uint64_t image;             // whose, and which of them
    float    zoom;
    float    opacity;
    int32_t  at_x, at_y;
    uint32_t text, text_len;    // where in the bytes after the draws
    uint32_t size;
    uint32_t part;
};

// An image's name on the stream: whose it is, and which of the owner's.
enum class PaintPart : uint32_t { Layer = 0, Lift = 1, Mask = 2, Disc = 3, SeatLift = 4, SeatMask = 5,
                                 Page = 16 };       // and up: the page with that many less for its id, small (PaintPages)

struct PaintImageId
{
    ETCS::RID owner = 0;
    PaintPart part  = PaintPart::Layer;
    bool operator<(const PaintImageId& o) const
    { return owner != o.owner ? owner < o.owner : part < o.part; }
};

// A float channel as a byte, rounded: the one conversion a colour goes through,
// on a layer and in a picture.
static inline uint8_t paint_to_byte(float v)
{
    if (v <= 0.0f) return 0;
    if (v >= 1.0f) return 255;
    return static_cast<uint8_t>(v * 255.0f + 0.5f);
}

// What one node shows, bottom first. A list of draws, no pixels.
class PaintPicture
{
public:
    void Clear(float r, float g, float b, float a) { add(PaintDrawKind::Fill, r, g, b, a); }

    void DrawRect(int32_t x, int32_t y, uint32_t w, uint32_t h, float r, float g, float b, float a)
    {
        if (w == 0 || h == 0 || a <= 0.0f) return;
        PaintDraw& d = add(PaintDrawKind::Rect, r, g, b, a);
        d.x = x; d.y = y; d.w = w; d.h = h;
    }

    void Image(PaintImageId image, int32_t x, int32_t y, float zoom, float opacity)
    {
        if (opacity <= 0.0f) return;
        PaintDraw& d = add(PaintDrawKind::Image);
        of(d, image); d.x = x; d.y = y; d.zoom = zoom; d.opacity = opacity;
    }

    // The image whole, fitted into the box over a checker.
    void Thumb(PaintImageId image, uint32_t w, uint32_t h)
    {
        PaintDraw& d = add(PaintDrawKind::Thumb);
        of(d, image); d.w = w; d.h = h;
    }

    // The edge of a mask whose corner is at (at_x, at_y) of the document.
    void Outline(PaintImageId mask, int32_t x, int32_t y, float zoom, int32_t at_x, int32_t at_y)
    {
        PaintDraw& d = add(PaintDrawKind::Outline);
        of(d, mask); d.x = x; d.y = y; d.zoom = zoom; d.at_x = at_x; d.at_y = at_y;
    }

    void Text(const ::std::string& text, uint32_t size_px, int32_t x, int32_t y,
              float r, float g, float b, float a, float zoom = 1.0f)
    {
        PaintDraw& d = add(PaintDrawKind::Text, r, g, b, a);
        d.x = x; d.y = y; d.size = size_px; d.zoom = zoom;
        d.text = static_cast<uint32_t>(m_text.size()); d.text_len = static_cast<uint32_t>(text.size());
        m_text += text;
    }

    // Another one's draws, over these.
    void Append(const PaintPicture& over)
    {
        const uint32_t at = static_cast<uint32_t>(m_text.size());
        for (PaintDraw d : over.m_draws) { d.text += at; m_draws.push_back(d); }
        m_text += over.m_text;
    }

    const ::std::vector<PaintDraw>& draws() const { return m_draws; }
    const ::std::string&            text()  const { return m_text; }

private:
    static void of(PaintDraw& d, PaintImageId image)
    { d.image = image.owner; d.part = static_cast<uint32_t>(image.part); }

    PaintDraw& add(PaintDrawKind kind, float r = 0, float g = 0, float b = 0, float a = 0)
    {
        PaintDraw d{};
        d.kind = static_cast<uint32_t>(kind);
        d.rgba[0] = paint_to_byte(r); d.rgba[1] = paint_to_byte(g);
        d.rgba[2] = paint_to_byte(b); d.rgba[3] = paint_to_byte(a);
        m_draws.push_back(d);
        return m_draws.back();
    }

    ::std::vector<PaintDraw> m_draws;
    ::std::string            m_text;
};

// An image's bytes as its owner has them, held while they are copied out.
struct PaintImageBytes
{
    uint32_t w = 0, h = 0, channels = 4;
    const uint8_t*         px = nullptr;
    ::std::vector<uint8_t> made;        // px points here when nobody keeps them
    ETCS::LifetimeHold     hold;
};

// False when the owner is gone or has no such image. PaintProvider.h, once the
// owners are types.
static inline bool paint_read_image(PaintImageId id, PaintImageBytes& out);

// Who follows what it observes, in the order they are asked: an input or a
// panel may change what the document shows, and a surface states the outcome.
enum class PaintFollows : uint8_t { Input, Menu, Panel, Pages, Surface, TextBar };
using PaintFollower = ::std::pair<PaintFollows, ETCS::RID>;

// Its Pull. False when it is gone.
static inline bool paint_pull(const PaintFollower& f);

// Which part of an image one edge has yet to send, in tiles: a long thin
// stroke across a page is the tiles it crosses, not the box around it.
class PaintDamage
{
public:
    static constexpr uint32_t TILE = 64;

    bool any() const { return m_tiles.empty() || m_any; }

    // The far end has none of a w x h image yet, or has it at another size.
    bool Whole(uint32_t w, uint32_t h) const { return m_tiles.empty() || w != m_w || h != m_h; }

    // It lacks all of it.
    void All() { m_tiles.clear(); }

    // The far end has a w x h image now, clear, and lacks nothing of it.
    void Begin(uint32_t w, uint32_t h)
    {
        m_w = w; m_h = h; m_any = false;
        m_tiles.assign(static_cast<size_t>(cols()) * rows(), 0);
    }

    // Something changed inside `r` of a w x h image.
    void Mark(const Rect2D& r, uint32_t w, uint32_t h)
    {
        if (Whole(w, h)) { All(); return; }
        const int64_t x0 = ::std::max<int64_t>(0, r.x), x1 = ::std::min<int64_t>(w, static_cast<int64_t>(r.x) + r.w);
        const int64_t y0 = ::std::max<int64_t>(0, r.y), y1 = ::std::min<int64_t>(h, static_cast<int64_t>(r.y) + r.h);
        if (x0 >= x1 || y0 >= y1) return;
        for (int64_t ty = y0 / TILE; ty <= (y1 - 1) / TILE; ++ty)
            for (int64_t tx = x0 / TILE; tx <= (x1 - 1) / TILE; ++tx)
                m_tiles[static_cast<size_t>(ty * cols() + tx)] = 1;
        m_any = true;
    }

    // The rectangles to send. Nothing is left.
    void Take(::std::vector<Rect2D>& out)
    {
        out.clear();
        for (uint32_t ty = 0; ty < rows(); ++ty)
            for (uint32_t tx = 0; tx < cols(); ++tx)
            {
                if (!m_tiles[static_cast<size_t>(ty) * cols() + tx]) continue;
                const uint32_t from = tx;
                while (tx < cols() && m_tiles[static_cast<size_t>(ty) * cols() + tx]) ++tx;
                const uint32_t x = from * TILE, y = ty * TILE;
                const Rect2D run{ static_cast<int32_t>(x), static_cast<int32_t>(y),
                                  ::std::min(tx * TILE, m_w) - x, ::std::min(TILE, m_h - y) };
                // The same columns as the row above it: one taller rectangle.
                bool joined = false;
                for (Rect2D& r : out)
                    if (r.x == run.x && r.w == run.w && r.y + static_cast<int64_t>(r.h) == run.y)
                    { r.h += run.h; joined = true; break; }
                if (!joined) out.push_back(run);
            }
        Begin(m_w, m_h);
    }

private:
    uint32_t cols() const { return (m_w + TILE - 1) / TILE; }
    uint32_t rows() const { return (m_h + TILE - 1) / TILE; }

    uint32_t m_w = 0, m_h = 0;          // the size the far end has it at
    ::std::vector<uint8_t> m_tiles;     // empty while it lacks all of it
    bool m_any = false;
};

struct PaintMessage
{
    PaintPictureHead       head{};
    ::std::vector<uint8_t> bytes;
};

/*
 * What Paint shows, and who is at work on it.
 *
 * A painter opens a PaintWork around each step that has to be seen whole: an
 * input, a verb. The feed copies nothing while one is open, so what it sends
 * is never half a step, and an image is never read while it is written. The
 * lock is only ever held for that count, the marks and the copy.
 */
class PaintDesk
{
public:
    // One edge of a feed, and what its far end has of the images. It starts
    // with nothing there, so an edge says everything once and then what changes.
    class Outlet
    {
    public:
        Outlet();
        ~Outlet();
        Outlet(const Outlet&)            = delete;
        Outlet& operator=(const Outlet&) = delete;
    private:
        friend class PaintDesk;
        ::std::map<PaintImageId, PaintDamage> sent;     // images at the far end
        ::std::vector<ETCS::RID> restated;              // nodes whose picture is new
    };

    enum class Took { Nothing, AtWork, Messages };

    void Open()
    {
        ::std::lock_guard<::std::mutex> g(m_mu);
        ++m_working;
    }

    // The last one out asks everyone who follows something whether it changed
    // under them, while the step is still open: what they state belongs to it.
    // A step of another thread that began and ended while they were asked is
    // asked about as well: that one was not the last out.
    void Close()
    {
        {
            ::std::unique_lock<::std::mutex> g(m_mu);
            m_unasked = true;
            while (m_working == 1 && ::std::exchange(m_unasked, false))
            {
                const ::std::set<PaintFollower> ask = m_followers;
                g.unlock();
                for (const PaintFollower& f : ask)
                    if (!paint_pull(f)) Unfollow(f);
                g.lock();
            }
            if (--m_working != 0 || !m_wanted) return;
            m_wanted = false;
        }
        ETCS::Cross();      // the feed sleeps on it
    }

    // Someone to ask at the end of each step, until it is gone.
    void Follow(const PaintFollower& f)
    {
        ::std::lock_guard<::std::mutex> g(m_mu);
        m_followers.insert(f);
    }

    void Unfollow(const PaintFollower& f)
    {
        ::std::lock_guard<::std::mutex> g(m_mu);
        m_followers.erase(f);
    }

    // `r` of an image changed, and the image is w x h.
    void Mark(PaintImageId image, const Rect2D& r, uint32_t w, uint32_t h)
    {
        ::std::lock_guard<::std::mutex> g(m_mu);
        for (Outlet* o : m_outlets)
        {
            auto it = o->sent.find(image);
            if (it != o->sent.end()) it->second.Mark(r, w, h);
            m_wanted = true;
        }
    }

    // All of it.
    void Mark(PaintImageId image)
    {
        ::std::lock_guard<::std::mutex> g(m_mu);
        for (Outlet* o : m_outlets)
        {
            auto it = o->sent.find(image);
            if (it != o->sent.end()) it->second.All();
            m_wanted = true;
        }
    }

    // What `node` shows from now on.
    void State(ETCS::RID node, PaintPicture&& picture)
    {
        if (node == 0) return;
        ::std::lock_guard<::std::mutex> g(m_mu);
        m_pictures[node] = ::std::move(picture);
        for (Outlet* o : m_outlets) { restate(*o, node); m_wanted = true; }
    }

    // Everything one far end lacks, as messages that belong together.
    Took Take(Outlet& to, ::std::vector<PaintMessage>& out)
    {
        out.clear();
        forget_gone_nodes();

        ::std::lock_guard<::std::mutex> g(m_mu);
        if (m_working != 0) { m_wanted = true; return Took::AtWork; }

        ::std::set<PaintImageId> used;
        for (const auto& entry : m_pictures)
            for (const PaintDraw& d : entry.second.draws())
                if (d.image != 0) used.insert(PaintImageId{ d.image, static_cast<PaintPart>(d.part) });

        for (auto it = to.sent.begin(); it != to.sent.end(); )
        {
            if (used.count(it->first)) { ++it; continue; }
            message(out, PaintSend::Drop, it->first.owner, it->first.part);
            it = to.sent.erase(it);
        }
        for (const PaintImageId& id : used) take_image(to, id, out);
        for (ETCS::RID node : to.restated)
        {
            auto it = m_pictures.find(node);
            if (it == m_pictures.end()) continue;
            const PaintPicture& p = it->second;
            PaintMessage& m = message(out, PaintSend::Picture, node);
            m.head.draws = static_cast<uint32_t>(p.draws().size());
            const size_t n = p.draws().size() * sizeof(PaintDraw);
            m.bytes.resize(n + p.text().size());
            if (n) ::std::memcpy(m.bytes.data(), p.draws().data(), n);
            if (!p.text().empty()) ::std::memcpy(m.bytes.data() + n, p.text().data(), p.text().size());
        }
        to.restated.clear();
        if (out.empty()) return Took::Nothing;
        message(out, PaintSend::Show, 0);
        return Took::Messages;
    }

private:
    static void restate(Outlet& o, ETCS::RID node)
    { if (::std::find(o.restated.begin(), o.restated.end(), node) == o.restated.end()) o.restated.push_back(node); }

    static PaintMessage& message(::std::vector<PaintMessage>& out, PaintSend kind, uint64_t id,
                                 PaintPart part = PaintPart::Layer)
    {
        out.emplace_back();
        PaintPictureHead& h = out.back().head;
        h.magic = PAINT_PICTURE_MAGIC;
        h.kind  = static_cast<uint32_t>(kind);
        h.id    = id;
        h.part  = static_cast<uint32_t>(part);
        return out.back();
    }

    // A rectangle of an image; the caller adds its bytes.
    static PaintMessage& image_message(::std::vector<PaintMessage>& out, PaintImageId id,
                                       const PaintImageBytes& image, const Rect2D& r)
    {
        PaintMessage& m = message(out, PaintSend::Image, id.owner, id.part);
        m.head.channels = image.channels;
        m.head.w = image.w; m.head.h = image.h;
        m.head.x = r.x; m.head.y = r.y; m.head.rw = r.w; m.head.rh = r.h;
        return m;
    }

    void take_image(Outlet& to, PaintImageId id, ::std::vector<PaintMessage>& out)
    {
        auto at = to.sent.find(id);
        if (at != to.sent.end() && !at->second.any()) return;
        PaintImageBytes image;
        if (!paint_read_image(id, image)) return;
        PaintDamage& lacks = (at == to.sent.end()) ? to.sent[id] : at->second;

        // Its size alone first, which is a clear image at the far end; then
        // the tiles that have something on them. A layer is mostly empty.
        if (lacks.Whole(image.w, image.h))
        {
            image_message(out, id, image, Rect2D{ 0, 0, 0, 0 });
            lacks.Begin(image.w, image.h);
            for (uint32_t y = 0; y < image.h; y += PaintDamage::TILE)
                for (uint32_t x = 0; x < image.w; x += PaintDamage::TILE)
                {
                    const Rect2D tile{ static_cast<int32_t>(x), static_cast<int32_t>(y),
                                       ::std::min(PaintDamage::TILE, image.w - x), ::std::min(PaintDamage::TILE, image.h - y) };
                    if (!is_clear(image, tile)) lacks.Mark(tile, image.w, image.h);
                }
        }
        ::std::vector<Rect2D> parts;
        lacks.Take(parts);
        for (const Rect2D& r : parts)
        {
            PaintMessage& m = image_message(out, id, image, r);
            const size_t row = static_cast<size_t>(r.w) * image.channels;
            m.bytes.resize(row * r.h);
            for (uint32_t y = 0; y < r.h; ++y) ::std::memcpy(m.bytes.data() + y * row, pixels_at(image, r, y), row);
        }
    }

    // Row `y` of a rectangle of an image.
    static const uint8_t* pixels_at(const PaintImageBytes& image, const Rect2D& r, uint32_t y)
    { return image.px + (static_cast<size_t>(r.y + y) * image.w + r.x) * image.channels; }

    static bool is_clear(const PaintImageBytes& image, const Rect2D& r)
    {
        static constexpr uint8_t CLEAR[PaintDamage::TILE * 4] = {};
        for (uint32_t y = 0; y < r.h; ++y)
            if (::std::memcmp(pixels_at(image, r, y), CLEAR, static_cast<size_t>(r.w) * image.channels) != 0) return false;
        return true;
    }

    // A picture of a node that is gone keeps no image at the far end. Looked
    // up outside the lock: the nodes are another provider's.
    void forget_gone_nodes()
    {
        ::std::vector<ETCS::RID> nodes;
        {
            ::std::lock_guard<::std::mutex> g(m_mu);
            for (const auto& entry : m_pictures) nodes.push_back(entry.first);
        }
        for (size_t i = nodes.size(); i-- > 0; )
            if (paint_node(nodes[i])) nodes.erase(nodes.begin() + static_cast<ptrdiff_t>(i));
        if (nodes.empty()) return;
        ::std::lock_guard<::std::mutex> g(m_mu);
        for (ETCS::RID node : nodes) m_pictures.erase(node);
    }

    ::std::mutex m_mu;                  // everything below
    uint32_t     m_working = 0;         // PaintWork scopes open
    bool         m_wanted  = false;     // a feed has something to take
    ::std::unordered_map<ETCS::RID, PaintPicture> m_pictures;
    ::std::vector<Outlet*> m_outlets;
    ::std::set<PaintFollower> m_followers;      // see Close
    bool                      m_unasked = false;   // a step ended since they were
};

static inline PaintDesk& paint_desk() { static PaintDesk d; return d; }

inline PaintDesk::Outlet::Outlet()
{
    PaintDesk& desk = paint_desk();
    ::std::lock_guard<::std::mutex> g(desk.m_mu);
    for (const auto& entry : desk.m_pictures) restated.push_back(entry.first);
    desk.m_outlets.push_back(this);
}

inline PaintDesk::Outlet::~Outlet()
{
    PaintDesk& desk = paint_desk();
    ::std::lock_guard<::std::mutex> g(desk.m_mu);
    desk.m_outlets.erase(::std::find(desk.m_outlets.begin(), desk.m_outlets.end(), this));
}

// One step of a painter, seen whole or not at all (PaintDesk). It nests.
class PaintWork
{
public:
    PaintWork()  { paint_desk().Open(); }
    ~PaintWork() { paint_desk().Close(); }
    PaintWork(const PaintWork&)            = delete;
    PaintWork& operator=(const PaintWork&) = delete;
};

#endif // PAINTPROVIDER_SEAM_H__
