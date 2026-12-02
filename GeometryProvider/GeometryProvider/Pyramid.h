#ifndef GEOMETRYPROVIDER_PYRAMID_H__
#define GEOMETRYPROVIDER_PYRAMID_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include "Facets.h"

#include <mutex>
#include <string>

/*
 * ── Pyramid ────────────────────────────────────────────────────────────────
 *
 * A regular pyramid of `sides` faces: its base a polygon `base` across the
 * corners (corner i at 2pi i / sides from +x), its apex `height` over the
 * middle. A shape (Facets.h): no pose, its base on y = 0 about the origin.
 *
 * FRACTAL, BY DEPTH AND SCALE: each level puts, in place of a pyramid, one
 * of `scale` its size at each of its base corners (a corner of the child on
 * the corner of the parent) and, on top, the parent's own top part -- the
 * child of (1 - scale) its size whose base corners stand on the corner
 * children's apexes, `height * scale` up the axis. At scale 0.5 with four
 * sides that is Sierpinski's pyramid; under 0.5 the corner ones stand apart,
 * a way through between each two at the ground and a hall under the top one
 * (its foot `height * scale` up) -- a hole a kart drives through. Depth 0 is
 * the plain one. (sides + 1)^depth pyramids in all, kept at most
 * kMaxPyramids -- a depth past it is refused, not shortened.
 *
 * WHAT A VERB SETS IS A VALUE (Commons readme): the five numbers are the
 * value behind "pyramid", as Fixed words -- base, height, sides, depth,
 * scale -- and onValue is the one writer of the working copy. The facets
 * are derived, bound behind "surface".
 */
class Pyramid : public DeletableBase<Pyramid>
{
public:
    WIRE_TYPE_IDENTITY(Pyramid);

    static constexpr int64_t kMaxSides    = 64;
    static constexpr int64_t kMaxPyramids = 625;

    Pyramid()
    {
        bindValue(ETCS::Buffer("surface"), ETCS::Entity::ValueBinding{
            this,
            [](void* self, std::string& out) { GeometryFacets::Pack(static_cast<Pyramid*>(self)->Facets(), out); },
            // Derived, so a value handed back is checked rather than taken:
            // the stored values came back first and say what it must be.
            [](void* self, const std::string& in) { std::string now; GeometryFacets::Pack(static_cast<Pyramid*>(self)->Facets(), now); return now == in; },
            [](void* self) { return static_cast<Pyramid*>(self)->digest(); } });
    }
    bool DeleteConcrete() override { return true; }

    void onValue(const ETCS::Buffer& key, const std::string* value) override
    {
        if (std::string_view(key.c_str()) != "pyramid") return;
        int64_t w[5];
        std::lock_guard<std::mutex> g(m_mu);
        m_made = GeometryFacets::ReadWords(value, w, 5);
        if (!m_made) return;
        m_base = Fixed::FromRaw(w[0]); m_height = Fixed::FromRaw(w[1]);
        m_sides = w[2]; m_depth = w[3]; m_scale = Fixed::FromRaw(w[4]);
    }

    // "" when taken; why not, otherwise.
    std::string Create(float base, float height, int64_t sides)
    {
        if (!(base > 0.0f) || !(height > 0.0f)) return "base and height must be above 0";
        if (sides < 3 || sides > kMaxSides) return "sides must be 3 to " + std::to_string(kMaxSides);
        int64_t depth = 0; Fixed scale = GeometryFacets::F(1, 2);
        { std::lock_guard<std::mutex> g(m_mu); if (m_made) { depth = m_depth; scale = m_scale; } }
        if (count(sides, depth) > kMaxPyramids) depth = 0;   // a new base can make an old depth too many
        this->addTag("pyramid", GeometryFacets::Words({ Fixed::From(base).raw, Fixed::From(height).raw, sides, depth, scale.raw }));
        this->addTag("active");
        return "";
    }
    std::string SetFractal(int64_t depth, float scale)
    {
        int64_t w[5];
        { std::lock_guard<std::mutex> g(m_mu);
          if (!m_made) return "Create it first";
          w[0] = m_base.raw; w[1] = m_height.raw; w[2] = m_sides; }
        if (depth < 0) return "depth must be 0 or more";
        if (!(scale > 0.0f) || !(scale < 1.0f)) return "scale must be between 0 and 1";
        if (count(w[2], depth) > kMaxPyramids)
            return "depth " + std::to_string(depth) + " is more than " + std::to_string(kMaxPyramids) + " pyramids";
        this->addTag("pyramid", GeometryFacets::Words({ w[0], w[1], w[2], depth, Fixed::From(scale).raw }));
        return "";
    }

