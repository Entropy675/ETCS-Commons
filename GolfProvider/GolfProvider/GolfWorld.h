#ifndef GOLFPROVIDER_GOLFWORLD_H__
#define GOLFPROVIDER_GOLFWORLD_H__

#include "../../../ontology/Fixed.h"
#include "../../../ontology/OrderVector.h"

#include <deque>
#include <map>
#include <utility>
#include <vector>

/*
 * THE WORLD A MATCH STEPS: balls that fall, roll and bounce on boxes, and a
 * cup that takes them in. Physics is a provider's (ontology/Causal.h), so this
 * is golf's own: plain values in the match, in Fixed, stepped by the match and
 * by nothing else. What is drawn is told where each body stands (GolfMatch,
 * sayPosesLocked); nothing drawn is read back.
 *
 * A BODY is keyed by the node drawn for it. One with no shape is only a place
 * something is drawn at, and meets nothing.
 *
 * ONE STEP: every free ball falls, slows and moves; then each contact is
 * settled, ball against box, then ball against ball, in the order the bodies were
 * made: the same scripts make them on every runtime, and a RID is not the same on two.
 * A ball that would pass through a box within its step is stopped where the two
 * first touch, and the rest of its step is taken from there. At rest on a
 * surface a ball feels only the part of the fall that runs along it.
 *
 * THE CUP is a space: a ball that fits inside it is in it, meets its floor and
 * the other balls there, and no slab. Being taken in is what holed means.
 */
struct GolfBody : OrderVector   // where it stands, how it is turned, its reach
{
    enum Shape : uint8_t { None, Ball, Box };
    Shape shape = None;
    Fixed vx, vy, vz;           // units a second
    Fixed hx, hy, hz;           // a box's half extents
    Fixed bounce, rub;          // [0,1]: the normal motion kept; the share of the load that rubs
    bool  held = true;          // never moves
    bool  resting = false;
    bool  in_cup = false;
    bool  said = false;         // the node drawn for it has been told
    bool  shown = false;        // drawn between two steps by the frame edge (GolfMatch, showLocked)
    Fixed sx, sy, sz;           // the surface it rests on, outward
    Fixed wx, wy, wz;           // a ball's turning: the axis, by the radians a second
    Fixed px, py, pz;           // where the step began

    Fixed Speed() const { return Fixed::Length(vx, vy, vz); }
    void  Halt()        { vx = vy = vz = Fixed::Zero(); }
    void  Still()       { Halt(); wx = wy = wz = Fixed::Zero(); }
    void  Accelerate(Fixed ax, Fixed ay, Fixed az, Fixed dt) { vx += ax * dt; vy += ay * dt; vz += az * dt; }
    // The kinetic share kept. Fixed's root is exact to its last bit, the same everywhere.
    void Dissipate(Fixed keep)
    {
        if (!keep.IsPositive()) { Halt(); return; }
        const Fixed k = keep.Sqrt();
        vx *= k; vy *= k; vz *= k;
    }
    // `joules` along a direction, added to the motion as energy with a direction
    // (OrderVector's K). A ball weighs one.
    void Push(Fixed dx, Fixed dy, Fixed dz, Fixed joules)
    {
        const Fixed l = Fixed::Length(dx, dy, dz), v = Speed();
        if (!l.IsPositive() || !joules.IsPositive()) return;
        const Fixed ke = v * v * Fixed::Half();
        Fixed kx = dx / l * joules, ky = dy / l * joules, kz = dz / l * joules;
        if (v.IsPositive()) { kx += vx / v * ke; ky += vy / v * ke; kz += vz / v * ke; }
        const Fixed k = Fixed::Length(kx, ky, kz);
        if (!k.IsPositive()) { Halt(); return; }
        const Fixed out = (k + k).Sqrt();
        vx = kx / k * out; vy = ky / k * out; vz = kz / k * out;
    }
};

// A direction of the world, in the frame a body is turned to.
inline void golf_into(const OrderVector& r, Fixed& x, Fixed& y, Fixed& z)
{
    OrderVector back;
    back.qx = -r.qx; back.qy = -r.qy; back.qz = -r.qz; back.qw = r.qw;
    back.RotateVector(x, y, z);
}

