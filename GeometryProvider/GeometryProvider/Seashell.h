#ifndef GEOMETRYPROVIDER_SEASHELL_H__
#define GEOMETRYPROVIDER_SEASHELL_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include <cmath>
#include <sstream>
#include <string>

/*
 * Seashell -- three-parameter tubular shell as a Drawable3D leaf.
 *
 * Drawable3D (+ Surface / Resizable under it) and Deletable: the Concrete
 * methods are the draw surface. Under a Scene3D parent, Project is invoked
 * as a foreign child (Scene3D::ProjectConcrete -- other-module Drawable3D).
 *
 * Surface ops are no-ops (no pixel buffer of our own). Host Project stamps
 * sample points onto the camera plane; device triangle path still goes through
 * Mesh upload on a Scene3D node when you need full GPU meshes.
 */

class Seashell : public Drawable3DBase<Seashell>, public DeletableBase<Seashell>
{
public:
    WIRE_TYPE_IDENTITY(Seashell);

    Seashell() = default;

    bool DeleteConcrete() override { return true; }

    bool Create(double a, double b, double turns)
    {
        if (a <= 0.0 || b <= 0.0 || turns <= 0.0) return false;
        m_a = a; m_b = b; m_turns = turns;
        this->addTag("active");
        return true;
    }

    bool SetParams(double a, double b, double turns)
    {
        if (a <= 0.0 || b <= 0.0 || turns <= 0.0) return false;
        m_a = a; m_b = b; m_turns = turns;
        return true;
    }

    void SetPose(double x, double y, double z,
                 double qw, double qx, double qy, double qz)
    {
        m_x = x; m_y = y; m_z = z;
        m_qw = qw; m_qx = qx; m_qy = qy; m_qz = qz;
        etcs_mark_observed(this);
    }

    std::string Sample(int n) const
    {
        if (n < 4) n = 4;
        std::ostringstream o;
        o << n;
        for (int i = 0; i < n; ++i)
        {
            float px, py, pz;
            samplePoint(static_cast<double>(i) / static_cast<double>(n), px, py, pz);
            o << ' ' << px << ' ' << py << ' ' << pz;
        }
        return o.str();
    }

    std::string Mesh() const
    {
        std::ostringstream o;
        o << "seashell " << m_a << ' ' << m_b << ' ' << m_turns
          << ' ' << m_x << ' ' << m_y << ' ' << m_z;
        return o.str();
    }

    Box3D Bounds3DConcrete() override
    {
        const float r = static_cast<float>(m_a + m_b);
        const float h = static_cast<float>(m_b * 2.0 + m_b * 0.35 * 2.0 * M_PI * m_turns);
        const float fx = static_cast<float>(m_x), fy = static_cast<float>(m_y), fz = static_cast<float>(m_z);
        return Box3D{ Point3D{ fx - r, fy - r, fz }, Point3D{ fx + r, fy + r, fz + h } };
    }

    bool ContainsLocal3DConcrete(Point3D p) override
    {
        const Box3D b = Bounds3DConcrete();
        return p.x >= b.min.x && p.x <= b.max.x
            && p.y >= b.min.y && p.y <= b.max.y
            && p.z >= b.min.z && p.z <= b.max.z;
    }

    DepthSpan DepthForConcrete(Camera_* camera) override
    {
        if (!camera) return DepthSpan{ -1.0f, -1.0f };
        const ViewFrustum v = camera->GetView();
        const Box3D b = Bounds3DConcrete();
        Point3D f{ v.look_at.x - v.position.x, v.look_at.y - v.position.y, v.look_at.z - v.position.z };
        const float fl = std::sqrt(f.x * f.x + f.y * f.y + f.z * f.z);
        if (fl <= 0.0f) return DepthSpan{ -1.0f, -1.0f };
        f.x /= fl; f.y /= fl; f.z /= fl;
        float lo = 0.0f, hi = 0.0f;
        bool first = true;
        const float xs[2] = { b.min.x, b.max.x }, ys[2] = { b.min.y, b.max.y }, zs[2] = { b.min.z, b.max.z };
        for (float x : xs) for (float y : ys) for (float z : zs)
        {
            const float d = (x - v.position.x) * f.x + (y - v.position.y) * f.y + (z - v.position.z) * f.z;
            if (first) { lo = hi = d; first = false; }
            else if (d < lo) lo = d;
            else if (d > hi) hi = d;
        }
        return first ? DepthSpan{ -1.0f, -1.0f } : DepthSpan{ lo, hi };
    }

