#ifndef KARTPROVIDER_KARTWALLS_H__
#define KARTPROVIDER_KARTWALLS_H__

#include "KartArena.h"
#include "KartHull.h"

#include <vector>

/*
 * WHAT STANDS UP IN A KART'S WAY, from above: a block's four sides, a ramp's
 * and an arc's sides and the end that drops, a pit's sides from inside it, and
 * the arena's own. Each says how far a kart is from it and which way is out of
 * it (Gap), so a kart meets it where it is drawn and slides along it.
 *
 * WHETHER ONE IS A WALL IS THE KART'S HEIGHT (Stands): only where its top is
 * more than Climb() over the ground the kart is on, carried on to that place
 * as it slopes, and over where the part of the kart that is there begins. So a
 * ramp is open at its foot, a wall further up its side, and nothing at all to
 * a kart on it or on a deck laid to it.
 *
 * A SHAPE'S BALLS (KartArena::Shape) are walls too, a line from each to the one
 * it runs on to. To a kart a ball is a circle, as wide as it is where the two
 * meet: one whose middle is over the kart's top at that top, one under what the
 * kart can drive up just over that, and one between, all of it. What is lower
 * than that is no wall but its ground, and what is higher than its top is room;
 * a kart in the air that rises comes up against it (Roof). A shape with none is
 * met by its facets, and KartBattle looks at that itself.
 */
struct KartWall
{
    enum Kind : uint8_t { Block, Ramp, Round, Hollow, Side, Edge, Tube };   // Round, Hollow: an arc from outside its circle, from inside it
    Kind     kind = Block;
    size_t   of = 0;             // which of the map's
    int      way = 0;            // a side's, an edge's: +x, -x, +z, -z
    KartRect plan;               // a block's, a ramp's: as it lies, a ramp's run on past an end that is open
    Fixed    top;                // a block's
    Fixed    y0, y1, r0, r1;     // a tube's: its balls' heights and radii at the line's two ends, back and fore
    Fixed    s0, c0, s1, c1;     // ...and the way it bends on there, half way between its two lines; none where it ends
    Fixed    x, z, reach;        // all of it is this near here
};

// How a kart stands: its feet, the slope under them (none in the air), and how
// high its feet clear the arena's wall.
// And where it stood so.
struct KartStance { Fixed feet, gx, gz, over, x, z; };

class KartWalls
{
public:
    // More ground than this at once is a wall.
    static Fixed Climb() { return KartArena::F(35, 100); }
    // The steepest it drives up, as a rise over a run.
    static Fixed Steep() { return KartArena::F(7, 9); }