    // A point `t` of the way up face `face` (0 to sides - 1, the face from
    // corner `face` to the next), from its base edge's middle to the apex:
    // the plain pyramid's face, whatever the depth.
    bool PathOnFace(int64_t face, float t, GeometryFacets::P& out, std::string& why) const
    {
        std::lock_guard<std::mutex> g(m_mu);
        if (!m_made) { why = "Create it first"; return false; }
        if (face < 0 || face >= m_sides) { why = "face must be 0 to " + std::to_string(m_sides - 1); return false; }
        if (!(t >= 0.0f) || !(t <= 1.0f)) { why = "t must be 0 to 1"; return false; }
        const Fixed r = m_base * Fixed::Half();
        const GeometryFacets::P a = GeometryFacets::Around(Fixed::Zero(), Fixed::Zero(), Fixed::Zero(), r, face, m_sides);
        const GeometryFacets::P b = GeometryFacets::Around(Fixed::Zero(), Fixed::Zero(), Fixed::Zero(), r, face + 1, m_sides);
        const Fixed ft = Fixed::From(t), mx = (a.x + b.x) * Fixed::Half(), mz = (a.z + b.z) * Fixed::Half();
        out = GeometryFacets::P{ mx - mx * ft, m_height * ft, mz - mz * ft };
        return true;
    }

    // The facets, made now from the working copy.
    GeometryFacets::List Facets() const
    {
        GeometryFacets::List out;
        std::lock_guard<std::mutex> g(m_mu);
        if (!m_made) return out;
        build(out, Fixed::Zero(), Fixed::Zero(), Fixed::Zero(), m_base * Fixed::Half(), m_height, m_depth);
        return out;
    }
    std::string Describe() const
    {
        const size_t n = Facets().size();
        std::lock_guard<std::mutex> g(m_mu);
        if (!m_made) return "pyramid -";
        return "pyramid " + GeometryFacets::Num(m_base) + " " + GeometryFacets::Num(m_height) + " " + std::to_string(m_sides)
             + " " + std::to_string(m_depth) + " " + GeometryFacets::Num(m_scale) + " " + std::to_string(n);
    }

private:
    static int64_t count(int64_t sides, int64_t depth)
    {
        int64_t n = 1;
        for (int64_t i = 0; i < depth; ++i) { n *= sides + 1; if (n > kMaxPyramids) return n; }
        return n;
    }
    // One pyramid about (cx, y, cz), circumradius r, height h; or, `level`
    // levels short of the bottom, the pyramids that stand in for it.
    void build(GeometryFacets::List& out, Fixed cx, Fixed y, Fixed cz, Fixed r, Fixed h, int64_t level) const
    {
        using GeometryFacets::P;
        if (level > 0)
        {
            const Fixed s = m_scale, rest = Fixed::One() - s;
            for (int64_t i = 0; i < m_sides; ++i)
            {
                const P c = GeometryFacets::Around(cx, y, cz, r, i, m_sides);
                build(out, cx + (c.x - cx) * rest, y, cz + (c.z - cz) * rest, r * s, h * s, level - 1);
            }
            build(out, cx, y + h * s, cz, r * rest, h * rest, level - 1);   // the top: on the corners' apexes
            return;
        }
        const P apex{ cx, y + h, cz };
        const P inside{ cx, y + h / GeometryFacets::F(4), cz };
        std::vector<P> ring(static_cast<size_t>(m_sides));
        for (int64_t i = 0; i < m_sides; ++i) ring[static_cast<size_t>(i)] = GeometryFacets::Around(cx, y, cz, r, i, m_sides);
        for (size_t i = 0; i < ring.size(); ++i) GeometryFacets::Add(out, ring[i], ring[(i + 1) % ring.size()], apex, inside);
        for (size_t i = 1; i + 1 < ring.size(); ++i) GeometryFacets::Add(out, ring[0], ring[i], ring[i + 1], inside);
    }
    uint64_t digest() const
    {
        std::lock_guard<std::mutex> g(m_mu);
        const int64_t w[5] = { m_made ? m_base.raw : -1, m_height.raw, m_sides, m_depth, m_scale.raw };
        return XXH3_64bits(w, sizeof w);
    }

    mutable std::mutex m_mu;   // the working copy: onValue writes it, a reader of "surface" on any thread reads it
    bool    m_made  = false;
    Fixed   m_base, m_height, m_scale = GeometryFacets::F(1, 2);
    int64_t m_sides = 4, m_depth = 0;
};

#endif // GEOMETRYPROVIDER_PYRAMID_H__
