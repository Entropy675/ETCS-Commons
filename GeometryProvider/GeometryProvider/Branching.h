#ifndef GEOMETRYPROVIDER_BRANCHING_H__
#define GEOMETRYPROVIDER_BRANCHING_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include "Facets.h"

#include <deque>
#include <mutex>
#include <string>
#include <vector>

/*
 * ── Branching ──────────────────────────────────────────────
 *
 * A TREE GROWN FROM A SEED: `branches` first branches out round a point -- a
 * little up to well up -- then one step of every live branch in turn (so
 * they grow together) until `steps` steps: each a fifth of the reach, turned
 * a little, costing what it goes, and now and then a fork off its way with
 * most of what it has (less often the deeper it is). At a reach of one, about
 * (0, 0, 0), heading out round +y. Fire is one (KartProvider's bursts); a
 * crack, a root, a coral, lightning are others -- the shape is the module's,
 * what it is is its user's.
 *
 * IN THE ROWS' OWN INTEGERS (ontology/Fixed.h), and the dice its own
 * (xorshift, as KartArms' are), so a seed grows the same tree to the bit on
 * every runtime: a burst's fire does the same damage everywhere it is played.
 *
 * READ OFF THE TAG SURFACE, by another module, as a shape's facets are: the
 * steps are the value bound behind "branches", derived on demand from the
 * form a verb set (the "branching" words: branches, steps, seed), never kept
 * twice. The word layout is
 *
 *     <n> then, per step, x0 y0 z0 x1 y1 z1 e0 e1 d0 from
 *     then <k> and the k first branches' bearings
 *
 * each an int64 Fixed raw (`from` an index, -1 for a first branch's first
 * step), little-endian (Entity::putWord). e0/e1 are what the branch carries
 * at the step's two ends (1 at the root, 0 spent), d0 the way it has come.
 */
class Branching : public DeletableBase<Branching>
{
public:
    WIRE_TYPE_IDENTITY(Branching);

    static constexpr int64_t kMaxBranches = 32;
    static constexpr int64_t kMaxSteps    = 512;

    struct Step { Fixed x0, y0, z0, x1, y1, z1, e0, e1, d0; int64_t from = -1; };

    Branching()
    {
        bindValue(ETCS::Buffer("branches"), ETCS::Entity::ValueBinding{
            this,
            [](void* self, std::string& out) { static_cast<Branching*>(self)->pack(out); },
            [](void* self, const std::string& in) { std::string now; static_cast<Branching*>(self)->pack(now); return now == in; },
            [](void* self) { return static_cast<Branching*>(self)->digest(); } });
    }
    bool DeleteConcrete() override { return true; }

    void onValue(const ETCS::Buffer& key, const std::string* value) override
    {
        if (std::string_view(key.c_str()) != "branching") return;
        int64_t w[3];
        std::lock_guard<std::mutex> g(m_mu);
        m_made = GeometryFacets::ReadWords(value, w, 3);
        if (m_made) { m_branches = w[0]; m_steps = w[1]; m_seed = static_cast<uint64_t>(w[2]); }
    }

    // Create <branches> <steps>: "" when taken; why not, otherwise. Grown from seed 1
    // until Grow says another.
    std::string Create(int64_t branches, int64_t steps)
    {
        if (branches < 1 || branches > kMaxBranches) return "branches must be 1 to " + std::to_string(kMaxBranches);
        if (steps < branches || steps > kMaxSteps) return "steps must be at least the branches and at most " + std::to_string(kMaxSteps);
        uint64_t seed = 1;
        { std::lock_guard<std::mutex> g(m_mu); if (m_made) seed = m_seed; }
        this->addTag("branching", GeometryFacets::Words({ branches, steps, static_cast<int64_t>(seed) }));
        this->addTag("active");
        return "";
    }
    // Grow <seed>: the same form, from this seed. "" when taken.
    std::string Grow(uint64_t seed)
    {
        int64_t b = 0, s = 0;
        {
            std::lock_guard<std::mutex> g(m_mu);
            if (!m_made) return "Create it first";
            b = m_branches; s = m_steps;
        }
        this->addTag("branching", GeometryFacets::Words({ b, s, static_cast<int64_t>(seed) }));
        return "";
    }
    // The tree as grown: its steps, and the first branches' bearings.
    void Tree(std::vector<Step>& steps, std::vector<Fixed>& bearings) const
    {
        int64_t nb = 0, ns = 0; uint64_t seed = 1;
        {
            std::lock_guard<std::mutex> g(m_mu);
            if (!m_made) { steps.clear(); bearings.clear(); return; }
            nb = m_branches; ns = m_steps; seed = m_seed;
        }
        grow(nb, ns, seed, steps, bearings);
    }
    std::string Describe() const
    {
        std::vector<Step> st; std::vector<Fixed> az;
        Tree(st, az);
        std::lock_guard<std::mutex> g(m_mu);
        if (!m_made) return "branching -";
        return "branching " + std::to_string(m_branches) + " " + std::to_string(m_steps) + " " + std::to_string(m_seed)
             + " " + std::to_string(st.size());
    }

