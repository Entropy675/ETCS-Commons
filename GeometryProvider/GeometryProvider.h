#ifndef GEOMETRYPROVIDER_H__
#define GEOMETRYPROVIDER_H__

#define ETCS_DLL_EXPORTS
#include "../../core_defs.h"
#include "../../ontology.h"
#include "Contract_GeometryProvider.h"

#include <string>

// GeometryProvider -- shapes, as their facets (GeometryProvider/Facets.h):
//
//   Pyramid   a regular pyramid, and its fractal (Sierpinski's at scale 0.5)
//   Seashell  a coiled tube
//   Grain     a granular material: a grain's size, repose and friction
//   GrainSet  grains dropped together, and the heap they settle into
//
// EVERY VERB ANSWERS -- "ok", "refused: <why>", or what it was asked -- so
// each is an untyped work function reading its own fields (a typed one has
// no buffer to answer in). An answer is one Buffer (255 characters), so
// nothing here answers a list of points: the facets go on a stream (Facets), or
// into a RenderProvider::Mesh (Bake).
//
// A field that does not read as a number is left at zero, and every verb
// here refuses a zero where it needs a size -- a typo is a refusal, never a
// default quietly taken.

static inline void geom_answer(ETCS::Buffer& data, const char* who, const std::string& why)
{
    data.reset();
    if (why.empty()) { data.writeString("ok"); return; }
    ETCS_LOG(who, "refused: " << why);
    data.writeString(("refused: " + why).c_str());
}
static inline void geom_reply(ETCS::Buffer& data, const std::string& text)
{
    data.reset();
    data.writeString(text.c_str());
}
// Bake <@mesh>: the facets into that RenderProvider::Mesh; answers how many.
static inline void geom_bake(ETCS::Buffer& data, const char* who, const GeometryFacets::List& fs)
{
    ETCS::RID mesh = 0;
    data >> mesh;
    std::string why;
    if (!GeometryFacets::Bake(mesh, fs, why)) { geom_answer(data, who, why); return; }
    geom_reply(data, std::to_string(fs.size()));
}

// ── Seashell ───────────────────────────────────────────────────────────────

// Create <a> <b> <turns>: the coil's radius, the tube's, and how many times round.
DEFINE_WORK_FUNC(Seashell, Create)
{
    (void)ctx;
    float a = 0, b = 0, turns = 0;
    data >> a >> b >> turns;
    geom_answer(data, "Seashell::Create", self.Create(a, b, turns));
}
DEFINE_WORK_FUNC(Seashell, SetParams)
{
    (void)ctx;
    float a = 0, b = 0, turns = 0;
    data >> a >> b >> turns;
    geom_answer(data, "Seashell::SetParams", self.SetParams(a, b, turns));
}
// SetForm <pitch> <growth> <flat>: which shell -- the rise a turn in tube radii
// (0 flat, 2.2 as made, 6 a spire), the mouth over the tip (1 a spring, 4 a
// whelk), the tube's height over its width (1 round, 0.5 a road on its top).
DEFINE_WORK_FUNC(Seashell, SetForm)
{
    (void)ctx;
    float pitch = -1, growth = 0, flat = 0;
    data >> pitch >> growth >> flat;
    geom_answer(data, "Seashell::SetForm", self.SetForm(pitch, growth, flat));
}
// Point <t>: "x y z", the tube's middle t (0 to 1) of the way along.
DEFINE_WORK_FUNC(Seashell, Point)
{
    (void)ctx;
    float t = -1.0f;
    data >> t;
    GeometryFacets::P p;
    std::string why;
    if (!self.Point(t, p, why)) { geom_answer(data, "Seashell::Point", why); return; }
    geom_reply(data, GeometryFacets::Point(p));
}
DEFINE_WORK_FUNC(Seashell, Bake)     { (void)ctx; geom_bake(data, "Seashell::Bake", self.Facets()); }
DEFINE_WORK_FUNC(Seashell, Describe) { (void)ctx; geom_reply(data, self.Describe()); }
DEFINE_WORK_FUNC(Seashell, Delete)   { (void)ctx; geom_answer(data, "Seashell::Delete", self.Delete() ? "" : "already deleted"); }

// ── Grain ──────────────────────────────────────────────────────────────────

// Create <radius>
DEFINE_WORK_FUNC(Grain, Create)
{
    (void)ctx;
    float r = 0;
    data >> r;
    geom_answer(data, "Grain::Create", self.Create(r));
}
// SetMaterial <repose degrees> <friction>
DEFINE_WORK_FUNC(Grain, SetMaterial)
{
    (void)ctx;
    float repose = 0, friction = -1.0f;
    data >> repose >> friction;
    geom_answer(data, "Grain::SetMaterial", self.SetMaterial(repose, friction));
}
DEFINE_WORK_FUNC(Grain, Describe) { (void)ctx; geom_reply(data, self.Describe()); }
DEFINE_WORK_FUNC(Grain, Delete)   { (void)ctx; geom_answer(data, "Grain::Delete", self.Delete() ? "" : "already deleted"); }

// ── GrainSet ───────────────────────────────────────────────────────────────

