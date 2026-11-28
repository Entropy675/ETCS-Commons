#ifndef GEOMETRYPROVIDER_GRAINSET_H__
#define GEOMETRYPROVIDER_GRAINSET_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

/*
 * GrainSet -- Drawable3D container of spawn descriptors + Observe memo.
 * Project stamps each grain sample on the host camera plane.
 */

class GrainSet : public Drawable3DBase<GrainSet>, public DeletableBase<GrainSet>
{
public:
    WIRE_TYPE_IDENTITY(GrainSet);

    GrainSet() = default;

    bool DeleteConcrete() override
    {
        m_spawns.clear();
        m_resolved = false;
        m_dirty = true;
        return true;
    }

    bool Create()
    {
        m_spawns.clear();
        m_memo_hash = 0;
        m_resolved = false;
        m_dirty = true;
        this->addTag("active");
        return true;
    }

    bool AddGrain(ETCS::RID) { dirty(); return true; }

    std::string SpawnGrain(double x, double y, double z, double r)
    {
        if (r <= 0.0) return "fail";
        m_spawns.push_back(SpawnRec{ x, y, z, r, m_default_repose });
        dirty();
        std::ostringstream o;
        o << "spawned " << m_spawns.size();
        return o.str();
    }

    void SetRepose(double deg)
    {
        if (deg < 0.0) deg = 0.0;
        if (deg > 90.0) deg = 90.0;
        m_default_repose = deg;
        this->addTag(ETCS::Buffer("repose"), std::to_string(deg));
        dirty();
    }

    std::string Observe()
    {
        if (m_resolved && !m_dirty)
        {
            std::ostringstream o;
            o << "memo " << m_memo_hash;
            return o.str();
        }
        uint64_t h = 14695981039346656037ull;
        h ^= static_cast<uint64_t>(m_spawns.size());
        h *= 1099511628211ull;
        for (const auto& s : m_spawns)
        {
            h ^= static_cast<uint64_t>(s.x * 1000) * 0x9e3779b97f4a7c15ull;
            h ^= static_cast<uint64_t>(s.y * 1000) * 0x9e3779b97f4a7c15ull;
            h ^= static_cast<uint64_t>(s.z * 1000) * 0x9e3779b97f4a7c15ull;
        }
        m_memo_hash = h;
        m_resolved = true;
        m_dirty = false;
        std::ostringstream o;
        o << "resolved " << m_spawns.size() << " hash " << m_memo_hash;
        return o.str();
    }

    std::string Sample() const
    {
        std::ostringstream o;
        o << m_spawns.size();
        for (const auto& s : m_spawns)
            o << ' ' << s.x << ' ' << s.y << ' ' << s.z << ' ' << s.r;
        return o.str();
    }

    Box3D Bounds3DConcrete() override
    {
        if (m_spawns.empty())
            return Box3D{ Point3D{ 0, 0, 0 }, Point3D{ 0, 0, 0 } };
        float lo[3] = { 1e9f, 1e9f, 1e9f }, hi[3] = { -1e9f, -1e9f, -1e9f };
        for (const auto& s : m_spawns)
        {
            const float r = static_cast<float>(s.r);
            lo[0] = std::min(lo[0], static_cast<float>(s.x) - r);
            lo[1] = std::min(lo[1], static_cast<float>(s.y) - r);
            lo[2] = std::min(lo[2], static_cast<float>(s.z) - r);
            hi[0] = std::max(hi[0], static_cast<float>(s.x) + r);
            hi[1] = std::max(hi[1], static_cast<float>(s.y) + r);
            hi[2] = std::max(hi[2], static_cast<float>(s.z) + r);
        }
        return Box3D{ Point3D{ lo[0], lo[1], lo[2] }, Point3D{ hi[0], hi[1], hi[2] } };
    }

    bool ContainsLocal3DConcrete(Point3D p) override
    {
        for (const auto& s : m_spawns)
        {
            const float dx = p.x - static_cast<float>(s.x);
            const float dy = p.y - static_cast<float>(s.y);
            const float dz = p.z - static_cast<float>(s.z);
            const float r = static_cast<float>(s.r);
            if (dx * dx + dy * dy + dz * dz <= r * r) return true;
        }
        return false;
    }

    DepthSpan DepthForConcrete(Camera_* camera) override
    {
        if (!camera || m_spawns.empty()) return DepthSpan{ -1.0f, -1.0f };
        const ViewFrustum v = camera->GetView();
        Point3D f{ v.look_at.x - v.position.x, v.look_at.y - v.position.y, v.look_at.z - v.position.z };
        const float fl = std::sqrt(f.x * f.x + f.y * f.y + f.z * f.z);
        if (fl <= 0.0f) return DepthSpan{ -1.0f, -1.0f };
        f.x /= fl; f.y /= fl; f.z /= fl;
        float lo = 0.0f, hi = 0.0f;
        bool first = true;
        for (const auto& s : m_spawns)
        {
            const float d = (static_cast<float>(s.x) - v.position.x) * f.x
                          + (static_cast<float>(s.y) - v.position.y) * f.y
                          + (static_cast<float>(s.z) - v.position.z) * f.z;
            const float r = static_cast<float>(s.r);
            if (first) { lo = d - r; hi = d + r; first = false; }
            else { lo = std::min(lo, d - r); hi = std::max(hi, d + r); }
        }
        return DepthSpan{ lo, hi };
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
        for (const auto& s : m_spawns)
        {
            const float dx = static_cast<float>(s.x) - v.position.x;
            const float dy = static_cast<float>(s.y) - v.position.y;
            const float dz = static_cast<float>(s.z) - v.position.z;
            const float depth = dx * f.x + dy * f.y + dz * f.z;
            if (depth <= v.near_plane) continue;
            const float inv = 1.0f / depth;
            const float cx = (dx * r.x + dy * r.y + dz * r.z) * inv / (th * aspect);
            const float cy = (dx * u.x + dy * u.y + dz * u.z) * inv / th;
            const int32_t sx = static_cast<int32_t>((cx * 0.5f + 0.5f) * sz.width);
            const int32_t sy = static_cast<int32_t>((1.0f - (cy * 0.5f + 0.5f)) * sz.height);
            const int32_t rad = std::max(2, static_cast<int32_t>(s.r * 8.0));
            if (sx - rad >= 0 && sy - rad >= 0 && sx + rad < (int32_t)sz.width && sy + rad < (int32_t)sz.height)
                plane->DrawRect(sx - rad, sy - rad, static_cast<uint32_t>(rad * 2), static_cast<uint32_t>(rad * 2),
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
    void dirty() { m_dirty = true; m_resolved = false; }
    struct SpawnRec { double x, y, z, r, repose; };
    std::vector<SpawnRec> m_spawns;
    double m_default_repose = 30.0;
    uint64_t m_memo_hash = 0;
    bool m_resolved = false, m_dirty = true;
};

#endif