    // The walls of a map, in the order it names them. It is kept, not copied.
    void Of(const KartArena::Map& m)
    {
        using namespace KartArena;
        const Fixed half = Fixed::Half(), zero = Fixed::Zero();
        m_map = &m;
        m_walls.clear();
        auto add = [&](KartWall w) { m_walls.push_back(w); };
        auto box = [&](KartWall::Kind kind, size_t of, Fixed x, Fixed z, Fixed s, Fixed c, Fixed w, Fixed d, Fixed top) {
            KartWall k;
            k.kind = kind; k.of = of; k.top = top;
            k.plan = KartRect{ x, z, s, c, w * half, d * half };
            k.x = x; k.z = z; k.reach = Fixed::Length(k.plan.across, zero, k.plan.along);
            add(k);
        };
        for (size_t i = 0; i < m.blocks.size(); ++i)
        {
            const Block& b = m.blocks[i];
            box(KartWall::Block, i, b.x, b.z, b.sx, b.cz, b.w, b.d, b.base + b.h);
        }
        for (size_t i = 0; i < m.ramps.size(); ++i)
        {
            const KartArena::Ramp& r = m.ramps[i];
            const Fixed fore = r.up.IsPositive() ? open() : zero, back = r.down.IsPositive() ? open() : zero, mid = (back - fore) * half;
            box(KartWall::Ramp, i, r.x + r.sx * mid, r.z + r.cz * mid, r.sx, r.cz, r.width, r.length() + fore + back, zero);
        }
        for (size_t i = 0; i < m.arcs.size(); ++i)
        {
            const KartArena::Arc& c = m.arcs[i];
            KartWall k;
            k.of = i; k.x = c.x; k.z = c.z; k.reach = c.radius + c.width * half;
            k.kind = KartWall::Round;  add(k);
            k.kind = KartWall::Hollow; add(k);
            // An end that drops: a block's side across it, half a unit deep.
            auto end = [&](Fixed s, int in) {
                Fixed x, z, sn, cs;
                ArcPoint(c, s + F(in, 4), x, z);
                (c.a0 + F(c.turn) * (s + F(in, 4)) / c.radius).SinCos(sn, cs);
                box(KartWall::Block, m.blocks.size(), x, z, sn, cs, half, c.width, c.base + c.height);
            };
            if (!c.up.IsPositive())   end(zero, 1);
            if (!c.down.IsPositive()) end(c.length(), -1);
        }
        for (size_t i = 0; i < m.pits.size(); ++i)
            for (int way = 0; way < 4; ++way)
            {
                const Pit& p = m.pits[i];
                KartWall k;
                k.kind = KartWall::Side; k.of = i; k.way = way;
                k.x = p.x; k.z = p.z; k.reach = Fixed::Length(p.w * half, zero, p.d * half);
                add(k);
            }
        for (int way = 0; way < 4; ++way)
        {
            KartWall k;
            k.kind = KartWall::Edge; k.way = way; k.reach = Half() + Half();
            add(k);
        }
        m_shapes.clear();
        for (size_t i = 0; i < m.shapes.size(); ++i)
        {
            const Shape& s = m.shapes[i];
            if (s.scenery || s.stood.empty()) continue;
            Balls of{ s.x, s.z, zero, m_walls.size(), 0 };
            for (size_t n = 0; n < s.stood.size(); ++n)
            {
                const Ball& a = s.stood[n];
                if (n && s.stood[n - 1].on && !a.on) continue;   // the end of a line
                const Ball& b = a.on ? s.stood[n + 1] : a;
                const Fixed dx = b.x - a.x, dz = b.z - a.z, l = Fixed::Length(dx, zero, dz);
                KartWall k;
                k.kind = KartWall::Tube; k.of = i;
                k.x = (a.x + b.x) * half; k.z = (a.z + b.z) * half;
                k.plan = KartRect{ k.x, k.z, l.IsPositive() ? dx / l : zero, l.IsPositive() ? dz / l : Fixed::One(), zero, l * half };
                k.y0 = a.y; k.y1 = b.y; k.r0 = a.r; k.r1 = b.r;
                if (n && s.stood[n - 1].on)
                {
                    KartWall& last = m_walls.back();
                    const Fixed bs = last.plan.s + k.plan.s, bc = last.plan.c + k.plan.c, bl = Fixed::Length(bs, zero, bc);
                    if (bl.IsPositive()) { last.s1 = k.s0 = bs / bl; last.c1 = k.c0 = bc / bl; }
                }
                k.reach = l * half + Fixed::Max(a.r, b.r);
                of.reach = Fixed::Max(of.reach, Fixed::Length(k.x - s.x, zero, k.z - s.z) + k.reach);
                add(k);
            }
            of.end = m_walls.size();
            m_shapes.push_back(of);
        }
    }

