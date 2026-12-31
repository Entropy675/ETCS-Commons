#ifndef KARTPROVIDER_KARTWORLD_H__
#define KARTPROVIDER_KARTWORLD_H__

#include "../../../ontology/Fixed.h"
#include "../../../ontology/OrderVector.h"
#include "KartWalls.h"

#include <deque>
#include <map>
#include <vector>

/*
 * THE WORLD A BATTLE STEPS: karts that slide on until something stops them,
 * against walls and blocks and each other. Physics is a provider's
 * (ontology/Causal.h), so this is kart's own: rows in the battle, in Fixed,
 * stepped by the battle and by nothing else. What is drawn is told where each
 * body stands (KartBattle, sayPosesLocked); nothing drawn is read back.
 *
 * A BODY is keyed by the node drawn for it. One with no shape is only a place
 * something is drawn at, and meets nothing. One that is `on` another stands in
 * its frame (a tyre) and sheds its heat into it.
 *
 * ITS ENERGY IS A LEDGER (OrderVector): what a push puts in is motion, what
 * the motion loses stays as heat, and heat leaves by its share a second. A
 * tyre's darkening of the road is that heat.
 *
 * ONE STEP: every free kart sheds, its tyres shed into it, and then each kart
 * is moved, in the order they were made: the same scripts make them on every
 * runtime, and a RID is not the same on two. A kart is its hull (KartHull) to
 * all it meets, part by part. It goes to the first wall in its way
 * (KartWalls), wherever in the step that is, so it passes through none; there
 * it loses the speed it has into the wall, but for what the two bounce, and
 * goes on along it with the rest of its step. Then the karts that met each other within the step part
 * and trade their speeds, and go on from there past the walls again.
 *
 * All of it is level. The way up and down is the battle's (groundLocked), so
 * nothing falls here, and no wall throws a kart up.
 */
struct KartBody : OrderVector
{
    enum Shape : uint8_t { None, Kart, Box };
    Shape     shape = None;
    Fixed     mass  = Fixed::One();
    Fixed     sheds = Fixed::Half();   // the share of its heat a second, as a rate
    Fixed     hx, hy, hz;              // a box's half extents
    Fixed     bounce;                  // [0,1]: the closing speed kept
    KartBody* on    = nullptr;         // whose frame it stands in
    bool      held  = true;            // never moves
    bool      said  = false;           // the node drawn for it has been told
    bool      shown = false;           // drawn between two steps by the frame edge (showLocked)
    Fixed     px, py, pz;              // where the step began
    // A kart's, set before the step: its shape, the way it points, how it
    // stands, and whether it is in the air.
    KartHull   hull;
    Fixed      sh, ch = Fixed::One();
    KartStance stance;
    bool       air = false;
    // ...and what the step says: the last wall it met, the way out of it, and
    // how far ahead of its middle it met it (behind it, under zero).
    bool       met = false;
    Fixed      nx, nz, lever;

    void Velocity(Fixed& vx, Fixed& vy, Fixed& vz) const { OrderVector::Velocity(mass, vx, vy, vz); }
    // The motion outright. What it loses stays as heat; it can gain only what is here.
    void SetVelocity(Fixed vx, Fixed vy, Fixed vz)
    {
        Rest();
        const Fixed v = Fixed::Length(vx, vy, vz), ke = Fixed::Min(Fixed::Half() * mass * v * v, energy);
        if (!ke.IsPositive()) return;
        energy -= ke;
        Impulse(vx, vy, vz, ke);
    }
    void TakeHeat(Fixed joules) { Absorb(joules); }

