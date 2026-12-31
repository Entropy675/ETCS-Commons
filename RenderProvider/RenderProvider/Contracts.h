#ifndef RENDERPROVIDER_CONTRACTS_H__
#define RENDERPROVIDER_CONTRACTS_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <type_traits>
#include <utility>
#include <vector>

/*
 * THE TRANSFORMATIONS, AS THIS PROVIDER'S OWN TYPES.
 *
 * The ontology says what a node in a picture IS: a View (where it stands, its
 * lens, its subject), a Drawable (its children in painter's order, whether it
 * is shown), an Orderable, an Observable, a Lifecycle, a Device. It says
 * nothing about how an image is made -- "projection, hit tests, depth queries
 * and the drawing itself are transformations, and they belong to the provider
 * that reads the views" (ontology/Drawable.h).
 *
 * These are those transformations for this provider: pixels, surfaces,
 * drawing into a surface, 2D and 3D geometry, clipping, text. They are plain
 * classes (Raster, Pixels, Renderable, Presentable, Clippable, Resizable,
 * Surface, Drawable2D, Drawable3D, Camera, Glyphs), not ontology families:
 * no family is published for them and no interface pointer is registered, so
 * nothing outside this module can reach one. Another provider
 * reads a node here through the ontology, tells it what to do through its
 * verbs, and hands it data over a stream (RenderProvider.h).
 *
 * A layer is a View and an Orderable (Subject, Neighbourhood, Resident), and a
 * drawable's order and hidden flag are Orderable::Order and Drawable::Hidden,
 * so none of that is repeated here.
 */

// ── one of this provider's nodes, seen as one of its contracts ────────────
//
// The answer is exact and needs no RTTI: the node's tag names its leaf type,
// and this provider knows its own leaves (Contract_RenderProvider.h, where
// render_as is defined once they are all complete). Null for a node that is
// another provider's -- nothing outside this module is ever cast.
template <typename I> I* render_as(ETCS::Entity* e);
template <typename I> I* render_resolve(ETCS::RID rid);

template <typename I>
inline ETCS::Held<I> render_held(ETCS::RID rid);

// Any live entity by RID: this module's own lists first, then the loader's
// view of every module. For the few places that follow a node which may be
// another provider's (a window a surface is bound to).
inline ETCS::Entity* render_any_entity(ETCS::RID rid)
{
    if (rid == 0) return nullptr;
    if (ETCS::Entity* e = ETCS::etcs_resolve_rid_anywhere(&ETCS::EventNode::getInstance(), rid))
        return e;
    return ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), rid);
}

// ── another provider's node: verbs, and the ontology ─────────────────────
//
// What this provider asks of a node it did not make goes through that node's
// own verbs, by name, with the answer (if any) in the call's buffer; what it
// reads of one is what the ontology states. A window is the case that exists.

// "<SourceTag>.<action>" on `target`.
inline void render_call(ETCS::Entity* target, const char* action, ETCS::Buffer& io)
{
    if (!target) return;
    ETCS::Buffer name;
    name.write(target->getSourceTag().c_str());
    name.write(".");
    name.write(action);
    target->call(name, io);
}

// Is its skin open (ontology/Gate.h)? False for something with no skin.
inline bool render_gate_open(ETCS::Entity* e)
{
    void* g = e ? e->getInterfacePointer(ETCS::Buffer("Gate")) : nullptr;
    return g && static_cast<Gate_*>(g)->IsOpen();
}

// A box of pixels, its far edges outside it.
struct RasterBox
{
    int64_t x0, y0, x1, y1;
    bool empty() const { return x0 >= x1 || y0 >= y1; }
    bool holds(const RasterBox& o) const { return x0 <= o.x0 && y0 <= o.y0 && x1 >= o.x1 && y1 >= o.y1; }
    RasterBox with(const RasterBox& o) const
    {
        return RasterBox{ ::std::max(x0, o.x0), ::std::max(y0, o.y0),
                          ::std::min(x1, o.x1), ::std::min(y1, o.y1) };
    }
};

// ── Raster / Pixels / Renderable ──────────────────────────────────────────
//
// A raster has a size in pixels. Pixels_ is one whose bytes are in host
// memory (RGBA8, straight alpha); Renderable_ is one that lives on a device.
// A leaf is one or the other: both inherit Raster_ virtually, so claiming
// the two leaves PixelWidth with no unique final overrider.

class Raster_ : virtual public ETCS::Entity
{
public:
    virtual ~Raster_() = default;
    virtual uint32_t PixelWidth()  const = 0;
    virtual uint32_t PixelHeight() const = 0;
    bool RasterEmpty() const { return PixelWidth() == 0 || PixelHeight() == 0; }
};

class Pixels_ : virtual public Raster_
{
public:
    virtual ~Pixels_() = default;

    uint32_t PixelWidth()  const override { return m_pw; }
    uint32_t PixelHeight() const override { return m_ph; }

