#ifndef RENDERPROVIDER_DEVICE_H__
#define RENDERPROVIDER_DEVICE_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include "Contracts.h"

// NO INSTANCE HEADER HERE. Contract_RenderProvider.h has already selected the
// platform's concrete Instance and typedef'd it before including this file, so
// naming `Instance` below is what keeps this header platform-invariant -- which
// is the claim its own comment makes. Including one backend's header would make
// that claim false for every other backend.

static inline ETCS::Entity* rp_resolve_tag(const char* tag, ETCS::RID rid)
{
    if (rid == 0) return nullptr;
    auto& ridMap = ETCS::EventNode::getInstance().ridMap;
    auto it = ridMap.find(ETCS::Buffer(tag));
    if (it == ridMap.end()) return nullptr;
    return it->second.invoke_get(rid);
}

// ---------------------------------------------------------------------------
// Device -- "this entity can reach that GPU".
//
// [Device + Lifecycle]. A capability attachment, and deliberately not the GPU
// itself: RenderProvider::Instance is the Vulkan device, one per process, and
// making a camera's capability a SECOND Instance would build a second device
// to express a relationship. So this names an existing one by RID and answers
// for it.
//
// WHY IT IS A SEPARATE ENTITY AT ALL, rather than a field on the camera.
// Because the capability is meant to be structural (ontology/Device.h): a
// camera that can reach a device is a camera with one of these under it, which
// puts the fact on the state surface, makes it enumerable by the ordinary
// typed-child walk, and marks the camera's observers when it appears or goes.
// A field would have been a second copy of that, settable to a value the graph
// disagrees with.
//
// It is also why `attach` is not the verb that would have worked here. attach
// is a pure lookup (doc/etcs_specification.md) -- it binds a name, it does not
// re-parent -- so an Instance spawned at the root cannot become a camera's
// child after the fact. Spawning one of these under the camera and pointing it
// at the Instance is how the relation gets INTO the tree, which is where every
// other relation in this system lives.
//
//     eye.spawn(RenderProvider::Device dev)
//     dev.Create(@gpu)
//     eye.SetDeviceProjection(1)
//
// BY RID, RESOLVED AT THE POINT OF USE, like every other cross-entity
// reference here: an Instance deleted out from under this one closes this
// device's skin (IsOpen is false) and the camera falls back to the host, which
// is exactly what "there is always a CPU" buys.
// ---------------------------------------------------------------------------
class Device : public DeviceBase<Device>,
               public LifecycleBase<Device>
{
public:
    WIRE_TYPE_IDENTITY(Device);

    Device()  = default;
    ~Device() = default;

    bool Create(ETCS::RID instance)
    {
        if (instance == 0)
        {
            ETCS_LOG("Device", "Create needs the RID of a RenderProvider::Instance.");
            return false;
        }
        m_instance = instance;
        this->addTag("active");
        return IsOpenConcrete();
    }

    // ── Gate: the device's skin (ontology/Device.h) ──────────────────────
    //
    // Open once the backing device exists. Open's config is what Create
    // takes: the RID of an Instance.
    bool OpenConcrete(const ETCS::Buffer& config)
    {
        ETCS::Buffer cfg = config;
        ETCS::RID instance = 0;
        if (cfg.written) cfg >> instance;
        return Create(instance ? instance : m_instance);
    }

    bool CloseConcrete()
    {
        if (!m_instance) return false;
        m_instance = 0;
        this->removeTag("active");
        return true;
    }

    bool IsOpenConcrete() const { return DeviceKey() != 0; }

    // ── Device_ dispatch ──────────────────────────────────────────────────

    // Whatever this platform's Instance calls its device -- the VkDevice on the
    // Vulkan backend, the canvas identity in the browser. The value is never
    // interpreted, only compared: a Renderable on the same device answers the
    // same key, and that equality is the whole of what a key is for
    // (RenderProvider/Contracts.h).
    // Which backing device, for this provider's own comparisons
    // (Renderable_::DeviceKey). Zero until it exists.
    uint64_t DeviceKey() const
    {
        Instance* vi = resolve();
        return vi ? reinterpret_cast<uint64_t>(vi->GetDevice()) : 0;
    }

    // The Instance it names, whether or not that has a device yet.
    ETCS::RID Names() const { return m_instance; }

    // Declared and usable are different answers: an Instance that exists but has
    // not been Created yet has no device, and a camera must not switch to one
    // that cannot draw.

    // ── Lifecycle_ ────────────────────────────────────────────────────────
    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "RenderProvider:Device", this }(); }

private:
    /*
     * Resolved per call, never held. The capability is answered from what is
     * true NOW rather than from what was true when the camera was set up --
     * an Instance deleted out from under this one stops resolving, the skin
     * reads closed, and the camera is back on the host with nothing to reset.
     *
     * Through the module's own "Instance" tag row rather than a family
     * aggregate, because Instance is flat by design (no ontology supertype but
     * Lifecycle) and that row is the only place it appears -- the same lookup
     * and the same reason as Surface::Create's, which is why rp_resolve_tag
     * exists rather than being written twice.
     *
     * getTrueType(), not a static_cast off Entity*: Entity is a virtual base
     * here, so a direct downcast from it is ill-formed.
     */
    Instance* resolve() const
    {
        ETCS::Entity* raw = rp_resolve_tag("Instance", m_instance);
        return raw ? static_cast<Instance*>(raw->getTrueType()) : nullptr;
    }

    ETCS::RID m_instance = 0;
};

#endif