    // A direction of the world, in the frame this is turned to.
    void Into(Fixed& vx, Fixed& vy, Fixed& vz) const
    {
        OrderVector back;
        back.qx = -qx; back.qy = -qy; back.qz = -qz; back.qw = qw;
        back.RotateVector(vx, vy, vz);
    }
    void Extent(Fixed w, Fixed h, Fixed d)
    {
        hx = w * Fixed::Half(); hy = h * Fixed::Half(); hz = d * Fixed::Half();
        radius = Fixed::Length(hx, hy, hz);
    }
    // How far a point of a box's own frame is from its faces: under zero, inside.
    Fixed Gap(Fixed X, Fixed Y, Fixed Z) const
    {
        const Fixed a = X.Abs() - hx, b = Y.Abs() - hy, c = Z.Abs() - hz, o = Fixed::Zero();
        if (a.raw <= 0 && b.raw <= 0 && c.raw <= 0) return Fixed::Max(a, Fixed::Max(b, c));
        return Fixed::Length(Fixed::Max(a, o), Fixed::Max(b, o), Fixed::Max(c, o));
    }
};

class KartWorld
{
public:
    // The body of a node, made if it has none.
    KartBody* Of(ETCS::RID r)
    {
        if (!r) return nullptr;
        KartBody*& at = m_of[r];
        if (!at) { m_bodies.emplace_back(); at = &m_bodies.back(); at->rid = r; }
        return at;
    }
    const KartBody* Find(ETCS::RID r) const { auto it = m_of.find(r); return it == m_of.end() ? nullptr : it->second; }
    std::deque<KartBody>& All() { return m_bodies; }

    void Kart(KartBody& k, Fixed bounce) { k.shape = KartBody::Kart; k.bounce = bounce; m_karts.push_back(&k); }
    void Rides(KartBody& tyre, KartBody& kart, Fixed sheds) { tyre.on = &kart; tyre.sheds = sheds; if (sheds.IsPositive()) m_riders.push_back(&tyre); }

    // How far apart two karts are, level: the two parts of them that are nearest.
    static Fixed Apart(const KartBody& a, const KartBody& b)
    {
        Fixed nx, nz, least = Fixed::FromInt(1000);
        for (int i = 0; i < a.hull.count; ++i)
            for (int j = 0; j < b.hull.count; ++j)
                if (!a.hull.parts[i].inner && !b.hull.parts[j].inner)
                    least = Fixed::Min(least, apart(piece(a, i, a.x, a.z), piece(b, j, b.x, b.z), nx, nz));
        return least;
    }
    // Is one no higher than the other's top, and no lower than its feet?
    static bool Abreast(const KartBody& a, const KartBody& b)
    {
        const Fixed up = a.stance.feet - b.stance.feet;
        return up < b.hull.Height() && -up < a.hull.Height();
    }

    void Step(Fixed dt, const KartWalls& walls, Fixed wall_bounce)
    {
        for (KartBody* k : m_karts)
        {
            k->CommitShare(OrderVector::EmissionShare(dt, k->sheds), dt);
            k->px = k->x; k->py = k->y; k->pz = k->z;
            k->met = false;
            if (k->held) k->Rest(); else k->said = false;
        }
        for (KartBody* t : m_riders) t->on->TakeHeat(t->CommitShare(OrderVector::EmissionShare(dt, t->sheds), dt).energy);
        for (KartBody* k : m_karts) if (!k->held) go(*k, dt, walls, wall_bounce);
        for (size_t i = 0; i + 1 < m_karts.size(); ++i)
            for (size_t j = i + 1; j < m_karts.size(); ++j)
                if (!m_karts[i]->held || !m_karts[j]->held) knock(*m_karts[i], *m_karts[j], dt, walls, wall_bounce);
    }

private:
    static Fixed slack()  { return Fixed::FromRaw(Fixed::ONE >> 10); }
    // One found in another -- turned into it, dropped beside it -- comes out this far a step at most.
    static Fixed easing() { return Fixed::FromInt(1) / Fixed::FromInt(10); }

    // This near a wall, a kart that points into it is on it.
    static Fixed beside() { return Fixed::FromInt(3) / Fixed::FromInt(100); }

