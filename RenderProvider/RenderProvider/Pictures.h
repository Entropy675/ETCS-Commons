#ifndef RENDERPROVIDER_PICTURES_H__
#define RENDERPROVIDER_PICTURES_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include "Contracts.h"
#include "TextLabel.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

/*
 * PICTURES OFF A STREAM.
 *
 * Another provider owns images (a paint layer is one) and says what a node of
 * this provider shows of them: a list of draws, in order. The stacking, the
 * scaling, the text and the outline are done here, and the node's raster is
 * the only copy of the result.
 *
 * What arrives, each a head slot and then its bytes (CompositeDrawable2D::
 * ConsumePixels reads them):
 *
 *   Image     a rectangle of an image, with the image's whole size; an empty
 *             rectangle is the image at that size, clear
 *   Picture   what a node shows: its draws, then their text
 *   Drop      an image no picture uses any more
 *   Show      what came since the last one belongs together: draw it now
 *
 * The stream is the contract. The sender declares the same layout for itself.
 */

static constexpr uint32_t RENDER_PICTURE_MAGIC = 0x31434950u;   // "PIC1"
static constexpr uint32_t RENDER_PICTURE_SIDE  = 16384;         // widest image taken

enum class RenderPictureKind : uint32_t { Image = 1, Picture = 2, Drop = 3, Show = 4 };

struct RenderPictureHead
{
    uint32_t magic;
    uint32_t kind;
    uint64_t id;            // whose image, or the node a picture is for
    uint32_t bytes;         // what follows
    uint32_t channels;      // an image's: 4 is RGBA8 (straight alpha), 1 a mask
    uint32_t w, h;          // an image's whole size
    int32_t  x, y;          // the rectangle of it that follows
    uint32_t rw, rh;
    uint32_t draws;         // a picture's: how many come before the text
    uint32_t part;          // which of the owner's images
};

enum class RenderDraw : uint32_t
{
    Fill    = 1,   // the whole node becomes rgba
    Rect    = 2,   // rgba over x, y, w, h
    Image   = 3,   // the image at x, y, `zoom` times its size, at `opacity`
    Thumb   = 4,   // the image fitted into x, y, w, h over a checker
    Outline = 5,   // the edge of a mask that sits at at_x, at_y of a picture
                   // whose origin is x, y and whose scale is `zoom`
    Text    = 6,   // rgba, `size` pixels high, `zoom` times that, top left at x, y
};

struct RenderPictureDraw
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

// What one stream has brought: the images, and what each node shows of them.
// It lives as long as the edge. A sender starts every edge from nothing. The
// edge's thread takes what comes; a node that has another size is drawn again on
// the thread that composes it.
class StreamedPictures : public Pixels_::Painter, public std::enable_shared_from_this<StreamedPictures>
{
public:
    void DrawAgain(Pixels_& node) override
    {
        std::lock_guard<std::mutex> g(m_mu);
        const auto it = m_pictures.find(node.getRID());
        if (it == m_pictures.end()) return;
        drawOnto(node, it->second);
        it->second.stale.clear();
    }

    // One message. False when the bytes are not what the head says.
    bool Take(const RenderPictureHead& head, const std::vector<uint8_t>& bytes)
    {
        std::lock_guard<std::mutex> g(m_mu);
        switch (static_cast<RenderPictureKind>(head.kind))
        {
        case RenderPictureKind::Image:   return takeImage(head, bytes);
        case RenderPictureKind::Picture: return takePicture(head, bytes);
        case RenderPictureKind::Drop:    dropImage(ImageId(head.id, head.part)); return true;
        case RenderPictureKind::Show:    show(); return true;
        }
        return false;
    }

private:
    using ImageId = std::pair<uint64_t, uint32_t>;      // the owner, and which of its images

    struct Image
    {
        uint32_t w = 0, h = 0, channels = 0;
        // From calloc: memory of a part nobody draws on is never touched, and
        // most of a layer is that.
        std::unique_ptr<uint8_t, void (*)(void*)> bytes{ nullptr, std::free };
    };