    // Those a kart `tall` high whose middle starts the step at (x, z) could meet within `reach`.
    void Near(Fixed x, Fixed z, Fixed reach, const KartStance& at, Fixed tall, std::vector<const KartWall*>& out) const
    {
        using namespace KartArena;
        out.clear();
        const Pit* in = m_map ? PitAt(*m_map, x, z) : nullptr;
        const size_t tubes = m_shapes.empty() ? m_walls.size() : m_shapes.front().begin;
        for (size_t i = 0; i < tubes; ++i)
        {
            const KartWall& w = m_walls[i];
            const Fixed far = w.reach + reach;
            if ((x - w.x).Abs() > far || (z - w.z).Abs() > far) continue;
            if (w.kind == KartWall::Ramp)   // over it: on it, or at its foot
            {
                const Fixed dx = x - w.plan.x, dz = z - w.plan.z;
                if ((dx * w.plan.c - dz * w.plan.s).Abs() <= w.plan.across && (dx * w.plan.s + dz * w.plan.c).Abs() <= w.plan.along) continue;
            }
            else if (w.kind == KartWall::Round || w.kind == KartWall::Hollow)
            {
                const KartArena::Arc& c = m_map->arcs[w.of];
                const Fixed d = Fixed::Length(x - c.x, Fixed::Zero(), z - c.z), half = c.width * Fixed::Half();
                if (w.kind == KartWall::Round ? d <= c.radius + half || d > far : d >= c.radius - half || d + reach < c.radius - half) continue;
            }
            else if (w.kind == KartWall::Side) { if (in != &m_map->pits[w.of]) continue; }
            else if (w.kind == KartWall::Edge)
            {
                const Fixed at = out_of(w.way, x, z);
                if (at > Half() || at + reach < Half()) continue;
            }
            out.push_back(&w);
        }
        const Fixed low = at.feet + Climb(), high = at.feet + tall;   // over what it can drive up, and under its top
        tubes_near(x, z, reach, [&](const KartWall& w) {
            const Fixed r = Fixed::Max(w.r0, w.r1);
            if (Fixed::Max(w.y0, w.y1) + r > low && Fixed::Min(w.y0, w.y1) - r < high) out.push_back(&w);
        });
    }

    /*
     * THE ROOF over a part of a kart in the air: how high the kart's feet can be
     * before the part's top meets a tube's underside, or `none`. Only of a tube
     * whose middle is over its top; one beside it holds it off as a wall does.
     */
    Fixed Roof(const KartPiece& p, const KartStance& at, Fixed none) const
    {
        const KartRect& k = p.plan;
        const Fixed top = at.feet + p.hi;
        Fixed most = none;
        tubes_near(k.x, k.z, k.across + k.along + p.round, [&](const KartWall& w) {
            Fixed nx, nz, y, r;
            const Fixed d = Fixed::Max(Fixed::Zero(), k.Gap(w.plan, nx, nz) - p.round);
            ball(w, k, nx, nz, y, r);
            if (!(y > top) || !(d < r)) return;
            most = Fixed::Min(most, y - (r * r - d * d).Sqrt() - p.hi);
        });
        return most;
    }

