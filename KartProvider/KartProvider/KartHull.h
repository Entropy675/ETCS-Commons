#ifndef KARTPROVIDER_KARTHULL_H__
#define KARTPROVIDER_KARTHULL_H__

#include "../../../ontology/Fixed.h"

#include <cstdint>

/*
 * WHAT A KART IS TO ALL IT MEETS: small balls, filling each box it is drawn
 * with and each of its wheels, and turned with them; between those there is
 * nothing. The balls of one run together -- every point of a box is the middle
 * of one -- so its sides are flat, its corners round, and nothing catches
 * between two of them.
 *
 * In plan a part is a rectangle (KartRect) with a margin of a ball round it,
 * which is how walls and other karts meet it (KartPiece); a shot meets the
 * whole, tilted as the kart is (KartHull::Meets).
 *
 * WHERE IT IS HIT IS THE PART; WHICH WAY IT IS TURNED ASIDE IS THE WHOLE KART'S
 * (Aside): a wall's corner that finds the room beside a wheel puts the kart off
 * to its side, as one that met an oblong ball would, and does not hold it there.
 */

// A rectangle on the ground: its middle, the way it is long (s, c) = (sin, cos)
// of its yaw, and half of it across that way, (c, -s), and along it.
struct KartRect
{
    Fixed x, z, s = Fixed::Zero(), c = Fixed::One(), across, along;

    // Half of its reach along a direction.
    Fixed Reach(Fixed nx, Fixed nz) const { return (nx * c - nz * s).Abs() * across + (nx * s + nz * c).Abs() * along; }
    // Its furthest point along a direction; the middle of a side square to it.
    void Furthest(Fixed nx, Fixed nz, Fixed& px, Fixed& pz) const
    {
        const Fixed u = nx * c - nz * s, w = nx * s + nz * c, square = Fixed::FromRaw(Fixed::ONE >> 9);
        const Fixed a = u > square ? across : u < -square ? -across : Fixed::Zero();
        const Fixed l = w > square ? along : w < -square ? -along : Fixed::Zero();
        px = x + a * c + l * s; pz = z - a * s + l * c;
    }

    /*
     * How far this is from `b`, under zero how deep in it, and the way out of
     * it. Apart, it is corner to side; in one another, the side it takes the
     * least to leave by, `b`'s own if two are the same.
     */
    Fixed Gap(const KartRect& b, Fixed& nx, Fixed& nz) const
    {
        const Fixed zero = Fixed::Zero(), one = Fixed::One();
        const Fixed dx = x - b.x, dz = z - b.z;
        const Fixed u = dx * b.c - dz * b.s, w = dx * b.s + dz * b.c;            // this one's middle, in b's frame
        const Fixed p = s * b.c - c * b.s, q = s * b.s + c * b.c;                // its way there: along (p, q), across (q, -p)
        const Fixed ap = p.Abs(), aq = q.Abs();
        const Fixed iu = -(u * q - w * p), iw = -(u * p + w * q);                // b's middle, in this one's
        const Fixed apart[4] = { u.Abs() - b.across - across * aq - along * ap, w.Abs() - b.along - across * ap - along * aq,
                                 iu.Abs() - across - b.across * aq - b.along * ap, iw.Abs() - along - b.across * ap - b.along * aq };
        int most = 0;
        for (int k = 1; k < 4; ++k) if (apart[k] > apart[most]) most = k;
        Fixed ou, ow;   // the way out, in b's frame
        auto out = [&]() {
            const Fixed su = u.raw < 0 ? -one : one, sw = w.raw < 0 ? -one : one;
            const Fixed tu = iu.raw < 0 ? one : -one, tw = iw.raw < 0 ? one : -one;
            if (most == 0)      { ou = su; ow = zero; }
            else if (most == 1) { ou = zero; ow = sw; }
            else if (most == 2) { ou = tu * q; ow = -(tu * p); }
            else                { ou = tw * p; ow = tw * q; }
        };
        Fixed gap = apart[most];
        if (!gap.IsPositive()) out();
        else
        {
            auto clamp = [](Fixed v, Fixed h) { return v > h ? h : v < -h ? -h : v; };
            Fixed best = Fixed::FromInt(1000000);
            auto nearer = [&](Fixed vu, Fixed vw) {
                const Fixed d = vu * vu + vw * vw;
                if (d < best) { best = d; ou = vu; ow = vw; }
            };
            for (int i = -1; i <= 1; i += 2)
                for (int j = -1; j <= 1; j += 2)
                {
                    const Fixed a = i < 0 ? -across : across, l = j < 0 ? -along : along;
                    const Fixed cu = u + a * q + l * p, cw = w - a * p + l * q;
                    nearer(cu - clamp(cu, b.across), cw - clamp(cw, b.along));
                    const Fixed bu = i < 0 ? -b.across : b.across, bw = j < 0 ? -b.along : b.along;
                    const Fixed ku = iu + bu * q - bw * p, kw = iw + bu * p + bw * q;   // b's corner, in this one's frame
                    const Fixed vu = clamp(ku, across) - ku, vw = clamp(kw, along) - kw;
                    nearer(vu * q + vw * p, vw * q - vu * p);
                }
            const Fixed d = Fixed::Length(ou, zero, ow);
            if (d.IsPositive()) { gap = d; ou /= d; ow /= d; }
            else out();
        }
        nx = ou * b.c + ow * b.s; nz = ow * b.c - ou * b.s;
        return gap;
    }
};