    struct Draw
    {
        RenderPictureDraw at;       // its text place zeroed: the text is here
        std::string       text;
        bool operator==(const Draw& o) const
        { return std::memcmp(&at, &o.at, sizeof(at)) == 0 && text == o.text; }
    };

    struct Picture
    {
        std::vector<Draw>      draws;
        std::vector<RasterBox> stale;       // what to draw again, in the node's pixels
        uint32_t w = 0, h = 0;              // the node's size when it was last drawn
    };

    bool takeImage(const RenderPictureHead& head, const std::vector<uint8_t>& bytes)
    {
        if (head.w == 0 || head.h == 0 || head.w > RENDER_PICTURE_SIDE || head.h > RENDER_PICTURE_SIDE
            || (head.channels != 1 && head.channels != 4)
            || head.x < 0 || head.y < 0
            || static_cast<uint64_t>(head.x) + head.rw > head.w
            || static_cast<uint64_t>(head.y) + head.rh > head.h
            || static_cast<uint64_t>(head.rw) * head.rh * head.channels != bytes.size())
            return false;

        const ImageId id(head.id, head.part);
        Image& image = m_images[id];
        RasterBox changed{ head.x, head.y,
                           static_cast<int64_t>(head.x) + head.rw, static_cast<int64_t>(head.y) + head.rh };
        if (bytes.empty() || image.w != head.w || image.h != head.h || image.channels != head.channels)
        {
            staleUses(id, nullptr);            // where it was, at its old size
            image.w = head.w; image.h = head.h; image.channels = head.channels;
            image.bytes.reset(static_cast<uint8_t*>(std::calloc(static_cast<size_t>(head.w) * head.h, head.channels)));
            if (!image.bytes) { m_images.erase(id); return false; }
            changed = RasterBox{ 0, 0, head.w, head.h };
        }
        const size_t row = static_cast<size_t>(head.rw) * head.channels;
        for (uint32_t y = 0; y < head.rh; ++y)
            std::memcpy(image.bytes.get()
                            + (static_cast<size_t>(head.y + y) * head.w + head.x) * head.channels,
                        bytes.data() + y * row, row);
        staleUses(id, &changed);
        return true;
    }

    // Where it still shows is stale: a picture that no longer has it comes after,
    // and by then nobody knows how large it was.
    void dropImage(const ImageId& id)
    {
        staleUses(id, nullptr);
        m_images.erase(id);
    }

    bool takePicture(const RenderPictureHead& head, const std::vector<uint8_t>& bytes)
    {
        const uint64_t at = static_cast<uint64_t>(head.draws) * sizeof(RenderPictureDraw);
        if (at > bytes.size()) return false;

        std::vector<Draw> draws(head.draws);
        for (uint32_t i = 0; i < head.draws; ++i)
        {
            Draw& d = draws[i];
            std::memcpy(&d.at, bytes.data() + i * sizeof(RenderPictureDraw), sizeof(RenderPictureDraw));
            if (static_cast<uint64_t>(d.at.text) + d.at.text_len > bytes.size() - at) return false;
            d.text.assign(reinterpret_cast<const char*>(bytes.data()) + at + d.at.text, d.at.text_len);
            d.at.text = d.at.text_len = 0;
        }

        // What the two lists share at either end is already on the node.
        Picture& p = m_pictures[head.id];
        size_t front = 0, back = 0;
        const size_t least = std::min(p.draws.size(), draws.size());
        while (front < least && p.draws[front] == draws[front]) ++front;
        while (back < least - front
               && p.draws[p.draws.size() - 1 - back] == draws[draws.size() - 1 - back]) ++back;
        for (size_t i = front; i + back < p.draws.size(); ++i) p.stale.push_back(boxOf(p.draws[i].at, p.draws[i].text));
        for (size_t i = front; i + back < draws.size(); ++i)   p.stale.push_back(boxOf(draws[i].at, draws[i].text));
        p.draws.swap(draws);
        return true;
    }

    // ── what a draw covers ───────────────────────────────────────────────

    static float scaleOf(const RenderPictureDraw& d) { return d.zoom > 0.0f ? d.zoom : 1.0f; }
    static uint32_t scaled(uint32_t n, float zoom)
    { return std::max(1u, static_cast<uint32_t>(n * zoom + 0.5f)); }

