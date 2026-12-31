#ifndef KARTPROVIDER_KARTFIRE_H__
#define KARTPROVIDER_KARTFIRE_H__

#include "../../../ontology/Fixed.h"
#include "KartArms.h"

#include <cstdint>
#include <deque>
#include <vector>

/*
 * WHAT A BURST'S FIRE IS MADE OF: a tree grown from a seed, and the noise that
 * curves it. Both decide damage, so both are in Fixed and take their dice from
 * the seed alone: the same tree to the bit on every runtime.
 *
 * A TREE is `branches` first branches out round a point, a little up to well up,
 * then one step of every live branch in turn until `steps`: each a fifth of the
 * reach, turned a little, costing what it goes, and now and then a fork off its
 * way with seven tenths of what it has. At a reach of one, about (0, 0, 0).
 */
namespace KartFire
{
inline Fixed F(int64_t n, int64_t d = 1) { return Fixed::FromInt(n) / Fixed::FromInt(d); }

// One step: its ends, what the branch carries at each (1 at the root, 0 spent),
// how far it has come, and the step it grew from (-1: the point itself).
struct Step { Fixed x0, y0, z0, x1, y1, z1, e0, e1, d0; int from = -1; };
// ...and the first branches' bearings.
struct Tree { std::vector<Step> steps; std::vector<Fixed> az; };

inline void unitize(Fixed& x, Fixed& y, Fixed& z)
{
    const Fixed l = Fixed::Length(x, y, z);
    if (!l.IsPositive()) { x = Fixed::Zero(); y = Fixed::One(); z = Fixed::Zero(); return; }
    x = x / l; y = y / l; z = z / l;
}

inline Tree Grow(int64_t branches, int64_t steps, uint64_t seed)
{
    Tree made;
    std::vector<Step>& out = made.steps;
    std::vector<Fixed>& az = made.az;
    uint64_t r = seed | 1;
    auto unit = [&r]() { return F(static_cast<int64_t>(KartArms::Next(r) % 2001) - 1000, 1000); };   // -1..1
    struct Tip { Fixed x, y, z, dx, dy, dz, e, d; int depth; int from; };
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
        t.e -= go; t.d += go; t.dx = dx; t.dy = dy; t.dz = dz; t.from = static_cast<int>(out.size()) - 1;
        if (!t.e.IsPositive()) continue;
        if (t.depth < 3 && t.e > F(1, 4) && static_cast<int>(KartArms::Next(r) % 100) < 30 - t.depth * 8)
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
    return made;
}

/*
 * PERLIN'S GRADIENT NOISE: every corner of a unit cube has one of the cube's
 * twelve edge directions, picked by hashing its integers with the seed; the
 * noise at a point is each corner's direction dotted with the way to the point,
 * blended by the quintic fade. About -1..1, zero at every corner. The mesh a
 * burst draws is curved with the same field in floats (RenderProvider's Mesh,
 * Warp): the two hash alike.
 */
inline uint32_t Hash(int32_t x, int32_t y, int32_t z, uint32_t seed)
{
    uint32_t h = seed * 0x9E3779B1u;
    h ^= static_cast<uint32_t>(x) * 0x85EBCA77u; h = (h << 13) | (h >> 19);
    h ^= static_cast<uint32_t>(y) * 0xC2B2AE3Du; h = (h << 13) | (h >> 19);
    h ^= static_cast<uint32_t>(z) * 0x27D4EB2Fu;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h;
}
// The cube's twelve edge directions.
inline void Gradient(uint32_t h, int& gx, int& gy, int& gz)
{
    static const int g[12][3] = { { 1, 1, 0 }, { -1, 1, 0 }, { 1, -1, 0 }, { -1, -1, 0 },
                                  { 1, 0, 1 }, { -1, 0, 1 }, { 1, 0, -1 }, { -1, 0, -1 },
                                  { 0, 1, 1 }, { 0, -1, 1 }, { 0, 1, -1 }, { 0, -1, -1 } };
    const int* v = g[h % 12];
    gx = v[0]; gy = v[1]; gz = v[2];
}

inline Fixed Perlin(Fixed x, Fixed y, Fixed z, uint32_t seed)
{
    const int32_t ix = static_cast<int32_t>(x.raw >> Fixed::SHIFT), iy = static_cast<int32_t>(y.raw >> Fixed::SHIFT),
                  iz = static_cast<int32_t>(z.raw >> Fixed::SHIFT);
    const Fixed fx = Fixed::FromRaw(x.raw & (Fixed::ONE - 1)), fy = Fixed::FromRaw(y.raw & (Fixed::ONE - 1)),
                fz = Fixed::FromRaw(z.raw & (Fixed::ONE - 1));
    auto fade = [](Fixed t) { return t * t * t * (t * (t * Fixed::FromInt(6) - Fixed::FromInt(15)) + Fixed::FromInt(10)); };
    auto corner = [&](int dx, int dy, int dz) {
        int gx, gy, gz;
        Gradient(Hash(ix + dx, iy + dy, iz + dz, seed), gx, gy, gz);
        const Fixed ox = fx - Fixed::FromInt(dx), oy = fy - Fixed::FromInt(dy), oz = fz - Fixed::FromInt(dz);
        return Fixed::FromRaw(gx * ox.raw + gy * oy.raw + gz * oz.raw);
    };
    auto lerp = [](Fixed a, Fixed b, Fixed t) { return a + (b - a) * t; };
    const Fixed u = fade(fx), v = fade(fy), w = fade(fz);
    return lerp(lerp(lerp(corner(0, 0, 0), corner(1, 0, 0), u), lerp(corner(0, 1, 0), corner(1, 1, 0), u), v),
                lerp(lerp(corner(0, 0, 1), corner(1, 0, 1), u), lerp(corner(0, 1, 1), corner(1, 1, 1), u), v), w);
}

// The noise in each of the three axes, `freq` cells to a unit, its push at a
// point `amp` times the point's distance from (0, 0, 0): nothing at the middle,
// most at the ends, so a branch curves along its length.
struct Warp
{
    uint32_t seed = 0;
    Fixed    freq, amp;
    void Push(Fixed x, Fixed y, Fixed z, Fixed& px, Fixed& py, Fixed& pz) const
    {
        const Fixed far = Fixed::Length(x, y, z) * amp, wx = x * freq, wy = y * freq, wz = z * freq;
        px += far * Perlin(wx, wy, wz, seed);
        py += far * Perlin(wx, wy, wz, seed + 0x51u);
        pz += far * Perlin(wx, wy, wz, seed + 0xA3u);
    }
};
} // namespace KartFire

#endif // KARTPROVIDER_KARTFIRE_H__