// One part of a kart where it is, as walls and karts meet it: its plan less the
// ball round it, how high over the kart's feet it begins and ends, the kart's
// own middle, and for a wheel at its side the way over to the other side.
struct KartPiece { KartRect plan; Fixed round, lo, hi, x, z, ox, oz; };

struct KartHull
{
    // A part in the kart's own frame: its middle across and along, the way it is
    // turned in it, half of what its balls' middles fill, the ball, and how high
    // over the kart's feet it begins and ends. `inner`: nothing of its plan is
    // outside another part's, so only what comes from over or under meets it.
    // `wheel`: a tyre; `steers`: a front one, turned with the wheel.
    struct Part { Fixed x, z, s = Fixed::Zero(), c = Fixed::One(), across, along, round, lo, hi; bool inner = false, steers = false, wheel = false; };
    static constexpr int kParts = 16;
    Part parts[kParts];
    int  count = 0;

    // The outline round them all: half the box the balls' middles fill, across,
    // up and along. Then the ball, and how high over the kart's feet the box's
    // middle is.
    Fixed across, up, along, round, middle;

    // A box of a kart, `w` by `d` in plan about (x, z), from `lo` to `hi`, its
    // corners as round as a ball of `r` or as it is wide.
    static Part Box(Fixed x, Fixed z, Fixed w, Fixed d, Fixed lo, Fixed hi, Fixed r)
    {
        const Fixed half = Fixed::Half();
        Part p;
        p.x = x; p.z = z; p.lo = lo; p.hi = hi;
        p.round = Fixed::Min(r, Fixed::Min(w, d) * half);
        p.across = w * half - p.round; p.along = d * half - p.round;
        return p;
    }
    // One more part. One past kParts is put together with the one it adds least
    // room to; one wholly in another is left out.
    void Add(const Part& p)
    {
        auto holds = [](const Part& a, const Part& b) {
            return (a.x - b.x).Abs() + b.across + b.round <= a.across + a.round && (a.z - b.z).Abs() + b.along + b.round <= a.along + a.round
                && b.lo >= a.lo && b.hi <= a.hi;
        };
        for (int i = 0; i < count; ++i) if (holds(parts[i], p)) return;
        int n = 0;
        for (int i = 0; i < count; ++i) if (!holds(p, parts[i])) parts[n++] = parts[i];
        count = n;
        if (count < kParts) { parts[count++] = p; return; }
        int best = 0;
        Fixed least = Fixed::FromInt(1000000);
        for (int i = 0; i < count; ++i)
        {
            const Part q = both(parts[i], p);
            const Fixed more = room(q) - room(parts[i]);
            if (more < least) { least = more; best = i; }
        }
        parts[best] = both(parts[best], p);
    }
    // The outline of what was added, and which of it is inner.
    void Close()
    {
        Fixed w, d, top;
        for (int i = 0; i < count; ++i)
        {
            Part& p = parts[i];
            w = Fixed::Max(w, p.x.Abs() + p.across + p.round); d = Fixed::Max(d, p.z.Abs() + p.along + p.round);
            top = Fixed::Max(top, p.hi);
            p.inner = false;
            for (int k = 0; k < count && !p.inner; ++k)
            {
                const Part& q = parts[k];
                p.inner = k != i && !q.inner && (q.x - p.x).Abs() + p.across + p.round <= q.across + q.round
                       && (q.z - p.z).Abs() + p.along + p.round <= q.along + q.round && q.lo <= p.lo;
            }
        }
        const KartHull o = Round(w, d, top);
        across = o.across; up = o.up; along = o.along; round = o.round; middle = o.middle;
    }
    // A part where it is: the kart's middle at (x, z), pointing (sh, ch).
    KartPiece At(int i, Fixed x, Fixed z, Fixed sh, Fixed ch) const
    {
        const Part& p = parts[i];
        KartPiece o;
        o.plan = KartRect{ x + p.x * ch + p.z * sh, z - p.x * sh + p.z * ch, sh * p.c + ch * p.s, ch * p.c - sh * p.s, p.across, p.along };
        o.round = p.round; o.lo = p.lo; o.hi = p.hi; o.x = x; o.z = z;
        if (p.wheel && p.x.raw < 0) { o.ox = ch;  o.oz = -sh; }
        if (p.wheel && p.x.raw > 0) { o.ox = -ch; o.oz = sh; }
        return o;
    }
    KartRect Outline(Fixed x, Fixed z, Fixed sh, Fixed ch) const { return KartRect{ x, z, sh, ch, across, along }; }
    // The way a kart leaves something small that it meets at (px, pz) from its
    // middle: away from it, square to the oblong round the whole kart.
    void Aside(Fixed px, Fixed pz, Fixed sh, Fixed ch, Fixed& nx, Fixed& nz) const
    {
        const Fixed w = Width(), l = Length();
        const Fixed u = (px * ch - pz * sh) / (w * w), v = (px * sh + pz * ch) / (l * l), far = Fixed::Length(u, Fixed::Zero(), v);
        if (!far.IsPositive()) return;
        nx = -(u * ch + v * sh) / far; nz = -(v * ch - u * sh) / far;
    }

