#ifndef RENDERPROVIDER_SCENETAKER_H__
#define RENDERPROVIDER_SCENETAKER_H__

#include "Contracts.h"

#include <cstdint>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <vector>

/*
 * A PROJECTION THE DEVICE DRAWS. Where a camera reaches a device and the
 * surface under it can draw a scene, the scene is not rasterised: it is said,
 * as the eye, the lens and one row a node, and the surface hands that to its
 * device (OS/WebGpu.h).
 *
 * The rows are what the host raster starts from (Scene3D's Node), so the
 * device does the same sums on the same numbers: the same shade a triangle,
 * the same falling-off of a glow, the same triangles left out.
 */
struct SceneNode
{
    float pos[3];
    float share;      // how much it glows or smokes
    float half[3];
    float soft;       // 0 a solid, 1 a glow, 2 smoke
    float turn[4];    // x y z w
    float color[4];
};
static_assert(sizeof(SceneNode) == 64, "read by the device as four vec4f");

struct SceneView
{
    float eye[3], near_p;
    float fwd[3], far_p;
    float right[3], pad0;   // over tan(fov / 2) * aspect
    float up[3], pad1;      // over tan(fov / 2)
    float clear[4];
};

struct DeviceScene
{
    SceneView view{};
    uint32_t w = 0, h = 0;
    ::std::vector<SceneNode> nodes;    // the solids, then the soft ones, farthest first
    ::std::vector<ETCS::RID> meshes;   // a node's Mesh, 0 its box
};

// The canvas's half: where a projection onto it is said, or null while it is
// drawn on the host.
class SceneSink
{
public:
    virtual ~SceneSink() = default;
    virtual DeviceScene* Recording() = 0;
};

/*
 * A FLAT PROJECTION THE DEVICE DRAWS. The same handing-over for a view with no
 * depth: what it shows is pictures and plain rectangles, in painter's order.
 * The view says them; the canvas under it holds them, and its pixels.
 */
struct FlatShape                  // one quad, read by the device as one instance
{
    int32_t  x, y, w, h;          // on the canvas
    int32_t  sx, sy;              // of the picture, the pixel at (x, y)
    int32_t  picture;             // its number, or 0 for the colour
    uint8_t  rgba[4];
    float    opacity;
};
static_assert(sizeof(FlatShape) == 36, "read by the device as vertex attributes");

// A changed part of a picture: where it goes, and where its bytes are staged.
struct FlatUpload { int32_t picture, pw, ph, x, y, w, h, at; };

/*
 * One canvas's flat frame, and a copy of what the device holds of each picture:
 * only the tiles that differ from it are sent. The canvas's frame thread only.
 */
class FlatScene
{
public:
    static constexpr uint32_t TILE = 64;

    void Begin(uint32_t w, uint32_t h)
    {
        // Uploads that never left mean the device's copies are not these.
        if (!uploads.empty()) Forget();
        m_w = w; m_h = h; ++m_frame;
        shapes.clear(); uploads.clear(); staged.clear();
    }

    // The device has this frame's uploads and let go of what was gone.
    void Sent() { uploads.clear(); staged.clear(); gone.clear(); }

    // The canvas becomes this: what was said before it is covered.
    void Clear() { shapes.clear(); }

