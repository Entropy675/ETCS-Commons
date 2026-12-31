#ifndef KARTPROVIDER_KARTSEAM_H__
#define KARTPROVIDER_KARTSEAM_H__

#include <cstdint>

/*
 * What kart and another provider must agree on, and all it takes of one. The
 * nodes it draws with are reached by their verbs, by name; the camera's lens is
 * the ontology's (View); the rest arrives on streams wired in a script, and these
 * are their slots, as whoever sends them declares them for itself.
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

static constexpr uint8_t INPUT_BUTTONS_STATED = 0x80;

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

// shape.Facets (GeometryProvider): a triangle of its surface, three corners of Fixed raws, wound outward.
struct ShapeFacet { int64_t raw[9]; };
// shell.Spheres (GeometryProvider): a ball of its inside, x y z r as Fixed raws; `on`: it runs on to the next.
struct ShapeBall { int64_t raw[4]; uint64_t on; };

#endif // KARTPROVIDER_KARTSEAM_H__