    // How far a part of a kart is from one, under zero in it, and the way out.
    Fixed Gap(const KartWall& w, const KartPiece& p, const KartStance& at, Fixed& nx, Fixed& nz) const
    {
        using namespace KartArena;
        const KartRect& k = p.plan;
        const Fixed round = p.round;
        const Fixed zero = Fixed::Zero();
        switch (w.kind)
        {
            case KartWall::Block: case KartWall::Ramp: return k.Gap(w.plan, nx, nz) - round;
            case KartWall::Side: case KartWall::Edge:
            {
                sideOf(w.way, nx, nz);
                const Fixed reach = k.Reach(nx, nz) + round;
                const Fixed inside = w.kind == KartWall::Edge ? Half() - out_of(w.way, k.x, k.z)
                                   : (w.way < 2 ? m_map->pits[w.of].w : m_map->pits[w.of].d) * Fixed::Half() - out_of(w.way, k.x - w.x, k.z - w.z);
                nx = -nx; nz = -nz;
                return inside - reach;
            }
            case KartWall::Round:
            {
                const KartArena::Arc& c = m_map->arcs[w.of];
                // The circle's middle in the kart's frame, and what of the kart is nearest it.
                const Fixed dx = c.x - k.x, dz = c.z - k.z, u = dx * k.c - dz * k.s, v = dx * k.s + dz * k.c;
                auto clamp = [](Fixed a, Fixed h) { return a > h ? h : a < -h ? -h : a; };
                const Fixed a = clamp(u, k.across) - u, l = clamp(v, k.along) - v, d = Fixed::Length(a, zero, l);
                if (!d.IsPositive()) { nx = Fixed::One(); nz = zero; return -c.radius; }
                nx = (a * k.c + l * k.s) / d; nz = (l * k.c - a * k.s) / d;
                return d - c.radius - c.width * Fixed::Half() - round;
            }
            case KartWall::Hollow:
            {
                const KartArena::Arc& c = m_map->arcs[w.of];
                Fixed far = zero;
                nx = Fixed::One(); nz = zero;
                for (int i = 0; i < 4; ++i)
                {
                    const Fixed a = i & 1 ? k.across : -k.across, l = i & 2 ? k.along : -k.along;
                    const Fixed dx = k.x + a * k.c + l * k.s - c.x, dz = k.z - a * k.s + l * k.c - c.z, d = Fixed::Length(dx, zero, dz);
                    if (d > far) { far = d; nx = -dx / d; nz = -dz / d; }
                }
                return c.radius - c.width * Fixed::Half() - far - round;
            }
            case KartWall::Tube:
            {
                Fixed y, r;
                const Fixed d = k.Gap(w.plan, nx, nz) - round;
                ball(w, k, nx, nz, y, r);
                // What it meets there is over what it drives up, from the ground
                // the step has taken it to.
                const Fixed gone = Fixed::Length(p.x - at.x, zero, p.z - at.z), up = at.gx * (p.x - at.x) + at.gz * (p.z - at.z);
                const Fixed e = k.Reach(nx, nz) + round - (k.x - p.x) * nx - (k.z - p.z) * nz;
                const Fixed low = at.feet + Fixed::Min(up, gone * Steep()) + Fixed::Max(Fixed::Max(Climb(), p.lo), e * Steep()), high = at.feet + p.hi;
                Fixed off = y > high ? y - high : zero;
                if (y < low)
                {
                    if (!(low - y < r) || !(off < r)) return Fixed::One();
                    off = y > high ? Fixed::Min(off, low - y) : low - y;
                }
                if (!(off < r)) return Fixed::One();
                return d - (off.IsPositive() ? (r * r - off * off).Sqrt() : r);
            }
        }
        return Fixed::One();
    }

    /*
     * THE WAY A WALL FACES where a kart (nx, nz) out of it meets it: what stops
     * the kart, and what it slides along. It is the way out but for a tube: that
     * faces square to its line, and to half way between two where they meet, so
     * a flat nose on the bend slides on round it. A wheel at a kart's side is
     * put off a tube to the other side: its thin edge finds the room between two
     * wheels, and would hold the kart fore and aft there.
     */
    static void Face(const KartWall& w, const KartPiece& p, Fixed& nx, Fixed& nz)
    {
        const KartRect& k = p.plan;
        if (w.kind != KartWall::Tube) return;
        if (!p.ox.IsZero() || !p.oz.IsZero()) { nx = p.ox; nz = p.oz; return; }
        if (!w.plan.along.IsPositive()) return;
        const Fixed t = at_line(w, k, nx, nz);
        const bool back = !t.IsPositive(), fore = t >= Fixed::One();
        const Fixed fx = back ? w.c0 : fore ? w.c1 : w.plan.c, fz = -(back ? w.s0 : fore ? w.s1 : w.plan.s), with = nx * fx + nz * fz;
        if (with.Abs() < Fixed::Half()) return;
        nx = with.raw < 0 ? -fx : fx; nz = with.raw < 0 ? -fz : fz;
    }

