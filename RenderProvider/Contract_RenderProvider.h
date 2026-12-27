#ifndef RENDERPROVIDER_CONTRACT__

#if defined(__EMSCRIPTEN__)
    #define RENDERPROVIDER_CONTRACT__
    #include "OS/CanvasInstance.h"
    #include "OS/CanvasSurface.h"
    typedef CanvasInstance Instance;
    typedef CanvasSurface  Surface;

#elif defined(_WIN32) || defined(__linux__)
    #define RENDERPROVIDER_CONTRACT__
    #include "OS/VulkanInstance.h"
    #include "OS/VulkanSurface.h"
    typedef VulkanInstance Instance;
    typedef VulkanSurface  Surface;

#else
    #warning "RenderProvider_Contract: Platform not detected (expects win/linux). Check preprocessor definitions."
    #error "Unsupported platform"
#endif

// The device capability attachment. Beside these rather than under OS/ for a
// reason that looks like an exception and is not: what varies per platform is
// the Instance it names, which is already selected above -- this type only
// says "reachable from here", which is the same statement everywhere.
#include "RenderProvider/Device.h"
#include "RenderProvider/ImageSurface.h"
#include "RenderProvider/PolygonDrawable2D.h"
#include "RenderProvider/CompositeDrawable2D.h"

// The 3D pair, and CPU-only for the same reason ImageSurface is: the
// projection is arithmetic and a depth test, with no device object anywhere in
// it. Scene3D fills a camera's Pixels_ and Camera3D owns those pixels, so the
// result reaches the GPU by the route every other CPU-side surface already
// takes -- one Blit into a VulkanSurface. A device-side renderer would be a
// second concrete Drawable3D under OS/, selected here; it would not change a
// line of either header, which is the point of the seam being Project.
#include "RenderProvider/Scene3D.h"
#include "RenderProvider/Camera3D.h"

// The Glyphs leaf. AFTER the surfaces, because a label bound to a frame rate
// reads it off this platform's concrete Surface -- the rate is a property of
// the frame loop, not of the Surface family, so the type has to be complete
// here rather than reachable by family name.
#include "RenderProvider/TextLabel.h"
#include "RenderProvider/Pictures.h"

/*
 * THIS PROVIDER'S LEAVES, BY TAG, and the casts built on them
 * (RenderProvider/Contracts.h declares them).
 *
 * A node's tag names its leaf type, and the leaf type says at compile time
 * which of this provider's contracts it carries, so a cast is a table lookup
 * with no RTTI and nothing registered anywhere. A tag added to
 * ETCS_MODULE_EXPORT_MAIN is added here.
 */
#define RENDERPROVIDER_LEAVES(X) \
    X(Instance) X(Device) X(Surface) X(ImageSurface) X(PolygonDrawable2D) \
    X(CompositeDrawable2D) X(Scene3D) X(Camera3D) X(TextLabel)

template <typename I, typename Leaf>
inline I* render_leaf_as(ETCS::Entity* e)
{
    if constexpr (::std::is_base_of<I, Leaf>::value)
        return static_cast<I*>(static_cast<Leaf*>(e->getTrueType()));
    else
        return nullptr;
}

template <typename I>
inline I* render_as(ETCS::Entity* e)
{
    if (!e) return nullptr;
    static const ETCS::Buffer mine("RenderProvider");
    if (!(e->getSourceModule() == mine)) return nullptr;
    const char* tag = e->getSourceTag().c_str();
#define RENDERPROVIDER_AS(Leaf) if (!::std::strcmp(tag, #Leaf)) return render_leaf_as<I, Leaf>(e);
    RENDERPROVIDER_LEAVES(RENDERPROVIDER_AS)
#undef RENDERPROVIDER_AS
    return nullptr;
}

// By RID: the list that holds it names the leaf. This module's own lists
// only -- every node this provider draws is one of its own.
template <typename I>
inline I* render_resolve(ETCS::RID rid)
{
    if (rid == 0) return nullptr;
    auto& lists = ETCS::EventNode::getInstance().ridMap;
#define RENDERPROVIDER_FIND(Leaf) \
    { \
        static const ETCS::Buffer key(#Leaf); \
        auto it = lists.find(key); \
        if (it != lists.end()) \
            if (ETCS::Entity* e = it->second.invoke_get(rid)) \
                return render_leaf_as<I, Leaf>(e); \
    }
    RENDERPROVIDER_LEAVES(RENDERPROVIDER_FIND)
#undef RENDERPROVIDER_FIND
    return nullptr;
}

// The same, with the interval over which the pointer stays valid.
template <typename I>
inline ETCS::Held<I> render_held(ETCS::RID rid)
{
    I* p = render_resolve<I>(rid);
    if (!p) return {};
    ETCS::LifetimeHold h(static_cast<ETCS::Entity*>(p));
    if (!h) return {};
    return ETCS::Held<I>(p, ::std::move(h));
}

// auto generated hashes of headers:
#include "../../ETCS.h"
#include "module_hashes.h"

#endif // RENDERPROVIDER_CONTRACT__
