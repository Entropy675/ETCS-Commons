#ifndef RENDERPROVIDER_CANVASSURFACE_H__
#define RENDERPROVIDER_CANVASSURFACE_H__

#include "../../../ontology.h"
#include "../RenderProvider/Contracts.h"
#include "../RenderProvider/FrameCall.h"
#include "../RenderProvider/FrameTimes.h"
#include "CanvasInstance.h"

#include <algorithm>
#include <array>
#include <mutex>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#include <emscripten/em_asm.h>
#include <emscripten/threading.h>
#endif

/*
 * CanvasSurface -- the window surface in a browser.
 *
 * [Surface + Pixels + Presentable + Resizable + Lifecycle + Observable]
 *
 * PIXELS, NOT RENDERABLE, and that choice is the whole design. The two are
 * exclusive under Raster (RenderProvider/Contracts.h): a Renderable keeps its pixels on a
 * device and answers a DeviceKey, a Pixels keeps host bytes. A canvas is reached
 * by handing it host bytes, so this is the Pixels side -- and everything that
 * follows falls out of it:
 *
 *   - Clear, DrawRect and Blit write the host-byte back buffer (same ops
 *     ImageSurface uses). No shaders, no pipelines, no descriptor sets.
 *
 *   - HOST FRONT BUFFER. Present snapshots the back buffer into a front
 *     buffer under the raster lock, then putImageData's the front only.
 *     That is VulkanSurface's composition boundary on a CPU raster: Clear
 *     starts a picture; DrawRect/Blit append; Present snapshots. Draws do
 *     not etcs_mark_observed -- a concurrent Present mid-batch would otherwise
 *     flash a cleared or half-composited frame. Foreign modules never name
 *     this type; they mark when a logical frame is finished.
 *
 *   - Blit accepts any Pixels_ source, so a PaintProvider layer or a camera's
 *     canvas composites onto the window with the same call it uses to
 *     composite onto another layer.
 *
 *   - Present is the only browser-specific code in the file: the front buffer
 *     goes to the canvas and nothing else happens.
 *
 * WHY THAT IS CHEAP RATHER THAN A CONCESSION. Pixels_ is 8-bit RGBA in ascending
 * byte order, NOT premultiplied, tightly packed, stride = width * 4, origin
 * top-left (RenderProvider/Contracts.h). That is byte-for-byte the layout of a canvas
 * ImageData, so presenting is one putImageData over the buffer -- no conversion,
 * no repack, no intermediate copy on the C++ side.
 *
 * A FLAT VIEW CAN BE THE GPU'S TOO (SceneTaker). A root compositor that reaches
 * a device says its children here as pictures and rectangles, and the device
 * draws the whole canvas from them: this raster then holds only the clear.
 *
 * A 3D SCENE CAN BE THE GPU'S (SceneTaker). A camera that reaches a device
 * hands over its scene and what its children drew. The children's picture goes
 * into this raster like any other, and it is clear where the scene shows; the
 * page draws the scene, which the device made in a canvas of its own (WebGpu.h),
 * and the raster over it. So everything flat is this raster
 * either way, and the element on the page holds the whole picture. The raster's
 * bytes are not the whole picture then: a reader of them finds the scene's
 * place clear.
 *
 * WHAT IT DOES NOT DO. A Renderable source cannot be composited: it has no host
 * bytes to read.
 */