    void Allocate(uint32_t w, uint32_t h)
    {
        if (w == m_pw && h == m_ph && !m_pixels.empty()) return;
        m_pw = w;
        m_ph = h;
        m_pixels.assign(static_cast<size_t>(w) * h * 4, 0);
        etcs_mark_observed(this);
    }

    uint8_t*        PixelData()             { return m_pixels.empty() ? nullptr : m_pixels.data(); }
    const uint8_t*  PixelData()       const { return m_pixels.empty() ? nullptr : m_pixels.data(); }
    uint32_t        PixelStride()     const { return m_pw * 4; }
    size_t          PixelBytes()      const { return m_pixels.size(); }

    void ClearTo(float r, float g, float b, float a)
    {
        if (m_pixels.empty()) return;
        const uint8_t px[4] = { toByte(r), toByte(g), toByte(b), toByte(a) };
        for (size_t i = 0; i < m_pixels.size(); i += 4)
            ::std::memcpy(m_pixels.data() + i, px, 4);
        etcs_mark_observed(this);
    }

    void FillRect(int32_t x, int32_t y, uint32_t w, uint32_t h,
                   float r, float g, float b, float a)
    {
        if (m_pixels.empty() || a <= 0.0f) return;
        int32_t x0 = x < 0 ? 0 : x;
        int32_t y0 = y < 0 ? 0 : y;
        int64_t x1 = static_cast<int64_t>(x) + w;
        int64_t y1 = static_cast<int64_t>(y) + h;
        if (x1 > m_pw) x1 = m_pw;
        if (y1 > m_ph) y1 = m_ph;
        if (x0 >= x1 || y0 >= y1) return;
        const uint8_t sr = toByte(r), sg = toByte(g), sb = toByte(b), sa = toByte(a);
        for (int64_t py = y0; py < y1; ++py)
        {
            uint8_t* row = m_pixels.data() + (static_cast<size_t>(py) * PixelStride());
            for (int64_t px = x0; px < x1; ++px)
                blendPixel(row + px * 4, sr, sg, sb, sa);
        }
        etcs_mark_observed(this);
    }

    void FillDisc(int32_t cx, int32_t cy, uint32_t radius,
                  float r, float g, float b, float a)
    {
        if (m_pixels.empty() || a <= 0.0f || radius == 0) return;
        const int64_t rad = radius;
        const int64_t r2  = rad * rad;
        const uint8_t sr = toByte(r), sg = toByte(g), sb = toByte(b), sa = toByte(a);
        int64_t dy0 = -rad, dy1 = rad;
        if (cy + dy0 < 0)    dy0 = -cy;
        if (cy + dy1 > m_ph - 1) dy1 = static_cast<int64_t>(m_ph) - 1 - cy;
        for (int64_t dy = dy0; dy <= dy1; ++dy)
        {
            int64_t k = 0;
            while ((k + 1) * (k + 1) + dy * dy <= r2) ++k;
            int64_t x0 = cx - k, x1 = cx + k;
            if (x0 < 0) x0 = 0;
            if (x1 > static_cast<int64_t>(m_pw) - 1) x1 = static_cast<int64_t>(m_pw) - 1;
            if (x0 > x1) continue;
            uint8_t* row = m_pixels.data() + (static_cast<size_t>(cy + dy) * PixelStride());
            for (int64_t px = x0; px <= x1; ++px)
                blendPixel(row + px * 4, sr, sg, sb, sa);
        }
        etcs_mark_observed(this);
    }

    // Source-over, unscaled, clipped to this raster.
    void Composite(const Pixels_& src, int32_t x, int32_t y, float opacity)
    {
        if (m_pixels.empty() || src.m_pixels.empty() || opacity <= 0.0f) return;
        for (uint32_t sy = 0; sy < src.m_ph; ++sy)
        {
            int64_t dy = static_cast<int64_t>(y) + sy;
            if (dy < 0 || dy >= m_ph) continue;
            const uint8_t* srow = src.m_pixels.data() + (static_cast<size_t>(sy) * src.PixelStride());
            uint8_t*       drow = m_pixels.data()     + (static_cast<size_t>(dy) * PixelStride());
            for (uint32_t sx = 0; sx < src.m_pw; ++sx)
            {
                int64_t dx = static_cast<int64_t>(x) + sx;
                if (dx < 0 || dx >= m_pw) continue;
                const uint8_t* s = srow + sx * 4;
                uint8_t alpha = static_cast<uint8_t>(s[3] * (opacity > 1.0f ? 1.0f : opacity));
                if (alpha == 0) continue;
                blendPixel(drow + dx * 4, s[0], s[1], s[2], alpha);
            }
        }
        etcs_mark_observed(this);
    }