DEFINE_WORK_FUNC(GrainSet, Create) { (void)ctx; self.Create(); geom_answer(data, "GrainSet::Create", ""); }
// AddGrain <@grain> <x> <y> <z>: that grain's material, dropped here. Answers "grains <n>".
DEFINE_WORK_FUNC(GrainSet, AddGrain)
{
    (void)ctx;
    ETCS::RID g = 0;
    float x = 0, y = 0, z = 0;
    data >> g >> x >> y >> z;
    size_t n = 0;
    const std::string why = self.AddGrain(g, x, y, z, n);
    if (!why.empty()) { geom_answer(data, "GrainSet::AddGrain", why); return; }
    geom_reply(data, "grains " + std::to_string(n));
}
// SpawnGrain <x> <y> <z> <radius>: one of this set's own material. Answers "grains <n>".
DEFINE_WORK_FUNC(GrainSet, SpawnGrain)
{
    (void)ctx;
    float x = 0, y = 0, z = 0, r = 0;
    data >> x >> y >> z >> r;
    size_t n = 0;
    const std::string why = self.SpawnGrain(x, y, z, r, n);
    if (!why.empty()) { geom_answer(data, "GrainSet::SpawnGrain", why); return; }
    geom_reply(data, "grains " + std::to_string(n));
}
// SetRepose <degrees>: what grains spawned after it lie at.
DEFINE_WORK_FUNC(GrainSet, SetRepose)
{
    (void)ctx;
    float deg = 0;
    data >> deg;
    geom_answer(data, "GrainSet::SetRepose", self.SetRepose(deg));
}
// Observe: "heap <grains> <x> <z> <radius> <height> <repose>", the heap they settle into.
DEFINE_WORK_FUNC(GrainSet, Observe)  { (void)ctx; geom_reply(data, self.Observe()); }
DEFINE_WORK_FUNC(GrainSet, Bake)     { (void)ctx; geom_bake(data, "GrainSet::Bake", self.Facets()); }
DEFINE_WORK_FUNC(GrainSet, Describe) { (void)ctx; geom_reply(data, self.Describe()); }
DEFINE_WORK_FUNC(GrainSet, Delete)   { (void)ctx; geom_answer(data, "GrainSet::Delete", self.Delete() ? "" : "already deleted"); }

// ── Pyramid ────────────────────────────────────────────────────────────────

// Create <base across the corners> <height> <sides>
DEFINE_WORK_FUNC(Pyramid, Create)
{
    (void)ctx;
    float base = 0, height = 0;
    int64_t sides = 0;
    data >> base >> height >> sides;
    geom_answer(data, "Pyramid::Create", self.Create(base, height, sides));
}
// SetFractal <depth> <scale>
DEFINE_WORK_FUNC(Pyramid, SetFractal)
{
    (void)ctx;
    int64_t depth = -1;
    float scale = 0;
    data >> depth >> scale;
    geom_answer(data, "Pyramid::SetFractal", self.SetFractal(depth, scale));
}
// PathOnFace <face> <t>: "x y z", t of the way up that face's middle.
DEFINE_WORK_FUNC(Pyramid, PathOnFace)
{
    (void)ctx;
    int64_t face = -1;
    float t = -1.0f;
    data >> face >> t;
    GeometryFacets::P p;
    std::string why;
    if (!self.PathOnFace(face, t, p, why)) { geom_answer(data, "Pyramid::PathOnFace", why); return; }
    geom_reply(data, GeometryFacets::Point(p));
}
DEFINE_WORK_FUNC(Pyramid, Bake)     { (void)ctx; geom_bake(data, "Pyramid::Bake", self.Facets()); }
DEFINE_WORK_FUNC(Pyramid, Describe) { (void)ctx; geom_reply(data, self.Describe()); }
DEFINE_WORK_FUNC(Pyramid, Delete)   { (void)ctx; geom_answer(data, "Pyramid::Delete", self.Delete() ? "" : "already deleted"); }

// ── a shape's surface on a stream ────────────────────────────────────────
//
// shape.Facets() -> <who>.<Takes>() -- its facets, in the order they are made.
template <class Shape, class Stream>
static inline void geom_say(const Shape& self, Stream& stream, const ETCS::SignalContext& ctx)
{
    for (const GeometryFacets::Facet& f : self.Facets())
    {
        if (ctx.isInterrupted() || ctx.isTerminated()) return;
        const GeometryFacet g{ { f.a.x.raw, f.a.y.raw, f.a.z.raw, f.b.x.raw, f.b.y.raw, f.b.z.raw, f.c.x.raw, f.c.y.raw, f.c.z.raw } };
        ETCS::Buffer slot;
        slot.writeRaw(&g, sizeof g);
        if (!stream.writeRaw(slot)) return;
    }
}
DEFINE_STREAM_FUNC_PRODUCE(Pyramid, Facets, ShapeFacet)  { (void)data; geom_say(self, stream, ctx); }
DEFINE_STREAM_FUNC_PRODUCE(Seashell, Facets, ShapeFacet) { (void)data; geom_say(self, stream, ctx); }
DEFINE_STREAM_FUNC_PRODUCE(GrainSet, Facets, ShapeFacet) { (void)data; geom_say(self, stream, ctx); }
// shell.Spheres() -> <who>.<Takes>() -- the balls that fill it, line after line.
DEFINE_STREAM_FUNC_PRODUCE(Seashell, Spheres, ShapeBall)
{
    (void)data;
    for (const GeometryFacets::Ball& b : self.Spheres())
    {
        if (ctx.isInterrupted() || ctx.isTerminated()) return;
        const GeometryBall g{ { b.at.x.raw, b.at.y.raw, b.at.z.raw, b.r.raw }, b.on ? 1u : 0u };
        ETCS::Buffer slot;
        slot.writeRaw(&g, sizeof g);
        if (!stream.writeRaw(slot)) return;
    }
}

#endif // GEOMETRYPROVIDER_H__
