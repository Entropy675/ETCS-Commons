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
 * READ OFF THE TAG SURFACE, by another module: the facets are the value
 * bound behind "surface" (Entity::bindValue), derived on demand from the
 * stored values a verb set, never kept twice. The word layout is
 *
 *     <count> then, per facet, ax ay az bx by bz cx cy cz
 *
 * each an int64 Fixed raw, little-endian (Entity::putWord). A consumer that
 * reads it (KartProvider's AddShape) keeps a copy: what a line saw is what it
 * meant, whatever the shape is told afterwards.
 *
 * Bake writes the same facets into a RenderProvider::Mesh, by its verbs --
 * flat-shaded, in the shape's units, so a node Create(1, 1, 1) with that
 * mesh shows the shape at its size.
 */
namespace GeometryFacets
{
    struct P { Fixed x, y, z; };
    struct Facet { P a, b, c; };
    using List = std::vector<Facet>;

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

    // ── words ────────────────────────────────────────────────────────────
    inline std::string Words(std::initializer_list<int64_t> ws)
    {
        std::string v;
        for (int64_t x : ws) ETCS::Entity::putWord(v, x);
        return v;
    }
    // `n` words exactly, or false (the caller's default then applies).
    inline bool ReadWords(const std::string* v, int64_t* out, size_t n)
    {
        if (!v || v->size() != 8 * n) return false;
        size_t at = 0;
        for (size_t i = 0; i < n; ++i) ETCS::Entity::getWord(*v, at, out[i]);
        return true;
    }
    inline void Pack(const List& fs, std::string& out)
    {
        out.clear();
        out.reserve(8 + fs.size() * 72);
        ETCS::Entity::putWord(out, static_cast<int64_t>(fs.size()));
        for (const Facet& f : fs)
            for (const P* p : { &f.a, &f.b, &f.c })
            {
                ETCS::Entity::putWord(out, p->x.raw);
                ETCS::Entity::putWord(out, p->y.raw);
                ETCS::Entity::putWord(out, p->z.raw);
            }
    }
    inline bool Unpack(const std::string& in, List& fs)
    {
        fs.clear();
        size_t at = 0;
        int64_t n = 0;
        if (!ETCS::Entity::getWord(in, at, n) || n < 0 || in.size() != 8 + static_cast<size_t>(n) * 72) return false;
        fs.resize(static_cast<size_t>(n));
        for (Facet& f : fs)
            for (P* p : { &f.a, &f.b, &f.c })
            {
                int64_t x = 0, y = 0, z = 0;   // the size was checked: every word is there
                ETCS::Entity::getWord(in, at, x); ETCS::Entity::getWord(in, at, y); ETCS::Entity::getWord(in, at, z);
                p->x = Fixed::FromRaw(x); p->y = Fixed::FromRaw(y); p->z = Fixed::FromRaw(z);
            }
        return true;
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