    static KartPiece piece(const KartBody& k, int i, Fixed x, Fixed z) { return k.hull.At(i, x, z, k.sh, k.ch); }
    static Fixed apart(const KartPiece& a, const KartPiece& b, Fixed& nx, Fixed& nz) { return a.plan.Gap(b.plan, nx, nz) - a.round - b.round; }
    // Could a kart come by a wall this near, whatever its height? By its outline.
    static bool far(const KartWall& w, const KartBody& k, Fixed x, Fixed z, Fixed length)
    {
        if (w.kind != KartWall::Block && w.kind != KartWall::Ramp && w.kind != KartWall::Tube) return false;
        Fixed nx, nz;
        return k.hull.Outline(x, z, k.sh, k.ch).Gap(w.plan, nx, nz) - k.hull.round - Fixed::Max(w.r0, w.r1) > length + easing() + easing();
    }

    /*
     * WHEN TWO FIRST TOUCH in a straight way: the share of it gone, or false.
     * `gap` of a share is how far apart they are, a curve that falls and then
     * rises, so one that is out at both ends is closed in on by thirds.
     */
    template <typename Gap>
    static bool first(Gap gap, Fixed length, Fixed& when)
    {
        const Fixed zero = Fixed::Zero(), one = Fixed::One();
        const Fixed g0 = gap(zero);
        if (!(g0 > slack())) { when = zero; return true; }
        auto close = [&](Fixed closed) {
            Fixed open = zero;
            for (int i = 0; i < 16; ++i)
            {
                const Fixed mid = (open + closed) * Fixed::Half();
                if (gap(mid).IsPositive()) open = mid; else closed = mid;
            }
            when = open;
            return true;
        };
        const Fixed g1 = gap(one);
        if (!g1.IsPositive()) return close(one);
        if (g0 + g1 > length) return false;
        Fixed lo = zero, hi = one;
        for (int i = 0; i < 24; ++i)
        {
            const Fixed third = (hi - lo) / Fixed::FromInt(3), m1 = lo + third, m2 = hi - third, h1 = gap(m1), h2 = gap(m2);
            if (!h1.IsPositive()) return close(m1);
            if (!h2.IsPositive()) return close(m2);
            if (h1 < h2) hi = m2; else lo = m1;
        }
        return false;
    }

