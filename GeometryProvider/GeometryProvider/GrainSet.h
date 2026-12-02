#ifndef GEOMETRYPROVIDER_GRAINSET_H__
#define GEOMETRYPROVIDER_GRAINSET_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include "Facets.h"

#include <mutex>
#include <string>
#include <vector>

/*
 * ── GrainSet ───────────────────────────────────────────────────────────────
 *
 * Grains dropped together, and the HEAP THEY SETTLE INTO: that heap is this
 * type's shape (Facets.h). A heap of a granular material stands at its angle
 * of repose and no steeper -- that is what the angle is -- so the shape is a
 * cone of kSides faces, each face at exactly the grains' angle of repose
 * (their mean, weighed by volume), holding all their volume at random close
 * packing (kPacking of the heap is grain). It stands on y = 0 about where the
 * grains were dropped (the middle of them, weighed by volume); where each one
 * was dropped says no more than that, since they all fall.
 *
 * A GRAIN COMES IN TWO WAYS: SpawnGrain makes one here, of the set's own
 * material (SetRepose: the angle grains spawned after it lie at), and
 * AddGrain takes a Grain entity's numbers by RID -- a copy, as the line meant
 * them. Either way the grain is a row of the value behind "grains" (Fixed
 * words: x y z radius repose), and the default repose is the value behind
 * "repose". The heap is derived, bound behind "surface".
 *
 * Observe answers the heap: "heap <grains> <x> <z> <radius> <height> <repose>".
 */
class GrainSet : public DeletableBase<GrainSet>
{
public:
    WIRE_TYPE_IDENTITY(GrainSet);

    static constexpr int64_t kSides     = 24;
    static constexpr size_t  kMaxGrains = 1024;
    static Fixed Packing() { return GeometryFacets::F(64, 100); }

    GrainSet()
    {
        bindValue(ETCS::Buffer("surface"), ETCS::Entity::ValueBinding{
            this,
            [](void* self, std::string& out) { GeometryFacets::Pack(static_cast<GrainSet*>(self)->Facets(), out); },
            [](void* self, const std::string& in) { std::string now; GeometryFacets::Pack(static_cast<GrainSet*>(self)->Facets(), now); return now == in; },
            [](void* self) { return static_cast<GrainSet*>(self)->digest(); } });
    }
    bool DeleteConcrete() override { return true; }

    void onValue(const ETCS::Buffer& key, const std::string* value) override
    {
        const std::string_view k(key.c_str());
        std::lock_guard<std::mutex> g(m_mu);
        if (k == "grains")
        {
            m_grains.clear();
            if (!value || value->size() % 40 != 0) return;
            size_t at = 0;
            for (size_t i = 0; i < value->size() / 40; ++i)
            {
                int64_t w[5];
                for (int64_t& x : w) ETCS::Entity::getWord(*value, at, x);
                m_grains.push_back(Row{ Fixed::FromRaw(w[0]), Fixed::FromRaw(w[1]), Fixed::FromRaw(w[2]), Fixed::FromRaw(w[3]), Fixed::FromRaw(w[4]) });
            }
        }
        else if (k == "repose")
        {
            int64_t w[1];
            m_repose = GeometryFacets::ReadWords(value, w, 1) ? Fixed::FromRaw(w[0]) : GeometryFacets::F(30);
        }
    }