    // A mask's column or row `n`, on the node.
    static int64_t maskAt(int32_t origin, int32_t at, int64_t n, float zoom)
    { return static_cast<int64_t>(origin) + std::lround(static_cast<float>(at + n) * zoom); }

    RasterBox boxOf(const RenderPictureDraw& d, const std::string& text) const
    {
        switch (static_cast<RenderDraw>(d.kind))
        {
        case RenderDraw::Rect:
        case RenderDraw::Thumb:
            return RasterBox{ d.x, d.y, static_cast<int64_t>(d.x) + d.w, static_cast<int64_t>(d.y) + d.h };
        case RenderDraw::Text:
        {
            const TextExtent e = TextLabel::ExtentOf(text.c_str(), d.size, scaleOf(d));
            return RasterBox{ d.x, d.y, static_cast<int64_t>(d.x) + e.width, static_cast<int64_t>(d.y) + e.height };
        }
        case RenderDraw::Image:
        case RenderDraw::Outline:
        {
            auto it = m_images.find(ImageId(d.image, d.part));
            if (it == m_images.end()) return RasterBox{ 0, 0, 0, 0 };
            const Image& image = it->second;
            const float z = scaleOf(d);
            if (static_cast<RenderDraw>(d.kind) == RenderDraw::Image)
                return RasterBox{ d.x, d.y, static_cast<int64_t>(d.x) + scaled(image.w, z),
                                  static_cast<int64_t>(d.y) + scaled(image.h, z) };
            return RasterBox{ maskAt(d.x, d.at_x, 0, z), maskAt(d.y, d.at_y, 0, z),
                              maskAt(d.x, d.at_x, image.w, z) + 1, maskAt(d.y, d.at_y, image.h, z) + 1 };
        }
        case RenderDraw::Fill: break;
        }
        return RasterBox{ 0, 0, RENDER_PICTURE_SIDE, RENDER_PICTURE_SIDE };
    }

    // Every place that shows `id`: all of it, or the part `changed` lands on.
    void staleUses(const ImageId& id, const RasterBox* changed)
    {
        for (auto& entry : m_pictures)
            for (const Draw& d : entry.second.draws)
            {
                if (ImageId(d.at.image, d.at.part) != id) continue;
                RasterBox box = boxOf(d.at, d.text);
                if (changed && static_cast<RenderDraw>(d.at.kind) == RenderDraw::Image)
                {
                    // A pixel wider each way than the rectangle lands, so the
                    // rounding of the resample is inside it.
                    const float z = scaleOf(d.at);
                    box = box.with(RasterBox{
                        d.at.x + static_cast<int64_t>(std::floor(changed->x0 * z)) - 2,
                        d.at.y + static_cast<int64_t>(std::floor(changed->y0 * z)) - 2,
                        d.at.x + static_cast<int64_t>(std::ceil(changed->x1 * z)) + 2,
                        d.at.y + static_cast<int64_t>(std::ceil(changed->y1 * z)) + 2 });
                }
                if (!box.empty()) entry.second.stale.push_back(box);
            }
    }

    // ── drawing ──────────────────────────────────────────────────────────

    void show()
    {
        for (auto it = m_pictures.begin(); it != m_pictures.end(); )
        {
            Picture& p = it->second;
            if (p.stale.empty()) { ++it; continue; }
            ETCS::Held<Pixels_> node = render_held<Pixels_>(it->first);
            if (!node) { it = m_pictures.erase(it); continue; }
            drawOnto(*node, p);
            p.stale.clear();
            ++it;
        }
    }

