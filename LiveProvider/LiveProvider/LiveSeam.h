#ifndef LIVEPROVIDER_LIVESEAM_H__
#define LIVEPROVIDER_LIVESEAM_H__

#include <cstdint>

/*
 * What the board takes of another provider: a press on a canvas, on a stream a
 * script wires, in the slot its sender declares.
 */

// window.ProducePointer / ProduceEvents (WindowProvider)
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

// <compositor>.ConsumePixels (RenderProvider.h): one head, then its bytes in as many slots as they take.
static constexpr uint32_t LIVE_PIXEL_MAGIC = 0x31465850u;   // "PXF1"
struct LivePixelHead
{
    uint32_t magic;
    uint32_t bytes;     // w*h*4, what follows: RGBA8, rows top to bottom
    uint64_t target;    // the node whose rectangle it replaces
    int32_t  x;
    int32_t  y;
    uint32_t w;
    uint32_t h;
};

#endif // LIVEPROVIDER_LIVESEAM_H__
