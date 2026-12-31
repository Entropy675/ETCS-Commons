#ifndef GEOMETRYPROVIDER_SEASHELL_H__
#define GEOMETRYPROVIDER_SEASHELL_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include "Facets.h"

#include <array>
#include <mutex>
#include <string>

/*
 * ── Seashell ───────────────────────────────────────────────────────────────
 *
 * A coiled tube: a circle of radius `b` swept round a coil of radius `a`
 * about +y, `turns` times, rising 0.35 b a radian -- so one turn rises 2.2 b
 * and the coils stand a little apart. Its lowest point is on y = 0. A shape
 * (Facets.h): no pose; it is drawn and stood wherever it is put.
 *
 * ITS FORM (SetForm) makes it one shell or another, as a real one's is its
 * growth: PITCH, the rise a turn in tube radii (2.2 as made; 0 a flat coil,
 * an ammonite's; 6 a tall spire, an auger's; under 0 the coil comes down as
 * it grows, its tip on top and its mouth on the ground, as a whelk's); GROWTH, how many times bigger
 * the tube and its coil are at the mouth than at the tip (1 as made, a
 * spring; a whelk 4, a nautilus 8) -- `a` and `b` are the mouth's, and the
 * rise is the tube's own, so it climbs less near the tip; FLAT, the tube's
 * height over its width (1 a round tube; 0.5 one squashed to a road along
 * its top). Each turn round the coil its top is a spiral way up.
 *
 * ITS INSIDE (Spheres) is balls in the facets' own section, touching them from
 * within: kAcross of them side by side at each ring, each running on along the
 * tube to the next ring's, and rows of small ones that close its two ends. So
 * it is never outside what is drawn, and at most about a twentieth of the
 * tube's width short of it.
 *
 * `a` must be more than `b`, or the tube runs through its own axis. A flat
 * coil may lie on itself (a tube over the last one): the solid is the two,
 * as a heap's grains are. Kept to kMaxTurns; the tube is kAround facets round
 * and kAlong a turn.
 */
class Seashell : public LifecycleBase<Seashell>
{
public:
    WIRE_TYPE_IDENTITY(Seashell);

    static constexpr int64_t kMaxTurns = 8;
    static constexpr int64_t kAround   = 12;
    static constexpr int64_t kAlong    = 24;
    static constexpr int64_t kAcross   = 9;    // balls side by side in the tube
    static constexpr int64_t kRows     = 11;   // ...and rows of them, closing an end

    Seashell() = default;
    bool DeleteConcrete() override
    {
        const std::string key = getSourceModule().toString() + ":" + getSourceTag().toString();
        return ETCS::DestroyEvent{key.c_str(), this}();
    }
    void ReleaseConcrete() {}


    // "" when taken; why not, otherwise. Create and SetParams are one act:
    // Create also says it came up (Lifecycle).
    std::string SetParams(float a, float b, float turns)
    {
        if (!(a > 0.0f) || !(b > 0.0f) || !(turns > 0.0f)) return "a, b and turns must be above 0";
        if (!(a > b)) return "a must be more than b (the tube would run through its axis)";
        if (turns > static_cast<float>(kMaxTurns)) return "turns must be " + std::to_string(kMaxTurns) + " or fewer";
        // Its form kept, or as made.
        Fixed rise = GeometryFacets::F(35, 100), growth = Fixed::One(), flat = Fixed::One();
        { std::lock_guard<std::mutex> g(m_mu); if (m_made) { rise = m_rise; growth = m_growth; flat = m_flat; } }
        keep({ { Fixed::From(a).raw, Fixed::From(b).raw, Fixed::From(turns).raw,
                                                         rise.raw, growth.raw, flat.raw } });
        return "";
    }
    // SetForm <pitch> <growth> <flat>: "" when taken (after Create); why not, otherwise.
    std::string SetForm(float pitch, float growth, float flat)
    {
        if (!(pitch >= -20.0f) || pitch > 20.0f) return "pitch must be -20 to 20 (tube radii a turn; under 0, the tip on top)";
        if (!(growth >= 1.0f) || growth > 16.0f) return "growth must be 1 to 16 (the mouth over the tip)";
        if (!(flat >= 0.2f) || flat > 1.0f) return "flat must be 0.2 to 1 (the tube's height over its width)";
        int64_t w[3];
        {
            std::lock_guard<std::mutex> g(m_mu);
            if (!m_made) return "Create it first";
            w[0] = m_a.raw; w[1] = m_b.raw; w[2] = m_turns.raw;
        }
        const Fixed rise = Fixed::From(pitch) / Fixed::TwoPi();   // a turn's rise, as a radian's
        keep({ { w[0], w[1], w[2], rise.raw, Fixed::From(growth).raw, Fixed::From(flat).raw } });
        return "";
    }
    std::string Create(float a, float b, float turns)
    {
        const std::string why = SetParams(a, b, turns);
        if (why.empty()) this->Establish();
        return why;
    }

