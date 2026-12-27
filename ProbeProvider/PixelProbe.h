#ifndef PROBEPROVIDER_PIXELPROBE_H__
#define PROBEPROVIDER_PIXELPROBE_H__

// PixelProbe -- the reading end of a pixel stream, for a tester.
//
//     <producer>.ProducePixels() -> <probe>.ConsumePixels()
//
// A loader reaches a module through its verbs and has no stream function of
// its own, so it cannot be the consumer of a stream. This type is one: it
// keeps the picture the frames build, one per node the frames name, and says
// what is at a pixel by verb.
//
// The stream is the contract. The head is declared here the way each producer
// declares it for itself.
//
// Nothing here is for use. It is in no composition, and only a tester spawns it.

#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

static constexpr uint32_t PROBE_FRAME_MAGIC = 0x31465850u;   // "PXF1"
static constexpr uint32_t PROBE_FRAME_SIDE  = 16384;         // widest rectangle taken

struct ProbeFrameHead
{
    uint32_t magic;
    uint32_t bytes;     // w*h*4, what follows
    uint64_t target;    // the node the rectangle belongs to
    int32_t  x;
    int32_t  y;
    uint32_t w;
    uint32_t h;
};

class PixelProbe : public LifecycleBase<PixelProbe>
{
public:
    WIRE_TYPE_IDENTITY(PixelProbe);

    bool DeleteConcrete() override
    {
        const std::string key = getSourceModule().toString() + ":" + getSourceTag().toString();
        return ETCS::DestroyEvent{key.c_str(), this}();
    }

    // One rectangle of one node's picture, RGBA8, rows top to bottom. The
    // picture grows to hold it, and the part of it left of or above the origin
    // is dropped.
    void Take(const ProbeFrameHead& head, const uint8_t* rgba)
    {
        std::lock_guard<std::mutex> lock(m_mu);
        ++m_frames;
        Picture& p = m_pictures[head.target];

        const int64_t right  = static_cast<int64_t>(head.x) + head.w;
        const int64_t bottom = static_cast<int64_t>(head.y) + head.h;
        if (right <= 0 || bottom <= 0) return;
        const uint32_t need_w = static_cast<uint32_t>(right)  > p.w ? static_cast<uint32_t>(right)  : p.w;
        const uint32_t need_h = static_cast<uint32_t>(bottom) > p.h ? static_cast<uint32_t>(bottom) : p.h;
        if (need_w != p.w || need_h != p.h)
        {
            std::vector<uint8_t> grown(static_cast<size_t>(need_w) * need_h * 4, 0);
            for (uint32_t row = 0; row < p.h; ++row)
                std::memcpy(grown.data() + static_cast<size_t>(row) * need_w * 4,
                            p.rgba.data() + static_cast<size_t>(row) * p.w * 4,
                            static_cast<size_t>(p.w) * 4);
            p.rgba.swap(grown);
            p.w = need_w;
            p.h = need_h;
        }

        const uint32_t skip_x = head.x < 0 ? static_cast<uint32_t>(-static_cast<int64_t>(head.x)) : 0;
        const uint32_t skip_y = head.y < 0 ? static_cast<uint32_t>(-static_cast<int64_t>(head.y)) : 0;
        const uint32_t at_x   = head.x < 0 ? 0 : static_cast<uint32_t>(head.x);
        const uint32_t at_y   = head.y < 0 ? 0 : static_cast<uint32_t>(head.y);
        for (uint32_t row = skip_y; row < head.h; ++row)
            std::memcpy(p.rgba.data() + (static_cast<size_t>(at_y + row - skip_y) * p.w + at_x) * 4,
                        rgba + (static_cast<size_t>(row) * head.w + skip_x) * 4,
                        static_cast<size_t>(head.w - skip_x) * 4);
    }

    // "w h" of the picture held for `node`; "0 0" when no frame named it.
    std::string Size(uint64_t node) const
    {
        std::lock_guard<std::mutex> lock(m_mu);
        auto it = m_pictures.find(node);
        if (it == m_pictures.end()) return "0 0";
        return std::to_string(it->second.w) + " " + std::to_string(it->second.h);
    }

    // "r g b a" at (x, y) of the picture held for `node`; "none" when no frame
    // named it or the point is outside what arrived.
    std::string At(uint64_t node, int32_t x, int32_t y) const
    {
        std::lock_guard<std::mutex> lock(m_mu);
        auto it = m_pictures.find(node);
        if (it == m_pictures.end()) return "none";
        const Picture& p = it->second;
        if (x < 0 || y < 0 || static_cast<uint32_t>(x) >= p.w || static_cast<uint32_t>(y) >= p.h)
            return "none";
        const uint8_t* px = p.rgba.data() + (static_cast<size_t>(y) * p.w + static_cast<uint32_t>(x)) * 4;
        return std::to_string(px[0]) + " " + std::to_string(px[1]) + " "
             + std::to_string(px[2]) + " " + std::to_string(px[3]);
    }

    uint64_t Frames() const
    {
        std::lock_guard<std::mutex> lock(m_mu);
        return m_frames;
    }

private:
    struct Picture
    {
        uint32_t w = 0;
        uint32_t h = 0;
        std::vector<uint8_t> rgba;
    };

    mutable std::mutex          m_mu;
    std::map<uint64_t, Picture> m_pictures;
    uint64_t                    m_frames = 0;
};

#endif