    // The dice: xorshift64, as KartArms::Next.
    static uint64_t Next(uint64_t& s)
    {
        s ^= s >> 12; s ^= s << 25; s ^= s >> 27;
        return s * 2685821657736338717ull;
    }

private:
    static Fixed F(int64_t n, int64_t d = 1) { return GeometryFacets::F(n, d); }
    static void unitize(Fixed& x, Fixed& y, Fixed& z)
    {
        const Fixed l = Fixed::Length(x, y, z);
        if (!l.IsPositive()) { x = Fixed::Zero(); y = Fixed::One(); z = Fixed::Zero(); return; }
        x = x / l; y = y / l; z = z / l;
    }
    /*
     * THE GROWTH -- as KartBattle grew its fire's trees before this module held it:
     * the first branches round the point, then one step of every live branch in turn
     * until `steps`; each step a fifth of the reach, turned a little, costing what it
     * goes; a fork now and then off its way with seven tenths of what it has.
     */
    static void grow(int64_t branches, int64_t steps, uint64_t seed, std::vector<Step>& out, std::vector<Fixed>& az)
    {
        out.clear(); az.clear();
        uint64_t r = seed | 1;
        auto unit = [&r]() { return F(static_cast<int64_t>(Next(r) % 2001) - 1000, 1000); };   // -1..1
        struct Tip { Fixed x, y, z, dx, dy, dz, e, d; int depth; int64_t from; };
        std::deque<Tip> tips;
        const Fixed step = F(1, 5);
        for (int64_t k = 0; k < branches; ++k)
        {
            Fixed sn, cs;
            const Fixed bearing = Fixed::TwoPi() * (F(k) + unit() * F(3, 10)) / F(branches);
            bearing.SinCos(sn, cs);
            az.push_back(bearing);
            Tip t{ Fixed::Zero(), Fixed::Zero(), Fixed::Zero(), sn, F(1, 10) + (unit() + Fixed::One()) * F(3, 10), cs,
                   Fixed::One(), Fixed::Zero(), 0, -1 };
            unitize(t.dx, t.dy, t.dz);
            tips.push_back(t);
        }
        while (!tips.empty() && static_cast<int64_t>(out.size()) < steps)
        {
            Tip t = tips.front(); tips.pop_front();
            Fixed dx = t.dx + unit() * F(35, 100), dy = t.dy + unit() * F(25, 100), dz = t.dz + unit() * F(35, 100);
            unitize(dx, dy, dz);
            const Fixed go = Fixed::Min(step, t.e);
            Step st;
            st.x0 = t.x; st.y0 = t.y; st.z0 = t.z;
            t.x += dx * go; t.y += dy * go; t.z += dz * go;
            st.x1 = t.x; st.y1 = t.y; st.z1 = t.z;
            st.e0 = t.e; st.e1 = t.e - go; st.d0 = t.d; st.from = t.from;
            out.push_back(st);
            t.e -= go; t.d += go; t.dx = dx; t.dy = dy; t.dz = dz; t.from = static_cast<int64_t>(out.size()) - 1;
            if (!t.e.IsPositive()) continue;
            if (t.depth < 3 && t.e > F(1, 4) && static_cast<int>(Next(r) % 100) < 30 - t.depth * 8)
            {
                Tip c = t;
                c.depth = t.depth + 1;
                c.e = t.e * F(7, 10);
                c.dx = t.dx + unit() * F(9, 10); c.dy = t.dy + unit() * F(6, 10); c.dz = t.dz + unit() * F(9, 10);
                unitize(c.dx, c.dy, c.dz);
                tips.push_back(c);
            }
            tips.push_back(t);
        }
    }
    void pack(std::string& out) const
    {
        std::vector<Step> st; std::vector<Fixed> az;
        Tree(st, az);
        out.clear();
        ETCS::Entity::putWord(out, static_cast<int64_t>(st.size()));
        for (const Step& s : st)
        {
            for (Fixed f : { s.x0, s.y0, s.z0, s.x1, s.y1, s.z1, s.e0, s.e1, s.d0 }) ETCS::Entity::putWord(out, f.raw);
            ETCS::Entity::putWord(out, s.from);
        }
        ETCS::Entity::putWord(out, static_cast<int64_t>(az.size()));
        for (Fixed f : az) ETCS::Entity::putWord(out, f.raw);
    }
    uint64_t digest() const
    {
        std::lock_guard<std::mutex> g(m_mu);
        const int64_t w[4] = { m_made ? 1 : 0, m_branches, m_steps, static_cast<int64_t>(m_seed) };
        return XXH3_64bits(w, sizeof w);
    }

    mutable std::mutex m_mu;
    bool     m_made = false;
    int64_t  m_branches = 0, m_steps = 0;
    uint64_t m_seed = 1;
};

#endif // GEOMETRYPROVIDER_BRANCHING_H__
