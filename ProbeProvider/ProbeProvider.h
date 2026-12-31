#ifndef PROBEPROVIDER_H__
#define PROBEPROVIDER_H__

#define ETCS_DLL_EXPORTS
#include "../../core_defs.h"
#include "../../ontology.h"
#include "Contract_ProbeProvider.h"

// Size <node> -- answered in the call's buffer: "w h".
DEFINE_WORK_FUNC(PixelProbe, Size)
{
    (void)ctx;
    uint64_t node = 0;
    data >> node;
    const std::string answer = self.Size(node);
    data.reset();
    data.writeString(answer.c_str());
}

// At <node> <x> <y> -- answered in the call's buffer: "r g b a", or "none".
DEFINE_WORK_FUNC(PixelProbe, At)
{
    (void)ctx;
    uint64_t node = 0;
    int32_t x = 0, y = 0;
    data >> node >> x >> y;
    const std::string answer = self.At(node, x, y);
    data.reset();
    data.writeString(answer.c_str());
}

// Frames -- answered in the call's buffer: how many frames have arrived.
DEFINE_WORK_FUNC(PixelProbe, Frames)
{
    (void)ctx;
    const std::string answer = std::to_string(self.Frames());
    data.reset();
    data.writeString(answer.c_str());
}

DEFINE_WORK_FUNC(PixelProbe, Delete)
{
    (void)data; (void)ctx;
    self.Delete();
}

// A frame is one head slot, then `bytes` of RGBA8 in order, in as many slots
// as that takes. A head that does not read as one ends the edge.
DEFINE_STREAM_FUNC_CONSUME(PixelProbe, ConsumePixels, PXF1)
{
    (void)data;
    std::vector<uint8_t> bytes;

    while (stream.isOpen())
    {
        if (ctx.isInterrupted() || ctx.isTerminated()) break;

        ETCS::Buffer slot;
        if (!stream.readRaw(slot)) break;

        ProbeFrameHead head{};
        if (slot.written != sizeof(head)) { ETCS_LOG("PixelProbe", "not a frame head -- ending the edge."); break; }
        slot.readRaw(&head, sizeof(head));
        if (head.magic != PROBE_FRAME_MAGIC
            || head.w == 0 || head.h == 0
            || head.w > PROBE_FRAME_SIDE || head.h > PROBE_FRAME_SIDE
            || static_cast<uint64_t>(head.w) * head.h * 4 != head.bytes)
        {
            ETCS_LOG("PixelProbe", "not a frame head -- ending the edge.");
            break;
        }

        bytes.resize(head.bytes);
        size_t got = 0;
        while (got < bytes.size())
        {
            if (!stream.readRaw(slot)) break;
            const size_t n = slot.written;
            if (n == 0 || n > bytes.size() - got) break;
            slot.readRaw(bytes.data() + got, n);
            got += n;
        }
        if (got != bytes.size()) break;

        self.Take(head, bytes.data());
    }
}

#endif
