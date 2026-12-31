#ifndef CAMERA3D_H__
#define CAMERA3D_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include "Contracts.h"
#include "SceneTaker.h"

#include <cstdint>
#include <vector>

// ---------------------------------------------------------------------------
// Camera3D — the Camera leaf: a view that projects a scene onto a canvas.
//
// Its subject is the scene. It owns no pixels, has no children in the picture
// and no place in the 2D tree: whoever owns a canvas asks it to project there.
// A compositor whose own View subject is a camera does that at each
// recomposition and draws its children over the result (CompositeDrawable2D.h).
//
//     camera.SetScene(@scene)          what is seen
//     canvas.SetSubject(@camera)       where it lands, every time it changes
//     camera.Draw(@image)              or once, onto any surface
//
// A change to the camera, or to the scene it looks at (Scene3D.h marks its
// cameras), is passed on to every canvas that views it: a canvas is not an
// ancestor, so nothing marked here would reach it otherwise. A scene in motion
// is the other case, and the canvas asks (Moving).
//
// The scene is held by RID and resolved per projection, so it may be deleted or
// replaced while the camera stands.
// ---------------------------------------------------------------------------
class Camera3D : public CameraBase<Camera3D>,
                 public LifecycleBase<Camera3D>
{
public:
    WIRE_TYPE_IDENTITY(Camera3D);

    // Orderable, which every View is. A camera has no place among siblings.
    bool operator<(const Camera3D&) const { return false; }

    Camera3D()  = default;
    ~Camera3D() = default;

    // The extent is the lens's until the first projection restates it from the
    // canvas, so a script can ask what a pointer means before anything is drawn.
    bool Create(uint32_t w, uint32_t h)
    {
        if (w == 0 || h == 0)
        {
            ETCS_LOG("Camera3D", "Create with a zero dimension (" << w << "x" << h << ").");
            return false;
        }
        stateExtent(WindowSize{ w, h });
        this->Establish();
        return true;
    }

    // What the canvas is cleared to before the scene is drawn: the sky. Clear
    // by default, so what is under the canvas shows where no geometry landed.
    void SetBackground(float r, float g, float b, float a)
    {
        m_bg[0] = r; m_bg[1] = g; m_bg[2] = b; m_bg[3] = a;
        tell();
    }

    // Pose and lens go in together (Contracts.h), so both script-facing setters
    // round-trip through the whole struct.
    void LookAt(float ex, float ey, float ez, float tx, float ty, float tz)
    {
        ViewFrustum v = m_view;
        v.position = Point3D{ex, ey, ez};
        v.look_at  = Point3D{tx, ty, tz};
        SetViewConcrete(v);
    }
    void SetLens(float fov_degrees, float near_plane, float far_plane)
    {
        ViewFrustum v = m_view;
        v.fov_y_radians = fov_degrees * 3.14159265f / 180.0f;
        v.near_plane    = near_plane;
        v.far_plane     = far_plane;
        SetViewConcrete(v);
    }

    // The preference to project through a device is the View's. It is yes by
    // default, and takes effect once a Device child is attached.
    void RequestDeviceProjection(bool on)
    {
        if (this->DeviceProjectionRequested() == on) return;
        this->SetDeviceProjection(on);
        tell();
    }

    // ── Camera_ dispatch ─────────────────────────────────────────────────

    void SetViewConcrete(ViewFrustum view) override
    {
        m_view = view;
        tell();
    }
    ViewFrustum GetViewConcrete() override { return m_view; }

    // What this camera is a view of is the View's subject. A view with none is
    // its own (ontology/View.h), which for a camera means no scene: zero.
    void SetSceneConcrete(ETCS::RID scene) override
    {
        this->SetSubject(scene);
        tell();
    }
    ETCS::RID GetSceneConcrete() override
    {
        const ETCS::RID s = this->Subject();
        return s == this->getRID() ? 0 : s;
    }

    bool RenderConcrete(Surface_* canvas) override
    {
        const ETCS::RID scene_rid = GetSceneConcrete();
        if (!canvas || scene_rid == 0) return false;
        // Held for the whole projection: it walks another node's graph.
        ETCS::Held<Drawable3D_> scene = render_held<Drawable3D_>(scene_rid);
        if (!scene)
        {
            ETCS_LOG("Camera3D", "scene RID:" << scene_rid << " is gone or going -- nothing to render.");
            return false;
        }
        WindowSize size{0, 0};
        if (!render_size_of(static_cast<ETCS::Entity*>(canvas), size) || !size.width || !size.height) return false;
        stateExtent(size);

        // Where a device draws the scene, the canvas holds only what lies over
        // it, and the sky goes with the scene.
        SceneSink* said = render_as<SceneSink>(canvas);
        if (said && said->Recording()) canvas->Clear(0.0f, 0.0f, 0.0f, 0.0f);
        else                           canvas->Clear(m_bg[0], m_bg[1], m_bg[2], m_bg[3]);
        ++m_renders;
        return scene->Project(this, canvas);
    }

    bool MovingConcrete() override
    {
        const ETCS::RID scene_rid = GetSceneConcrete();
        if (scene_rid == 0) return false;
        ETCS::Held<Drawable3D_> scene = render_held<Drawable3D_>(scene_rid);
        if (!scene) return false;
        // By tag: another module's leaf has no such question, and is covered by
        // the marks alone.
        if (scene->getSourceTag() != ETCS::Buffer("Scene3D")) return false;
        return static_cast<Scene3D*>(scene->getTrueType())->InMotion();
    }

    const float* SkyConcrete() override { return m_bg; }

    // Said of this camera, by itself or by the scene it looks at: whoever views
    // it is told in turn, up its own tree.
    void MarkObserved(uint64_t origin_rid) override
    {
        ObservableBase<Camera3D>::MarkObserved(origin_rid);
        std::vector<uint64_t> viewers;
        this->ObserverRids(viewers);
        for (uint64_t rid : viewers)
            if (Drawn_* canvas = render_resolve<Drawn_>(rid))
                if (ETCS::IWireObservable* o = etcs_observable_of(canvas))
                    o->MarkObserved(this->getRID());
    }

    // ── Lifecycle_ ───────────────────────────────────────────────────────

    void ReleaseConcrete() { tell(); }

    bool DeleteConcrete() override
    {
        std::string conjugate_key = getSourceModule().toString() + ":" + getSourceTag().toString();
        ETCS_LOG("Camera3D", "firing self-DestroyEvent for RID:" << getRID());
        return ETCS::DestroyEvent{conjugate_key.c_str(), this}();
    }

    // How many projections this camera has driven. A still view stops
    // incrementing it, and a scene under WASD does not.
    uint64_t Renders() const { return m_renders; }

private:
    // From nobody, so that no viewer's edge is skipped.
    void tell() { MarkObserved(0); }

    void stateExtent(WindowSize size)
    {
        ViewLens lens = this->Lens();
        if (lens.width == size.width && lens.height == size.height) return;
        lens.width  = size.width;
        lens.height = size.height;
        this->ViewBase<Camera3D>::SetLens(lens);
    }

    float m_bg[4] = {0.0f, 0.0f, 0.0f, 0.0f};

    // A default that renders something: eye back along -z, looking at the
    // origin, 60 degrees. A script that forgets LookAt still sees its scene.
    ViewFrustum m_view{ Point3D{0.0f, 0.0f, -8.0f},
                        Point3D{0.0f, 0.0f,  0.0f},
                        Point3D{0.0f, 1.0f,  0.0f},
                        60.0f * 3.14159265f / 180.0f, 0.1f, 200.0f };

    uint64_t m_renders = 0;
};

#endif
