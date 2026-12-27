#ifndef VULKAN_PLATFORM_H__
#define VULKAN_PLATFORM_H__

// The single place RenderProvider's window-system (WSI) selection is made,
// and -- since it is already the one platform-conditional file -- the
// place the VkSurfaceKHR factory lives too.
//
// Defining VK_USE_PLATFORM_* before <vulkan/vulkan.h> is what makes that
// header pull in both the platform's own types (Display*/Window/VisualID,
// HWND/HINSTANCE) and the matching surface extension -- which is where
// VK_KHR_XLIB_SURFACE_EXTENSION_NAME / vkCreateXlibSurfaceKHR and their
// Win32 counterparts actually come from. Including <vulkan/vulkan.h> bare
// gets neither, so every file in this module goes through this header
// rather than including Vulkan directly.
//
// Note this lands X11's `typedef XID Window` at file scope in every TU
// that reaches it. Safe HERE (RenderProvider has no type of its own called
// `Window`: a window is another provider's node, held as an Entity) but NOT
// in WindowProvider, whose Contract typedefs `Window` itself -- see the
// namespace wrapper in WindowProvider/OS/GLFWWindow.h for that side.

#if defined(_WIN32)
    #define VK_USE_PLATFORM_WIN32_KHR
#else
    #define VK_USE_PLATFORM_XLIB_KHR
#endif

#include <vulkan/vulkan.h>

#include "../../../ontology.h"
#include "../RenderProvider/Contracts.h"
#include <iostream>

/*
 * THE WINDOW'S NATIVE HANDLE, AS THE NativeSurface VERB ANSWERS IT.
 *
 * A window is another provider's node. Its NativeSurface verb writes these
 * bytes into the call's buffer: a platform byte and two pointers' worth. The
 * layout is that verb's answer, declared here for this side of it, and the
 * window's provider declares its own copy -- neither includes the other.
 */
// (Xlib defines `None` as a macro, so the empty case is spelled Absent here.)
enum class NativeSurfacePlatform : uint8_t { Absent = 0, X11 = 1, Win32 = 2 };

struct NativeSurfaceHandle
{
    NativeSurfacePlatform platform = NativeSurfacePlatform::Absent;
    union
    {
        struct { void* display; unsigned long window; } x11;   // Display*, XID
        struct { void* hinstance; void* hwnd; }        win32;  // HINSTANCE, HWND
    };
};

// Ask `window` for its native handle. False when it has no such verb, is not
// up, or answered something that is not a handle.
inline bool render_native_surface(ETCS::Entity* window, NativeSurfaceHandle& out)
{
    if (!window) return false;
    ETCS::Buffer io;
    try { render_call(window, "NativeSurface", io); }
    catch (const std::exception& e)
    {
        ETCS_LOG("VulkanPlatform", "RID:" << window->getRID() << " has no NativeSurface verb ("
                 << e.what() << ").");
        return false;
    }
    if (io.written != sizeof(NativeSurfaceHandle)) return false;
    std::memcpy(static_cast<void*>(&out), io.buf, sizeof(NativeSurfaceHandle));
    return out.platform != NativeSurfacePlatform::Absent;
}

// Builds a VkSurfaceKHR straight from a window's NativeSurfaceHandle using
// Vulkan's own platform-surface extensions -- never GLFW. GLFW is vendored
// static into WindowProvider.so alone, and a second, independently-linked
// copy in this module would carry its own never-initialized platform state.
//
// Returns VK_NULL_HANDLE on failure (bad platform tag, or the Vulkan call
// itself failing) -- caller logs/handles, this stays a plain function.
inline VkSurfaceKHR CreateSurfaceFromNativeHandle(VkInstance instance, const NativeSurfaceHandle& native)
{
#if defined(_WIN32)
    if (native.platform != NativeSurfacePlatform::Win32)
    {
        ETCS_LOG("VulkanPlatform", "NativeSurfaceHandle is not Win32 on a Win32 build.");
        return VK_NULL_HANDLE;
    }
    VkWin32SurfaceCreateInfoKHR ci{};
    ci.sType     = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
    ci.hinstance = static_cast<HINSTANCE>(native.win32.hinstance);
    ci.hwnd      = static_cast<HWND>(native.win32.hwnd);

    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (vkCreateWin32SurfaceKHR(instance, &ci, nullptr, &surface) != VK_SUCCESS)
    {
        ETCS_LOG("VulkanPlatform", "vkCreateWin32SurfaceKHR failed.");
        return VK_NULL_HANDLE;
    }
    return surface;
#else
    if (native.platform != NativeSurfacePlatform::X11)
    {
        ETCS_LOG("VulkanPlatform", "NativeSurfaceHandle is not X11 on a Linux build.");
        return VK_NULL_HANDLE;
    }
    VkXlibSurfaceCreateInfoKHR ci{};
    ci.sType  = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
    ci.dpy    = static_cast<Display*>(native.x11.display);
    ci.window = static_cast<Window>(native.x11.window);

    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (vkCreateXlibSurfaceKHR(instance, &ci, nullptr, &surface) != VK_SUCCESS)
    {
        ETCS_LOG("VulkanPlatform", "vkCreateXlibSurfaceKHR failed.");
        return VK_NULL_HANDLE;
    }
    return surface;
#endif
}

#endif