class CanvasSurface : public SurfaceBase<CanvasSurface>,
                       public Pixels_,
                       public PresentableBase<CanvasSurface>,
                       public LifecycleBase<CanvasSurface>,
                       public ObservableBase<CanvasSurface>,
                       public SceneTaker
{
public:
    WIRE_TYPE_IDENTITY(CanvasSurface);

    CanvasSurface()  = default;
    ~CanvasSurface() { dropScenes(); }

    /*
     * The parent link IS the binding between a surface and the window it draws
     * into -- same contract VulkanSurface states, and the reason a Surface is a
     * typed CHILD of a Window rather than a root spawn.
     *
     * shader_dir is accepted and ignored: there are no shaders on this path, and
     * the signature is the family's rather than this backend's.
     */
    bool Create(CanvasInstance* instance, const std::string& shader_dir)
    {
        (void)shader_dir;
        if (PixelWidth() != 0 && PixelHeight() != 0) return true;   // idempotent

        if (!instance || !instance->IsActive())
        {
            ETCS_LOG("CanvasSurface", "Create needs an active RenderProvider::Instance.");
            return false;
        }
        m_instance = instance;

        ETCS::Entity* parent = getParent();
        if (!parent)
        {
            ETCS_LOG("CanvasSurface", "Create: no parent -- a surface is a typed child of "
                     "the window it draws into.");
            return false;
        }
        // The window is another provider's node: its size is read as the
        // ontology states it, a View's lens.
        WindowSize size{0, 0};
        if (!parent->getInterfacePointer(ETCS::Buffer("View")) || !render_size_of(parent, size))
        {
            ETCS_LOG("CanvasSurface", "Create: parent RID:" << parent->getRID()
                     << " is not a View -- a window surface takes its size from its parent's lens.");
            return false;
        }
        m_window = parent->getRID();

        if (size.width == 0 || size.height == 0)
        {
            ETCS_LOG("CanvasSurface", "Create: the window reports a zero dimension ("
                     << size.width << "x" << size.height << ").");
            return false;
        }
        Allocate(size.width, size.height);
        this->FollowResize(parent);
        this->Establish();
        ETCS_LOG("CanvasSurface", "ready (RID:" << getRID() << ") " << size.width
                 << "x" << size.height << " -- presenting to #" << m_target
                 << (TargetExists() ? "." : " (NO SUCH ELEMENT on the page yet)."));
        return true;
    }

    /*
     * WHICH CANVAS THIS SURFACE PRESENTS TO, and the whole of what makes more
     * than one of them possible.
     *
     * A page can hold any number of canvases and a session any number of
     * surfaces; what was missing was the link between a particular surface and a
     * particular element. It belongs on the SURFACE rather than on the window:
     * emscripten's GLFW owns exactly one canvas (`Browser.getCanvas()`), every
     * one of its event handlers drops events whose target is not that canvas, and
     * `glfwCreateWindow` makes each new window the active one -- so a second GLFW
     * window cannot host a second canvas, it can only take the first one's input
     * away. A second SURFACE has none of those problems: presenting is a
     * putImageData, and nothing about it is global.
     *
     * Named, not numbered. An index into the page's canvases would make the
     * script depend on the order elements appear in the HTML; an id is what the
     * page already calls the thing.
     *
     * The Vulkan backend has this verb too, where it names the presentation
     * target and there is currently one -- see VulkanSurface::SetTarget.
     */
    bool SetTarget(const std::string& element_id)
    {
        if (element_id.empty())
        {
            ETCS_LOG("CanvasSurface", "SetTarget: an empty id names nothing -- keeping #"
                     << m_target << ".");
            return false;
        }
        {
            std::lock_guard<std::mutex> lock(m_rasterMutex);
            m_target = element_id;
            m_walk   = true;
        }
        ETCS_LOG("CanvasSurface", "target -> #" << m_target
                 << (TargetExists() ? "" : " (NO SUCH ELEMENT on the page)"));
        return true;
    }

    const std::string& Target() const { return m_target; }

    /*
     * AN EXPLICIT SIZE WINS OVER THE WINDOW'S, which is what lets a surface be a
     * REGION rather than the whole frame -- a toolbar strip beside the page it
     * belongs to, for instance.
     *
     * Following and being told are the two ways a surface can get its size and
     * they cannot both be live: PollResize would snap an explicitly sized surface
     * back to the window's dimensions at the next frame boundary. So this drops
     * the follow, which also states the precedence in one place instead of a flag
     * every reader has to correlate.
     */
    bool ResizeTo(WindowSize sz) override
    {
        if (sz.width == 0 || sz.height == 0)
        {
            ETCS_LOG("CanvasSurface", "ResizeTo: a zero dimension is not a size ("
                     << sz.width << "x" << sz.height << ").");
            return false;
        }
        if (sz.width == PixelWidth() && sz.height == PixelHeight()) return true;

        std::lock_guard<std::mutex> lock(m_rasterMutex);
        ETCS_LOG("CanvasSurface", "resize (explicit) " << PixelWidth() << "x"
                 << PixelHeight() << " -> " << sz.width << "x" << sz.height
                 << " -- no longer following the window.");
        m_window = 0;
        Allocate(sz.width, sz.height);
        m_front.clear();
        m_front_w = m_front_h = 0;
        m_walk   = true;
        m_walked = false;
        return true;
    }

    // ── Surface_ dispatch ────────────────────────────────────────────────────
    //
    // CLEAR IS THE COMPOSITION BOUNDARY, same rule as VulkanSurface. Draws write
    // the back buffer only and do not mark observed -- Present is what publishes
    // a finished picture. A mark from every FillRect would wake ConsumeFrames
    // mid-batch and putImageData a cleared or half-composited raster (the drag
    // flicker). Foreign code (PaintProvider) still marks once a logical frame is
    // done; that mark is the only edge that should reach Present.

    void ClearConcrete(float r, float g, float b, float a) override
    {
        std::lock_guard<std::mutex> lock(m_rasterMutex);
        m_clearColor = { r, g, b, a };
        m_scene.reset();
        m_flatTaken = false;
        m_frames.DrawnOnGpu(false);
        uint8_t* data = PixelData();
        if (!data) return;
        const uint8_t px[4] = {
            static_cast<uint8_t>(r <= 0.f ? 0 : r >= 1.f ? 255 : r * 255.f + 0.5f),
            static_cast<uint8_t>(g <= 0.f ? 0 : g >= 1.f ? 255 : g * 255.f + 0.5f),
            static_cast<uint8_t>(b <= 0.f ? 0 : b >= 1.f ? 255 : b * 255.f + 0.5f),
            static_cast<uint8_t>(a <= 0.f ? 0 : a >= 1.f ? 255 : a * 255.f + 0.5f)
        };
        const size_t n = PixelBytes();
        for (size_t i = 0; i < n; i += 4)
            std::memcpy(data + i, px, 4);
        // no etcs_mark_observed -- see class comment
    }

    void DrawRectConcrete(int32_t x, int32_t y, uint32_t w, uint32_t h,
                           float r, float g, float b, float a) override
    {
        std::lock_guard<std::mutex> lock(m_rasterMutex);
        // FillRect marks; write through PixelData instead so Present is not
        // woken on every rubber-band or stamp dab.
        uint8_t* base = PixelData();
        if (!base || a <= 0.0f) return;
        const uint32_t pw = PixelWidth();
        const uint32_t ph = PixelHeight();
        if (pw == 0 || ph == 0) return;
        const int32_t x0 = x < 0 ? 0 : x;
        const int32_t y0 = y < 0 ? 0 : y;
        const int32_t x1 = std::min(static_cast<int32_t>(pw), x + static_cast<int32_t>(w));
        const int32_t y1 = std::min(static_cast<int32_t>(ph), y + static_cast<int32_t>(h));
        if (x0 >= x1 || y0 >= y1) return;
        const uint8_t sr = static_cast<uint8_t>(r <= 0.f ? 0 : r >= 1.f ? 255 : r * 255.f + 0.5f);
        const uint8_t sg = static_cast<uint8_t>(g <= 0.f ? 0 : g >= 1.f ? 255 : g * 255.f + 0.5f);
        const uint8_t sb = static_cast<uint8_t>(b <= 0.f ? 0 : b >= 1.f ? 255 : b * 255.f + 0.5f);
        const uint8_t sa = static_cast<uint8_t>(a <= 0.f ? 0 : a >= 1.f ? 255 : a * 255.f + 0.5f);
        const uint32_t stride = PixelStride();
        for (int32_t py = y0; py < y1; ++py)
        {
            uint8_t* row = base + static_cast<size_t>(py) * stride;
            for (int32_t px = x0; px < x1; ++px)
            {
                uint8_t* d = row + static_cast<size_t>(px) * 4;
                if (sa == 255) { d[0] = sr; d[1] = sg; d[2] = sb; d[3] = 255; continue; }
                const uint32_t inv = 255u - sa;
                const uint32_t da  = d[3];
                const uint32_t oa  = sa + (da * inv) / 255u;
                if (oa == 0) { d[0] = d[1] = d[2] = d[3] = 0; continue; }
                d[0] = static_cast<uint8_t>((sr * sa + d[0] * da * inv / 255u) / oa);
                d[1] = static_cast<uint8_t>((sg * sa + d[1] * da * inv / 255u) / oa);
                d[2] = static_cast<uint8_t>((sb * sa + d[2] * da * inv / 255u) / oa);
                d[3] = static_cast<uint8_t>(oa);
            }
        }
    }

    void BlitConcrete(Surface_* source, int32_t x, int32_t y,
                       uint32_t w, uint32_t h, float opacity) override
    {

        if (!source) { ETCS_LOG("CanvasSurface", "Blit called with no source."); return; }
        Pixels_* px = render_as<Pixels_>(source);
        if (!px)
        {
            ETCS_LOG("CanvasSurface", "Blit source RID:" << source->getRID()
                     << " owns no pixels -- a device-side source cannot be read "
                        "back into a CPU composite.");
            return;
        }
        if (px == static_cast<Pixels_*>(this))
        {
            ETCS_LOG("CanvasSurface", "Blit source is this surface -- refusing to composite onto itself.");
            return;
        }
        std::lock_guard<std::mutex> lock(m_rasterMutex);
        // Composite marks; do the blend here without marking.
        if (PixelBytes() == 0 || px->PixelBytes() == 0 || opacity <= 0.0f) return;
        // w/h are the destination extent when they differ from the source's own
        // size (RenderProvider/Contracts.h). Still no mark: on this
        // surface a draw is not a frame -- Present is (see the class comment).
        if (render_blit_is_scaled(*px, w, h))
        {
            render_composite_scaled(*this, *px, x, y, w, h, opacity);
            return;
        }
        const uint32_t dw = PixelWidth();
        const uint32_t dh = PixelHeight();
        const uint32_t sw = px->PixelWidth();
        const uint32_t sh = px->PixelHeight();
        const uint32_t dstride = PixelStride();
        const uint32_t sstride = px->PixelStride();
        uint8_t* dst = PixelData();
        const uint8_t* src = px->PixelData();
        if (!dst || !src) return;
        for (uint32_t sy = 0; sy < sh; ++sy)
        {
            int64_t dy = static_cast<int64_t>(y) + sy;
            if (dy < 0 || dy >= static_cast<int64_t>(dh)) continue;
            const uint8_t* srow = src + static_cast<size_t>(sy) * sstride;
            uint8_t*       drow = dst + static_cast<size_t>(dy) * dstride;
            for (uint32_t sx = 0; sx < sw; ++sx)
            {
                int64_t dx = static_cast<int64_t>(x) + sx;
                if (dx < 0 || dx >= static_cast<int64_t>(dw)) continue;
                const uint8_t* s = srow + sx * 4;
                uint8_t* d = drow + static_cast<size_t>(dx) * 4;
                const uint8_t sa = static_cast<uint8_t>(s[3] * (opacity > 1.0f ? 1.0f : opacity));
                if (sa == 0) continue;
                if (sa == 255) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255; continue; }
                const uint32_t inv = 255u - sa;
                const uint32_t da  = d[3];
                const uint32_t oa  = sa + (da * inv) / 255u;
                if (oa == 0) { d[0] = d[1] = d[2] = d[3] = 0; continue; }
                d[0] = static_cast<uint8_t>((s[0] * sa + d[0] * da * inv / 255u) / oa);
                d[1] = static_cast<uint8_t>((s[1] * sa + d[1] * da * inv / 255u) / oa);
                d[2] = static_cast<uint8_t>((s[2] * sa + d[2] * da * inv / 255u) / oa);
                d[3] = static_cast<uint8_t>(oa);
            }
        }
    }

    // ── SceneTaker ───────────────────────────────────────────────────────────

    // One scene a frame. A second camera draws on the host, over this one.
    bool TakesScene(ETCS::RID instance) override
    {
        if (m_scene) return false;
        const ETCS::Held<CanvasInstance> gpu = render_held<CanvasInstance>(instance);
        const int32_t number = gpu ? gpu->DeviceNumber() : 0;
        if (number <= 0) return false;
        m_sceneGpu    = instance;
        m_sceneNumber = number;
        m_frames.DrawnOnGpu(true);
        return true;
    }

    void TakeScene(std::shared_ptr<const DeviceScene> scene, const Pixels_& over, int32_t x, int32_t y) override
    {
        std::lock_guard<std::mutex> lock(m_rasterMutex);
        // It BECOMES what is there: the scene is opaque, so nothing under the
        // camera shows.
        const RasterBox at = RasterBox{ 0, 0, PixelWidth(), PixelHeight() }
            .with(RasterBox{ x, y, static_cast<int64_t>(x) + over.PixelWidth(), static_cast<int64_t>(y) + over.PixelHeight() });
        for (int64_t row = at.y0; row < at.y1 && !at.empty(); ++row)
            std::memcpy(PixelData() + static_cast<size_t>(row) * PixelStride() + static_cast<size_t>(at.x0) * 4,
                        over.PixelData() + static_cast<size_t>(row - y) * over.PixelStride() + static_cast<size_t>(at.x0 - x) * 4,
                        static_cast<size_t>(at.x1 - at.x0) * 4);
        m_scene  = std::move(scene);
        m_sceneX = x;
        m_sceneY = y;
    }

    // One flat frame, and only onto an opaque clear: the device's canvas lays
    // over nothing.
    FlatScene* TakesFlat(ETCS::RID instance) override
    {
        if (m_flatTaken || m_scene || m_clearColor[3] < 1.0f) return nullptr;
        const ETCS::Held<CanvasInstance> gpu = render_held<CanvasInstance>(instance);
        const int32_t number = gpu ? gpu->DeviceNumber() : 0;
        if (number <= 0) return nullptr;
        if (number != m_sceneNumber || instance != m_sceneGpu) m_flat.Forget();
        m_sceneGpu    = instance;
        m_sceneNumber = number;
        m_flatTaken        = true;
        m_frames.DrawnOnGpu(true);
        m_flat.Begin(PixelWidth(), PixelHeight());
        return &m_flat;
    }

    // ── Presentable_ dispatch ────────────────────────────────────────────────
    /*
     * Snapshot back -> front under the lock, then putImageData the front with
     * the lock released. Holding the mutex across MAIN_THREAD_EM_ASM would stall
     * drawers for a full vsync; the front vector is stable for the proxy once
     * the copy completes.
     */
    void PresentConcrete() override
    {
        if (Retired()) return;

        PollResize();
        m_frames.Start();

        uint32_t w = 0, h = 0;
        std::string target;
        std::shared_ptr<const DeviceScene> scene;
        std::array<float, 4> behind;
        int32_t scene_x = 0, scene_y = 0;
        bool flat = false;
        {
            std::lock_guard<std::mutex> lock(m_rasterMutex);
            const uint8_t* data = PixelData();
            w = PixelWidth();
            h = PixelHeight();
            if (!data || w == 0 || h == 0) return;
            // Under a bound root a frame is a walk of it, and without a walk
            // since the last one the canvas shows this picture already.
            if (m_composeRoot != 0 && !m_walked) return;
            m_walked = false;
            if (m_flatTaken) { target = m_target; behind = m_clearColor; flat = true; }
            else
            {
                /*
                 * ONE COPY, INTO THE FRONT BUFFER, and it is the front buffer that
                 * ships. There were three before: back -> m_front, m_front -> a
                 * local snapshot, and the local -> the page. At 1024x768 that is
                 * 3 MB copied twice more than the boundary requires, every frame,
                 * on a worker -- and nothing ever read m_front, so the middle
                 * buffer the comment above describes was not a front buffer at all,
                 * only a write nobody consumed.
                 *
                 * m_front is still the thing handed over, which is what makes the
                 * remaining copy load-bearing rather than incidental: the lock is
                 * released before the proxy call, so the page must be reading
                 * something the drawers cannot move under it.
                 */
                m_front.resize(static_cast<size_t>(w) * h * 4);
                std::memcpy(m_front.data(), data, m_front.size());
                m_front_w = w;
                m_front_h = h;
                target  = m_target;
                scene   = m_scene;
                behind  = m_clearColor;
                scene_x = m_sceneX;
                scene_y = m_sceneY;
            }
        }
        if (flat) { presentFlat(target, behind); return; }
        if (m_front.empty()) return;
        const int32_t* gpu = nullptr;
        if (scene)
        {
            // Held to the end: the page finds the device by this one's address.
            const ETCS::Held<CanvasInstance> instance = render_held<CanvasInstance>(m_sceneGpu);
            if (instance) gpu = m_scenes.Pack(*scene, behind.data(), instance->Handle(), m_sceneNumber, surfaceId());
            m_sceneHandle = instance ? instance->Handle() : 0;
        }
        m_frames.Stop();
        if (scene && !gpu) { walkAgain(); return; }

#if defined(__EMSCRIPTEN__)
        /*
         * ONE DECLARATION PER STATEMENT in the block below, and no bare commas.
         * The braces do not make this one macro argument -- only PARENTHESES
         * protect a comma from the preprocessor's argument split, so
         * `var w = $1, h = $2;` would hand MAIN_THREAD_EM_ASM four arguments and
         * stringify a fragment of the code. Commas inside a call's parentheses
         * (putImageData, subarray) are fine.
         */
        // The page's own share, timed there: this thread's wait for the page to
        // take the call is no work of the frame's (FrameTimes.h). Below 0: the
        // device went, and the canvas keeps the picture it has.
        const double took = MAIN_THREAD_EM_ASM_DOUBLE({
            var began = performance.now();
            var scene = $4 ? Module.etcsGpu.draw($4) : null;
            if ($4 && !scene) return -1;
            var w = $1;
            var h = $2;
            var id = UTF8ToString($3);
            // BY ID, never Module.canvas. Module.canvas is the ONE canvas
            // emscripten's own machinery points at, so falling back to it would
            // quietly draw this surface over whichever one that is -- exactly the
            // bug a second canvas exists to avoid. A missing element draws
            // nothing; Create already said so in the log.
            var canvas = document.getElementById(id);
            if (!canvas) return 0;
            // The framebuffer is authoritative: a canvas whose backing store is a
            // different size would scale the bytes instead of showing them.
            if (canvas.width !== w)  canvas.width  = w;
            if (canvas.height !== h) canvas.height = h;
            var ctx = canvas.getContext('2d');
            if (!ctx) return 0;   // a WebGL context was taken on this canvas
            var img = ctx.createImageData(w, h);
            img.data.set(HEAPU8.subarray($0, $0 + w * h * 4));
            // Under a scene the raster is drawn, from a canvas of its own, and
            // not put on this one: a phone's card leaves a tile it drew the same
            // last frame alone, and the bytes put there since would stay.
            if (scene) {
                var over = canvas.etcsOver;
                if (!over || over.width !== w || over.height !== h) over = canvas.etcsOver = new OffscreenCanvas(w, h);
                over.getContext('2d').putImageData(img, 0, 0);
                ctx.globalCompositeOperation = 'copy';
                ctx.drawImage(scene, $5, $6);
                ctx.globalCompositeOperation = 'source-over';
                ctx.drawImage(over, 0, 0);
            } else ctx.putImageData(img, 0, 0);
            // A browser may drop a canvas's picture and say so once it can be
            // drawn again. A still tree sends no new frame, so this one goes back,
            // and a scene is asked for again: its own canvas keeps no picture.
            var gpu = $7;
            canvas.oncontextrestored = function() {
                ctx.putImageData(img, 0, 0);
                if (gpu) Module.etcsGpu.again(gpu);
            };
            return performance.now() - began;
        }, m_front.data(), w, h, target.c_str(), gpu, scene_x, scene_y, gpu ? m_sceneHandle : 0);
        if (took < 0.0) { walkAgain(); return; }
        m_frames.Add(took);
#endif
        m_frames.Presented();
    }

    // ── Resizable_ dispatch ──────────────────────────────────────────────────

    WindowSize GetSizeConcrete() override
    {
        return { PixelWidth(), PixelHeight() };
    }

    // ── the compose root ─────────────────────────────────────────────────────
    //
    // Bind a Drawable root and a frame is Clear and a walk of it, taken when
    // something under the root changed or it animates. Otherwise the canvas
    // keeps the last one, and the tick costs the question. Bind zero and
    // whatever a script drew is retained. Exclusive by construction rather than
    // by a flag, because a bound root clears first.

    void SetComposeRoot(ETCS::RID root)
    {
        std::lock_guard<std::mutex> lock(m_rasterMutex);
        m_composeRoot = root;
        m_walk        = true;
    }
    ETCS::RID ComposeRoot() const { return m_composeRoot; }

    bool RecomposeBound()
    {
        if (Retired()) return false;
        // Nobody can see it. What changed stays marked, for the walk when shown.
        if (PageHidden()) return false;

        PollResize();

        ETCS::RID root_rid;
        std::array<float, 4> clear;
        bool walk;
        {
            std::lock_guard<std::mutex> lock(m_rasterMutex);
            root_rid = m_composeRoot;
            clear    = m_clearColor;
            walk     = m_walk;
            m_walk   = false;
        }
        if (root_rid == 0) return false;
        // The canvas holds a picture of the device's, and that one is gone.
        if (m_sceneGpu)
        {
            const ETCS::Held<CanvasInstance> gpu = render_held<CanvasInstance>(m_sceneGpu);
            if (!gpu || gpu->DeviceNumber() != m_sceneNumber) { m_sceneGpu = 0; walk = true; }
        }

        ETCS::Held<Drawn_> root = render_held<Drawn_>(root_rid);
        if (!root)
        {
            ETCS_LOG("CanvasSurface", "compose root RID:" << root_rid
                     << " is gone or going -- unbinding.");
            SetComposeRoot(0);
            return false;
        }

        // An edge of the frame's own: the walk takes the one under this
        // surface's RID, and a change that lands during the walk has to be
        // here for the next tick. A root that is not Observable is walked.
        ETCS::IWireObservable* seen = etcs_observable_of(static_cast<ETCS::Entity*>(root.get()));
        if (walk && seen) m_frameEdge = seen->Observe(getRID() ^ kFrame);
        const bool changed = !seen || seen->TakeObserved(m_frameEdge);
        if (!walk && !changed && !root->Animating()) return false;

        m_frames.Start();
        ClearConcrete(clear[0], clear[1], clear[2], clear[3]);
        root->DrawInto(this);
        m_frames.Stop();
        std::lock_guard<std::mutex> lock(m_rasterMutex);
        m_walked = true;
        return true;
    }

    // What this surface's last frames took. A tick that walked nothing is no
    // frame and isn't in it.
    const FrameTimes& Frames() const { return m_frames; }

    // Whom the frame edge tells before it draws (FrameCall.h).
    FrameCall& Before() { return m_before; }

    // ── Lifecycle_ ───────────────────────────────────────────────────────────
    //
    // Let go of the tree before teardown. A bound root means the frame edge is
    // walking somebody else's entities, and a closure ending reclaims those
    // while the walk may still be running.
    void ReleaseConcrete()
    {
        ETCS_LOG("CanvasSurface", "release: unbinding the compose root and marking the "
                 "surface dead (RID:" << getRID() << ").");
        SetComposeRoot(0);
        dropScenes();
        m_dead = true;
    }

    // Two ways of being past it, and a walk is invalid under either:
    //   m_dead      the WINDOW answer  -- this surface is going
    //   Released()  the GRAPH answer   -- it has let go of what it held
    // Somebody asking the bodies to stop is the interrupt on each body's own
    // context, not a flag here (see VulkanSurface::Retired).
    bool Retired() const { return m_dead || Released(); }

    bool IsActive() const { return !Retired() && PixelWidth() != 0; }

    // ── the page's frames ────────────────────────────────────────────────────
    //
    // For the frame edge (RenderProvider.h, ProduceFrames). One ask is one
    // requestAnimationFrame, so the page runs nothing for an edge that is not
    // waiting. Each ask has a number, and its frame leaves the number in a word
    // and crosses, which is what a sleeping body wakes on (SignalContext.h). The
    // word only goes forward: a frame answers every ask made before it and none
    // made after. The frame's time isn't used: a browser can give two frames the
    // same one. A hidden tab is given no frames: the page says when it is hidden
    // (WatchPage), and the edge beats on its own until shown.
    bool PageHidden() const { return pageHidden().load(std::memory_order_acquire) != 0; }

    // Once for the module: the page's visibility, now and at every change.
    static void WatchPage()
    {
        static std::atomic<bool> watched{false};
        if (watched.exchange(true)) return;
#if defined(__EMSCRIPTEN__)
        MAIN_THREAD_ASYNC_EM_ASM({
            var hidden = $0 >>> 2;
            var crossings = $1 >>> 2;
            var say = function() {
                Atomics.store(HEAP32, hidden, document.hidden ? 1 : 0);
                Atomics.add(HEAP32, crossings, 1);
                Atomics.notify(HEAP32, crossings);
            };
            document.addEventListener('visibilitychange', say);
            say();
        }, static_cast<int>(reinterpret_cast<uintptr_t>(&pageHidden())),
           static_cast<int>(reinterpret_cast<uintptr_t>(&ETCS::Crossings())));
#endif
    }

    uint32_t AskFrame()
    {
        const uint32_t ask = frameAsks().fetch_add(1, std::memory_order_relaxed) + 1;
#if defined(__EMSCRIPTEN__)
        MAIN_THREAD_ASYNC_EM_ASM({
            var at = $0 >>> 2;
            var crossings = $1 >>> 2;
            var ask = $2 | 0;
            requestAnimationFrame(function() {
                if (((ask - Atomics.load(HEAP32, at)) | 0) > 0) Atomics.store(HEAP32, at, ask);
                Atomics.add(HEAP32, crossings, 1);
                Atomics.notify(HEAP32, crossings);
            });
        }, static_cast<int>(reinterpret_cast<uintptr_t>(&pageFrame())),
           static_cast<int>(reinterpret_cast<uintptr_t>(&ETCS::Crossings())),
           static_cast<int>(ask));
#endif
        return ask;
    }
    bool FrameCame(uint32_t ask) const
    {
        return static_cast<int32_t>(pageFrame().load(std::memory_order_acquire) - ask) >= 0;
    }

    // ── Lifecycle_ ───────────────────────────────────────────────────────────

    bool DeleteConcrete() override
    {
        std::string conjugate_key = getSourceModule().toString() + ":" + getSourceTag().toString();
        ETCS_LOG("CanvasSurface", "firing self-DestroyEvent for RID:" << getRID());
        return ETCS::DestroyEvent{conjugate_key.c_str(), this}();
    }

    // Manual-verification convenience only, matching the device backend's: .etcs
    // has no loop construct yet, so a Clear/DrawRect/Present cycle has to happen
    // inside one work func.
    void RunDemo(ETCS::Entity* windowEntity, uint32_t frameCount)
    {
        // The window is pumped through its own verb, and whether it is still
        // up is its skin (ontology/Gate.h).
        if (!windowEntity || !windowEntity->getInterfacePointer(ETCS::Buffer("Gate")))
        { ETCS_LOG("CanvasSurface", "RunDemo: parent has no skin to ask whether it is open."); return; }

        for (uint32_t i = 0; i < frameCount && render_gate_open(windowEntity); ++i)
        {
            ETCS::Buffer none;
            render_call(windowEntity, "PollEvents", none);
            ClearConcrete(0.05f, 0.05f, 0.08f, 1.0f);
            DrawRectConcrete(40, 40, 200, 120, 0.85f, 0.2f, 0.2f, 1.0f);
            DrawRectConcrete(260, 160, 150, 150, 0.2f, 0.7f, 0.3f, 1.0f);
            PresentConcrete();
        }
    }