    float DepthAtConcrete(Camera_*, int32_t, int32_t) override { return -1.0f; }

    Drawable2D_* ProjectConcrete(Camera_* camera) override
    {
        if (!camera) return nullptr;
        auto* plane = dynamic_cast<Drawable2D_*>(camera);
        if (!plane) return nullptr;
        if (camera->DeviceProjection()) return plane; // device: need Mesh on Scene3D for triangles

        const WindowSize sz = plane->GetSize();
        if (sz.width == 0 || sz.height == 0) return plane;
        const ViewFrustum v = camera->GetView();
        const float aspect = static_cast<float>(sz.width) / static_cast<float>(sz.height > 0 ? sz.height : 1);
        Point3D f{ v.look_at.x - v.position.x, v.look_at.y - v.position.y, v.look_at.z - v.position.z };
        auto norm = [](Point3D& p) {
            const float l = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
            if (l <= 0.0f) return false;
            p.x /= l; p.y /= l; p.z /= l; return true;
        };
        if (!norm(f)) return plane;
        Point3D r{ v.up.y * f.z - v.up.z * f.y, v.up.z * f.x - v.up.x * f.z, v.up.x * f.y - v.up.y * f.x };
        if (!norm(r)) return plane;
        const Point3D u{ f.y * r.z - f.z * r.y, f.z * r.x - f.x * r.z, f.x * r.y - f.y * r.x };
        const float th = LensTanHalf(v, aspect);
        constexpr int N = 48;
        for (int i = 0; i < N; ++i)
        {
            float px, py, pz;
            samplePoint(static_cast<double>(i) / N, px, py, pz);
            const float dx = px - v.position.x, dy = py - v.position.y, dz = pz - v.position.z;
            const float depth = dx * f.x + dy * f.y + dz * f.z;
            if (depth <= v.near_plane) continue;
            const float inv = 1.0f / depth;
            const float cx = (dx * r.x + dy * r.y + dz * r.z) * inv / (th * aspect);
            const float cy = (dx * u.x + dy * u.y + dz * u.z) * inv / th;
            const int32_t sx = static_cast<int32_t>((cx * 0.5f + 0.5f) * sz.width);
            const int32_t sy = static_cast<int32_t>((1.0f - (cy * 0.5f + 0.5f)) * sz.height);
            if (sx < 0 || sy < 0 || sx + 2 >= (int32_t)sz.width || sy + 2 >= (int32_t)sz.height) continue;
            plane->DrawRect(sx, sy, 2, 2, 0.85f, 0.75f, 0.55f, 1.0f);
        }
        return plane;
    }

    void ClearConcrete(float, float, float, float) override {}
    void DrawRectConcrete(int32_t, int32_t, uint32_t, uint32_t, float, float, float, float) override {}
    void BlitConcrete(Surface_*, int32_t, int32_t, uint32_t, uint32_t, float) override {}
    WindowSize GetSizeConcrete() override { return WindowSize{ 0, 0 }; }
    void DrawIntoConcrete(Surface_*) override {}

private:
    void samplePoint(double t, float& ox, float& oy, float& oz) const
    {
        const double pitch = m_b * 0.35;
        const double theta = t * 2.0 * M_PI * m_turns;
        const double phi   = t * 2.0 * M_PI * 3.0;
        ox = static_cast<float>(m_x + (m_a + m_b * std::cos(phi)) * std::cos(theta));
        oy = static_cast<float>(m_y + (m_a + m_b * std::cos(phi)) * std::sin(theta));
        oz = static_cast<float>(m_z +  m_b * std::sin(phi) + pitch * theta);
    }

    double m_a = 1.0, m_b = 0.25, m_turns = 3.0;
    double m_x = 0, m_y = 0, m_z = 0;
    double m_qw = 1, m_qx = 0, m_qy = 0, m_qz = 0;
};

#endif
