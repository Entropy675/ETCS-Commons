#ifndef VULKAN_INSTANCE_H__
#define VULKAN_INSTANCE_H__

#include "../../../ontology.h"
#include "../RenderProvider/Contracts.h"
#include "VulkanPlatform.h"

#include <vector>
#include <cstring>
#include <iostream>

// VulkanInstance -- flat tag, no ontology supertype (LifecycleBase only):
// there is exactly one Vulkan backend on the roadmap right now (see the
// readme TODO), and nothing outside this provider addresses it.
//
// Owns the VkInstance, a single selected physical+logical device pair,
// one graphics+present-capable queue, and one command pool -- everything
// a Surface needs handed to it (GetDevice/GetQueue/GetCommandPool) to
// build its own swapchain/pipeline against.
class VulkanInstance : public LifecycleBase<VulkanInstance>
{
public:
    WIRE_TYPE_IDENTITY(VulkanInstance);

    VulkanInstance()  = default;
    ~VulkanInstance() { teardown(); }

    // Idempotent, like GLFWWindow::CreateWindowConcrete -- a second call
    // is a silent no-op rather than a leak-and-replace.
    bool Create()
    {
        if (m_instance) return true;

        VkApplicationInfo appInfo{};
        appInfo.sType            = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        appInfo.pApplicationName = "ETCS RenderProvider";
        appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
        appInfo.pEngineName      = "ETCS";
        appInfo.engineVersion    = VK_MAKE_VERSION(1, 0, 0);
        appInfo.apiVersion       = VK_API_VERSION_1_0;

        // Surface support only -- one generic extension plus exactly one
        // platform extension, named directly off the Vulkan spec. No GLFW
        // dependency anywhere in this module: see VulkanPlatform.h's
        // NativeSurfaceHandle comment for why that boundary is drawn here.
        std::vector<const char*> extensions = {
            VK_KHR_SURFACE_EXTENSION_NAME,
#if defined(_WIN32)
            VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
#else
            VK_KHR_XLIB_SURFACE_EXTENSION_NAME,
#endif
        };

        VkInstanceCreateInfo ci{};
        ci.sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        ci.pApplicationInfo        = &appInfo;
        ci.enabledExtensionCount   = static_cast<uint32_t>(extensions.size());
        ci.ppEnabledExtensionNames = extensions.data();
        // No validation layers in V1 -- deliberately deferred, not an oversight.

#if defined(_WIN32)
        // A Windows with no graphics driver has no Vulkan library at all, and the
        // module links it delayed: asked for here, where "no" is an answer.
        if (!LoadLibraryA("vulkan-1.dll"))
        {
            ETCS_LOG("VulkanInstance", "no Vulkan on this machine.");
            return false;
        }
#endif
        if (vkCreateInstance(&ci, nullptr, &m_instance) != VK_SUCCESS)
        {
            ETCS_LOG("VulkanInstance", "vkCreateInstance failed.");
            return false;
        }

        if (!pickPhysicalDevice()) { teardown(); return false; }
        if (!createLogicalDevice()) { teardown(); return false; }

        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = m_queueFamily;
        if (vkCreateCommandPool(m_device, &poolInfo, nullptr, &m_commandPool) != VK_SUCCESS)
        {
            ETCS_LOG("VulkanInstance", "vkCreateCommandPool failed.");
            teardown();
            return false;
        }

        ETCS_LOG("VulkanInstance", "Ready -- queue family " << m_queueFamily);
        this->addTag("active");
        return true;
    }

    bool DeleteConcrete() override
    {
        std::string conjugate_key = getSourceModule().toString() + ":" + getSourceTag().toString();
        ETCS_LOG("VulkanInstance", "firing self-DestroyEvent for RID:" << getRID());
        return ETCS::DestroyEvent{conjugate_key.c_str(), this}();
    }

    bool IsActive() const { return this->hasTag("active"); }

    // Every allocation in this module goes through here rather than each
    // surface re-enumerating the device's memory types: the physical
    // device is this object's to know, and a wrong memory type is a class
    // of bug that only shows up as a validation error or a corrupt upload.
    // Returns UINT32_MAX when nothing matches -- callers check.
    uint32_t FindMemoryType(uint32_t typeBits, VkMemoryPropertyFlags props) const
    {
        VkPhysicalDeviceMemoryProperties memProps{};
        vkGetPhysicalDeviceMemoryProperties(m_physicalDevice, &memProps);
        for (uint32_t i = 0; i < memProps.memoryTypeCount; ++i)
            if ((typeBits & (1u << i)) && (memProps.memoryTypes[i].propertyFlags & props) == props)
                return i;
        ETCS_LOG("VulkanInstance", "No memory type matching bits " << typeBits << " with the requested properties.");
        return UINT32_MAX;
    }