    // Which way it turns a kart aside that meets it from (nx, nz): the way it
    // faces, but where a corner of it is the nearest to the kart's middle, by
    // the kart's own shape as a whole (KartHull::Aside). So one that clips the
    // end of a wall, with its nose or a wheel, comes off round it.
    static void Aside(const KartWall& w, const KartPiece& p, const KartHull& hull, Fixed sh, Fixed ch, Fixed nx, Fixed nz, Fixed& ax, Fixed& az)
    {
        ax = nx; az = nz;
        if (w.kind != KartWall::Block && w.kind != KartWall::Ramp) return;
        const KartRect& b = w.plan;
        const Fixed dx = p.x - b.x, dz = p.z - b.z, u = dx * b.c - dz * b.s, v = dx * b.s + dz * b.c;
        if (u.Abs() < b.across || v.Abs() < b.along) return;
        const Fixed a = u.raw < 0 ? -b.across : b.across, l = v.raw < 0 ? -b.along : b.along;
        Fixed hx = nx, hz = nz;
        hull.Aside(b.x + a * b.c + l * b.s - p.x, b.z - a * b.s + l * b.c - p.z, sh, ch, hx, hz);
        if ((hx * nx + hz * nz).IsPositive()) { ax = hx; az = hz; }
    }

    // Is it a wall to a part of a kart that meets it from (nx, nz)?
    bool Stands(const KartWall& w, const KartPiece& p, Fixed nx, Fixed nz, const KartStance& at) const
    {
        using namespace KartArena;
        const KartRect& k = p.plan;
        const Fixed zero = Fixed::Zero(), round = p.round, least = Fixed::Max(Climb(), p.lo);
        Fixed px, pz;
        k.Furthest(-nx, -nz, px, pz);
        px -= nx * round; pz -= nz * round;
        auto over = [&](Fixed top, Fixed x, Fixed z) { return top > at.feet + at.gx * (x - p.x) + at.gz * (z - p.z) + least; };
        switch (w.kind)
        {
            case KartWall::Block: return over(w.top, px, pz);
            case KartWall::Edge:  return at.feet < at.over;
            case KartWall::Tube:  return true;
            case KartWall::Side:
            {
                // The ground over its edge, in the middle of what meets it and at both ends.
                const Fixed most = k.Reach(nz, -nx) + round, out = F(1, 20);
                const Fixed off = (px - k.x) * nz - (pz - k.z) * nx;
                for (Fixed a : { off, most, -most })
                {
                    const Fixed x = px + (a - off) * nz - nx * out, z = pz - (a - off) * nx - nz * out;
                    if (over(Solid(*m_map, x, z), x, z)) return true;
                }
                return false;
            }
            case KartWall::Ramp:
            {
                const KartArena::Ramp& r = m_map->ramps[w.of];
                const Fixed s = (k.x - r.x) * r.sx + (k.z - r.z) * r.cz + r.length() * Fixed::Half();
                const Fixed v = (px - k.x) * r.cz - (pz - k.z) * r.sx;
                return climbs(r.up, r.flat, r.down, r.height, r.base, s, k.Reach(r.sx, r.cz) + round,
                              [&](Fixed top, Fixed d) { return over(top, k.x + r.sx * d + r.cz * v, k.z + r.cz * d - r.sx * v); });
            }
            case KartWall::Round: case KartWall::Hollow:
            {
                const KartArena::Arc& c = m_map->arcs[w.of];
                const Fixed dx = k.x - c.x, dz = k.z - c.z, d = Fixed::Length(dx, zero, dz);
                if (!d.IsPositive()) return false;
                const Fixed tx = F(c.turn) * dz / d, tz = -(F(c.turn) * dx / d);   // the way it runs, there
                Fixed s = (Bearing(dx, dz) - c.a0) * F(c.turn);
                if (s.raw < 0) s += Fixed::TwoPi();
                if (!(s < Fixed::TwoPi())) s -= Fixed::TwoPi();
                s = s * c.radius;
                const Fixed all = Fixed::TwoPi() * c.radius;
                if (s > c.length() && all - s < s - c.length()) s -= all;          // short of its foot, not past its end
                const Fixed stretch = d / c.radius, v = (px - k.x) * nx + (pz - k.z) * nz;
                return climbs(c.up, c.flat, c.down, c.height, c.base, s, (k.Reach(tx, tz) + round) / stretch,
                              [&](Fixed top, Fixed e) { return over(top, k.x + tx * e * stretch + nx * v, k.z + tz * e * stretch + nz * v); });
            }
        }
        return false;
    }

private:
    // How far a ramp's plan runs on past an end that is open: more than a kart is long.
    static Fixed open() { return Fixed::FromInt(4); }
    static void sideOf(int way, Fixed& x, Fixed& z)
    {
        const Fixed one = way & 1 ? -Fixed::One() : Fixed::One();
        x = way < 2 ? one : Fixed::Zero(); z = way < 2 ? Fixed::Zero() : one;
    }
    static Fixed out_of(int way, Fixed x, Fixed z) { const Fixed v = way < 2 ? x : z; return way & 1 ? -v : v; }
    // Of a profile, is any within `reach` of `s` along it over the kart? A line
    // against a line, so its ends and its corners say.
    template <typename Over>
    static bool climbs(Fixed up, Fixed flat, Fixed down, Fixed height, Fixed base, Fixed s, Fixed reach, Over over)
    {
        const Fixed len = up + flat + down, lo = Fixed::Max(Fixed::Zero(), s - reach), hi = Fixed::Min(len, s + reach);
        if (lo > hi) return false;
        for (Fixed at : { lo, hi, up, up + flat })
        {
            Fixed rise;
            if (at < lo || at > hi) continue;
            if (over(base + KartArena::Profile(at, up, flat, down, height, rise), at - s)) return true;
        }
        return false;
    }

