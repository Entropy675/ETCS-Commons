#include "GeometryProvider.h"

// Shapes, as their facets (GeometryProvider/Facets.h). The pattern is
// RenderProvider::Mesh's: Deletable, and nothing that draws or steps -- a
// shape is what something is drawn with and stands on, and where it is
// belongs to whatever places it (a Scene3D node, a kart map line). Each
// shape's facets are the value bound behind "surface", in the rows' own
// integers; Bake writes them into a Mesh.
ETCS_MODULE_EXPORT_MAIN(GeometryProvider, "Seashell Grain GrainSet Pyramid Branching")

ETCS_TAG_BLOCK_BASIC(Seashell,
    Create, SetParams, SetForm, Point, Bake, Describe, Delete)

ETCS_TAG_BLOCK_BASIC(Grain,
    Create, SetMaterial, Describe, Delete)

ETCS_TAG_BLOCK_BASIC(GrainSet,
    Create, AddGrain, SpawnGrain, SetRepose, Observe, Bake, Describe, Delete)

ETCS_TAG_BLOCK_BASIC(Pyramid,
    Create, SetFractal, PathOnFace, Bake, Describe, Delete)

// Branching (GeometryProvider/Branching.h): a tree grown from a seed, read off its tag surface.
ETCS_TAG_BLOCK_BASIC(Branching, Create, Grow, Describe, Delete)
