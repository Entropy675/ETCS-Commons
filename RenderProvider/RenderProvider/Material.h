#ifndef RENDERPROVIDER_MATERIAL_H__
#define RENDERPROVIDER_MATERIAL_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"

// ---------------------------------------------------------------------------
// Material -- what a scene node looks to be made of (Scene3D.SetMaterial).
//
// The mesh says a node's shape and the material its colour. One material serves
// any number of nodes, by RID, as a mesh does: painting it paints them all, and
// the nodes of one are drawn next to each other (Scene3D's operator<). It is
// kept under the scene it is used in, whose viewers a new colour tells.
//
// How it LOOKS, and no more: what it weighs, or how it burns, is a game's own
// to say beside it (KartBattle's AddMaterial), in the game's arithmetic.
// ---------------------------------------------------------------------------
class Material : public LifecycleBase<Material>
{
public:
    WIRE_TYPE_IDENTITY(Material);

    Material() = default;
    bool DeleteConcrete() override
    {
        const std::string key = getSourceModule().toString() + ":" + getSourceTag().toString();
        return ETCS::DestroyEvent{key.c_str(), this}();
    }
    void ReleaseConcrete() {}

    bool Create(float r, float g, float b, float a) { SetColor(r, g, b, a); this->Establish(); return true; }
    void SetColor(float r, float g, float b, float a) { m_color[0] = r; m_color[1] = g; m_color[2] = b; m_color[3] = a; }
    const float* Color() const { return m_color; }

private:
    float m_color[4] = { 0.8f, 0.8f, 0.85f, 1.0f };   // as a node's own, until it is painted
};

#endif // RENDERPROVIDER_MATERIAL_H__