    // `box` in the colour, over what is there. A box that carries on the one
    // before it (a polygon's spans) grows it.
    void Rect(const RasterBox& box, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
    {
        const RasterBox at = box.with(RasterBox{ 0, 0, m_w, m_h });
        if (at.empty() || a == 0) return;
        FlatShape s{ static_cast<int32_t>(at.x0), static_cast<int32_t>(at.y0), static_cast<int32_t>(at.x1 - at.x0),
                     static_cast<int32_t>(at.y1 - at.y0), 0, 0, 0, { r, g, b, a }, 1.0f };
        if (!shapes.empty())
        {
            FlatShape& last = shapes.back();
            if (last.picture == 0 && ::std::memcmp(last.rgba, s.rgba, 4) == 0
                && last.x == s.x && last.w == s.w && last.y + last.h == s.y) { last.h += s.h; return; }
        }
        shapes.push_back(s);
    }

    // The pw x ph pixels of `key` with their top left at (x, y), inside `in`.
    // `version` names these bytes; 0 is "compare them every time".
    void Picture(uint64_t key, const uint8_t* rgba, uint32_t pw, uint32_t ph, uint64_t version,
                 int32_t x, int32_t y, float opacity, const RasterBox& in)
    {
        if (!rgba || pw == 0 || ph == 0 || opacity <= 0.0f) return;
        const RasterBox at = in.with(RasterBox{ 0, 0, m_w, m_h })
                               .with(RasterBox{ x, y, static_cast<int64_t>(x) + pw, static_cast<int64_t>(y) + ph });
        if (at.empty()) return;
        Held& held = m_held[key];
        if (held.number == 0) held.number = m_next++;
        held.seen = m_frame;
        if (held.w != pw || held.h != ph)
        {
            held.w = pw; held.h = ph;
            held.px.assign(rgba, rgba + static_cast<size_t>(pw) * ph * 4);
            send(held, 0, 0, pw, ph);
        }
        else if (version == 0 || version != held.version) differences(held, rgba);
        held.version = version;
        shapes.push_back(FlatShape{ static_cast<int32_t>(at.x0), static_cast<int32_t>(at.y0),
            static_cast<int32_t>(at.x1 - at.x0), static_cast<int32_t>(at.y1 - at.y0),
            static_cast<int32_t>(at.x0 - x), static_cast<int32_t>(at.y0 - y),
            held.number, { 255, 255, 255, 255 }, opacity > 1.0f ? 1.0f : opacity });
    }

    // Pictures nothing showed this frame and whose node is gone leave the device.
    template <typename Lives>
    void Sweep(Lives lives)
    {
        for (auto it = m_held.begin(); it != m_held.end();)
        {
            if (it->second.seen == m_frame || lives(it->first)) { ++it; continue; }
            gone.push_back(it->second.number);
            it = m_held.erase(it);
        }
    }

    // The device holds nothing (it is another one, or a frame did not arrive):
    // the next frame sends every picture again.
    void Forget()
    {
        for (const auto& entry : m_held) gone.push_back(entry.second.number);
        m_held.clear();
    }

    uint32_t width()  const { return m_w; }
    uint32_t height() const { return m_h; }

    ::std::vector<FlatShape>  shapes;
    ::std::vector<FlatUpload> uploads;
    ::std::vector<uint8_t>    staged;     // the uploads' bytes, rows packed tight
    ::std::vector<int32_t>    gone;       // pictures the device can let go

private:
    struct Held { int32_t number = 0; uint32_t w = 0, h = 0; uint64_t version = 0, seen = 0; ::std::vector<uint8_t> px; };

    void send(const Held& held, uint32_t x, uint32_t y, uint32_t w, uint32_t h)
    {
        const size_t at = staged.size(), row = static_cast<size_t>(w) * 4;
        staged.resize(at + row * h);
        for (uint32_t i = 0; i < h; ++i)
            ::std::memcpy(staged.data() + at + i * row, held.px.data() + (static_cast<size_t>(y + i) * held.w + x) * 4, row);
        uploads.push_back(FlatUpload{ held.number, static_cast<int32_t>(held.w), static_cast<int32_t>(held.h),
            static_cast<int32_t>(x), static_cast<int32_t>(y), static_cast<int32_t>(w), static_cast<int32_t>(h),
            static_cast<int32_t>(at) });
    }

    // Tile by tile, a run of changed ones in a row sent as one.
    void differences(Held& held, const uint8_t* now)
    {
        const size_t stride = static_cast<size_t>(held.w) * 4;
        for (uint32_t ty = 0; ty < held.h; ty += TILE)
        {
            const uint32_t th = held.h - ty < TILE ? held.h - ty : TILE;
            uint32_t from = 0;
            bool open = false;
            for (uint32_t tx = 0; tx < held.w; tx += TILE)
            {
                const uint32_t tw = held.w - tx < TILE ? held.w - tx : TILE;
                bool differs = false;
                for (uint32_t y = ty; y < ty + th; ++y)
                {
                    const size_t at = y * stride + static_cast<size_t>(tx) * 4;
                    if (!differs && ::std::memcmp(held.px.data() + at, now + at, static_cast<size_t>(tw) * 4) == 0) continue;
                    differs = true;
                    ::std::memcpy(held.px.data() + at, now + at, static_cast<size_t>(tw) * 4);
                }
                if (differs && !open) { open = true; from = tx; }
                if (!differs && open) { open = false; send(held, from, ty, tx - from, th); }
            }
            if (open) send(held, from, ty, held.w - from, th);
        }
    }

    ::std::unordered_map<uint64_t, Held> m_held;
    int32_t  m_next = 1;
    uint32_t m_w = 0, m_h = 0;
    uint64_t m_frame = 0;
};

// The view's half: where a flat projection is said, on the thread that is
// saying it, and null otherwise (FlatScene).
class FlatSink
{
public:
    virtual ~FlatSink() = default;
    virtual FlatScene* Saying() = 0;
};

// `dst`'s bytes, unless it is saying a flat frame: then only its verbs reach it.
inline Pixels_* render_host_pixels(Surface_* dst)
{
    FlatSink* sink = render_as<FlatSink>(dst);
    return sink && sink->Saying() ? nullptr : render_as<Pixels_>(dst);
}

// The surface's half. A camera's canvas asks at every draw, because a device
// comes and goes by itself, and it draws on the host whenever the answer is no.
class SceneTaker
{
public:
    virtual ~SceneTaker() = default;
    // Will this frame's scene be drawn by the device behind `instance`?
    virtual bool TakesScene(ETCS::RID instance) = 0;
    // The scene, at (x, y), under `over`: what the canvas's children drew,
    // clear where the scene shows.
    virtual void TakeScene(::std::shared_ptr<const DeviceScene> scene, const Pixels_& over, int32_t x, int32_t y) = 0;
    // A flat view's frame: what to say it into, or null to compose it on the host.
    virtual FlatScene* TakesFlat(ETCS::RID instance) = 0;
};

#endif // RENDERPROVIDER_SCENETAKER_H__