class GolfWorld
{
public:
    // The body of a node, made if it has none.
    GolfBody* Of(ETCS::RID r)
    {
        if (!r) return nullptr;
        GolfBody*& at = m_of[r];
        if (!at) { m_bodies.emplace_back(); at = &m_bodies.back(); at->rid = r; }
        return at;
    }
    const GolfBody* Find(ETCS::RID r) const { auto it = m_of.find(r); return it == m_of.end() ? nullptr : it->second; }
    std::deque<GolfBody>& All() { return m_bodies; }

    static Fixed Fall()   { return Fixed::FromInt(98) / Fixed::FromInt(10); }
    static Fixed Light()  { return Fixed::FromInt(16); }              // the fastest a ball goes
    static Fixed Reach()  { return Fixed::FromInt(6) / Fixed::FromInt(10); }   // the cup's space, about its middle
    static Fixed Floor()  { return Fixed::One() / Fixed::FromInt(10); }        // its floor: this far under, this thick
    static Fixed Wide()   { return Fixed::FromInt(35) / Fixed::FromInt(100); } // ...and half as wide

    void Step(Fixed dt, const GolfBody* cup)
    {
        std::vector<GolfBody*> balls;
        std::vector<const GolfBody*> boxes;
        for (GolfBody& b : m_bodies)
        {
            if (b.shape == GolfBody::Box) boxes.push_back(&b);
            else if (b.shape == GolfBody::Ball && !b.held) balls.push_back(&b);
        }
        // What drag leaves of the kinetic share in a step: 5% a second.
        const Fixed keep = Fixed::One() - dt / Fixed::FromInt(20);
        for (GolfBody* b : balls) move(*b, dt, keep);
        for (GolfBody* b : balls)
        {
            b->resting = false;
            if (b->in_cup) { if (cup) { const GolfBody f = floorOf(*cup); meet(*b, f, dt); } continue; }
            for (const GolfBody* s : boxes) meet(*b, *s, dt);
        }
        for (size_t i = 0; i + 1 < balls.size(); ++i)
            for (size_t j = i + 1; j < balls.size(); ++j)
                if (balls[i]->in_cup == balls[j]->in_cup) knock(*balls[i], *balls[j]);
        for (GolfBody* b : balls)
        {
            const Fixed turning = Fixed::Length(b->wx, b->wy, b->wz);
            if (turning.IsPositive()) b->RotateBy(b->wx, b->wy, b->wz, turning * dt);
            b->in_cup = cup && Fixed::Length(b->x - cup->x, b->y - cup->y, b->z - cup->z) + b->radius <= Reach();
            b->said = false;
        }
    }

private:
    static Fixed slack() { return Fixed::FromRaw(Fixed::ONE >> 10); }   // a resting ball counts as touching at no depth

    static void move(GolfBody& b, Fixed dt, Fixed keep)
    {
        b.px = b.x; b.py = b.y; b.pz = b.z;
        Fixed gx = Fixed::Zero(), gy = -Fall(), gz = Fixed::Zero();
        if (b.resting)
        {
            const Fixed gn = gy * b.sy;
            if (gn.raw < 0) { gx -= b.sx * gn; gy -= b.sy * gn; gz -= b.sz * gn; }
        }
        b.Accelerate(gx, gy, gz, dt);
        b.Dissipate(keep);
        const Fixed v = b.Speed();
        if (v > Light()) { const Fixed k = Light() / v; b.vx *= k; b.vy *= k; b.vz *= k; }
        else if (b.resting && v < Fixed::One() / Fixed::FromInt(250)) b.Halt();
        b.PlaceAt(b.x + b.vx * dt, b.y + b.vy * dt, b.z + b.vz * dt);
    }

