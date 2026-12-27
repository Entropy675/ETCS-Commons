#include "ProbeProvider.h"

ETCS_MODULE_EXPORT_MAIN(ProbeProvider, "PixelProbe")

// The reading end of a pixel stream, for a tester: ConsumePixels takes the
// frames, and the verbs say what arrived.
ETCS_TAG_BLOCK_HYBRID(PixelProbe,
    (Size, At, Frames, Delete),
    (ConsumePixels))
