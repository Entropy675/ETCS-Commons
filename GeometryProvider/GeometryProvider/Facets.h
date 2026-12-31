#ifndef GEOMETRYPROVIDER_FACETS_H__
#define GEOMETRYPROVIDER_FACETS_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>

/*
 * ── A SHAPE IS ITS FACETS ───────────────────────────────────────────────────
 *
 * What every type in this module is, to anyone outside it: a closed surface
 * of triangles in the shape's own frame -- y up, its base on y = 0 about the
 * origin -- each wound so (b - a) x (c - a) points out of the solid. Not a
 * drawable and not causal (RenderProvider's Mesh is the precedent: a shape is
 * what a node is drawn WITH, and where it stands is whoever places it). So a
 * shape has no pose here: a Scene3D node or a kart map line puts it
 * somewhere.
 *
 * IN THE ROWS' OWN INTEGERS (ontology/Fixed.h), sines and all, so the
 * surface is the same to the bit on every runtime: a kart map that drives on
 * a pyramid has the same ground everywhere it is played.
 *
 * SAID ON A STREAM, to another module: `shape.Facets() -> <who>.<Takes>()`, a
 * facet to a slot (GeometryFacet), derived when it is asked for and never kept
 * twice. What takes it (KartProvider's TakeFacets) keeps a copy: what a line saw
 * is what it meant, whatever the shape is told afterwards.
 *
 * WHAT IS INSIDE IT, for whoever is stopped by it: a set of balls that fills
 * the solid (GeometryBall), on a stream of its own, `shape.Spheres() ->
 * <who>.<Takes>()`. A shape that is a swept tube has one (Seashell).
 *
 * Bake writes the same facets into a RenderProvider::Mesh, by its verbs --
 * flat-shaded, in the shape's units, so a node Create(1, 1, 1) with that
 * mesh shows the shape at its size.
 */
// A facet on a stream: its three corners, x y z each, as Fixed raws.
struct GeometryFacet { int64_t raw[9]; };
// A ball on a stream: its middle and its radius, as Fixed raws. With `on`, the
// solid between it and the next is filled too, by balls that go evenly from this
// one to that one.
struct GeometryBall { int64_t raw[4]; uint64_t on; };

namespace GeometryFacets
{
    struct P { Fixed x, y, z; };
    struct Facet { P a, b, c; };
    using List = std::vector<Facet>;
    struct Ball { P at; Fixed r; bool on = false; };
    using Balls = std::vector<Ball>;

    inline Fixed F(int64_t n, int64_t d = 1) { return Fixed::FromInt(n) / Fixed::FromInt(d); }

    // Turned, if need be, so its normal points away from `inside`.
    inline void Outward(Facet& f, const P& inside)
    {
        const Fixed ux = f.b.x - f.a.x, uy = f.b.y - f.a.y, uz = f.b.z - f.a.z;
        const Fixed vx = f.c.x - f.a.x, vy = f.c.y - f.a.y, vz = f.c.z - f.a.z;
        const Fixed nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
        const Fixed three = F(3);
        const Fixed ox = (f.a.x + f.b.x + f.c.x) / three - inside.x;
        const Fixed oy = (f.a.y + f.b.y + f.c.y) / three - inside.y;
        const Fixed oz = (f.a.z + f.b.z + f.c.z) / three - inside.z;
        if ((nx * ox + ny * oy + nz * oz).raw < 0) std::swap(f.b, f.c);
    }
    inline void Add(List& out, P a, P b, P c, const P& inside)
    {
        Facet f{ a, b, c };
        Outward(f, inside);
        out.push_back(f);
    }

    // ── answers ──────────────────────────────────────────────────────────
    // A number for an answer (an answer is one Buffer, 255 characters): a
    // picture of the Fixed, not the state, which stays in the words.
    inline std::string Num(Fixed f)
    {
        char b[32];
        const double d = f.ToDouble();
        std::snprintf(b, sizeof b, "%.4f", std::fabs(d) < 0.00005 ? 0.0 : d);   // never "-0.0000"
        return b;
    }
    inline std::string Point(const P& p) { return Num(p.x) + " " + Num(p.y) + " " + Num(p.z); }

    // ── into a RenderProvider::Mesh ──────────────────────────────────────
    //
    // By its verbs, through the loader -- this module never sees Mesh's
    // type, only that the entity answers to the tag. False, with why, for
    // a RID that is not one.
    inline bool CallVerb(ETCS::Entity* e, const char* name, const std::string& args)
    {
        ETCS::Buffer action((e->getSourceTag().toString() + "." + name).c_str());
        ETCS::Buffer payload(args.c_str());
        try { e->call(action, payload); } catch (...) { return false; }
        return true;
    }
    inline bool Bake(ETCS::RID mesh, const List& fs, std::string& why)
    {
        ETCS::Entity* e = mesh ? ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), mesh) : nullptr;
        if (!e || e->getSourceTag() != ETCS::Buffer("Mesh")) { why = "not a RenderProvider::Mesh"; return false; }
        if (fs.empty()) { why = "no shape yet (Create it)"; return false; }
        CallVerb(e, "Clear", "");
        char line[160];
        uint32_t n = 0;
        for (const Facet& f : fs)
        {
            const double ax = f.a.x.ToDouble(), ay = f.a.y.ToDouble(), az = f.a.z.ToDouble();
            const double ux = f.b.x.ToDouble() - ax, uy = f.b.y.ToDouble() - ay, uz = f.b.z.ToDouble() - az;
            const double vx = f.c.x.ToDouble() - ax, vy = f.c.y.ToDouble() - ay, vz = f.c.z.ToDouble() - az;
            double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
            const double l = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (l <= 0.0) continue;            // a sliver: nothing to draw
            nx /= l; ny /= l; nz /= l;
            for (const P* p : { &f.a, &f.b, &f.c })
            {
                std::snprintf(line, sizeof line, "%.5f, %.5f, %.5f, %.5f, %.5f, %.5f",
                              p->x.ToDouble(), p->y.ToDouble(), p->z.ToDouble(), nx, ny, nz);
                CallVerb(e, "AddVertex", line);
            }
            std::snprintf(line, sizeof line, "%u, %u, %u", n, n + 1, n + 2);
            CallVerb(e, "AddTriangle", line);
            n += 3;
        }
        return true;
    }

    // ── Fixed helpers the shapes share ───────────────────────────────────
    // A point on a circle of radius r about (cx, cz), angle 2pi * i / n from +x.
    inline P Around(Fixed cx, Fixed y, Fixed cz, Fixed r, int64_t i, int64_t n)
    {
        Fixed s, c;
        (Fixed::TwoPi() * F(i, n)).SinCos(s, c);
        return P{ cx + r * c, y, cz + r * s };
    }
    // The cube root of q >= 0, by Newton from above: the same integers on
    // every runtime (no libm).
    inline Fixed Cbrt(Fixed q)
    {
        if (!q.IsPositive()) return Fixed::Zero();
        Fixed x = Fixed::Max(Fixed::One(), q);
        for (int i = 0; i < 200; ++i)
        {
            const Fixed next = (x + x + q / (x * x)) / F(3);
            if (!(next < x)) break;
            x = next;
        }
        return x;
    }
}

#endif // GEOMETRYPROVIDER_FACETS_H__