    void drawOnto(Pixels_& node, Picture& p)
    {
        std::lock_guard<std::mutex> sized(node.SizeLock());
        node.PaintedBy(weak_from_this());
        const RasterBox all{ 0, 0, node.PixelWidth(), node.PixelHeight() };
        if (all.empty()) return;
        if (p.w != node.PixelWidth() || p.h != node.PixelHeight())
        {
            p.w = node.PixelWidth(); p.h = node.PixelHeight();
            for (const Draw& d : p.draws) p.stale.push_back(boxOf(d.at, d.text));
        }

        // A box inside another is drawn with it.
        std::vector<RasterBox> boxes;
        for (const RasterBox& stale : p.stale)
        {
            const RasterBox in = stale.with(all);
            if (in.empty() || std::any_of(boxes.begin(), boxes.end(), [&](const RasterBox& b) { return b.holds(in); })) continue;
            boxes.erase(std::remove_if(boxes.begin(), boxes.end(), [&](const RasterBox& b) { return in.holds(b); }), boxes.end());
            boxes.push_back(in);
        }

        // One picture: it is marked, and so published, once, at the end.
        etcs_observed_batch whole(&node);
        for (const RasterBox& in : boxes)
        {
            render_replace(node, in, 0, 0, 0, 0);
            for (const Draw& d : p.draws) drawOne(node, in, d);
        }
        etcs_mark_observed(&node);
    }

    void drawOne(Pixels_& node, const RasterBox& in, const Draw& draw) const
    {
        const RenderPictureDraw& d = draw.at;
        const RenderDraw kind = static_cast<RenderDraw>(d.kind);
        const float r = d.rgba[0] / 255.0f, g = d.rgba[1] / 255.0f,
                    b = d.rgba[2] / 255.0f, a = d.rgba[3] / 255.0f;
        if (kind == RenderDraw::Fill)
        { render_replace(node, in, d.rgba[0], d.rgba[1], d.rgba[2], d.rgba[3]); return; }
        if (kind == RenderDraw::Rect)
        { render_fill_in(node, in, d.x, d.y, d.w, d.h, r, g, b, a); return; }
        if (kind == RenderDraw::Text)
        { TextLabel::DrawRun(node, in, draw.text.c_str(), d.x, d.y, d.size, scaleOf(d), r, g, b, a); return; }

        auto it = m_images.find(ImageId(d.image, d.part));
        const Image* image = (it == m_images.end()) ? nullptr : &it->second;
        const uint32_t want = (kind == RenderDraw::Outline) ? 1u : 4u;
        if (image && image->channels != want) return;
        if (kind == RenderDraw::Thumb) { thumb(node, in, d, image); return; }
        if (!image) return;
        const float z = scaleOf(d);
        if (kind == RenderDraw::Image)
            render_composite_scaled(node, image->bytes.get(), image->w, image->h, d.x, d.y,
                                    scaled(image->w, z), scaled(image->h, z), d.opacity, in);
        else if (kind == RenderDraw::Outline)
            outline(node, in, d, *image, z);
    }