    // How far along a tube's line, of all of it, is nearest a kart (nx, nz) from it; and the ball there.
    static Fixed at_line(const KartWall& w, const KartRect& k, Fixed nx, Fixed nz)
    {
        if (!w.plan.along.IsPositive()) return Fixed::Zero();
        Fixed px, pz;
        k.Furthest(-nx, -nz, px, pz);
        const Fixed s = (px - w.x) * w.plan.s + (pz - w.z) * w.plan.c;
        return Fixed::Max(Fixed::Zero(), Fixed::Min(Fixed::One(), (s / w.plan.along + Fixed::One()) * Fixed::Half()));
    }
    static void ball(const KartWall& w, const KartRect& k, Fixed nx, Fixed nz, Fixed& y, Fixed& r)
    {
        const Fixed t = at_line(w, k, nx, nz);
        y = w.y0 + (w.y1 - w.y0) * t; r = w.r0 + (w.r1 - w.r0) * t;
    }
    template <typename Take>
    void tubes_near(Fixed x, Fixed z, Fixed reach, Take take) const
    {
        for (const Balls& s : m_shapes)
        {
            if ((x - s.x).Abs() > s.reach + reach || (z - s.z).Abs() > s.reach + reach) continue;
            for (size_t i = s.begin; i < s.end; ++i)
            {
                const KartWall& w = m_walls[i];
                if ((x - w.x).Abs() <= w.reach + reach && (z - w.z).Abs() <= w.reach + reach) take(w);
            }
        }
    }

    const KartArena::Map* m_map = nullptr;
    std::vector<KartWall> m_walls;     // the tubes last, a shape's together
    struct Balls { Fixed x, z, reach; size_t begin, end; };
    std::vector<Balls>    m_shapes;
};

#endif // KARTPROVIDER_KARTWALLS_H__