    static GolfBody floorOf(const GolfBody& cup)
    {
        GolfBody f;
        f.shape = GolfBody::Box;
        f.PlaceAt(cup.x, cup.y - Floor(), cup.z);
        f.hx = f.hz = Wide(); f.hy = Floor() * Fixed::Half();
        f.radius = Wide() + Wide();
        f.bounce = Fixed::One() / Fixed::FromInt(10); f.rub = Fixed::FromInt(6) / Fixed::FromInt(10);
        return f;
    }

    // How far a point of the box's own frame is from its faces: under zero, inside.
    static Fixed boxGap(const GolfBody& s, Fixed x, Fixed y, Fixed z)
    {
        const Fixed ox = x.Abs() - s.hx, oy = y.Abs() - s.hy, oz = z.Abs() - s.hz, o = Fixed::Zero();
        if (ox.raw <= 0 && oy.raw <= 0 && oz.raw <= 0) return Fixed::Max(ox, Fixed::Max(oy, oz));
        return Fixed::Length(Fixed::Max(ox, o), Fixed::Max(oy, o), Fixed::Max(oz, o));
    }

    static void meet(GolfBody& b, const GolfBody& s, Fixed dt)
    {
        const Fixed one = Fixed::One(), zero = Fixed::Zero();
        const Fixed ex = b.x, ey = b.y, ez = b.z;
        const Fixed moved = Fixed::Length(ex - b.px, ey - b.py, ez - b.pz);
        const Fixed reach = s.radius + b.radius + moved + slack();
        if ((ex - s.x).Abs() > reach || (ey - s.y).Abs() > reach || (ez - s.z).Abs() > reach) return;

        // The step, seen from the box.
        Fixed ax = b.px - s.x, ay = b.py - s.y, az = b.pz - s.z, mx = ex - b.px, my = ey - b.py, mz = ez - b.pz;
        golf_into(s, ax, ay, az);
        golf_into(s, mx, my, mz);
        auto gap = [&](Fixed t) { return boxGap(s, ax + mx * t, ay + my * t, az + mz * t) - b.radius; };
        // The share of the step gone when they first touch: all of it, unless found sooner.
        Fixed cut = one;
        if (moved.IsPositive())
        {
            auto first = [&](Fixed closed) {
                Fixed open = zero;
                for (int i = 0; i < 24; ++i)
                {
                    const Fixed mid = (open + closed) * Fixed::Half();
                    if (gap(mid).IsPositive()) open = mid; else closed = mid;
                }
                return open;
            };
            const Fixed g0 = gap(zero), g1 = gap(one);
            if (g0 > slack())
            {
                if (!g1.IsPositive()) cut = first(one);
                else if (!(g0 + g1 > moved))   // out at both ends, and near enough to have passed through
                {
                    Fixed lo = zero, hi = one;
                    for (int i = 0; i < 32 && cut == one; ++i)
                    {
                        const Fixed third = (hi - lo) / Fixed::FromInt(3), m1 = lo + third, m2 = hi - third;
                        const Fixed h1 = gap(m1), h2 = gap(m2);
                        if (!h1.IsPositive())      cut = first(m1);
                        else if (!h2.IsPositive()) cut = first(m2);
                        else if (h1 < h2) hi = m2; else lo = m1;
                    }
                }
            }
            else if (g1 < g0 - slack()) cut = zero;
        }

        // The contact there: the nearest face, and how deep.
        Fixed x = ax + mx * cut, y = ay + my * cut, z = az + mz * cut;
        auto clamp = [](Fixed v, Fixed h) { return v > h ? h : (v < -h ? -h : v); };
        Fixed nx = x - clamp(x, s.hx), ny = y - clamp(y, s.hy), nz = z - clamp(z, s.hz), depth;
        const Fixed dist = Fixed::Length(nx, ny, nz);
        if (dist.IsPositive())
        {
            depth = b.radius - dist;
            if (depth + slack() <= zero) return;
            nx /= dist; ny /= dist; nz /= dist;
        }
        else
        {
            const Fixed fx = s.hx - x.Abs(), fy = s.hy - y.Abs(), fz = s.hz - z.Abs();
            nx = ny = nz = zero;
            if (fx <= fy && fx <= fz) { nx = x.raw < 0 ? -one : one; depth = b.radius + fx; }
            else if (fy <= fz)        { ny = y.raw < 0 ? -one : one; depth = b.radius + fy; }
            else                      { nz = z.raw < 0 ? -one : one; depth = b.radius + fz; }
        }
        s.RotateVector(nx, ny, nz);
        Fixed cx = b.px + (ex - b.px) * cut, cy = b.py + (ey - b.py) * cut, cz = b.pz + (ez - b.pz) * cut;
        if (depth.IsPositive()) { cx += nx * depth; cy += ny * depth; cz += nz * depth; }

        const Fixed vn = b.vx * nx + b.vy * ny + b.vz * nz;
        const Fixed press = Fixed::Max(zero, Fall() * ny);              // the fall, into the surface
        const Fixed fall = press * dt, landing = fall + fall + slack();
        Fixed jn;                                                        // what the surface gives back along n
        if (vn.raw < 0)
        {
            Fixed back = (b.bounce + s.bounce) * Fixed::Half() * Fixed::Max(zero, -vn - fall);
            if (back < landing) back = zero;                             // too slow to leave it again
            jn = back - vn;
        }
        Fixed load = jn;
        if (press.IsPositive() && vn < landing) load += press * dt;
        const Fixed tx = b.vx - nx * vn, ty = b.vy - ny * vn, tz = b.vz - nz * vn, vt = Fixed::Length(tx, ty, tz);
        Fixed jt;
        if (vt.IsPositive()) jt = Fixed::Min((b.rub + s.rub) * Fixed::Half() * load, vt);
        b.vx += nx * jn; b.vy += ny * jn; b.vz += nz * jn;
        if (jt.IsPositive()) { b.vx -= tx / vt * jt; b.vy -= ty / vt * jt; b.vz -= tz / vt * jt; }
        if (press.IsPositive() && b.vx * nx + b.vy * ny + b.vz * nz < landing) { b.resting = true; b.sx = nx; b.sy = ny; b.sz = nz; }
        // On what is under it a ball rolls as far as it goes; off it, it turns on as it left it.
        if (press.IsPositive())
        {
            b.wx = (ny * b.vz - nz * b.vy) / b.radius;
            b.wy = (nz * b.vx - nx * b.vz) / b.radius;
            b.wz = (nx * b.vy - ny * b.vx) / b.radius;
        }

        // The rest of the step from there, and the next contact's step begins there.
        b.px = cx; b.py = cy; b.pz = cz;
        const Fixed rest = (one - cut) * dt;
        b.PlaceAt(cx + b.vx * rest, cy + b.vy * rest, cz + b.vz * rest);
    }