    // The middle of the tube `t` of the way along (0 to 1).
    bool Point(float t, GeometryFacets::P& out, std::string& why) const
    {
        std::lock_guard<std::mutex> g(m_mu);
        if (!m_made) { why = "Create it first"; return false; }
        if (!(t >= 0.0f) || !(t <= 1.0f)) { why = "t must be 0 to 1"; return false; }
        out = centre(Fixed::TwoPi() * m_turns * Fixed::From(t));
        // Stood as the facets are: the tube's bottom is up(th) over the
        // middle's own, lowest at the tip, or at the mouth of one coming down.
        const GeometryFacets::P end = centre(Fixed::TwoPi() * m_turns);
        const Fixed fall = end.y - m_b * m_flat;   // the mouth's bottom (its scale is 1)
        if (fall.raw < 0) out.y -= fall;
        return true;
    }

    GeometryFacets::List Facets() const
    {
        using GeometryFacets::P;
        GeometryFacets::List out;
        std::lock_guard<std::mutex> g(m_mu);
        if (!m_made) return out;
        std::vector<P> rings, mids;
        const int64_t along = tube(rings, mids);
        for (int64_t i = 0; i < along; ++i)
        {
            // The tube's middle between the two rings is inside this quad's solid.
            const P in{ (mids[i].x + mids[i + 1].x) * Fixed::Half(), (mids[i].y + mids[i + 1].y) * Fixed::Half(),
                        (mids[i].z + mids[i + 1].z) * Fixed::Half() };
            for (int64_t k = 0; k < kAround; ++k)
            {
                const P& p00 = rings[static_cast<size_t>(i * kAround + k)];
                const P& p01 = rings[static_cast<size_t>(i * kAround + (k + 1) % kAround)];
                const P& p10 = rings[static_cast<size_t>((i + 1) * kAround + k)];
                const P& p11 = rings[static_cast<size_t>((i + 1) * kAround + (k + 1) % kAround)];
                GeometryFacets::Add(out, p00, p10, p11, in);
                GeometryFacets::Add(out, p00, p11, p01, in);
            }
        }
        // The two ends, closed: a fan about each end's middle, facing away
        // from the tube's next ring in.
        for (int e = 0; e < 2; ++e)
        {
            const int64_t at = e ? along : 0, next = e ? along - 1 : 1;
            const P& m = mids[static_cast<size_t>(at)];
            const P& in = mids[static_cast<size_t>(next)];
            for (int64_t k = 0; k < kAround; ++k)
                GeometryFacets::Add(out, m, rings[static_cast<size_t>(at * kAround + k)],
                                    rings[static_cast<size_t>(at * kAround + (k + 1) % kAround)], in);
        }
        return out;
    }
    /*
     * ITS INSIDE, in balls. The section is a figure of kAround sides about the
     * tube's middle, the same at every ring but for its size, so where the balls
     * go in it is found once, in tube radii: a ball at `u` across is as big as
     * the nearest side lets it be.
     */
    GeometryFacets::Balls Spheres() const
    {
        using GeometryFacets::P;
        using GeometryFacets::F;
        GeometryFacets::Balls out;
        std::lock_guard<std::mutex> g(m_mu);
        if (!m_made) return out;
        std::vector<P> rings, mids;
        const int64_t along = tube(rings, mids);
        const Fixed zero = Fixed::Zero();
        // The section's sides: the way out of each, and how far out it is.
        struct Side { Fixed nx, ny, d; };
        std::array<Side, kAround> sides;
        for (int64_t k = 0; k < kAround; ++k)
        {
            Fixed s0, c0, s1, c1;
            (Fixed::TwoPi() * F(k, kAround)).SinCos(s0, c0);
            (Fixed::TwoPi() * F(k + 1, kAround)).SinCos(s1, c1);
            const Fixed ex = c1 - c0, ey = (s1 - s0) * m_flat, l = Fixed::Length(ex, ey, zero);
            sides[static_cast<size_t>(k)] = Side{ ey / l, -ex / l, (c0 * ey - s0 * m_flat * ex) / l };
        }
        // `u` tube radii across a ring and `v` up it.
        auto in = [&](int64_t i, Fixed u, Fixed v) {
            const P& m = mids[static_cast<size_t>(i)];
            const P& rim = rings[static_cast<size_t>(i * kAround)];
            return P{ m.x + (rim.x - m.x) * u, m.y + size(i, along) * v, m.z + (rim.z - m.z) * u };
        };
        auto far = [](const P& a, const P& b) { return Fixed::Length(a.x - b.x, a.y - b.y, a.z - b.z); };
        auto between = [](const P& a, const P& b, Fixed t) { return P{ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t }; };
        // Where a line of balls begins behind an end: as far in as its ball is
        // big there. The ring it begins before, or past the other end if it is short.
        auto begin = [&](int64_t end, int64_t step, Fixed u, Fixed r, P& at, Fixed& big) {
            const P face = in(end, u, zero);
            P last = face;
            Fixed was = zero;
            for (int64_t i = end + step; i >= 0 && i <= along; i += step)
            {
                const P p = in(i, u, zero);
                const Fixed d = far(p, face), need = r * size(i, along);
                if (d > need)
                {
                    const Fixed t = (r * size(i - step, along) - was) / (d - was + r * (size(i - step, along) - size(i, along)));
                    at = between(last, p, t);
                    big = r * (size(i - step, along) + (size(i, along) - size(i - step, along)) * t);
                    return i;
                }
                last = p; was = d;
            }
            return step > 0 ? along + 1 : static_cast<int64_t>(-1);
        };
        for (int64_t n = 0; n < kAcross; ++n)
        {
            const Fixed u = F(22 * (2 * n - (kAcross - 1)), 25 * (kAcross - 1));   // evenly, to 0.88 of the way out
            Fixed r = Fixed::One();
            for (const Side& s : sides) r = Fixed::Min(r, s.d - s.nx * u);
            P a, b;
            Fixed ra, rb;
            const int64_t from = begin(0, 1, u, r, a, ra), to = begin(along, -1, u, r, b, rb);
            if (from > along || to < 0 || from > to + 1) continue;   // shorter than it is thick
            out.push_back({ a, ra, true });
            for (int64_t i = from; i <= to; ++i) out.push_back({ in(i, u, zero), r * size(i, along), true });
            out.push_back({ b, rb, false });
        }
        // An end is flat: rows of balls across it, each touching it from within.
        const Fixed small = m_flat / F((kRows + 1) / 2);
        for (int64_t end : { static_cast<int64_t>(0), along })
        {
            const int64_t next = end ? end - 1 : 1;
            const Fixed r = small * size(end, along), t = r / far(mids[static_cast<size_t>(end)], mids[static_cast<size_t>(next)]);
            for (int64_t n = 0; n < kRows; ++n)
            {
                const Fixed v = small * F(n - (kRows - 1) / 2);
                Fixed u = Fixed::One();
                for (const Side& s : sides) if (s.nx > F(1, 1000)) u = Fixed::Min(u, (s.d - small - s.ny * v) / s.nx);
                if (u.raw < 0) u = zero;
                out.push_back({ between(in(end, -u, v), in(next, -u, v), t), r, true });
                out.push_back({ between(in(end, u, v), in(next, u, v), t), r, false });
            }
        }
        return out;
    }
    std::string Describe() const
    {
        const size_t n = Facets().size();
        std::lock_guard<std::mutex> g(m_mu);
        if (!m_made) return "seashell -";
        return "seashell " + GeometryFacets::Num(m_a) + " " + GeometryFacets::Num(m_b) + " " + GeometryFacets::Num(m_turns)
             + " " + std::to_string(n) + " " + GeometryFacets::Num(m_rise * Fixed::TwoPi()) + " " + GeometryFacets::Num(m_growth)
             + " " + GeometryFacets::Num(m_flat);
    }

private:
    void keep(const std::array<int64_t, 6>& w)
    {
        std::lock_guard<std::mutex> g(m_mu);
        m_made = true;
        m_a = Fixed::FromRaw(w[0]); m_b = Fixed::FromRaw(w[1]); m_turns = Fixed::FromRaw(w[2]);
        m_rise = Fixed::FromRaw(w[3]); m_growth = Fixed::FromRaw(w[4]); m_flat = Fixed::FromRaw(w[5]);
    }
    // The tube's rings, kAround points each, and their middles, stood on y = 0;
    // how many lengths it is from the first ring to the last.
    int64_t tube(std::vector<GeometryFacets::P>& rings, std::vector<GeometryFacets::P>& mids) const
    {
        using GeometryFacets::P;
        const Fixed sweep = Fixed::TwoPi() * m_turns;
        // kAlong a turn, rounded up, and never fewer than four.
        const Fixed rings_f = m_turns * GeometryFacets::F(kAlong);
        const int64_t along = std::max<int64_t>(4, (rings_f.raw + Fixed::ONE - 1) >> Fixed::SHIFT);
        rings.resize(static_cast<size_t>((along + 1) * kAround));
        mids.resize(static_cast<size_t>(along + 1));
        for (int64_t i = 0; i <= along; ++i)
        {
            const Fixed th = sweep * GeometryFacets::F(i, along);
            Fixed s, c;
            th.SinCos(s, c);
            const P m = centre(th);
            mids[static_cast<size_t>(i)] = m;
            const Fixed b = size(i, along);
            for (int64_t k = 0; k < kAround; ++k)
            {
                Fixed ps, pc;
                (Fixed::TwoPi() * GeometryFacets::F(k, kAround)).SinCos(ps, pc);
                // Out from the coil's axis by b cos phi, up it by b flat sin phi.
                rings[static_cast<size_t>(i * kAround + k)] = P{ m.x + b * pc * c, m.y + b * m_flat * ps, m.z + b * pc * s };
            }
        }
        // Stood on y = 0 by its lowest point as made, not as reckoned: Fixed's
        // sine of 3pi/2 is -1 to within its last bit, not always to the bit.
        Fixed lo = rings.front().y;
        for (const P& p : rings) lo = Fixed::Min(lo, p.y);
        for (P& p : rings) p.y -= lo;
        for (P& p : mids)  p.y -= lo;
        return along;
    }
    // The tube's own radius at a ring.
    Fixed size(int64_t i, int64_t along) const { return m_b * scale(Fixed::TwoPi() * m_turns * GeometryFacets::F(i, along)); }
    // How big the tube and its coil are at angle th, the mouth's 1: from
    // 1/growth at the tip, evenly.
    Fixed scale(Fixed th) const
    {
        if (!(m_growth > Fixed::One())) return Fixed::One();
        const Fixed tip = Fixed::One() / m_growth, sweep = Fixed::TwoPi() * m_turns;
        return tip + (Fixed::One() - tip) * th / sweep;
    }
    // The tube's middle at angle th round the coil. It rises its own radius
    // times the rise a radian: so much over the way from the tip, in closed
    // form (the integral of the even growth).
    GeometryFacets::P centre(Fixed th) const
    {
        Fixed s, c;
        th.SinCos(s, c);
        const Fixed k = scale(th);
        Fixed up = m_b * m_rise * th;
        if (m_growth > Fixed::One())
        {
            const Fixed tip = Fixed::One() / m_growth, sweep = Fixed::TwoPi() * m_turns;
            up = m_b * m_rise * (tip * th + (Fixed::One() - tip) * th * th / (sweep * GeometryFacets::F(2)));
        }
        return GeometryFacets::P{ m_a * k * c, m_b * k * m_flat + up, m_a * k * s };
    }

    mutable std::mutex m_mu;
    bool  m_made = false;
    Fixed m_a, m_b, m_turns;
    Fixed m_rise = GeometryFacets::F(35, 100), m_growth = Fixed::One(), m_flat = Fixed::One();
};

#endif // GEOMETRYPROVIDER_SEASHELL_H__