    // The w x h block at (x, y) BECOMES `rgba` (rows top to bottom, no blend).
    // What falls outside the raster is dropped.
    void Replace(int32_t x, int32_t y, uint32_t w, uint32_t h, const uint8_t* rgba)
    {
        if (m_pixels.empty() || !rgba || w == 0 || h == 0) return;
        const int64_t x0 = x < 0 ? 0 : x;
        const int64_t y0 = y < 0 ? 0 : y;
        const int64_t x1 = ::std::min<int64_t>(m_pw, static_cast<int64_t>(x) + w);
        const int64_t y1 = ::std::min<int64_t>(m_ph, static_cast<int64_t>(y) + h);
        if (x0 >= x1 || y0 >= y1) return;
        for (int64_t py = y0; py < y1; ++py)
            ::std::memcpy(m_pixels.data() + static_cast<size_t>(py) * PixelStride() + static_cast<size_t>(x0) * 4,
                          rgba + (static_cast<size_t>(py - y) * w + static_cast<size_t>(x0 - x)) * 4,
                          static_cast<size_t>(x1 - x0) * 4);
        etcs_mark_observed(this);
    }

    static uint8_t toByte(float v)
    {
        if (v <= 0.0f) return 0;
        if (v >= 1.0f) return 255;
        return static_cast<uint8_t>(v * 255.0f + 0.5f);
    }

    // Held by whoever writes this raster from a stream, and by the resize that
    // replaces its bytes: the two are on different threads.
    ::std::mutex& SizeLock() { return m_size_mu; }

    // Whoever holds the picture that is on this raster, for the resize to have
    // it drawn at the new size. Said and read under SizeLock.
    struct Painter
    {
        virtual ~Painter() = default;
        virtual void DrawAgain(Pixels_& node) = 0;
    };
    void PaintedBy(::std::weak_ptr<Painter> who) { m_painter = ::std::move(who); }

protected:
    ::std::vector<uint8_t> m_pixels;
    uint32_t             m_pw    = 0;
    uint32_t             m_ph    = 0;

    ::std::weak_ptr<Painter> m_painter;

private:
    ::std::mutex m_size_mu;

    static void blendPixel(uint8_t* d, uint8_t sr, uint8_t sg, uint8_t sb, uint8_t sa)
    {
        if (sa == 255) { d[0] = sr; d[1] = sg; d[2] = sb; d[3] = 255; return; }
        const uint32_t inv = 255u - sa;
        const uint32_t da  = d[3];
        const uint32_t oa  = sa + (da * inv) / 255u;
        if (oa == 0) { d[0] = d[1] = d[2] = d[3] = 0; return; }
        d[0] = static_cast<uint8_t>((sr * sa + d[0] * da * inv / 255u) / oa);
        d[1] = static_cast<uint8_t>((sg * sa + d[1] * da * inv / 255u) / oa);
        d[2] = static_cast<uint8_t>((sb * sa + d[2] * da * inv / 255u) / oa);
        d[3] = static_cast<uint8_t>(oa);
    }
};

// Every pixel of `box` becomes this one. `box` lies inside the raster; the
// caller marks it.
static inline void render_replace(Pixels_& dst, const RasterBox& box,
                                  uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    uint8_t* dp = dst.PixelData();
    if (!dp) return;
    const uint8_t px[4] = { r, g, b, a };
    for (int64_t y = box.y0; y < box.y1; ++y)
        for (int64_t x = box.x0; x < box.x1; ++x)
            ::std::memcpy(dp + static_cast<size_t>(y) * dst.PixelStride() + static_cast<size_t>(x) * 4, px, 4);
}

// FillRect, kept inside `in`.
static inline void render_fill_in(Pixels_& dst, const RasterBox& in,
                                  int32_t x, int32_t y, uint32_t w, uint32_t h,
                                  float r, float g, float b, float a)
{
    const RasterBox box = in.with(RasterBox{ x, y, static_cast<int64_t>(x) + w, static_cast<int64_t>(y) + h });
    if (box.empty()) return;
    dst.FillRect(static_cast<int32_t>(box.x0), static_cast<int32_t>(box.y0),
                 static_cast<uint32_t>(box.x1 - box.x0), static_cast<uint32_t>(box.y1 - box.y0), r, g, b, a);
}