    /*
     * A KART GOES ON for `dt` from where it is. What it is in already it is
     * eased out of; then it is wall after wall, the soonest first. A corner
     * takes two or three of them; what is left of the step after kContacts is
     * not gone.
     */
    static constexpr int kContacts = 4;
    void go(KartBody& k, Fixed dt, const KartWalls& walls, Fixed wall_bounce)
    {
        const Fixed zero = Fixed::Zero(), one = Fixed::One();
        Fixed vx, vy, vz, nx, nz, x = k.x, z = k.z;
        k.Velocity(vx, vy, vz);
        // The way it goes this step. In the air a wall it cannot bounce off only
        // holds it back: it keeps its speed, and goes on once it is over it.
        Fixed mx = vx, mz = vz;
        const Fixed most = Fixed::Length(mx, zero, mz) * dt;
        walls.Near(x, z, most + k.hull.Width() + k.hull.Length() + easing(), k.stance, k.hull.Height(), m_near);
        size_t near = 0;
        for (const KartWall* w : m_near) if (!far(*w, k, x, z, most)) m_near[near++] = w;
        m_near.resize(near);
        for (const KartWall* w : m_near)
            for (int i = 0; i < k.hull.count; ++i)
            {
                if (k.hull.parts[i].inner && w->kind != KartWall::Tube) continue;
                const KartPiece p = piece(k, i, x, z);
                const Fixed in = -walls.Gap(*w, p, k.stance, nx, nz);
                if (!(in > slack()) || !walls.Stands(*w, p, nx, nz, k.stance)) continue;
                KartWalls::Face(*w, p, nx, nz);
                const Fixed by = Fixed::Min(in, easing());
                x += nx * by; z += nz * by;
            }
        Fixed left = dt;
        for (int i = 0; i < kContacts && left.IsPositive(); ++i)
        {
            const Fixed dx = mx * left, dz = mz * left, length = Fixed::Length(dx, zero, dz);
            if (!length.IsPositive()) break;
            const KartWall* at = nullptr;
            Fixed soonest = one, cx = zero, cz = zero;
            int part = 0;
            for (const KartWall* w : m_near)
                for (int j = 0; j < k.hull.count; ++j)
                {
                    if (k.hull.parts[j].inner && w->kind != KartWall::Tube) continue;
                    Fixed when;
                    auto gap = [&](Fixed t) { return walls.Gap(*w, piece(k, j, x + dx * t, z + dz * t), k.stance, nx, nz); };
                    if (!first(gap, length, when)) continue;
                    // One it may be over where it meets it, and not further on: a
                    // ramp's side, going up it. Tried in quarters of what is left.
                    const Fixed quarter = (one - when) / Fixed::FromInt(4);
                    for (int q = 0; q <= 4 && (!at || when < soonest); ++q, when += quarter)
                    {
                        if (gap(when) > slack()) break;
                        const KartPiece there = piece(k, j, x + dx * when, z + dz * when);
                        const bool stands = walls.Stands(*w, there, nx, nz, k.stance);
                        KartWalls::Face(*w, there, nx, nz);
                        if (!(dx * nx + dz * nz < -Fixed::FromRaw(Fixed::ONE >> 20))) break;
                        if (!stands) continue;
                        at = w; part = j; soonest = when; cx = nx; cz = nz;
                        break;
                    }
                }
            x += dx * soonest; z += dz * soonest;
            left = left * (one - soonest);
            if (!at) break;
            const bool bounces = at->kind == KartWall::Block;
            // It bounces as it hits squarely: by what goes into the wall past
            // what goes along it, so one that comes in flatter than half way slides.
            const KartPiece there = piece(k, part, x, z);
            Fixed ax, az;
            KartWalls::Aside(*at, there, k.hull, k.sh, k.ch, cx, cz, ax, az);
            const Fixed into = Fixed::Max(zero, -(mx * ax + mz * az)), along = (mx * az - mz * ax).Abs();
            Fixed back = bounces ? (k.bounce + wall_bounce) * Fixed::Half() * Fixed::Max(zero, into - along) : zero;
            if (back < slack()) back = zero;
            mx += ax * (into + back); mz += az * (into + back);
            // Turned aside, it still does not go into what it met.
            const Fixed still = Fixed::Min(zero, mx * cx + mz * cz);
            mx -= cx * still; mz -= cz * still;
            if (!k.air || bounces) { vx = mx; vz = mz; k.SetVelocity(vx, zero, vz); }
            touch(k, there, cx, cz);
        }
        // One it is right beside and still points into is met, though this step
        // came to no closer: its end stays on it, and does not grip between.
        if (!k.met && !k.air)
            for (size_t i = 0; i < m_near.size() && !k.met; ++i)
                for (int j = 0; j < k.hull.count && !k.met; ++j)
                {
                    const KartWall& w = *m_near[i];
                    if (k.hull.parts[j].inner && w.kind != KartWall::Tube) continue;
                    const KartPiece p = piece(k, j, x, z);
                    if (walls.Gap(w, p, k.stance, nx, nz) > beside() || !walls.Stands(w, p, nx, nz, k.stance)) continue;
                    KartWalls::Face(w, p, nx, nz);
                    if ((mx * k.sh + mz * k.ch) * (nx * k.sh + nz * k.ch) < zero) touch(k, p, nx, nz);
                }
        k.PlaceAt(x, k.y, z);
    }

    // It met a wall that faces (nx, nz), and how far ahead of its middle its
    // outline is the nearest to it: the end that the wall leads along.
    static void touch(KartBody& k, const KartPiece& p, Fixed nx, Fixed nz)
    {
        Fixed px, pz;
        k.hull.Outline(p.x, p.z, k.sh, k.ch).Furthest(-nx, -nz, px, pz);
        k.met = true; k.nx = nx; k.nz = nz;
        k.lever = (px - p.x) * k.sh + (pz - p.z) * k.ch;
    }

