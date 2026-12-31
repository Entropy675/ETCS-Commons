#ifndef RENDERPROVIDER_CANVASINSTANCE_H__
#define RENDERPROVIDER_CANVASINSTANCE_H__

#include "../../../ontology.h"
#include "../RenderProvider/Contracts.h"
#include "WebGpu.h"

#include <atomic>

// CanvasInstance -- the browser's answer to "which GPU are we on".
//
// [Lifecycle], flat, exactly like VulkanInstance: Instance is never addressed
// generically, so it claims no ontology family beyond Lifecycle and is resolved
// through this module's own "Instance" tag row (rp_resolve_tag, Device.h).
//
// A page has one canvas and the runtime already has it -- the window owns it,
// and a CanvasSurface presents to it by name -- so there is nothing to create
// for a surface, and one needs no device here.
//
// THE DEVICE IS THE BROWSER'S, through WebGPU (WebGpu.h), and it is asked for
// the first time a Device that names this one asks whether it is there
// (Device.h). A page with no Device under a camera never asks. The browser
// answers through promises, so it is not there at first, and one that is lost
// is gone for a while: whoever draws asks at every frame, and draws on the
// host until the answer is yes.
//
// GetDevice() returns `this` while there is one: device keys are only compared
// for equality, so any stable non-null identity is a correct answer.
class CanvasInstance : public LifecycleBase<CanvasInstance>
{
public:
    WIRE_TYPE_IDENTITY(CanvasInstance);

    CanvasInstance() = default;
    ~CanvasInstance() { letGo(); }

    bool Create()
    {
        if (m_active) return true;
        m_active = true;
        this->Establish();
        ETCS_LOG("CanvasInstance", "ready (RID:" << getRID() << ") -- the page's canvas.");
        return true;
    }

    bool IsActive() const { return m_active; }

    // Named GetDevice for parity with VulkanInstance, which is what Device.h
    // calls. See the class comment on why identity is a sufficient answer.
    const void* GetDevice() const
    {
        if (!m_active) return nullptr;
        if (!m_asked.exchange(true))
        {
            rp_webgpu_install();
            MAIN_THREAD_ASYNC_EM_ASM({ Module.etcsGpu.ask($0); }, Handle());
        }
        return DeviceNumber() > 0 ? static_cast<const void*>(this) : nullptr;
    }

    // Above 0 while there is a device, and another number for another device.
    int32_t DeviceNumber() const { return m_device.load(); }
    // What the page knows this one by.
    int32_t Handle() const { return static_cast<int32_t>(reinterpret_cast<uintptr_t>(&m_device)); }

    bool DeleteConcrete() override
    {
        m_active = false;
        letGo();
        std::string conjugate_key = getSourceModule().toString() + ":" + getSourceTag().toString();
        ETCS_LOG("CanvasInstance", "firing self-DestroyEvent for RID:" << getRID());
        return ETCS::DestroyEvent{conjugate_key.c_str(), this}();
    }

private:
    // The page writes m_device from its promises, so it has to stop first.
    void letGo()
    {
        if (m_asked.exchange(true))
            MAIN_THREAD_EM_ASM({ if (Module.etcsGpu) Module.etcsGpu.close($0); }, Handle());
    }

    bool m_active = false;
    mutable std::atomic<bool> m_asked{ false };
    mutable std::atomic<int32_t> m_device{ 0 };
    static_assert(sizeof(std::atomic<int32_t>) == 4, "the page stores an int32 there");
};

#endif // RENDERPROVIDER_CANVASINSTANCE_H__
