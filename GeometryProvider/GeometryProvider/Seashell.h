#ifndef GEOMETRYPROVIDER_SEASHELL_H__
#define GEOMETRYPROVIDER_SEASHELL_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include "Facets.h"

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
 * `a` must be more than `b`, or the tube runs through its own axis. A flat
 * coil may lie on itself (a tube over the last one): the solid is the two,
 * as a heap's grains are. Kept to kMaxTurns; the tube is kAround facets round
 * and kAlong a turn.
 *
 * The six numbers are the value behind "seashell" (Fixed words: a, b, turns,
 * rise a radian in tube radii, growth, flat); the facets are derived, bound
 * behind "surface".
 */
class Seashell : public DeletableBase<Seashell>
{
public:
    WIRE_TYPE_IDENTITY(Seashell);

    static constexpr int64_t kMaxTurns = 8;
    static constexpr int64_t kAround   = 12;
    static constexpr int64_t kAlong    = 24;

    Seashell()
    {
        bindValue(ETCS::Buffer("surface"), ETCS::Entity::ValueBinding{
            this,
            [](void* self, std::string& out) { GeometryFacets::Pack(static_cast<Seashell*>(self)->Facets(), out); },
            [](void* self, const std::string& in) { std::string now; GeometryFacets::Pack(static_cast<Seashell*>(self)->Facets(), now); return now == in; },
            [](void* self) { return static_cast<Seashell*>(self)->digest(); } });
    }
    bool DeleteConcrete() override { return true; }

    void onValue(const ETCS::Buffer& key, const std::string* value) override
    {
        if (std::string_view(key.c_str()) != "seashell") return;
        int64_t w[6];
        std::lock_guard<std::mutex> g(m_mu);
        m_made = GeometryFacets::ReadWords(value, w, 6);
        if (m_made)
        {
            m_a = Fixed::FromRaw(w[0]); m_b = Fixed::FromRaw(w[1]); m_turns = Fixed::FromRaw(w[2]);
            m_rise = Fixed::FromRaw(w[3]); m_growth = Fixed::FromRaw(w[4]); m_flat = Fixed::FromRaw(w[5]);
        }
    }

    // "" when taken; why not, otherwise. Create and SetParams are one act:
    // Create also says the entity is in use (the "active" flag).
    std::string SetParams(float a, float b, float turns)
    {
        if (!(a > 0.0f) || !(b > 0.0f) || !(turns > 0.0f)) return "a, b and turns must be above 0";
        if (!(a > b)) return "a must be more than b (the tube would run through its axis)";
        if (turns > static_cast<float>(kMaxTurns)) return "turns must be " + std::to_string(kMaxTurns) + " or fewer";
        // Its form kept, or as made.
        Fixed rise = GeometryFacets::F(35, 100), growth = Fixed::One(), flat = Fixed::One();
        { std::lock_guard<std::mutex> g(m_mu); if (m_made) { rise = m_rise; growth = m_growth; flat = m_flat; } }
        this->addTag("seashell", GeometryFacets::Words({ Fixed::From(a).raw, Fixed::From(b).raw, Fixed::From(turns).raw,
                                                         rise.raw, growth.raw, flat.raw }));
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
        this->addTag("seashell", GeometryFacets::Words({ w[0], w[1], w[2], rise.raw, Fixed::From(growth).raw, Fixed::From(flat).raw }));
        return "";
    }
    std::string Create(float a, float b, float turns)
    {
        const std::string why = SetParams(a, b, turns);
        if (why.empty()) this->addTag("active");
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
        const Fixed sweep = Fixed::TwoPi() * m_turns;
        // kAlong a turn, rounded up, and never fewer than four.
        const Fixed rings_f = m_turns * GeometryFacets::F(kAlong);
        const int64_t along = std::max<int64_t>(4, (rings_f.raw + Fixed::ONE - 1) >> Fixed::SHIFT);
        std::vector<P> rings(static_cast<size_t>((along + 1) * kAround));
        std::vector<P> mids(static_cast<size_t>(along + 1));
        for (int64_t i = 0; i <= along; ++i)
        {
            const Fixed th = sweep * GeometryFacets::F(i, along);
            Fixed s, c;
            th.SinCos(s, c);
            const P m = centre(th);
            mids[static_cast<size_t>(i)] = m;
            const Fixed b = m_b * scale(th);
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
    uint64_t digest() const
    {
        std::lock_guard<std::mutex> g(m_mu);
        const int64_t w[6] = { m_made ? m_a.raw : -1, m_b.raw, m_turns.raw, m_rise.raw, m_growth.raw, m_flat.raw };
        return XXH3_64bits(w, sizeof w);
    }

    mutable std::mutex m_mu;
    bool  m_made = false;
    Fixed m_a, m_b, m_turns;
    Fixed m_rise = GeometryFacets::F(35, 100), m_growth = Fixed::One(), m_flat = Fixed::One();
};

#endif // GEOMETRYPROVIDER_SEASHELL_H__