    // Round a whole kart: `w` and `d` half of it across and along, wheels and
    // all, and `top` how high it stands.
    static KartHull Round(Fixed w, Fixed d, Fixed top)
    {
        const Fixed zero = Fixed::Zero();
        KartHull h;
        h.round = Fixed::Min(Fixed::FromRaw(Fixed::ONE / 4), Fixed::Min(w, d));
        h.across = w - h.round; h.along = d - h.round;
        h.middle = top * Fixed::Half();
        h.up = Fixed::Max(zero, h.middle - h.round);
        return h;
    }
    Fixed Width() const  { return across + round; }
    Fixed Length() const { return along + round; }
    Fixed Height() const { return middle + middle; }

    /*
     * A ball of `r` going straight from a to b, both in the kart's own frame
     * about the outline's middle: does it meet a part of the kart, and how much
     * of the way has it gone when it first does?
     */
    bool Meets(const Fixed (&a)[3], const Fixed (&b)[3], Fixed r, Fixed& when) const
    {
        bool met = false;
        for (int i = 0; i < count; ++i)
        {
            const Part& p = parts[i];
            const Fixed high = (p.lo + p.hi) * Fixed::Half() - middle;
            Fixed from[3], to[3], at;
            auto into = [&](const Fixed (&w)[3], Fixed (&o)[3]) {
                const Fixed x = w[0] - p.x, z = w[2] - p.z;
                o[0] = x * p.c - z * p.s; o[1] = w[1] - high; o[2] = x * p.s + z * p.c;
            };
            into(a, from); into(b, to);
            const Fixed tall = (p.hi - p.lo) * Fixed::Half(), ball = Fixed::Min(p.round, tall);
            if (!meets(p.across + p.round - ball, tall - ball, p.along + p.round - ball, ball + r, from, to, at)) continue;
            if (!met || at < when) when = at;
            met = true;
        }
        return met;
    }

private:
    static Fixed room(const Part& p) { return (p.across + p.round) * (p.along + p.round); }
    // The box round two parts.
    static Part both(const Part& a, const Part& b)
    {
        auto span = [](Fixed p, Fixed hp, Fixed q, Fixed hq, Fixed& mid, Fixed& size) {
            const Fixed lo = Fixed::Min(p - hp, q - hq), hi = Fixed::Max(p + hp, q + hq);
            mid = (lo + hi) * Fixed::Half(); size = hi - lo;
        };
        Fixed x, z, w, d;
        span(a.x, a.across + a.round, b.x, b.across + b.round, x, w);
        span(a.z, a.along + a.round, b.z, b.along + b.round, z, d);
        return Box(x, z, w, d, Fixed::Min(a.lo, b.lo), Fixed::Max(a.hi, b.hi), Fixed::Min(a.round, b.round));
    }
    /*
     * ...a box of balls' middles about nothing, `reach` round it. The distance
     * from it falls and then rises, so its least is closed in on by thirds.
     */
    static bool meets(Fixed across, Fixed up, Fixed along, Fixed reach, const Fixed (&a)[3], const Fixed (&b)[3], Fixed& when)
    {
        const Fixed zero = Fixed::Zero(), one = Fixed::One();
        const Fixed half[3] = { across + reach, up + reach, along + reach };
        for (int k = 0; k < 3; ++k)
            if ((a[k] > half[k] && b[k] > half[k]) || (a[k] < -half[k] && b[k] < -half[k])) return false;
        auto away = [&](Fixed t) {   // squared
            const Fixed u = Fixed::Max((a[0] + (b[0] - a[0]) * t).Abs() - across, zero), v = Fixed::Max((a[1] + (b[1] - a[1]) * t).Abs() - up, zero);
            const Fixed w = Fixed::Max((a[2] + (b[2] - a[2]) * t).Abs() - along, zero);
            return u * u + v * v + w * w;
        };
        const Fixed limit = reach * reach;
        Fixed lo = zero, hi = one;
        for (int i = 0; i < 24; ++i)
        {
            const Fixed third = (hi - lo) / Fixed::FromInt(3), m1 = lo + third, m2 = hi - third;
            if (away(m1) <= away(m2)) hi = m2; else lo = m1;
        }
        when = (lo + hi) * Fixed::Half();
        Fixed near2 = away(when);
        if (away(zero) < near2) { near2 = away(zero); when = zero; }
        if (away(one) < near2)  { near2 = away(one); when = one; }
        if (near2 > limit) return false;
        if (!(away(zero) > limit)) { when = zero; return true; }
        Fixed out = zero;
        for (int i = 0; i < 16; ++i)
        {
            const Fixed mid = (out + when) * Fixed::Half();
            if (away(mid) > limit) out = mid; else when = mid;
        }
        return true;
    }
};

#endif // KARTPROVIDER_KARTHULL_H__