    // Two balls: apart, and what one had toward the other handed over but for what the bounce loses.
    static void knock(GolfBody& a, GolfBody& b)
    {
        Fixed nx = a.x - b.x, ny = a.y - b.y, nz = a.z - b.z;
        const Fixed d = Fixed::Length(nx, ny, nz), depth = a.radius + b.radius - d;
        if (!d.IsPositive() || depth + slack() <= Fixed::Zero()) return;
        nx /= d; ny /= d; nz /= d;
        if (depth.IsPositive())
        {
            const Fixed h = depth * Fixed::Half();
            a.PlaceAt(a.x + nx * h, a.y + ny * h, a.z + nz * h);
            b.PlaceAt(b.x - nx * h, b.y - ny * h, b.z - nz * h);
        }
        const Fixed vn = (a.vx - b.vx) * nx + (a.vy - b.vy) * ny + (a.vz - b.vz) * nz;
        if (vn.raw >= 0) return;
        const Fixed j = -vn * (Fixed::One() + (a.bounce + b.bounce) * Fixed::Half()) * Fixed::Half();
        a.vx += nx * j; a.vy += ny * j; a.vz += nz * j;
        b.vx -= nx * j; b.vy -= ny * j; b.vz -= nz * j;
    }

    std::deque<GolfBody>           m_bodies;   // in the order made; none ever moves
    std::map<ETCS::RID, GolfBody*> m_of;
};

#endif // GOLFPROVIDER_GOLFWORLD_H__