    /*
     * An image, whole and centred in a small box, over a 4px checker.
     *
     * Averaged, not sampled: a box of 24 pixels over a page of 1024 would miss
     * a thin mark with one tap a pixel. Each pixel takes its whole cell of the
     * image, at up to 8x8 taps, weighed by alpha.
     */
    static void thumb(Pixels_& node, const RasterBox& in, const RenderPictureDraw& d, const Image* image)
    {
        const int32_t tw = static_cast<int32_t>(d.w), th = static_cast<int32_t>(d.h);
        const int32_t lw = image ? static_cast<int32_t>(image->w) : 0;
        const int32_t lh = image ? static_cast<int32_t>(image->h) : 0;
        const float scale = image ? std::max(static_cast<float>(lw) / tw, static_cast<float>(lh) / th) : 0.0f;
        const int32_t ox = image ? (tw - static_cast<int32_t>(lw / scale)) / 2 : 0;
        const int32_t oy = image ? (th - static_cast<int32_t>(lh / scale)) / 2 : 0;
        const RasterBox at = in.with(RasterBox{ d.x, d.y, static_cast<int64_t>(d.x) + tw, static_cast<int64_t>(d.y) + th });

        for (int64_t py = at.y0; py < at.y1; ++py)
            for (int64_t px = at.x0; px < at.x1; ++px)
            {
                const int32_t x = static_cast<int32_t>(px - d.x), y = static_cast<int32_t>(py - d.y);
                const bool light = (((x >> 2) + (y >> 2)) & 1) != 0;
                float r = light ? 0.44f : 0.34f, g = r, b = r;

                const int32_t sx0 = static_cast<int32_t>((x - ox) * scale);
                const int32_t sy0 = static_cast<int32_t>((y - oy) * scale);
                const int32_t sx1 = std::min(static_cast<int32_t>((x - ox + 1) * scale), lw);
                const int32_t sy1 = std::min(static_cast<int32_t>((y - oy + 1) * scale), lh);
                if (image && sx0 >= 0 && sy0 >= 0 && sx1 > sx0 && sy1 > sy0)
                {
                    const int32_t stepx = std::max(1, (sx1 - sx0) / 8);
                    const int32_t stepy = std::max(1, (sy1 - sy0) / 8);
                    float ar = 0, ag = 0, ab = 0, aa = 0; int taps = 0;
                    for (int32_t sy = sy0; sy < sy1; sy += stepy)
                        for (int32_t sx = sx0; sx < sx1; sx += stepx)
                        {
                            const uint8_t* s = image->bytes.get() + (static_cast<size_t>(sy) * lw + sx) * 4;
                            const float a = s[3] / 255.0f;
                            ar += (s[0] / 255.0f) * a; ag += (s[1] / 255.0f) * a;
                            ab += (s[2] / 255.0f) * a; aa += a;
                            ++taps;
                        }
                    if (aa > 0.0f)
                    {
                        const float cover = aa / taps;
                        r = r * (1.0f - cover) + (ar / aa) * cover;
                        g = g * (1.0f - cover) + (ag / aa) * cover;
                        b = b * (1.0f - cover) + (ab / aa) * cover;
                    }
                }
                render_replace(node, RasterBox{ px, py, px + 1, py + 1 },
                               Pixels_::toByte(r), Pixels_::toByte(g), Pixels_::toByte(b), 255);
            }
    }

    /*
     * The edge of a mask: one pixel wide at every zoom, on the side of each
     * edge pixel that faces out. Two tones, by where the edge is on the node,
     * so one of them reads on any ground. Outside the mask counts as off.
     */
    static void outline(Pixels_& node, const RasterBox& in, const RenderPictureDraw& d,
                        const Image& mask, float z)
    {
        const int64_t mw = mask.w, mh = mask.h;
        auto on = [&](int64_t x, int64_t y)
        { return x >= 0 && y >= 0 && x < mw && y < mh && mask.bytes.get()[y * mw + x] != 0; };

        for (int64_t y = 0; y < mh; ++y)
        {
            const int64_t vy = maskAt(d.y, d.at_y, y, z);
            const int64_t vh = std::max<int64_t>(1, maskAt(d.y, d.at_y, y + 1, z) - vy);
            if (vy >= in.y1 || vy + vh <= in.y0) continue;
            for (int64_t x = 0; x < mw; ++x)
            {
                if (!on(x, y)) continue;
                const bool l = !on(x - 1, y), r = !on(x + 1, y), t = !on(x, y - 1), b = !on(x, y + 1);
                if (!l && !r && !t && !b) continue;
                const int64_t vx = maskAt(d.x, d.at_x, x, z);
                const int64_t vw = std::max<int64_t>(1, maskAt(d.x, d.at_x, x + 1, z) - vx);
                const uint8_t c = ((((vx + vy) >> 2) & 1) != 0) ? Pixels_::toByte(0.97f) : Pixels_::toByte(0.06f);
                auto put = [&](RasterBox box) { render_replace(node, box.with(in), c, c, c, 255); };
                if (l) put({ vx, vy, vx + 1, vy + vh });
                if (r) put({ vx + vw - 1, vy, vx + vw, vy + vh });
                if (t) put({ vx, vy, vx + vw, vy + 1 });
                if (b) put({ vx, vy + vh - 1, vx + vw, vy + vh });
            }
        }
    }

    std::mutex                  m_mu;           // both of these
    std::map<ImageId, Image>    m_images;
    std::map<uint64_t, Picture> m_pictures;
};

#endif // RENDERPROVIDER_PICTURES_H__