    // Two karts: back to where they first touched in the step, what one had
    // toward the other handed over by their shares of the mass but for what the
    // bounce loses, and on from there. What one is given it is given as energy;
    // what the other lost past that is its heat. Two in one another are eased
    // apart, by the same shares.
    void knock(KartBody& a, KartBody& b, Fixed dt, const KartWalls& walls, Fixed wall_bounce)
    {
        const Fixed zero = Fixed::Zero(), one = Fixed::One();
        if (!Abreast(a, b)) return;
        const Fixed ax0 = a.px - b.px, az0 = a.pz - b.pz, dx = a.x - b.x - ax0, dz = a.z - b.z - az0;   // a, seen from b
        const Fixed length = Fixed::Length(dx, zero, dz), near = a.hull.Width() + a.hull.Length() + b.hull.Width() + b.hull.Length() + length;
        if ((a.x - b.x).Abs() > near || (a.z - b.z).Abs() > near) return;
        // Where they meet is between two parts; the way they part is between
        // the two karts whole, so a wheel does not hold on to another's.
        Fixed nx, nz, when = one, in = zero;
        bool met = false;
        for (int i = 0; i < a.hull.count; ++i)
            for (int j = 0; j < b.hull.count; ++j)
            {
                if (a.hull.parts[i].inner || b.hull.parts[j].inner) continue;
                const KartPiece pb = piece(b, j, zero, zero);
                auto gap = [&](Fixed t) { return apart(piece(a, i, ax0 + dx * t, az0 + dz * t), pb, nx, nz); };
                Fixed at;
                if (!first(gap, length, at) || (met && at > when)) continue;
                const Fixed deep = -gap(at);
                in = met && at == when ? Fixed::Max(in, deep) : deep;
                when = at; met = true;
            }
        if (!met) return;
        a.hull.Outline(ax0 + dx * when, az0 + dz * when, a.sh, a.ch).Gap(b.hull.Outline(zero, zero, b.sh, b.ch), nx, nz);
        const Fixed both = a.mass + b.mass;
        const Fixed sa = a.held ? zero : b.held ? one : b.mass / both, sb = one - sa;
        Fixed ax, ay, az, bx, by, bz;
        a.Velocity(ax, ay, az);
        b.Velocity(bx, by, bz);
        const Fixed vn = (ax - bx) * nx + (az - bz) * nz;
        const Fixed ease = in > slack() ? Fixed::Min(in, easing()) : zero;
        if (vn.raw >= 0 && ease.IsZero()) return;
        if (vn.raw < 0)
        {
            const Fixed j = -vn * (one + (a.bounce + b.bounce) * Fixed::Half());
            const Fixed was = a.KineticEnergy() + b.KineticEnergy();
            const Fixed heat = a.Heat() + b.Heat();
            ax += nx * j * sa; az += nz * j * sa;
            bx -= nx * j * sb; bz -= nz * j * sb;
            auto motion = [](const KartBody& k, Fixed x, Fixed z) { const Fixed v = Fixed::Length(x, Fixed::Zero(), z); return Fixed::Half() * k.mass * v * v; };
            const Fixed ea = motion(a, ax, az), eb = motion(b, bx, bz);
            const Fixed lost = Fixed::Max(zero, was - ea - eb) + heat;
            a.energy = ea + lost * Fixed::Half();
            b.energy = eb + lost * Fixed::Half();
            a.SetVelocity(ax, zero, az);
            b.SetVelocity(bx, zero, bz);
        }
        else when = one;
        auto on = [&](KartBody& k, Fixed way, Fixed share) {
            if (k.held) return;
            k.PlaceAt(k.px + (k.x - k.px) * when + nx * way * ease * share, k.y, k.pz + (k.z - k.pz) * when + nz * way * ease * share);
            if (when < one) go(k, dt * (one - when), walls, wall_bounce);
        };
        on(a, one, sa);
        on(b, -one, sb);
        a.said = b.said = false;
    }

    std::deque<KartBody>           m_bodies;   // in the order made; none ever moves
    std::map<ETCS::RID, KartBody*> m_of;
    std::vector<KartBody*>         m_karts, m_riders;
    std::vector<const KartWall*>   m_near;    // go's own
};

#endif // KARTPROVIDER_KARTWORLD_H__