// Nearest-neighbour scaled source-over of sw x sh RGBA8 at `sp` into the
// dw x dh box at (x, y) of `dst`, as much of it as is inside `in`. The caller
// marks `dst`.
static inline void render_composite_scaled(Pixels_& dst,
                                           const uint8_t* sp, uint32_t sw, uint32_t sh,
                                           int32_t x, int32_t y,
                                           uint32_t dw, uint32_t dh,
                                           float opacity, const RasterBox& in)
{
    if (sw == 0 || sh == 0 || dw == 0 || dh == 0 || opacity <= 0.0f) return;
    uint8_t* dp = dst.PixelData();
    if (!dp || !sp) return;
    const uint32_t dstride = dst.PixelStride();
    const uint32_t sstride = sw * 4;
    const float o = (opacity > 1.0f) ? 1.0f : opacity;
    const RasterBox at = in.with(RasterBox{ 0, 0, dst.PixelWidth(), dst.PixelHeight() })
                           .with(RasterBox{ x, y, static_cast<int64_t>(x) + dw, static_cast<int64_t>(y) + dh });
    if (at.empty()) return;
    const int64_t x0 = at.x0, y0 = at.y0, x1 = at.x1, y1 = at.y1;
    for (int64_t dy = y0; dy < y1; ++dy)
    {
        const int64_t sy = ((dy - y) * sh) / dh;
        if (sy < 0 || sy >= static_cast<int64_t>(sh)) continue;
        const uint8_t* srow = sp + static_cast<size_t>(sy) * sstride;
        uint8_t*       drow = dp + static_cast<size_t>(dy) * dstride;
        for (int64_t dx = x0; dx < x1; ++dx)
        {
            const int64_t sx = ((dx - x) * sw) / dw;
            if (sx < 0 || sx >= static_cast<int64_t>(sw)) continue;
            const uint8_t* s = srow + static_cast<size_t>(sx) * 4;
            const uint32_t sa = static_cast<uint32_t>(s[3] * o);
            if (sa == 0) continue;
            uint8_t* d = drow + static_cast<size_t>(dx) * 4;
            if (sa >= 255)
            {
                d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255;
                continue;
            }
            const uint32_t inv = 255u - sa;
            const uint32_t da  = d[3];
            const uint32_t oa  = sa + (da * inv) / 255u;
            if (oa == 0) { d[0] = d[1] = d[2] = d[3] = 0; continue; }
            d[0] = static_cast<uint8_t>((s[0] * sa + d[0] * da * inv / 255u) / oa);
            d[1] = static_cast<uint8_t>((s[1] * sa + d[1] * da * inv / 255u) / oa);
            d[2] = static_cast<uint8_t>((s[2] * sa + d[2] * da * inv / 255u) / oa);
            d[3] = static_cast<uint8_t>(oa);
        }
    }
}

static inline void render_composite_scaled(Pixels_& dst, const Pixels_& src,
                                           int32_t x, int32_t y, uint32_t dw, uint32_t dh, float opacity)
{
    render_composite_scaled(dst, src.PixelData(), src.PixelWidth(), src.PixelHeight(), x, y, dw, dh, opacity,
                            RasterBox{ 0, 0, dst.PixelWidth(), dst.PixelHeight() });
}

