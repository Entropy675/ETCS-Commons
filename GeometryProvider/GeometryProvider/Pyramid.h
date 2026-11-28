#ifndef GEOMETRYPROVIDER_PYRAMID_H__
#define GEOMETRYPROVIDER_PYRAMID_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include <cmath>
#include <sstream>
#include <string>

/*
 * Pyramid -- Drawable3D leaf. Concrete methods are the draw surface; under a
 * Scene3D, Project runs as a foreign child.
 */

class Pyramid : public Drawable3DBase<Pyramid>, public DeletableBase<Pyramid>
{
public:
    WIRE_TYPE_IDENTITY(Pyramid);

    Pyramid() = default;

    bool DeleteConcrete() override { return true; }

    bool Create(double base, double height, int sides)
    {
        if (base <= 0.0 || height <= 0.0 || sides < 3) return false;
        m_base = base; m_height = height; m_sides = sides;
        m_depth = 0; m_scale = 0.5;
        this->addTag("active");
        return true;
    }

    void SetFractal(int depth, double scale)
    {
        if (depth < 0) depth = 0;
        if (scale <= 0.0 || scale >= 1.0) scale = 0.5;
        m_depth = depth;
        m_scale = scale;
        this->addTag(ETCS::Buffer("fractal_depth"), std::to_string(depth));
        this->addTag(ETCS::Buffer("fractal_scale"), std::to_string(scale));
    }

    void SetPose(double x, double y, double z,
                 double qw, double qx, double qy, double qz)
    {
        m_x = x; m_y = y; m_z = z;
        m_qw = qw; m_qx = qx; m_qy = qy; m_qz = qz;
        etcs_mark_observed(this);
    }

    std::string PathOnFace(int face, double t) const
    {
        if (t < 0.0) t = 0.0;
        if (t > 1.0) t = 1.0;
        std::ostringstream o;
        if (face <= 0)
        {
            const double a0 = t * 2.0 * M_PI;
            o << m_x + (m_base * 0.5) * std::cos(a0) << ' ' << m_y << ' '
              << m_z + (m_base * 0.5) * std::sin(a0);
        }
        else
        {
            const int i = (face - 1) % m_sides;
            const double a  = (2.0 * M_PI * i) / m_sides;
            const double bx = (m_base * 0.5) * std::cos(a);
            const double bz = (m_base * 0.5) * std::sin(a);
            o << m_x + bx * (1.0 - t) << ' ' << m_y + m_height * t << ' ' << m_z + bz * (1.0 - t);
        }
        return o.str();
    }

    std::string PathEdges() const
    {
        std::ostringstream o;
        for (int i = 0; i <= m_sides; ++i)
        {
            const double a = (2.0 * M_PI * (i % m_sides)) / m_sides;
            o << m_x + (m_base * 0.5) * std::cos(a) << ' ' << m_y << ' '
              << m_z + (m_base * 0.5) * std::sin(a) << ' ';
        }
        for (int i = 0; i < m_sides; ++i)
        {
            const double a = (2.0 * M_PI * i) / m_sides;
            o << m_x + (m_base * 0.5) * std::cos(a) << ' ' << m_y << ' '
              << m_z + (m_base * 0.5) * std::sin(a) << ' '
              << m_x << ' ' << (m_y + m_height) << ' ' << m_z << ' ';
        }
        return o.str();
    }

    std::string Sample(int n) const
    {
        if (n < m_sides) n = m_sides;
        std::ostringstream o;
        o << (n + 1);
        for (int i = 0; i < n; ++i)
        {
            const double a = (2.0 * M_PI * i) / n;
            o << ' ' << m_x + (m_base * 0.5) * std::cos(a)
              << ' ' << m_y
              << ' ' << m_z + (m_base * 0.5) * std::sin(a);
        }
        o << ' ' << m_x << ' ' << (m_y + m_height) << ' ' << m_z;
        return o.str();
    }

    std::string Mesh() const
    {
        std::ostringstream o;
        o << "pyramid " << m_base << ' ' << m_height << ' ' << m_sides
          << ' ' << m_depth << ' ' << m_scale
          << ' ' << m_x << ' ' << m_y << ' ' << m_z;
        return o.str();
    }

    Box3D Bounds3DConcrete() override
    {
        const float h = static_cast<float>(m_base * 0.5);
        const float ht = static_cast<float>(m_height);
        const float fx = static_cast<float>(m_x), fy = static_cast<float>(m_y), fz = static_cast<float>(m_z);
        return Box3D{ Point3D{ fx - h, fy, fz - h }, Point3D{ fx + h, fy + ht, fz + h } };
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
        if (camera->DeviceProjection()) return plane;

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

        auto stamp = [&](float px, float py, float pz) {
            const float dx = px - v.position.x, dy = py - v.position.y, dz = pz - v.position.z;
            const float depth = dx * f.x + dy * f.y + dz * f.z;
            if (depth <= v.near_plane) return;
            const float inv = 1.0f / depth;
            const float cx = (dx * r.x + dy * r.y + dz * r.z) * inv / (th * aspect);
            const float cy = (dx * u.x + dy * u.y + dz * u.z) * inv / th;
            const int32_t sx = static_cast<int32_t>((cx * 0.5f + 0.5f) * sz.width);
            const int32_t sy = static_cast<int32_t>((1.0f - (cy * 0.5f + 0.5f)) * sz.height);
            if (sx < 0 || sy < 0 || sx + 2 >= (int32_t)sz.width || sy + 2 >= (int32_t)sz.height) return;
            plane->DrawRect(sx, sy, 2, 2, 0.70f, 0.68f, 0.62f, 1.0f);
        };

        for (int i = 0; i < m_sides; ++i)
        {
            const double a = (2.0 * M_PI * i) / m_sides;
            stamp(static_cast<float>(m_x + (m_base * 0.5) * std::cos(a)),
                  static_cast<float>(m_y),
                  static_cast<float>(m_z + (m_base * 0.5) * std::sin(a)));
            // edge to apex
            for (int k = 1; k <= 6; ++k)
            {
                const double t = k / 6.0;
                const double bx = (m_base * 0.5) * std::cos(a);
                const double bz = (m_base * 0.5) * std::sin(a);
                stamp(static_cast<float>(m_x + bx * (1.0 - t)),
                      static_cast<float>(m_y + m_height * t),
                      static_cast<float>(m_z + bz * (1.0 - t)));
            }
        }
        stamp(static_cast<float>(m_x), static_cast<float>(m_y + m_height), static_cast<float>(m_z));
        return plane;
    }

    void ClearConcrete(float, float, float, float) override {}
    void DrawRectConcrete(int32_t, int32_t, uint32_t, uint32_t, float, float, float, float) override {}
    void BlitConcrete(Surface_*, int32_t, int32_t, uint32_t, uint32_t, float) override {}
    WindowSize GetSizeConcrete() override { return WindowSize{ 0, 0 }; }
    void DrawIntoConcrete(Surface_*) override {}

private:
    double m_base = 1.0, m_height = 1.0, m_scale = 0.5;
    int    m_sides = 4, m_depth = 0;
    double m_x = 0, m_y = 0, m_z = 0;
    double m_qw = 1, m_qx = 0, m_qy = 0, m_qz = 0;
};

#endif
