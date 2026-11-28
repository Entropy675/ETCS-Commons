#ifndef GEOMETRYPROVIDER_GRAIN_H__
#define GEOMETRYPROVIDER_GRAIN_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include <cmath>
#include <string>

class Grain : public Drawable3DBase<Grain>, public DeletableBase<Grain>
{
public:
    WIRE_TYPE_IDENTITY(Grain);

    int32_t m_order = 0;
    bool operator<(const Grain& o) const
    { return Hidden() != o.Hidden() ? Hidden() : m_order < o.m_order; }
    int32_t Order() override { return m_order; }

    Grain() = default;
    bool DeleteConcrete() override { return true; }

    bool Create(double radius)
    {
        if (radius <= 0.0) return false;
        m_radius = radius;
        this->addTag("active");
        this->addTag(ETCS::Buffer("radius"), std::to_string(radius));
        return true;
    }
    bool SetMaterial(double repose_deg, double friction)
    {
        if (repose_deg < 0.0 || repose_deg > 90.0 || friction < 0.0) return false;
        m_repose_deg = repose_deg; m_friction = friction;
        this->addTag(ETCS::Buffer("repose"), std::to_string(repose_deg));
        this->addTag(ETCS::Buffer("friction"), std::to_string(friction));
        return true;
    }
    void SetPose(double x, double y, double z) { m_x = x; m_y = y; m_z = z; etcs_mark_observed(this); }
    double Radius() const { return m_radius; }
    double AngleOfRepose() const { return m_repose_deg; }

    Box3D Bounds3DConcrete() override
    {
        const float r = static_cast<float>(m_radius);
        const float fx = static_cast<float>(m_x), fy = static_cast<float>(m_y), fz = static_cast<float>(m_z);
        return Box3D{ Point3D{ fx - r, fy - r, fz - r }, Point3D{ fx + r, fy + r, fz + r } };
    }
    bool ContainsLocal3DConcrete(Point3D p) override
    {
        const float dx = p.x - static_cast<float>(m_x), dy = p.y - static_cast<float>(m_y), dz = p.z - static_cast<float>(m_z);
        const float r = static_cast<float>(m_radius);
        return dx*dx + dy*dy + dz*dz <= r*r;
    }
    DepthSpan DepthForConcrete(Camera_* camera) override
    {
        if (!camera) return DepthSpan{ -1.0f, -1.0f };
        const ViewFrustum v = camera->GetView();
        Point3D f{ v.look_at.x - v.position.x, v.look_at.y - v.position.y, v.look_at.z - v.position.z };
        const float fl = std::sqrt(f.x*f.x + f.y*f.y + f.z*f.z);
        if (fl <= 0.0f) return DepthSpan{ -1.0f, -1.0f };
        f.x /= fl; f.y /= fl; f.z /= fl;
        const float d = (static_cast<float>(m_x) - v.position.x)*f.x
                      + (static_cast<float>(m_y) - v.position.y)*f.y
                      + (static_cast<float>(m_z) - v.position.z)*f.z;
        const float r = static_cast<float>(m_radius);
        return DepthSpan{ d - r, d + r };
    }
    float DepthAtConcrete(Camera_*, int32_t, int32_t) override { return -1.0f; }

    Drawable2D_* ProjectConcrete(Camera_* camera) override
    {
        if (!camera) return nullptr;
        auto* plane = dynamic_cast<Drawable2D_*>(camera);
        auto* res   = dynamic_cast<Resizable_*>(camera);
        auto* surf  = dynamic_cast<Surface_*>(camera);
        if (!plane) return nullptr;
        if (camera->DeviceProjection()) return plane;
        if (!res || !surf) return plane;

        const WindowSize sz = res->GetSize();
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

        const float dx = static_cast<float>(m_x) - v.position.x;
        const float dy = static_cast<float>(m_y) - v.position.y;
        const float dz = static_cast<float>(m_z) - v.position.z;
        const float depth = dx * f.x + dy * f.y + dz * f.z;
        if (depth > v.near_plane) {

            const float inv = 1.0f / depth;
            const float cx = (dx * r.x + dy * r.y + dz * r.z) * inv / (th * aspect);
            const float cy = (dx * u.x + dy * u.y + dz * u.z) * inv / th;
            const int32_t sx = static_cast<int32_t>((cx * 0.5f + 0.5f) * sz.width);
            const int32_t sy = static_cast<int32_t>((1.0f - (cy * 0.5f + 0.5f)) * sz.height);
            const int32_t rad = std::max(2, static_cast<int32_t>(m_radius * 8.0));
            if (sx - rad >= 0 && sy - rad >= 0
                && sx + rad < static_cast<int32_t>(sz.width)
                && sy + rad < static_cast<int32_t>(sz.height))
                surf->DrawRect(sx - rad, sy - rad,
                    static_cast<uint32_t>(rad * 2), static_cast<uint32_t>(rad * 2),
                    0.76f, 0.70f, 0.48f, 1.0f);

        }
        return plane;
    }

    void ClearConcrete(float, float, float, float) override {}
    void DrawRectConcrete(int32_t, int32_t, uint32_t, uint32_t, float, float, float, float) override {}
    void BlitConcrete(Surface_*, int32_t, int32_t, uint32_t, uint32_t, float) override {}
    WindowSize GetSizeConcrete() override { return WindowSize{ 0, 0 }; }
    void DrawIntoConcrete(Surface_*) override {}

private:
    double m_radius = 0.05, m_repose_deg = 30.0, m_friction = 0.5;
    double m_x = 0, m_y = 0, m_z = 0;
};
#endif
