#ifndef GEOMETRYPROVIDER_CONTRACT__

// One implementation serves every platform: the shapes are arithmetic in the
// rows' own integers (ontology/Fixed.h), with nothing of any OS in them.
#if defined(_WIN32)
// <windows.h> (through core) defines SetForm as winspool's SetFormA, which would
// rename Seashell.SetForm on Windows alone; core is read first so the name is
// taken back before any shape is.
#include "../../ontology.h"
#ifdef SetForm
#undef SetForm
#endif
#endif
#include "GeometryProvider/Facets.h"
#include "GeometryProvider/Seashell.h"
#include "GeometryProvider/Grain.h"
#include "GeometryProvider/GrainSet.h"
#include "GeometryProvider/Pyramid.h"
#include "GeometryProvider/Branching.h"

#define GEOMETRYPROVIDER_CONTRACT__

#include "../../ETCS.h"
#include "module_hashes.h"

#endif // GEOMETRYPROVIDER_CONTRACT__