// The same, from a bare RGBA8 block and unscaled.
static inline void render_composite_raw(Pixels_& dst,
                                        const uint8_t* sp, uint32_t sw, uint32_t sh,
                                        int32_t x, int32_t y, float opacity)
{
    if (!sp || sw == 0 || sh == 0 || opacity <= 0.0f) return;
    uint8_t* dp = dst.PixelData();
    if (!dp) return;
    const uint32_t dstw = dst.PixelWidth();
    const uint32_t dsth = dst.PixelHeight();
    const uint32_t dstride = dst.PixelStride();
    const uint32_t sstride = sw * 4;
    const float o = (opacity > 1.0f) ? 1.0f : opacity;
    const int64_t x0 = std::max<int64_t>(0, x);
    const int64_t y0 = std::max<int64_t>(0, y);
    const int64_t x1 = std::min<int64_t>(dstw, static_cast<int64_t>(x) + sw);
    const int64_t y1 = std::min<int64_t>(dsth, static_cast<int64_t>(y) + sh);
    for (int64_t dy = y0; dy < y1; ++dy)
    {
        const uint8_t* srow = sp + static_cast<size_t>(dy - y) * sstride;
        uint8_t*       drow = dp + static_cast<size_t>(dy) * dstride;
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

static inline bool render_blit_is_scaled(const Pixels_& src, uint32_t w, uint32_t h)
{
    return (w != 0 && h != 0) && (w != src.PixelWidth() || h != src.PixelHeight());
}

// A raster that lives on a device. DeviceKey says which: two rasters with the
// same non-zero key can be sampled from one another without a read-back.
class Renderable_ : virtual public Raster_
{
public:
    virtual ~Renderable_() = default;
    virtual uint64_t DeviceKey() const = 0;
};

template <typename Derived>
class RenderableBase : public Renderable_
{
public:
    ETCS_DISPATCH_METHOD_CONST(uint64_t, DeviceKey);
    ETCS_DISPATCH_METHOD_CONST(uint32_t, PixelWidth);
    ETCS_DISPATCH_METHOD_CONST(uint32_t, PixelHeight);
};

// ── Presentable: has somewhere to present to ──────────────────────────────

class Presentable_ : virtual public ETCS::Entity
{
public:
    virtual ~Presentable_() = default;
    virtual void Present() = 0;
};

template <typename Derived>
class PresentableBase : public Presentable_
{
public:
    ETCS_DISPATCH_METHOD(void, Present);
};

// ── Clippable: a scissor stack ────────────────────────────────────────────
//
// The arithmetic is here; applying a rectangle is the leaf's (SetScissor).

class Clippable_ : virtual public ETCS::Entity
{
public:
    virtual ~Clippable_() = default;

    virtual void SetScissor(int32_t x, int32_t y, uint32_t w, uint32_t h) = 0;

    void PushClip(int32_t x, int32_t y, uint32_t w, uint32_t h)
    {
        ClipRect next{x, y, w, h};
        if (!m_clipStack.empty()) next = intersect(m_clipStack.back(), next);
        m_clipStack.push_back(next);
        SetScissor(next.x, next.y, next.w, next.h);
    }

    void PopClip()
    {
        if (m_clipStack.empty()) return;
        m_clipStack.pop_back();
        if (m_clipStack.empty()) { ClearClip(); return; }
        const ClipRect& top = m_clipStack.back();
        SetScissor(top.x, top.y, top.w, top.h);
    }

    virtual void ClearClip() { SetScissor(0, 0, UINT32_MAX, UINT32_MAX); }

    bool HasClip() const { return !m_clipStack.empty(); }

    void CurrentClip(int32_t& x, int32_t& y, uint32_t& w, uint32_t& h) const
    {
        if (m_clipStack.empty()) { x = 0; y = 0; w = UINT32_MAX; h = UINT32_MAX; return; }
        const ClipRect& top = m_clipStack.back();
        x = top.x; y = top.y; w = top.w; h = top.h;
    }

protected:
    struct ClipRect { int32_t x; int32_t y; uint32_t w; uint32_t h; };

    static ClipRect intersect(const ClipRect& a, const ClipRect& b)
    {
        const int64_t ax0 = a.x, ay0 = a.y;
        const int64_t ax1 = ax0 + static_cast<int64_t>(a.w), ay1 = ay0 + static_cast<int64_t>(a.h);
        const int64_t bx0 = b.x, by0 = b.y;
        const int64_t bx1 = bx0 + static_cast<int64_t>(b.w), by1 = by0 + static_cast<int64_t>(b.h);
        const int64_t x0 = ::std::max(ax0, bx0), y0 = ::std::max(ay0, by0);
        const int64_t x1 = ::std::min(ax1, bx1), y1 = ::std::min(ay1, by1);
        if (x1 <= x0 || y1 <= y0)
            return ClipRect{ static_cast<int32_t>(x0), static_cast<int32_t>(y0), 0, 0 };
        return ClipRect{ static_cast<int32_t>(x0), static_cast<int32_t>(y0),
                         static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(y1 - y0) };
    }

    ::std::vector<ClipRect> m_clipStack;
};

template <typename Derived>
class ClippableBase : public Clippable_
{
public:
    ETCS_DISPATCH_METHOD(void, SetScissor, (int32_t, x), (int32_t, y),
                                            (uint32_t, w), (uint32_t, h));
};

// ── Resizable: a size, and following someone else's ───────────────────────

struct WindowSize
{
    uint32_t width;
    uint32_t height;

    float aspectRatio() const
    {
        if (height == 0) return 1.0f;
        return static_cast<float>(width) / static_cast<float>(height);
    }
};

class Resizable_;

// The size of whatever `e` is: one of this provider's nodes answers GetSize,
// and anything else is read as the ontology states it -- a View's lens
// (a window is one). False when it is neither.
inline bool render_size_of(ETCS::Entity* e, WindowSize& out);

class Resizable_ : virtual public ETCS::Entity
{
public:
    virtual ~Resizable_() = default;

    virtual WindowSize GetSize() = 0;

    // BE this size. False is "I have a size but it is not mine to set", the
    // honest answer for anything that has not opted in.
    virtual bool ResizeTo(WindowSize) { return false; }

    /*
     * Track `source`: when its size moves, so does this.
     *
     * The edge is an Observe on the source and nothing more. A resize is not
     * a message: the size is already state on the source, so the only thing
     * worth sending is that it moved, one bit per observer, and whoever asks
     * reads the size as it is then. The follower asks on its own tick
     * (PollResize), which is what keeps a swapchain rebuild on the frame
     * thread. The source is named by RID because the follower can outlive it,
     * and it may be another provider's (the window a surface is bound to).
     */
    void FollowResize(ETCS::Entity* source)
    {
        if (!source || source->getRID() == getRID()) return;
        if (ETCS::IWireObservable* o = etcs_observable_of(source))
            o->Observe(getRID());
        m_resizeSource = source->getRID();
        m_followed     = WindowSize{0, 0};
    }

    /*
     * Has my source moved, and if so become its size. True when it acted.
     *
     * A new observer starts dirty, so the first poll after FollowResize
     * always reads. The size is compared as well as the bit, because the bit
     * is the source's whole value surface: a window that was only dragged
     * marks too, and that must not rebuild anything.
     */
    bool PollResize()
    {
        if (!m_resizeSource) return false;
        ETCS::Entity* src = render_any_entity(m_resizeSource);
        ETCS::LifetimeHold hold(src);
        if (!src || !hold) { m_resizeSource = 0; return false; }   // source gone: stop asking
        ETCS::IWireObservable* o = etcs_observable_of(src);
        if (o && !o->TakeObserved(getRID())) return false;
        WindowSize s{0, 0};
        if (!render_size_of(src, s)) return false;
        if (s.width == m_followed.width && s.height == m_followed.height) return false;
        m_followed = s;
        return ResizeTo(s);
    }

protected:
    // Record the new size and say so.
    void notifyResize(WindowSize newSize)
    {
        m_size = newSize;
        etcs_mark_observed(this);
    }

    WindowSize m_size = {};

private:
    ETCS::RID  m_resizeSource = 0;
    WindowSize m_followed     = {};
};

// ── Surface: something that can be drawn into ─────────────────────────────

class Surface_ : virtual public ETCS::Entity
{
public:
    virtual ~Surface_() = default;

    virtual void Clear(float r, float g, float b, float a) = 0;

    virtual void DrawRect(int32_t x, int32_t y, uint32_t w, uint32_t h,
                           float r, float g, float b, float a) = 0;

    // w and h of zero mean the source's own size.
    virtual void Blit(Surface_* source, int32_t x, int32_t y,
                       uint32_t w, uint32_t h, float opacity) = 0;
};

/*
 * Every surface has a size that can follow another's, so this is where a leaf
 * picks up Resizable. It tells its watchers when its picture changes too, but
 * Observable is not claimed here: a surface that is a View (an
 * ImageSurface, every drawable) is Observable through ViewBase, and one place
 * in a lineage claims it. A surface that is not a view claims ObservableBase
 * itself (the two window surfaces).
 */
template <typename Derived>
class SurfaceBase : public Surface_, public Resizable_
{
public:
    ETCS_DISPATCH_METHOD(WindowSize, GetSize);
    ETCS_DISPATCH_METHOD(void, Clear,    (float, r), (float, g), (float, b), (float, a));
    ETCS_DISPATCH_METHOD(void, DrawRect, (int32_t, x), (int32_t, y), (uint32_t, w), (uint32_t, h),
                                          (float, r), (float, g), (float, b), (float, a));
    ETCS_DISPATCH_METHOD(void, Blit,     (Surface_*, source), (int32_t, x), (int32_t, y),
                                          (uint32_t, w), (uint32_t, h), (float, opacity));
};

// ── Drawn: a node this provider knows how to draw ─────────────────────────
//
// The drawing half of what the ontology calls a Drawable. Which children a
// node has, in what order, and whether each is shown is the ontology's
// (Drawable_::collectDrawableChildren, Hidden); realising one onto a surface
// is this.

class Drawn_ : virtual public ETCS::Entity
{
public:
    virtual ~Drawn_() = default;

    // Realise this node, and whatever is nested in it, onto `dst`.
    virtual void DrawInto(Surface_* dst) = 0;

    // Does this node change with no write to mark it (a counter, a body in
    // motion)? A compositor above it then cannot skip its recompose.
    virtual bool Animating() { return false; }

    bool anyChildAnimating()
    {
        ::std::vector<Drawable_::ChildRef> ordered;
        if (!orderedChildren(ordered)) return false;
        for (const Drawable_::ChildRef& c : ordered)
            if (Drawn_* child = render_as<Drawn_>(getTypedChild(c.tag, c.rid)))
                if (child->Animating()) return true;
        return false;
    }

protected:
    // This node's drawable children in painter's order, as the ontology
    // states them. False when this node is not a Drawable.
    bool orderedChildren(::std::vector<Drawable_::ChildRef>& out) const
    {
        void* d = getInterfacePointer(ETCS::Buffer("Drawable"));
        if (!d) return false;
        static_cast<Drawable_*>(d)->collectDrawableChildren(out);
        return true;
    }

    // Children are named by RID and resolved at the point of use, never held
    // across the walk: a subtree can be reclaimed while this is partway
    // through it. A child that is not one of this provider's is skipped.
    void drawChildren(Surface_* dst)
    {
        if (!dst) return;
        ::std::vector<Drawable_::ChildRef> ordered;
        if (!orderedChildren(ordered)) return;
        for (const Drawable_::ChildRef& c : ordered)
            if (Drawn_* child = render_as<Drawn_>(getTypedChild(c.tag, c.rid)))
                child->DrawInto(dst);
    }
};

// ── Drawable2D: flat geometry ─────────────────────────────────────────────

struct Point2D
{
    int32_t x;
    int32_t y;
};

struct Rect2D
{
    int32_t  x;
    int32_t  y;
    uint32_t w;
    uint32_t h;
};

struct Pick2D
{
    class Drawable2D_* node = nullptr;
    Point2D            local{ 0, 0 };
    explicit operator bool() const { return node != nullptr; }
};

class Drawable2D_ : virtual public ETCS::Entity
{
public:
    virtual ~Drawable2D_() = default;

    // In the PARENT's space.
    virtual Rect2D Bounds() = 0;

    // In this node's OWN space.
    virtual bool ContainsLocal(int32_t x, int32_t y) = 0;

    virtual bool MoveTo(Point2D) { return false; }

    virtual Point2D ToParent(Point2D local)
    {
        const Rect2D b = Bounds();
        return Point2D{ local.x + b.x, local.y + b.y };
    }

    virtual Point2D ToLocal(Point2D parent)
    {
        const Rect2D b = Bounds();
        return Point2D{ parent.x - b.x, parent.y - b.y };
    }

    bool ContainsParent(Point2D parent)
    {
        const Point2D local = ToLocal(parent);
        return ContainsLocal(local.x, local.y);
    }

    Drawable2D_* Pick(Point2D local) { return PickAt(local).node; }

    // The deepest shown node under `local`, with the point already in that
    // node's own space. Walks the same ordered list the draw does, backwards,
    // so what is hit is what is seen.
    Pick2D PickAt(Point2D local)
    {
        if (!ContainsLocal(local.x, local.y)) return {};

        void* as_drawable = getInterfacePointer(ETCS::Buffer("Drawable"));
        if (!as_drawable) return Pick2D{ this, local };
        Drawable_* me = static_cast<Drawable_*>(as_drawable);
        if (me->Hidden()) return {};

        ::std::vector<Drawable_::ChildRef> ordered;
        me->collectDrawableChildren(ordered);
        for (size_t i = ordered.size(); i-- > 0; )
        {
            Drawable_* child = me->resolveChild(ordered[i]);
            if (!child || child->Hidden()) continue;
            Drawable2D_* d = render_as<Drawable2D_>(child);
            if (!d) continue;
            if (Pick2D hit = d->PickAt(d->ToLocal(local))) return hit;
        }
        return Pick2D{ this, local };
    }
};

/*
 * A flat node of this provider: the ontology's Drawable (and through it View,
 * Orderable and Causal), a surface, and the 2D geometry above.
 *
 * A leaf owes operator< (Orderable), DrawIntoConcrete, BoundsConcrete,
 * ContainsLocalConcrete and the surface verbs. It calls stateGeometry()
 * wherever its bounds change, so the View says where it stands and how big it
 * is for anyone reading it through the ontology.
 */
template <typename Derived>
class Drawable2DBase : public DrawableBase<Derived>, public SurfaceBase<Derived>,
                       public Drawn_, public Drawable2D_
{
public:
    virtual void DrawIntoConcrete(Surface_* dst) = 0;

    // A hidden node draws nothing, and its children go with it.
    void DrawInto(Surface_* dst) override
    {
        if (this->Hidden()) return;
        static_cast<Derived*>(this)->DrawIntoConcrete(dst);
    }

    ETCS_DISPATCH_METHOD(Rect2D, Bounds);
    ETCS_DISPATCH_METHOD(bool,   ContainsLocal, (int32_t, x), (int32_t, y));

protected:
    // Pose row 0 is the place in the parent, the flat lens is the size.
    // Restated only when it moved, so a watcher's bit means it did.
    void stateGeometry()
    {
        const Rect2D b = static_cast<Derived*>(this)->BoundsConcrete();
        const OrderVector& at = this->Pose();
        if (at.x != Fixed::FromInt(b.x) || at.y != Fixed::FromInt(b.y))
        {
            OrderVector pose = at;
            pose.x = Fixed::FromInt(b.x);
            pose.y = Fixed::FromInt(b.y);
            this->SetPose(pose);
        }
        ViewLens lens = this->Lens();
        if (lens.width != b.w || lens.height != b.h)
        {
            lens.width  = b.w;
            lens.height = b.h;
            this->SetLens(lens);
        }
    }
};

// ── Drawable3D: deep geometry ─────────────────────────────────────────────

class Camera_;

struct Point3D
{
    float x;
    float y;
    float z;
};

struct Box3D
{
    Point3D min;
    Point3D max;
};

struct DepthSpan
{
    float nearest;
    float furthest;
};

class Drawable3D_ : virtual public ETCS::Entity
{
public:
    virtual ~Drawable3D_() = default;

    virtual Box3D Bounds3D() = 0;
    virtual bool ContainsLocal3D(Point3D p) = 0;
    virtual DepthSpan DepthFor(Camera_* camera) = 0;
    virtual float DepthAt(Camera_* camera, int32_t x, int32_t y) = 0;

    // Project this node and its subtree through the camera onto `canvas`, over
    // what is there. False when nothing could be.
    virtual bool Project(Camera_* camera, Surface_* canvas) = 0;
};

template <typename Derived>
class Drawable3DBase : public DrawableBase<Derived>, public SurfaceBase<Derived>,
                       public Drawn_, public Drawable3D_
{
public:
    virtual void DrawIntoConcrete(Surface_* dst) = 0;

    void DrawInto(Surface_* dst) override
    {
        if (this->Hidden()) return;
        static_cast<Derived*>(this)->DrawIntoConcrete(dst);
    }

    ETCS_DISPATCH_METHOD(Box3D,        Bounds3D);
    ETCS_DISPATCH_METHOD(bool,         ContainsLocal3D, (Point3D, p));
    ETCS_DISPATCH_METHOD(DepthSpan,    DepthFor,        (Camera_*, camera));
    ETCS_DISPATCH_METHOD(float,        DepthAt,         (Camera_*, camera), (int32_t, x), (int32_t, y));
    ETCS_DISPATCH_METHOD(bool,         Project,         (Camera_*, camera), (Surface_*, canvas));
};

// ── Camera: a view that projects a scene onto a canvas ────────────────────
//
// What it is a view OF (the scene), whether it projects through a device,
// and which device are the ontology's: View::Subject, DeviceProjection and
// DeviceSource. Its lens's extent is that of the canvas it last projected onto.
// It owns no pixels and has no place in a 2D tree. What is here is how this
// provider looks: the frustum, and the sky it clears to.

struct ViewFrustum
{
    Point3D position;
    Point3D look_at;
    Point3D up;
    float fov_y_radians;
    float near_plane;
    float far_plane;
};

class Camera_ : virtual public ETCS::Entity
{
public:
    virtual ~Camera_() = default;

    virtual void SetView(ViewFrustum view) = 0;
    virtual ViewFrustum GetView() = 0;

    virtual void SetScene(ETCS::RID scene) = 0;
    virtual ETCS::RID GetScene() = 0;

    // Clear `canvas` to the sky and project the scene onto it. False, with the
    // canvas untouched, when there is nothing to project.
    virtual bool Render(Surface_* canvas) = 0;
    // Is what it views still moving?
    virtual bool Moving() = 0;
    // Four floats: red, green, blue, alpha.
    virtual const float* Sky() = 0;
};

template <typename Derived>
class CameraBase : public ViewBase<Derived>, public Camera_
{
public:
    ETCS_DISPATCH_METHOD(void,        SetView,  (ViewFrustum, view));
    ETCS_DISPATCH_METHOD(ViewFrustum, GetView);
    ETCS_DISPATCH_METHOD(void,        SetScene, (ETCS::RID, scene));
    ETCS_DISPATCH_METHOD(ETCS::RID,   GetScene);
    ETCS_DISPATCH_METHOD(bool,        Render,   (Surface_*, canvas));
    ETCS_DISPATCH_METHOD(bool,        Moving);
    ETCS_DISPATCH_METHOD(const float*, Sky);
};

// ── Glyphs: text ──────────────────────────────────────────────────────────

struct TextExtent
{
    uint32_t width;
    uint32_t height;
    uint32_t baseline;
};

class Glyphs_ : virtual public ETCS::Entity
{
public:
    virtual ~Glyphs_() = default;

    virtual TextExtent MeasureText(const char* text, uint32_t font, uint32_t size_px) = 0;

    // Onto `target`, one of this provider's surfaces, named by RID.
    virtual TextExtent RasterizeText(ETCS::RID target, const char* text,
                                     uint32_t font, uint32_t size_px,
                                     int32_t x, int32_t y,
                                     float r, float g, float b, float a) = 0;
};

template <typename Derived>
class GlyphsBase : public Glyphs_
{
public:
    ETCS_DISPATCH_METHOD(TextExtent, MeasureText,
                         (const char*, text), (uint32_t, font), (uint32_t, size_px));
    ETCS_DISPATCH_METHOD(TextExtent, RasterizeText,
                         (ETCS::RID, target), (const char*, text),
                         (uint32_t, font), (uint32_t, size_px),
                         (int32_t, x), (int32_t, y),
                         (float, r), (float, g), (float, b), (float, a));
};

// ── a window's input streams, as this provider reads them ─────────────────
//
// Eight bytes a slot. The stream is the contract: the producer is another
// provider and declares the same layout for itself (its ProduceEvents and
// ProducePointer write it), and neither includes the other.
//
//   key      the key for a key event, the button for a button event, else 0
//   action   one of the INPUT_* values
//   buttons  which buttons are down, bit (1 << button); INPUT_BUTTONS_STATED
//            says the platform reported them
//   x, y     the pointer in the window's content area, in pixels; for
//            INPUT_SCROLL the scroll offset
struct InputEvent
{
    uint16_t key;
    uint8_t  action;
    uint8_t  buttons;
    int16_t  x;
    int16_t  y;
};

static constexpr uint8_t INPUT_UP          = 0;
static constexpr uint8_t INPUT_DOWN        = 1;
static constexpr uint8_t INPUT_MOTION      = 2;
static constexpr uint8_t INPUT_BUTTON_DOWN = 3;
static constexpr uint8_t INPUT_BUTTON_UP   = 4;
static constexpr uint8_t INPUT_SCROLL      = 5;

static constexpr uint8_t INPUT_BUTTONS_STATED = 0x80;
static constexpr uint8_t INPUT_BUTTONS_MASK   = 0x7F;

// How many keys a key event can name.
#define NUM_KEYS 1024

// ── the lookups, once Resizable_ is complete ──────────────────────────────

inline bool render_size_of(ETCS::Entity* e, WindowSize& out)
{
    if (!e) return false;
    if (Resizable_* r = render_as<Resizable_>(e)) { out = r->GetSize(); return true; }
    if (void* v = e->getInterfacePointer(ETCS::Buffer("View")))
    {
        const ViewLens& lens = static_cast<View_*>(v)->Lens();
        out = WindowSize{ lens.width, lens.height };
        return true;
    }
    return false;
}

#endif // RENDERPROVIDER_CONTRACTS_H__