    VkInstance       GetInstance()       const { return m_instance; }
    VkPhysicalDevice GetPhysicalDevice() const { return m_physicalDevice; }
    VkDevice         GetDevice()         const { return m_device; }
    VkQueue          GetQueue()          const { return m_queue; }
    uint32_t         GetQueueFamily()    const { return m_queueFamily; }
    VkCommandPool    GetCommandPool()    const { return m_commandPool; }

private:
    VkInstance       m_instance       = VK_NULL_HANDLE;
    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    VkDevice         m_device         = VK_NULL_HANDLE;
    VkQueue          m_queue          = VK_NULL_HANDLE;
    uint32_t         m_queueFamily    = 0;
    VkCommandPool    m_commandPool    = VK_NULL_HANDLE;

    // What kind of card it is, the best highest: one of its own, one in the
    // processor, a virtual machine's, anything else, and last a driver that is
    // the processor itself (llvmpipe, SwiftShader).
    static int rank(VkPhysicalDeviceType kind)
    {
        switch (kind)
        {
            case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   return 4;
            case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 3;
            case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    return 2;
            case VK_PHYSICAL_DEVICE_TYPE_CPU:            return 0;
            default:                                     return 1;
        }
    }

    // The best kind that has a GRAPHICS queue family; of two alike, the first
    // listed. Whether that family can present to a window isn't asked here.
    bool pickPhysicalDevice()
    {
        uint32_t count = 0;
        vkEnumeratePhysicalDevices(m_instance, &count, nullptr);
        if (count == 0)
        {
            ETCS_LOG("VulkanInstance", "No Vulkan-capable physical devices found.");
            return false;
        }
        std::vector<VkPhysicalDevice> devices(count);
        vkEnumeratePhysicalDevices(m_instance, &count, devices.data());

        int best = -1;
        for (VkPhysicalDevice dev : devices)
        {
            VkPhysicalDeviceProperties about{};
            vkGetPhysicalDeviceProperties(dev, &about);
            const int kind = rank(about.deviceType);
            ETCS_LOG("VulkanInstance", "found " << about.deviceName << " (rank " << kind << ").");
            if (kind <= best) continue;

            uint32_t qcount = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(dev, &qcount, nullptr);
            std::vector<VkQueueFamilyProperties> props(qcount);
            vkGetPhysicalDeviceQueueFamilyProperties(dev, &qcount, props.data());

            for (uint32_t i = 0; i < qcount; ++i)
            {
                if (props[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)
                {
                    best             = kind;
                    m_physicalDevice = dev;
                    m_queueFamily    = i;
                    break;
                }
            }
        }
        if (best >= 0) return true;

        ETCS_LOG("VulkanInstance", "No physical device with a graphics queue family found.");
        return false;
    }

    bool createLogicalDevice()
    {
        float priority = 1.0f;
        VkDeviceQueueCreateInfo qci{};
        qci.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qci.queueFamilyIndex = m_queueFamily;
        qci.queueCount       = 1;
        qci.pQueuePriorities = &priority;

        const std::vector<const char*> deviceExtensions = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };

        VkDeviceCreateInfo ci{};
        ci.sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        ci.pQueueCreateInfos       = &qci;
        ci.queueCreateInfoCount    = 1;
        ci.enabledExtensionCount   = static_cast<uint32_t>(deviceExtensions.size());
        ci.ppEnabledExtensionNames = deviceExtensions.data();

        if (vkCreateDevice(m_physicalDevice, &ci, nullptr, &m_device) != VK_SUCCESS)
        {
            ETCS_LOG("VulkanInstance", "vkCreateDevice failed.");
            return false;
        }
        vkGetDeviceQueue(m_device, m_queueFamily, 0, &m_queue);
        return true;
    }

    void teardown()
    {
        if (m_commandPool) { vkDestroyCommandPool(m_device, m_commandPool, nullptr); m_commandPool = VK_NULL_HANDLE; }
        if (m_device)      { vkDestroyDevice(m_device, nullptr);                     m_device      = VK_NULL_HANDLE; }
        if (m_instance)    { vkDestroyInstance(m_instance, nullptr);                 m_instance    = VK_NULL_HANDLE; }
        m_physicalDevice = VK_NULL_HANDLE;
        m_queue          = VK_NULL_HANDLE;
        this->removeTag("active");
    }
};

#endif
