#include "GeometryProvider.h"

// Shapes, as their facets (GeometryProvider/Facets.h). The pattern is
// RenderProvider::Mesh's: nothing that draws or steps -- a
// shape is what something is drawn with and stands on, and where it is
// belongs to whatever places it (a Scene3D node, a kart map line). Each
// shape says its facets on a stream (Facets), in Fixed; Bake writes them into a
// Mesh. A shell says the balls that fill it too (Spheres).
ETCS_MODULE_EXPORT_MAIN(GeometryProvider, "Seashell Grain GrainSet Pyramid")

ETCS_TAG_BLOCK_HYBRID(Seashell,
    (Create, SetParams, SetForm, Point, Bake, Describe, Delete),
    (Facets, Spheres))

ETCS_TAG_BLOCK_BASIC(Grain,
    Create, SetMaterial, Describe, Delete)

ETCS_TAG_BLOCK_HYBRID(GrainSet,
    (Create, AddGrain, SpawnGrain, SetRepose, Observe, Bake, Describe, Delete),
    (Facets))

ETCS_TAG_BLOCK_HYBRID(Pyramid,
    (Create, SetFractal, PathOnFace, Bake, Describe, Delete),
    (Facets))