    // A set with no grains. Again: empty again.
    void Create()
    {
        this->addTag("grains", std::string());
        this->addTag("active");
    }
    std::string SetRepose(float deg)
    {
        if (!(deg > 0.0f) || !(deg < 90.0f)) return "repose must be between 0 and 90 degrees";
        this->addTag("repose", GeometryFacets::Words({ Fixed::From(deg).raw }));
        return "";
    }
    // "" when taken, with how many there are now; why not, otherwise.
    std::string SpawnGrain(float x, float y, float z, float r, size_t& count)
    {
        if (!(r > 0.0f)) return "radius must be above 0";
        Fixed repose;
        { std::lock_guard<std::mutex> g(m_mu); repose = m_repose; }
        return append(Row{ Fixed::From(x), Fixed::From(y), Fixed::From(z), Fixed::From(r), repose }, count);
    }
    std::string AddGrain(ETCS::RID grain, float x, float y, float z, size_t& count)
    {
        ETCS::Entity* e = grain ? ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), grain) : nullptr;
        if (!e || e->getSourceTag() != ETCS::Buffer("Grain")) return "not a GeometryProvider::Grain";
        std::string v;
        int64_t w[3];
        if (!e->valueOf(ETCS::Buffer("grain"), v) || !GeometryFacets::ReadWords(&v, w, 3)) return "that grain is not made yet (Create it)";
        return append(Row{ Fixed::From(x), Fixed::From(y), Fixed::From(z), Fixed::FromRaw(w[0]), Fixed::FromRaw(w[1]) }, count);
    }

    // The heap, as it settles: false with no grains.
    struct Heap { size_t grains = 0; Fixed x, z, radius, height, repose; };
    bool Settle(Heap& h) const
    {
        std::lock_guard<std::mutex> g(m_mu);
        return settleLocked(h);
    }

    GeometryFacets::List Facets() const
    {
        using GeometryFacets::P;
        GeometryFacets::List out;
        Heap h;
        if (!Settle(h)) return out;
        const P apex{ h.x, h.height, h.z }, inside{ h.x, h.height / GeometryFacets::F(4), h.z };
        std::vector<P> ring(static_cast<size_t>(kSides));
        for (int64_t i = 0; i < kSides; ++i) ring[static_cast<size_t>(i)] = GeometryFacets::Around(h.x, Fixed::Zero(), h.z, h.radius, i, kSides);
        for (size_t i = 0; i < ring.size(); ++i) GeometryFacets::Add(out, ring[i], ring[(i + 1) % ring.size()], apex, inside);
        for (size_t i = 1; i + 1 < ring.size(); ++i) GeometryFacets::Add(out, ring[0], ring[i], ring[i + 1], inside);
        return out;
    }
    std::string Observe() const
    {
        Heap h;
        if (!Settle(h)) return "heap 0";
        return "heap " + std::to_string(h.grains) + " " + GeometryFacets::Num(h.x) + " " + GeometryFacets::Num(h.z) + " "
             + GeometryFacets::Num(h.radius) + " " + GeometryFacets::Num(h.height) + " " + GeometryFacets::Num(h.repose);
    }
    std::string Describe() const
    {
        std::lock_guard<std::mutex> g(m_mu);
        return "grainset " + std::to_string(m_grains.size()) + " " + GeometryFacets::Num(m_repose);
    }

private:
    struct Row { Fixed x, y, z, r, repose; };

    std::string append(const Row& row, size_t& count)
    {
        std::string v;
        {
            std::lock_guard<std::mutex> g(m_mu);
            if (m_grains.size() >= kMaxGrains) return "a set holds " + std::to_string(kMaxGrains) + " grains at most";
            for (const Row& r : m_grains) for (Fixed f : { r.x, r.y, r.z, r.r, r.repose }) ETCS::Entity::putWord(v, f.raw);
            count = m_grains.size() + 1;
        }
        for (Fixed f : { row.x, row.y, row.z, row.r, row.repose }) ETCS::Entity::putWord(v, f.raw);
        this->addTag("grains", v);
        return "";
    }

    bool settleLocked(Heap& h) const
    {
        using GeometryFacets::F;
        if (m_grains.empty()) return false;
        // Volume, and the volume-weighted middle and repose.
        Fixed vol, sx, sz, sr;
        const Fixed four_thirds_pi = F(4, 3) * Fixed::Pi();
        for (const Row& g : m_grains)
        {
            const Fixed v = four_thirds_pi * g.r * g.r * g.r;
            vol += v; sx += v * g.x; sz += v * g.z; sr += v * g.repose;
        }
        if (!vol.IsPositive()) return false;
        h.grains = m_grains.size();
        h.x = sx / vol; h.z = sz / vol; h.repose = sr / vol;
        // The heap's own volume, then the cone of kSides faces at the repose
        // that holds it: a face rises tan(repose) per unit in from its edge,
        // so the height is the apothem times that, and the volume is a third
        // of the base's area times the height:
        //   R^3 = 3V / ((n/2) sin(2pi/n) cos(pi/n) tan(repose))
        const Fixed heap = vol / Packing();
        Fixed rs, rc, s2, c2, s1, c1;
        (Fixed::Pi() * h.repose / F(180)).SinCos(rs, rc);
        (Fixed::TwoPi() / F(kSides)).SinCos(s2, c2);
        (Fixed::Pi() / F(kSides)).SinCos(s1, c1);
        const Fixed tan = rs / rc;
        const Fixed shape = F(kSides, 2) * s2 * c1 * tan;
        h.radius = GeometryFacets::Cbrt(F(3) * heap / shape);
        h.height = h.radius * c1 * tan;
        return true;
    }
    uint64_t digest() const
    {
        std::lock_guard<std::mutex> g(m_mu);
        uint64_t d = XXH3_64bits(&m_repose.raw, sizeof m_repose.raw);
        for (const Row& r : m_grains) { const int64_t w[5] = { r.x.raw, r.y.raw, r.z.raw, r.r.raw, r.repose.raw }; d = XXH3_64bits_withSeed(w, sizeof w, d); }
        return d;
    }

    mutable std::mutex m_mu;
    std::vector<Row>   m_grains;
    Fixed              m_repose = GeometryFacets::F(30);   // what grains spawned now lie at (SetRepose)
};

#endif // GEOMETRYPROVIDER_GRAINSET_H__
