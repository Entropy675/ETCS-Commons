#ifndef GEOMETRYPROVIDER_GRAIN_H__
#define GEOMETRYPROVIDER_GRAIN_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include "Facets.h"

#include <mutex>
#include <string>

/*
 * ── Grain ──────────────────────────────────────────────────────────────────
 *
 * One grain of a granular material: how big it is and how it lies. Its
 * radius, its angle of repose (degrees: the steepest a heap of it stands)
 * and its friction are the value behind "grain", as Fixed words, set by
 * Create and SetMaterial. A GrainSet takes a grain by RID (AddGrain) and
 * keeps a copy of these numbers -- what the line meant is what the heap is
 * made of.
 *
 * Not a shape on its own (a grain is the material, the heap is the shape),
 * so it binds no "surface".
 */
class Grain : public DeletableBase<Grain>
{
public:
    WIRE_TYPE_IDENTITY(Grain);

    Grain() = default;
    bool DeleteConcrete() override { return true; }

    void onValue(const ETCS::Buffer& key, const std::string* value) override
    {
        if (std::string_view(key.c_str()) != "grain") return;
        int64_t w[3];
        std::lock_guard<std::mutex> g(m_mu);
        m_made = GeometryFacets::ReadWords(value, w, 3);
        if (m_made) { m_radius = Fixed::FromRaw(w[0]); m_repose = Fixed::FromRaw(w[1]); m_friction = Fixed::FromRaw(w[2]); }
    }

    // "" when taken; why not, otherwise. A new radius keeps the material.
    std::string Create(float radius)
    {
        if (!(radius > 0.0f)) return "radius must be above 0";
        Fixed repose = GeometryFacets::F(30), friction = GeometryFacets::F(1, 2);
        { std::lock_guard<std::mutex> g(m_mu); if (m_made) { repose = m_repose; friction = m_friction; } }
        this->addTag("grain", GeometryFacets::Words({ Fixed::From(radius).raw, repose.raw, friction.raw }));
        this->addTag("active");
        return "";
    }
    std::string SetMaterial(float repose_deg, float friction)
    {
        Fixed radius;
        { std::lock_guard<std::mutex> g(m_mu); if (!m_made) return "Create it first"; radius = m_radius; }
        if (!(repose_deg > 0.0f) || !(repose_deg < 90.0f)) return "repose must be between 0 and 90 degrees";
        if (!(friction >= 0.0f)) return "friction must be 0 or more";
        this->addTag("grain", GeometryFacets::Words({ radius.raw, Fixed::From(repose_deg).raw, Fixed::From(friction).raw }));
        return "";
    }
    std::string Describe() const
    {
        std::lock_guard<std::mutex> g(m_mu);
        if (!m_made) return "grain -";
        return "grain " + GeometryFacets::Num(m_radius) + " " + GeometryFacets::Num(m_repose) + " " + GeometryFacets::Num(m_friction);
    }

private:
    mutable std::mutex m_mu;
    bool  m_made = false;
    Fixed m_radius, m_repose, m_friction;
};

#endif // GEOMETRYPROVIDER_GRAIN_H__