private:
    // One for the module's life: an ask still waiting when its surface goes
    // writes into nothing that was freed.
    static std::atomic<uint32_t>& frameAsks()
    {
        static std::atomic<uint32_t> asks{0};
        return asks;
    }
    static std::atomic<uint32_t>& pageFrame()
    {
        static std::atomic<uint32_t> at{0};
        return at;
    }
    static std::atomic<uint32_t>& pageHidden()
    {
        static std::atomic<uint32_t> hidden{0};
        return hidden;
    }

    void walkAgain()
    {
        std::lock_guard<std::mutex> lock(m_rasterMutex);
        m_walk = true;
    }

    int32_t surfaceId() const { return static_cast<int32_t>(reinterpret_cast<uintptr_t>(this)); }

    // The flat frame, drawn by the device and put on the canvas whole. No byte
    // of this raster goes to the page.
    void presentFlat(const std::string& target, const std::array<float, 4>& behind)
    {
        m_flat.Sweep([](uint64_t rid) { return render_any_entity(static_cast<ETCS::RID>(rid)) != nullptr; });
        const int32_t* frame = nullptr;
        // Held to the end: the page finds the device by this one's address.
        const ETCS::Held<CanvasInstance> instance = render_held<CanvasInstance>(m_sceneGpu);
        if (instance) frame = m_scenes.PackFlat(m_flat, behind.data(), instance->Handle(), m_sceneNumber, surfaceId());
        m_sceneHandle = instance ? instance->Handle() : 0;
        m_frames.Stop();
        if (!frame) { walkAgain(); return; }

#if defined(__EMSCRIPTEN__)
        const double took = MAIN_THREAD_EM_ASM_DOUBLE({
            var began = performance.now();
            var drawn = Module.etcsGpu.flat($0);
            if (!drawn) return -1;
            var canvas = document.getElementById(UTF8ToString($1));
            if (!canvas) return 0;
            if (canvas.width !== $2) canvas.width = $2;
            if (canvas.height !== $3) canvas.height = $3;
            var ctx = canvas.getContext('2d');
            if (!ctx) return 0;
            ctx.globalCompositeOperation = 'copy';
            ctx.drawImage(drawn, 0, 0);
            ctx.globalCompositeOperation = 'source-over';
            // A canvas the browser dropped is drawn again from a new frame.
            var gpu = $4;
            canvas.oncontextrestored = function() { Module.etcsGpu.again(gpu); };
            return performance.now() - began;
        }, frame, target.c_str(), m_flat.width(), m_flat.height(), m_sceneHandle);
        if (took < 0.0) { m_flat.Forget(); walkAgain(); return; }
        m_frames.Add(took);
#endif
        m_flat.Sent();
        m_frames.Presented();
    }

    // What this surface kept on the device goes with it.
    void dropScenes()
    {
        if (!m_sceneHandle) return;
        MAIN_THREAD_EM_ASM({ Module.etcsGpu.drop($0, $1); }, m_sceneHandle, surfaceId());
        m_sceneHandle = 0;
    }

    // Reallocate to the window's size at a frame boundary. Allocate is
    // idempotent for an unchanged size, so this is a comparison in the common
    // case; a real change loses the frame in progress, which is what a resize is.
    void PollResize()
    {
        ETCS::Entity* window = render_any_entity(m_window);
        ETCS::LifetimeHold hold(window);
        if (!window || !hold) return;
        WindowSize want{0, 0};
        if (!render_size_of(window, want)) return;
        if (want.width == 0 || want.height == 0) return;
        if (want.width == PixelWidth() && want.height == PixelHeight()) return;

        std::lock_guard<std::mutex> lock(m_rasterMutex);
        ETCS_LOG("CanvasSurface", "resize " << PixelWidth() << "x" << PixelHeight()
                 << " -> " << want.width << "x" << want.height);
        Allocate(want.width, want.height);
        m_front.clear();
        m_front_w = m_front_h = 0;
        m_walk   = true;
        m_walked = false;
    }

    /*
     * Whether the page actually has the element this surface is aimed at. Asked
     * once at Create and once per SetTarget, purely so a typo in an id reads as a
     * named complaint in the log rather than as a canvas that stays blank for no
     * stated reason.
     */
    bool TargetExists() const
    {
#if defined(__EMSCRIPTEN__)
        return MAIN_THREAD_EM_ASM_INT({
            return document.getElementById(UTF8ToString($0)) ? 1 : 0;
        }, m_target.c_str()) != 0;
#else
        return false;
#endif
    }

    CanvasInstance* m_instance        = nullptr;
    // The window this surface is bound to, by RID: it is another provider's
    // node and can go away first. Zero once a script sized the surface itself.
    ETCS::RID       m_window          = 0;
    /*
     * The canvas element this surface presents to. Defaults to "canvas" because
     * that is the id emscripten's own machinery assumes and the id every page in
     * this tree has used so far, so a session that never mentions a target
     * behaves exactly as it did before targets existed.
     *
     * Under m_rasterMutex with the pixels, not beside them: Present reads the
     * bytes and the destination together, and a SetTarget landing between the two
     * would put one surface's raster on another surface's canvas for a frame.
     */
    std::string     m_target          = "canvas";

    // One mutex over the raster. Every entry point either writes pixels or reads
    // them all at once, so there is nothing finer to lock.
    std::mutex            m_rasterMutex;
    std::array<float, 4>  m_clearColor { 0.0f, 0.0f, 0.0f, 1.0f };
    ETCS::RID             m_composeRoot = 0;

    // The next tick walks the root whatever its edge says: it is a new one, or
    // the raster or the canvas is. And a walk that Present has not shown yet.
    bool                  m_walk   = true;
    bool                  m_walked = false;
    ETCS::ObserverEdge    m_frameEdge;
    static constexpr uint64_t kFrame = 0x4652414D45000000ull;   // "FRAME"

    // This frame's scene, when the device draws it, and which device: the
    // Instance, its number for it, and what the page knows that Instance by.
    std::shared_ptr<const DeviceScene> m_scene;
    int32_t      m_sceneX = 0, m_sceneY = 0;
    // A flat view's frame instead, and what the device holds of its pictures.
    FlatScene    m_flat;
    bool         m_flatTaken = false;
    ETCS::RID    m_sceneGpu    = 0;
    int32_t      m_sceneNumber = 0;
    int32_t      m_sceneHandle = 0;
    WebGpuScenes m_scenes;

    // Front buffer -- last snapshot Present published. Draws never touch it.
    std::vector<uint8_t>  m_front;
    uint32_t              m_front_w = 0;
    uint32_t              m_front_h = 0;

    bool       m_dead = false;
    FrameTimes m_frames;
    FrameCall  m_before;
};

#endif // RENDERPROVIDER_CANVASSURFACE_H__
