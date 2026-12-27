#ifndef RENDERPROVIDER_H__
#define RENDERPROVIDER_H__

#define ETCS_DLL_EXPORTS
#include "../../core_defs.h"
#include "../../ontology.h"
#include "Contract_RenderProvider.h"

#include <chrono>
#include <string>
#include <thread>

// RenderProvider -- Vulkan, three tags:
//
//   Instance     -- the VkInstance/device/queue/command pool. Flat (no
//                   ontology supertype but Lifecycle): there is one Vulkan
//                   backend, and nothing addresses "an instance"
//                   generically.
//   Surface      -- the window-bound presentable surface
//                   [Surface + Presentable + Resizable]. Spawned as a
//                   CHILD of a WindowProvider::Window; reaches its parent
//                   through the generic interface-pointer surface, never
//                   through a compile-time dependency on WindowProvider.
//   ImageSurface -- an offscreen CPU-backed surface
//                   [Surface + Pixels + Resizable]. A layer.
//
// The pair is the point: both answer Clear/DrawRect/Blit, one composites
// on the CPU into its own bytes and the other uploads and draws on the
// GPU, and a caller composing a layer stack writes the same calls either
// way. That is the surface PintaProvider projects onto.
//
// Deliberately absent, all flagged rather than forgotten:
//   - validation layers (VulkanInstance::Create's own comment)
//   - a script-driven frame loop: .etcs has no loop construct today, so
//     Surface.RunDemo drives frames internally the way Window.Run already
//     does. The real fix is a ProduceFrames/ConsumeFrames stream pair, at
//     which point this tag becomes HYBRID -- see RenderProvider.cc.
//   - resampling on blit (Pixels_::Composite's own comment)

// Source resolution for Blit: a RID in, a Surface_* out, through this
// provider's own leaf table (render_resolve, Contract_RenderProvider.h).
//
// A surface is this provider's contract, not an ontology family, so the RID
// has to name one of this provider's own nodes: any of them, whichever tag it
// was spawned as. Another provider's pixels do not arrive by RID -- they
// arrive on a stream the script wires.

// rp_resolve_tag now lives in Contract_RenderProvider.h -- see its comment
// there for why it had to move up.

// ── Instance ─────────────────────────────────────────────────────────────

DEFINE_WORK_FUNC(Instance, Create)
{
    (void)ctx; (void)data;
    if (!self.Create())
        ETCS_LOG("Instance::Create", "Vulkan instance bring-up failed.");
}

DEFINE_WORK_FUNC(Instance, Delete)
{
    (void)ctx; (void)data;
    self.DeleteConcrete();
}

// ── Device ───────────────────────────────────────────────────────────────
//
// Takes the Instance's RID and nothing else: what this type says is which
// device is reachable from whatever it is a child of, and that is one fact.

DEFINE_WORK_FUNC_TYPED(Device, Create, (ETCS::RID, instance_rid))
{
    (void)ctx;
    if (!self.Create(instance_rid))
        ETCS_LOG("Device::Create", "RID:" << instance_rid
                 << " is not a Created RenderProvider::Instance -- whatever owns "
                    "this keeps working on the host.");
}

DEFINE_WORK_FUNC(Device, Delete)
{
    (void)ctx; (void)data;
    self.Delete();
}

// ── Surface (window-bound, presentable) ──────────────────────────────────

// Create <instance_rid> [<shader_dir>] -- the RID is parsed off the raw
// buffer rather than declared as a typed field, matching HttpServer's own
// AddHandler/AddRoute convention (NetworkProvider.h) for taking a
// script-supplied @name. shader_dir defaults to "shaders/", resolved
// relative to the process cwd exactly like FileHtmlPage::LoadFromDisk's
// path -- nothing in this codebase locates a module's own install
// directory yet, and inventing that mechanism here would be a bigger
// change than this milestone warrants.
DEFINE_WORK_FUNC(Surface, Create)
{
    (void)ctx;
    ETCS::RID   instance_rid = 0;
    std::string shader_dir;
    data >> instance_rid;
    data >> shader_dir;

    if (instance_rid == 0)
    {
        ETCS_LOG("Surface::Create", "no Instance RID given -- spawn a RenderProvider::Instance, "
                                     "call Create on it, and pass it here.");
        return;
    }

    // Resolved through this module's own "Instance" tag list rather than a
    // family aggregate: Instance is flat by design, so its tag list IS the
    // only place it appears.
    ETCS::Entity* raw = rp_resolve_tag("Instance", instance_rid);
    if (!raw)
    {
        ETCS_LOG("Surface::Create", "RID:" << instance_rid << " is not a RenderProvider::Instance.");
        return;
    }
    // getTrueType(), not a static_cast off Entity*: Entity is a VIRTUAL
    // base here, so a direct downcast from it is ill-formed -- this is the
    // same recovery route the work-func trampolines themselves use.
    Instance* instance = static_cast<Instance*>(raw->getTrueType());

    if (!self.Create(instance, shader_dir))
        ETCS_LOG("Surface::Create", "surface bring-up failed.");
}

/*
 * WHICH OUTPUT THIS SURFACE PRESENTS TO, by name.
 *
 * One session, several surfaces, several destinations: in the browser the name is
 * a canvas element's id and a page may hold as many as it likes, which is what
 * makes a toolbar strip beside the main view possible at all
 * (CanvasSurface::SetTarget explains why this belongs to the surface and not to
 * the window). The device backend has one target per swapchain and says so
 * (VulkanSurface::SetTarget) rather than storing a name nothing reads.
 */
DEFINE_WORK_FUNC_TYPED(Surface, SetTarget, (std::string, element_id))
{
    (void)ctx;
    self.SetTarget(element_id);
}

/*
 * An explicit size, which a surface following its window does not have. Stating
 * one makes this surface a REGION of the page rather than the whole frame, and on
 * the browser backend it also stops the follow -- being told and following cannot
 * both be live (CanvasSurface::ResizeTo).
 */
DEFINE_WORK_FUNC_TYPED(Surface, ResizeTo, (uint32_t, w), (uint32_t, h))
{
    (void)ctx;
    if (!self.ResizeTo(WindowSize{ w, h }))
        ETCS_LOG("Surface::ResizeTo", "the surface declined " << w << "x" << h << ".");
}

DEFINE_WORK_FUNC_TYPED(Surface, Clear, (float, r), (float, g), (float, b), (float, a))
{
    (void)ctx;
    self.Clear(r, g, b, a);
}

DEFINE_WORK_FUNC_TYPED(Surface, DrawRect, (int32_t, x), (int32_t, y), (uint32_t, w), (uint32_t, h),
                                            (float, r), (float, g), (float, b), (float, a))
{
    (void)ctx;
    self.DrawRect(x, y, w, h, r, g, b, a);
}

// Blit <source_rid> <x> <y> <w> <h> <opacity> -- w/h of 0 mean the
// source's own size. The source is resolved through the Surface family, so
// it can be any surface from any module.
DEFINE_WORK_FUNC_TYPED(Surface, Blit, (ETCS::RID, source), (int32_t, x), (int32_t, y),
                                       (uint32_t, w), (uint32_t, h), (float, opacity))
{
    (void)ctx;
    Surface_* src = render_resolve<Surface_>(source);
    if (!src)
    {
        ETCS_LOG("Surface::Blit", "RID:" << source << " is not a Surface.");
        return;
    }
    self.Blit(src, x, y, w, h, opacity);
}

// Compose <drawable_rid> -- bind a Drawable root that the frame edge re-walks
// every tick, instead of replaying whatever the script last drew. Zero unbinds
// and returns the surface to the retained model. See
// VulkanSurface::SetComposeRoot for why a tree that moves needs the other one.
DEFINE_WORK_FUNC_TYPED(Surface, Compose, (ETCS::RID, root))
{
    (void)ctx;
    if (root != 0 && !render_resolve<Drawn_>(root))
    {
        ETCS_LOG("Surface::Compose", "RID:" << root << " does not resolve as a Drawable.");
        return;
    }
    self.SetComposeRoot(root);
    ETCS_LOG("Surface::Compose", (root == 0
             ? "unbound -- back to the retained composition."
             : "bound; the frame edge now re-walks this tree each tick."));
}

DEFINE_WORK_FUNC(Surface, Present)
{
    (void)ctx; (void)data;
    self.Present();
}

DEFINE_WORK_FUNC(Surface, Delete)
{
    (void)ctx; (void)data;
    self.DeleteConcrete();
}

// ── Surface frame edge ───────────────────────────────────────────────────
//
// The frame pump, as a produce/consume pair -- the same shape
// Window.ProduceEvents/ConsumeEvents already uses for input, applied to
// output. This is what lets a renderer run somewhere other than the thread
// that owns the window's poll loop (scripts/render_frames.etcs).
//
// THE SPLIT, and why it is this way round: ProduceFrames is a CLOCK and
// nothing else, ConsumeFrames does every Vulkan call.
//
// The tempting split -- acquire on the produce side, record/submit/present
// on the consume side -- puts two threads on the same VkQueue and
// VkSwapchainKHR, both of which Vulkan requires the application to
// externally synchronise. That buys nothing: the goal is only to get frames
// OFF the poll thread, not to parallelise a single surface's submission. So
// every queue-touching call stays on the consume thread, which makes this
// surface single-threaded from Vulkan's point of view, and the edge carries
// a tick rather than a half-built frame.
//
// Where the thread ledger lands (see render_script_streamed.etcs):
//   produce -> a ThreadPool worker, held for the surface's lifetime
//   consume -> the detached script thread, blocked on the stream
//
// Draws still arrive from whatever thread calls Clear/DrawRect/Blit -- the
// script's -- so the surface's own state is mutex-guarded and Present works
// off a snapshot. See VulkanSurface::PresentConcrete.
struct RenderFrameTick { uint64_t index; };

// Default pacing, in milliseconds, when the stream config says nothing.
// ~60Hz, a placeholder for asking the swapchain about its present mode,
// which is where real pacing belongs.
static constexpr uint32_t RENDER_FRAME_INTERVAL_MS = 16;

// ProduceFrames [<interval_ms>] -- the stream's config buffer carries the
// pacing, and ZERO means unpaced: emit as fast as the edge accepts, and let
// the consumer's back-pressure set the rate.
//
// That mode is the honest way to ask "how fast can this pipeline actually
// go", because the answer is then measured BY the pipeline rather than by a
// clock on one of its calls -- writeRaw blocks exactly when the consumer is
// behind, so ticks completed over an interval IS throughput, with acquire,
// submit and present all inside it. A fixed sleep here would silently cap
// any such measurement at its own frequency, which is what 16ms did.
//
// Paced stays the default because a normal frame loop should not spin a
// pool worker at 100% to draw a canvas nobody is editing.
DEFINE_STREAM_FUNC_PRODUCE(Surface, ProduceFrames)
{
    uint32_t interval_ms = RENDER_FRAME_INTERVAL_MS;
    {
        std::string cfg = data.restAsString();
        if (!cfg.empty())
        {
            try { interval_ms = static_cast<uint32_t>(std::stoul(cfg)); }
            catch (const std::exception&)
            {
                ETCS_LOG("Surface::ProduceFrames", "unreadable interval '" << cfg
                         << "' -- using the " << RENDER_FRAME_INTERVAL_MS << "ms default.");
            }
        }
    }
    ETCS_LOG("Surface::ProduceFrames", "clock started at "
             << (interval_ms == 0 ? std::string("max speed (back-pressure paced)")
                                   : std::to_string(interval_ms) + "ms"));

    // Same wait ProduceEvents does: the surface is spawned and Create()d by
    // the script, and detaching the pump before that has finished would
    // start ticking at a swapchain that does not exist yet.
    while (!self.IsActive())
    {
        if (ctx.isInterrupted() || ctx.isTerminated() || !stream.isOpen()) return;
        // Retired BEFORE active is a real order: a script that deletes the
        // surface while this edge is still waiting for it to come up would
        // otherwise spin here forever on an object being reclaimed.
        if (self.Retired()) return;
        // Cooperative, not a yield: IsActive() flips from somewhere this thread
        // does not control, and on the browser's main thread a yield loop never
        // returns to the event loop that would deliver the change. A refusal
        // there means the frame edge was not detached, which is the real mistake.
        if (!etcs_cooperative_pause_ms(1))
        {
            ETCS_LOG("Surface::ProduceFrames", "on the browser's main thread -- detach "
                     "the frame edge so the wait happens off the event loop. Not "
                     "producing frames.");
            return;
        }
    }

    uint64_t index = 0;
    bool stream_alive = true;

    /*
 * RETIRED IS THE FIRST QUESTION, ahead of IsActive.
 *
 * VulkanSurface publishes Retired() for this edge specifically -- its own
 * comment says it is "the question the frame edge asks BEFORE the walk" --
 * and this loop was not asking it. Release sets it while the surface is
 * still whole, so a clock that checks it stops one tick after the release
 * rather than on the tick that faults.
 *
 * AND THE INTERRUPT IS ASKED EVERY ITERATION, which is what makes this loop
 * stoppable rather than merely well-informed. etcs_retire_entity interrupts
 * this body's scope BEFORE it releases anything -- the flag on ctx is set
 * while everything this loop is about to touch is still valid, instead of
 * after -- and ctx is this body's own, so asking it touches nothing of the
 * surface's.
 *
 * STILL COOPERATIVE, so the honest limit stands: this stops at the next
 * iteration, not instantly, and a tick already inside the body runs to its
 * end. What changed is that the window is now bounded by one iteration
 * rather than by whenever the object happens to be reclaimed.
 */
    while (!self.Retired() && self.IsActive() && stream_alive)
    {
        if (ctx.isInterrupted() || ctx.isTerminated()) break;

        RenderFrameTick tick{ index++ };
        ETCS::Buffer slot;
        slot.writeRaw(&tick, sizeof(tick));

        if (!stream.writeRaw(slot))
        {
            ETCS_LOG("Surface::ProduceFrames", "writeRaw failed -- stream closed at frame " << tick.index);
            stream_alive = false;
            break;
        }
        if (interval_ms != 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(interval_ms));
    }

    if (stream.isOpen())
        stream.closeWrite();

    // THIS BODY HAS LEFT, and its scope says so when this returns: the flag
    // comes off the surface and whoever waits for its bodies is woken
    // (ScopeTag, Entity::awaitScopesDrained).
    ETCS_LOG("Surface::ProduceFrames", "clock stopped after " << index << " ticks.");
}

DEFINE_STREAM_FUNC_CONSUME(Surface, ConsumeFrames)
{
    (void)data;

    uint64_t presented = 0;
    // Timed from the FIRST tick, not from entry: the producer waits for the
    // surface to go active, so entry-to-first-tick is setup latency, not
    // frame time, and folding it in would drag the rate down by however
    // long the script took to get here.
    std::chrono::steady_clock::time_point first{};

    while (stream.isOpen())
    {
        if (ctx.isInterrupted() || ctx.isTerminated()) break;

        ETCS::Buffer slot;
        if (!stream.readRaw(slot)) break;

        RenderFrameTick tick{};
        slot.readRaw(&tick, sizeof(tick));
        if (presented == 0) first = std::chrono::steady_clock::now();

        // THE EDGE ENDS WHEN THE SURFACE DOES, and it has to be asked here
        // rather than left to the stream closing. A surface goes retired for
        // reasons the stream knows nothing about -- its window's connection
        // dropped, or the arena released it -- and in the moments between that
        // and the closure ending, this loop is the thing still walking a tree
        // that is being torn down. Ending on the surface's own answer makes
        // the frame edge outlive nothing it draws through.
        if (self.Retired())
        {
            ETCS_LOG("Surface::ConsumeFrames", "surface retired after " << presented
                     << " frames -- ending the frame edge rather than drawing "
                     "through a torn-down graph.");
            break;
        }

        // Everything Vulkan happens here, on this one thread. Present pulls
        // the current composition itself -- retained, so a script that drew
        // once keeps being shown rather than blinking out on frame two.
        //
        // Unless a root is bound (Surface.Compose), in which case the tree is
        // re-walked first and the retained list is what that walk produces.
        // The walk is on THIS thread rather than the producer's for the same
        // reason every other Vulkan call is: Blit uploads into mapped staging
        // memory, and that is frame state.
        self.RecomposeBound();
        self.Present();
        ++presented;
    }

    // The throughput number, reported by the side that actually knows it.
    // With an unpaced producer this IS the pipeline's rate and needs no
    // external clock on any single call: writeRaw blocks exactly when this
    // loop falls behind, so frames completed over the interval is what the
    // whole edge -- acquire, record, submit, present -- sustained. Under a
    // paced producer it just reports the pacing back, which is the correct
    // answer to a different question.
    const double secs = (presented > 1)
        ? std::chrono::duration<double>(std::chrono::steady_clock::now() - first).count()
        : 0.0;
    ETCS_LOG("Surface::ConsumeFrames", "stream closed after presenting " << presented
             << " frames" << (secs > 0.0
                 ? " in " + std::to_string(secs) + "s = "
                   + std::to_string(static_cast<double>(presented) / secs) + " fps"
                 : "") << ".");
}

// Manual-verification convenience -- see this file's own header comment.
DEFINE_WORK_FUNC_TYPED(Surface, RunDemo, (uint32_t, frames))
{
    (void)ctx;
    ETCS::Entity* parent = self.getParent();
    if (!parent)
    {
        ETCS_LOG("Surface::RunDemo", "no parent window to poll.");
        return;
    }
    self.RunDemo(parent, frames);
}

// ── ImageSurface (offscreen, CPU-backed) ─────────────────────────────────

DEFINE_WORK_FUNC_TYPED(ImageSurface, Create, (uint32_t, w), (uint32_t, h))
{
    (void)ctx;
    if (!self.Create(w, h))
        ETCS_LOG("ImageSurface::Create", "allocation failed for " << w << "x" << h);
}

DEFINE_WORK_FUNC_TYPED(ImageSurface, Clear, (float, r), (float, g), (float, b), (float, a))
{
    (void)ctx;
    self.Clear(r, g, b, a);
}

DEFINE_WORK_FUNC_TYPED(ImageSurface, DrawRect, (int32_t, x), (int32_t, y), (uint32_t, w), (uint32_t, h),
                                                 (float, r), (float, g), (float, b), (float, a))
{
    (void)ctx;
    self.DrawRect(x, y, w, h, r, g, b, a);
}

// Same call as Surface.Blit, resolved the same way -- this is the CPU
// half of the pair (layer onto layer, rather than layer onto screen).
DEFINE_WORK_FUNC_TYPED(ImageSurface, Blit, (ETCS::RID, source), (int32_t, x), (int32_t, y),
                                            (uint32_t, w), (uint32_t, h), (float, opacity))
{
    (void)ctx;
    Surface_* src = render_resolve<Surface_>(source);
    if (!src)
    {
        ETCS_LOG("ImageSurface::Blit", "RID:" << source << " is not a Surface.");
        return;
    }
    self.Blit(src, x, y, w, h, opacity);
}

DEFINE_WORK_FUNC(ImageSurface, Delete)
{
    (void)ctx; (void)data;
    self.DeleteConcrete();
}

// ── PolygonDrawable2D ────────────────────────────────────────────────────
//
// The scene-graph leaf. A script builds a shape out of corner points stated
// in the PARENT's space, nests more of them inside it, and realises the whole
// tree onto any Surface with one call.

DEFINE_WORK_FUNC(PolygonDrawable2D, Create)
{
    (void)ctx; (void)data;
    self.Create();
}

// Corner points, in the parent's coordinate space -- which is what makes the
// child's own space a consequence of where you put it rather than a second
// thing to configure.
DEFINE_WORK_FUNC_TYPED(PolygonDrawable2D, AddPoint, (int32_t, x), (int32_t, y))
{
    (void)ctx;
    self.AddPoint(x, y);
}

DEFINE_WORK_FUNC(PolygonDrawable2D, ClearPoints)
{
    (void)ctx; (void)data;
    self.ClearPoints();
}

DEFINE_WORK_FUNC_TYPED(PolygonDrawable2D, SetFill,
                       (float, r), (float, g), (float, b), (float, a))
{
    (void)ctx;
    self.SetFill(r, g, b, a);
}

// Restacks among siblings and tells the parent's list its ordering is stale
// -- the explicit seam, since the key moved without membership changing
// (ontology/Orderable.h).
DEFINE_WORK_FUNC_TYPED(PolygonDrawable2D, SetOrder, (int32_t, z))
{
    (void)ctx;
    self.SetOrder(z);
}

// Realise this node and EVERYTHING NESTED UNDER IT onto a surface. One call
// per frame for a whole scene -- the downward half of the contract, which is
// what removes the restatement a script-held scene needs.
//
// The target is resolved through the family aggregate, so it can be this
// module's window surface, its CPU layer, or any Surface a future provider
// registers: this work function has no idea which it got.
DEFINE_WORK_FUNC_TYPED(PolygonDrawable2D, Draw, (ETCS::RID, target))
{
    (void)ctx;
    Surface_* dst = render_resolve<Surface_>(target);
    if (!dst)
    {
        ETCS_LOG("PolygonDrawable2D::Draw", "target RID:" << target
                 << " does not resolve as a Surface.");
        return;
    }
    self.DrawInto(dst);
}

DEFINE_WORK_FUNC_TYPED(PolygonDrawable2D, Clear,
                       (float, r), (float, g), (float, b), (float, a))
{
    (void)ctx;
    self.Clear(r, g, b, a);
}

DEFINE_WORK_FUNC_TYPED(PolygonDrawable2D, DrawRect,
                       (int32_t, x), (int32_t, y), (uint32_t, w), (uint32_t, h),
                       (float, r), (float, g), (float, b), (float, a))
{
    (void)ctx;
    self.DrawRect(x, y, w, h, r, g, b, a);
}

DEFINE_WORK_FUNC_TYPED(PolygonDrawable2D, Blit, (ETCS::RID, source),
                       (int32_t, x), (int32_t, y), (uint32_t, w), (uint32_t, h),
                       (float, opacity))
{
    (void)ctx;
    Surface_* src = render_resolve<Surface_>(source);
    if (!src)
    {
        ETCS_LOG("PolygonDrawable2D::Blit", "source RID:" << source
                 << " does not resolve as a Surface.");
        return;
    }
    self.Blit(src, x, y, w, h, opacity);
}

DEFINE_WORK_FUNC(PolygonDrawable2D, Delete)
{
    (void)data; (void)ctx;
    self.DeleteConcrete();
}

// ── CompositeDrawable2D ──────────────────────────────────────────────────

DEFINE_WORK_FUNC_TYPED(CompositeDrawable2D, Create, (uint32_t, w), (uint32_t, h))
{
    (void)ctx;
    self.Create(w, h);
}

// Where this buffer sits in its parent's space. Its CONTENTS do not move with
// it -- children are stated in this node's own space, so moving the compositor
// moves the whole merged result and nothing inside it is recomputed.
/*
 * SetHidden <0|1> -- present in the tree, not drawn. The family's own flag
 * (ontology/DrawableBase.h says why it lives there and what it does not mean);
 * this is only the script's way to reach it, and a popup is the caller that needs
 * it: a panel with no way to be hidden is either always on screen or has to be
 * unparented, and both make "is it showing" a second fact.
 */
DEFINE_WORK_FUNC_TYPED(CompositeDrawable2D, SetHidden, (int32_t, hidden))
{
    (void)ctx;
    self.SetHidden(hidden != 0);
}

DEFINE_WORK_FUNC_TYPED(CompositeDrawable2D, SetPosition, (int32_t, x), (int32_t, y))
{
    (void)ctx;
    self.SetPosition(x, y);
}

DEFINE_WORK_FUNC_TYPED(CompositeDrawable2D, SetOrder, (int32_t, z))
{
    (void)ctx;
    self.SetOrder(z);
}

DEFINE_WORK_FUNC_TYPED(CompositeDrawable2D, SetBackground,
                       (float, r), (float, g), (float, b), (float, a))
{
    (void)ctx;
    self.SetBackground(r, g, b, a);
}

// SetRetain <0|1> -- stop clearing to the background on recompose, for a node
// whose pixels something outside the tree also writes. See SetRetain itself.
DEFINE_WORK_FUNC_TYPED(CompositeDrawable2D, SetRetain, (int32_t, on))
{
    (void)ctx;
    self.SetRetain(on != 0);
    ETCS_LOG("CompositeDrawable2D", "retain " << (on ? "ON -- the buffer is the picture"
                                                    : "OFF -- the buffer is derived from the tree"));
}

/*
 * MoveTo / ResizeTo -- the FAMILY verbs, exposed so a script can drive by hand
 * exactly what a layout drives automatically.
 *
 * MoveTo does the same work as SetPosition and both stay: SetPosition is what a
 * compositor has always been told, MoveTo is what the family asks of anything
 * placeable (RenderProvider/Contracts.h). Naming them apart rather than aliasing one
 * to the other keeps a script that never heard of layout reading the way it
 * always did.
 *
 * ResizeTo REALLOCATES the buffer -- see CompositeDrawable2D.h on what happens
 * to a retained canvas's pixels when it does.
 */
DEFINE_WORK_FUNC_TYPED(CompositeDrawable2D, MoveTo, (int32_t, x), (int32_t, y))
{
    (void)ctx;
    self.MoveTo(Point2D{ x, y });
}

DEFINE_WORK_FUNC_TYPED(CompositeDrawable2D, ResizeTo, (uint32_t, w), (uint32_t, h))
{
    (void)ctx;
    if (!self.ResizeTo(WindowSize{ w, h }))
        ETCS_LOG("CompositeDrawable2D::ResizeTo", "refused " << w << "x" << h << ".");
}

// Recompose if anything beneath changed, then blit once. The same verb
// PolygonDrawable2D answers, doing the same job -- which is what lets a script
// swap one for the other without knowing which it has.
DEFINE_WORK_FUNC_TYPED(CompositeDrawable2D, Draw, (ETCS::RID, target))
{
    (void)ctx;
    Surface_* dst = render_resolve<Surface_>(target);
    if (!dst)
    {
        ETCS_LOG("CompositeDrawable2D::Draw", "target RID:" << target
                 << " does not resolve as a Surface.");
        return;
    }
    self.DrawInto(dst);
    ETCS_LOG("CompositeDrawable2D::Draw", "recompositions so far: "
             << self.Recompositions());
}

DEFINE_WORK_FUNC_TYPED(CompositeDrawable2D, Clear,
                       (float, r), (float, g), (float, b), (float, a))
{
    (void)ctx;
    self.Clear(r, g, b, a);
}

DEFINE_WORK_FUNC_TYPED(CompositeDrawable2D, DrawRect,
                       (int32_t, x), (int32_t, y), (uint32_t, w), (uint32_t, h),
                       (float, r), (float, g), (float, b), (float, a))
{
    (void)ctx;
    self.DrawRect(x, y, w, h, r, g, b, a);
}

DEFINE_WORK_FUNC_TYPED(CompositeDrawable2D, Blit, (ETCS::RID, source),
                       (int32_t, x), (int32_t, y), (uint32_t, w), (uint32_t, h),
                       (float, opacity))
{
    (void)ctx;
    Surface_* src = render_resolve<Surface_>(source);
    if (!src)
    {
        ETCS_LOG("CompositeDrawable2D::Blit", "source RID:" << source
                 << " does not resolve as a Surface.");
        return;
    }
    self.Blit(src, x, y, w, h, opacity);
}

DEFINE_WORK_FUNC(CompositeDrawable2D, Delete)
{
    (void)data; (void)ctx;
    self.DeleteConcrete();
}

/*
 * PIXELS AND PICTURES IN, OFF A STREAM: <producer> -> <compositor>.ConsumePixels,
 * wired in the script. This is how what another provider holds gets here; the
 * stream is the whole contract. A message is one head slot, then its bytes in
 * order in as many slots as they take. The head's first word says which kind:
 *
 *   "PXF1"  RGBA8 (straight alpha), rows top to bottom, that replaces a
 *           rectangle of the node the head names
 *   "PIC1"  images, and what nodes show of them (RenderProvider/Pictures.h)
 *
 * A node is this compositor or any other pixel node of this provider. What
 * names a node that is gone is read and dropped, so the stream stays in step;
 * a head that does not read as one ends the edge.
 */
static constexpr uint32_t RENDER_PIXEL_FRAME_MAGIC = 0x31465850u;   // "PXF1"
static constexpr uint32_t RENDER_PIXEL_FRAME_SIDE  = 16384;         // widest rectangle taken

struct RenderPixelFrameHead
{
    uint32_t magic;
    uint32_t bytes;     // w*h*4, what follows
    uint64_t target;
    int32_t  x;
    int32_t  y;
    uint32_t w;
    uint32_t h;
};

DEFINE_STREAM_FUNC_CONSUME(CompositeDrawable2D, ConsumePixels)
{
    (void)data; (void)self;
    StreamedPictures pictures;
    std::vector<uint8_t> bytes;
    uint64_t messages = 0;
    ETCS::Buffer slot;

    auto read_bytes = [&](size_t want)
    {
        bytes.resize(want);
        for (size_t got = 0; got < want; )
        {
            if (!stream.readRaw(slot)) return false;
            const size_t n = slot.written;
            if (n == 0 || n > want - got) return false;
            slot.readRaw(bytes.data() + got, n);
            got += n;
        }
        return true;
    };

    while (stream.isOpen())
    {
        if (ctx.isInterrupted() || ctx.isTerminated()) break;
        if (!stream.readRaw(slot)) break;

        RenderPictureHead    picture{};
        RenderPixelFrameHead frame{};
        bool read = false;
        if (slot.written == sizeof(picture))
        {
            slot.readRaw(&picture, sizeof(picture));
            read = picture.magic == RENDER_PICTURE_MAGIC && read_bytes(picture.bytes)
                && pictures.Take(picture, bytes);
        }
        else if (slot.written == sizeof(frame))
        {
            slot.readRaw(&frame, sizeof(frame));
            read = frame.magic == RENDER_PIXEL_FRAME_MAGIC
                && frame.w != 0 && frame.h != 0
                && frame.w <= RENDER_PIXEL_FRAME_SIDE && frame.h <= RENDER_PIXEL_FRAME_SIDE
                && static_cast<uint64_t>(frame.w) * frame.h * 4 == frame.bytes
                && read_bytes(frame.bytes);
            if (read)
                if (ETCS::Held<Pixels_> dst = render_held<Pixels_>(frame.target))
                {
                    std::lock_guard<std::mutex> sized(dst->SizeLock());
                    dst->Replace(frame.x, frame.y, frame.w, frame.h, bytes.data());
                }
        }
        if (!read)
        {
            ETCS_LOG("ConsumePixels", "not a message, or cut short -- ending the edge.");
            break;
        }
        ++messages;
    }

    ETCS_LOG("ConsumePixels", "edge closed after " << messages << " messages.");
}

/*
 * PIXELS OUT, ON A STREAM: <layer>.ProducePixels [<target>] -> <consumer>,
 * wired in the script. One frame in the format above, holding the layer's
 * whole picture as it stands when the edge starts, and then the edge closes.
 *
 * The head names <target> when the config gives one and this layer when it
 * gives none, so wired into ConsumePixels with another pixel node as the
 * target it is a copy onto that node.
 */
static constexpr uint32_t RENDER_PIXEL_FRAME_CHUNK = 240;

DEFINE_STREAM_FUNC_PRODUCE(ImageSurface, ProducePixels)
{
    uint64_t target = self.getRID();
    {
        std::string cfg = data.restAsString();
        if (!cfg.empty())
        {
            try { target = std::stoull(cfg); }
            catch (const std::exception&)
            {
                ETCS_LOG("ImageSurface::ProducePixels", "unreadable target '" << cfg
                         << "' -- producing nothing.");
                return;
            }
        }
    }
    if (ctx.isInterrupted() || ctx.isTerminated()) return;
    if (!self.PixelData())
    {
        ETCS_LOG("ImageSurface::ProducePixels", "RID:" << self.getRID()
                 << " has no pixels yet -- producing nothing.");
        return;
    }

    // Copied out first: the frame is one picture, whatever is drawn while it
    // crosses.
    const std::vector<uint8_t> bytes(self.PixelData(), self.PixelData() + self.PixelBytes());

    RenderPixelFrameHead head{};
    head.magic  = RENDER_PIXEL_FRAME_MAGIC;
    head.bytes  = static_cast<uint32_t>(bytes.size());
    head.target = target;
    head.x = 0; head.y = 0;
    head.w = self.PixelWidth(); head.h = self.PixelHeight();

    ETCS::Buffer slot;
    slot.writeRaw(&head, sizeof(head));
    if (!stream.writeRaw(slot)) return;

    for (size_t at = 0; at < bytes.size(); at += RENDER_PIXEL_FRAME_CHUNK)
    {
        if (ctx.isInterrupted() || ctx.isTerminated()) return;
        const size_t n = std::min<size_t>(RENDER_PIXEL_FRAME_CHUNK, bytes.size() - at);
        slot.reset();
        slot.writeRaw(bytes.data() + at, n);
        if (!stream.writeRaw(slot)) return;
    }
}

// The turn rate, reported the way it is derived: the setting on one side, the
// lens it is measured against in the middle, and the radians that come out --
// so a value that feels wrong can be traced to which input is wrong rather
// than guessed at.
//
// The turns-per-pass line stays because it is the intuition people carry, but
// it reads as a CONSEQUENCE now. It used to be the setting, and printing it
// next to the sensitivity is the clearest way to say which of the two is
// upstream of the other.
static inline void logTurnRate(Scene3D& self)
{
    ETCS_LOG("Scene3D", "look mapping: the " << self.FrameWidth() << "x" << self.FrameHeight()
             << " frame spans " << self.YawSpanTurns() << " full turn(s) of yaw across its width "
             << "and " << self.PitchSpanDeg() << " degrees of pitch down its height "
             << "(sensitivity " << self.Sensitivity() << "). The pointer's position over the "
             << "frame IS the direction -- nothing accumulates, so putting it back where it was "
             << "puts the view back exactly.");
}

// ── Scene3D ──────────────────────────────────────────────────────────────

DEFINE_WORK_FUNC_TYPED(Scene3D, Create, (float, w), (float, h), (float, d))
{
    (void)ctx;
    self.Create(w, h, d);
}

// The CENTRE of this box, in its parent's space. On the root of a scene this
// is also the whole scene's position -- which is what makes WASD one
// translation rather than a walk (Scene3D.h).
DEFINE_WORK_FUNC_TYPED(Scene3D, SetPosition, (float, x), (float, y), (float, z))
{
    (void)ctx;
    self.SetPosition(x, y, z);
}

DEFINE_WORK_FUNC_TYPED(Scene3D, Move, (float, dx), (float, dy), (float, dz))
{
    (void)ctx;
    self.Move(dx, dy, dz);
}

DEFINE_WORK_FUNC_TYPED(Scene3D, SetColor, (float, r), (float, g), (float, b), (float, a))
{
    (void)ctx;
    self.SetColor(r, g, b, a);
}

DEFINE_WORK_FUNC_TYPED(Scene3D, SetOrder, (int32_t, z))
{
    (void)ctx;
    self.SetOrder(z);
}

// Terminal speed in scene units per SECOND, and how fast motion bleeds off.
// Held keys are an acceleration, not a displacement, so these two are the whole
// of the feel: terminal speed is where impulse and drag balance, and damping
// sets how quickly it gets there and how long it coasts after release.
DEFINE_WORK_FUNC_TYPED(Scene3D, SetSpeed, (float, units_per_sec))
{
    (void)ctx;
    self.SetSpeed(units_per_sec);
}

DEFINE_WORK_FUNC_TYPED(Scene3D, SetDamping, (float, per_sec))
{
    (void)ctx;
    self.SetDamping(per_sec);
}

/*
 * SetSensitivity <span> -- the ONE knob, and its unit is a SPAN: how much of
 * each rotational axis the camera's frame covers. 1.0 means the width is one
 * full turn of yaw and the height is the full pitch range, so every direction
 * is reachable without the pointer leaving the view.
 *
 * A RANGE, NOT A RATE, and that is why it can finally be tuned once. Nothing
 * accumulates in an absolute mapping, so this cannot compound or drift, and it
 * means the same thing after an hour as in the first second. The two rates it
 * replaces both failed for the same underlying reason -- see
 * Scene3D::SetSensitivity, and PointerPosition for why deltas were the wrong
 * primitive on a display that will not move a pointer.
 */
DEFINE_WORK_FUNC_TYPED(Scene3D, SetSensitivity, (float, scale))
{
    (void)ctx;
    self.SetSensitivity(scale);
    logTurnRate(self);
}

// A push, in joules along a direction -- the primitive the input edge drives,
// exposed because a script nudging a scene should go through the same energy
// accounting the keys do rather than around it.
DEFINE_WORK_FUNC_TYPED(Scene3D, Impulse, (float, dx), (float, dy), (float, dz),
                                          (float, joules))
{
    (void)ctx;
    self.Push(dx, dy, dz, joules);
}

// All kinetic energy to heat, at once. What a collision with something
// immovable does; the energy stays on the point, it just stops being motion.
DEFINE_WORK_FUNC(Scene3D, Halt)
{
    (void)data; (void)ctx;
    self.Halt();
}

// Read the order vector back: both rows, and the three quantities the relation
// between them defines. The shell's window into what a point is carrying.
// Where the look is pointing and how fast it gets there. Both angles carry
// bounds that applyLookTo enforces and nothing could previously read, and the
// rate is now derived from the camera's lens rather than set -- so all four of
// these are answers rather than settings, and this is the only place to see
// them.
DEFINE_WORK_FUNC(Scene3D, Look)
{
    (void)data; (void)ctx;
    constexpr float DEG = 57.2957795f;
    ETCS_LOG("Scene3D::Look",
             "yaw=" << self.Yaw() << " rad (" << self.Yaw() * DEG << " deg), wrapped to [-pi, pi)"
             "   pitch=" << self.Pitch() << " rad (" << self.Pitch() * DEG << " deg), "
             "the VIEW's elevation, +/-85 deg"
             "\n    the " << self.FrameWidth() << "x" << self.FrameHeight() << " frame spans "
             << self.YawSpanTurns() << " turn(s) of yaw across its width and "
             << self.PitchSpanDeg() << " degrees of pitch down its height (sensitivity "
             << self.Sensitivity() << ", yaw only -- a bounded axis cannot be compressed "
             "without putting its own stops inside the frame). Seeded looking "
             << self.ReferenceElevationDeg() << " deg from the horizon, which the pitch "
             "range is NOT centred on: the range is the world's, so the view cannot run "
             "past the pole at one end while stopping short at the other."
             "\n    Absolute: the pointer's position over the frame is the direction, so "
             "nothing accumulates and nothing drifts.");
}

DEFINE_WORK_FUNC(Scene3D, Order)
{
    (void)data; (void)ctx;
    // Printed as floats: the rows are fixed-point, and a report is a picture.
    const OrderVector& o = self.Body();
    const OrderVector& e = self.LastEmission();
    ETCS_LOG("Scene3D::Order",
             "row0 (" << o.x.ToFloat() << ", " << o.y.ToFloat() << ", " << o.z.ToFloat() << ", RID:" << o.rid << ")  "
             "row1 (" << o.ox.ToFloat() << ", " << o.oy.ToFloat() << ", " << o.oz.ToFloat() << ", E=" << o.energy.ToFloat() << ")  "
             "kinetic=" << o.KineticEnergy().ToFloat() << " heat=" << o.Heat().ToFloat()
             << " fraction=" << o.KineticFraction().ToFloat()
             << "  emissivity=" << self.Emissivity()
             << " shed-to-environment=" << self.EmittedToEnvironment()
             << "\n    row2 pivot (" << o.fx.ToFloat() << ", " << o.fy.ToFloat() << ", " << o.fz.ToFloat()
             << ", r=" << o.radius.ToFloat() << ")  "
             << (o.IsAggregate() ? "aggregate" : "leaf")
             << "   row3 spinor (" << o.qx.ToFloat() << ", " << o.qy.ToFloat() << ", " << o.qz.ToFloat()
             << ", w=" << o.qw.ToFloat() << ")"
             << "\n    body-ticks=" << self.BodyTicks()
             << "\n    last crossing: row0 (" << e.x.ToFloat() << ", "
             << e.y.ToFloat() << ", " << e.z.ToFloat()
             << ", RID:" << e.rid << ")  row1 ("
             << e.ox.ToFloat() << ", " << e.oy.ToFloat() << ", "
             << e.oz.ToFloat() << ", E=" << e.energy.ToFloat() << ")"
             << "  heat=" << e.Heat().ToFloat()
             << " interval=" << e.interval.ToFloat()
             << " uncertainty=" << std::hex << e.uncertainty
             << std::dec);
}

// How fast this node sheds heat into whatever contains it, per second. Drag
// turns motion into heat; this is where the heat goes. Zero is a perfect
// insulator and a legitimate thing to be.
DEFINE_WORK_FUNC_TYPED(Scene3D, SetEmissivity, (float, per_sec))
{
    (void)ctx;
    self.SetEmissivity(per_sec);
}

DEFINE_WORK_FUNC_TYPED(Scene3D, SetVisible, (int32_t, on))
{
    (void)ctx;
    self.SetVisible(on != 0);
}

// Project into a camera on demand -- the same verb the frame path calls, so a
// script can force one view without a frame edge running at all. Useful in the
// shell: move the scene, Render, look at it.
DEFINE_WORK_FUNC_TYPED(Scene3D, Project, (ETCS::RID, camera))
{
    (void)ctx;
    Camera_* cam = render_resolve<Camera_>(camera);
    if (!cam)
    {
        ETCS_LOG("Scene3D::Project", "camera RID:" << camera
                 << " does not resolve as a Camera.");
        return;
    }
    self.Project(cam);
    ETCS_LOG("Scene3D::Project", "projections so far: " << self.Projections());
}

// Depth read-back, per pixel of a camera's frame, in scene units. The family's
// answer made reachable from a script -- negative means nothing of this scene
// is visible there (RenderProvider/Contracts.h).
DEFINE_WORK_FUNC_TYPED(Scene3D, DepthAt, (ETCS::RID, camera), (int32_t, x), (int32_t, y))
{
    (void)ctx;
    Camera_* cam = render_resolve<Camera_>(camera);
    if (!cam)
    {
        ETCS_LOG("Scene3D::DepthAt", "camera RID:" << camera
                 << " does not resolve as a Camera.");
        return;
    }
    ETCS_LOG("Scene3D::DepthAt", "(" << x << "," << y << ") = " << self.DepthAt(cam, x, y));
}

/*
 * ConsumeInput -- the WASD edge.
 *
 * A stream CONSUMER on the scene, fed by the window's own event producer:
 *
 *     window.ProduceEvents() -> scene.ConsumeInput()
 *
 * The two ends live on different entities in different modules, which is a
 * property of what a stream pair IS here (CommandExecutor.h builds the pair on
 * the consumer and hands the producer in) and not an arrangement this module
 * had to negotiate. WindowProvider does not know a renderer exists; this file
 * does not know GLFW exists. What crosses is an eight-byte InputEvent slot:
 * the stream is the contract, and each side declares the layout for itself
 * (RenderProvider/Contracts.h has this side's).
 *
 * WHY A BITSET AND A TICK, rather than moving once per event. An event says a
 * key CHANGED; motion depends on what is currently HELD, and those are
 * different questions. Draining every pending event into the bitset and then
 * integrating once per tick answers the second from the first, gives a rate
 * that is the tick's rather than the OS key-repeat's, and makes two keys held
 * at once a diagonal instead of a race between two repeat timers.
 *
 * hasData() is what makes that possible without a second thread: it is a
 * non-advancing liveness check (MirrorBuffer.h), so the drain takes what is
 * there and returns, where readRaw alone would block until the next keypress
 * and freeze the scene mid-stride the moment a key stopped repeating.
 *
 * The edge ends when the stream closes -- which the window does when it is
 * closed -- or when the closure is signalled. Nothing here polls the window
 * or touches GLFW; the producer already owns that.
 */
/*
 * The keyboard edge: W/S forward, A/D strafe, Q/E vertical.
 *
 * Blocking, and doing nothing but recording. It must not integrate -- motion is
 * advanced where it is OBSERVED, in Scene3D::Project, over the interval since
 * the last projection.
 *
 * hasData() is not used: there is nothing to do here between two events, so a
 * drain loop built on it would spin. readRaw waits, as in every consumer here.
 */
DEFINE_STREAM_FUNC_CONSUME(Scene3D, ConsumeInput)
{
    (void)data;

    ETCS_LOG("Scene3D::ConsumeInput", "key edge open on RID:" << self.getRID()
             << " (" << self.Speed() << " u/s terminal, damping " << self.Damping() << "/s)");

    while (stream.isOpen())
    {
        if (ctx.isInterrupted() || ctx.isTerminated()) break;

        ETCS::Buffer slot;
        if (!stream.readRaw(slot)) break;

        InputEvent ev{};
        slot.readRaw(&ev, sizeof(InputEvent));
        if (ev.action == INPUT_MOTION || ev.key == 0) continue;

        if (ev.action == INPUT_DOWN) self.KeyDown(ev.key);
        else                         self.KeyUp(ev.key);

        // One mark per key change, no polling: it restarts a settled pipeline,
        // and motion sustains its own frames after that.
        self.WakeObservers();
    }

    ETCS_LOG("Scene3D::ConsumeInput", "key edge closed.");
}

/*
 * The pointer edge: absolute position in, look angle out.
 *
 * SEPARATE FROM THE KEYS on purpose. The two channels have nothing to
 * synchronise -- the look is a function of where the pointer is, and a step is a
 * function of which keys are held -- so sharing a stream would only let each
 * queue behind the other's bursts.
 */
DEFINE_STREAM_FUNC_CONSUME(Scene3D, ConsumeLook)
{
    (void)data;

    ETCS_LOG("Scene3D::ConsumeLook", "pointer edge open on RID:" << self.getRID()
             << " -- the pointer's position over the frame IS the direction.");

    while (stream.isOpen())
    {
        if (ctx.isInterrupted() || ctx.isTerminated()) break;

        ETCS::Buffer slot;
        if (!stream.readRaw(slot)) break;

        InputEvent ev{};
        slot.readRaw(&ev, sizeof(InputEvent));
        if (ev.action != INPUT_MOTION) continue;

        self.PointerPosition(ev.x, ev.y);
        self.WakeObservers();
    }

    ETCS_LOG("Scene3D::ConsumeLook", "pointer edge closed.");
}

DEFINE_WORK_FUNC(Scene3D, Delete)
{
    (void)data; (void)ctx;
    self.DeleteConcrete();
}

// ── Camera3D ─────────────────────────────────────────────────────────────

DEFINE_WORK_FUNC_TYPED(Camera3D, Create, (uint32_t, w), (uint32_t, h))
{
    (void)ctx;
    self.Create(w, h);
}

// Where the VIEW sits in its parent's 2D space -- the camera is a Drawable2D
// like any other, so this is the same call a compositor takes and means the
// same thing.
DEFINE_WORK_FUNC_TYPED(Camera3D, SetPosition, (int32_t, x), (int32_t, y))
{
    (void)ctx;
    self.SetPosition(x, y);
}

// The family verbs, same pair as CompositeDrawable2D's and here for the same
// reason -- a 3D view in a resizing panel is the first thing anyone puts in a
// layout. ResizeTo keeps nothing: the next projection fills the frame anyway.
DEFINE_WORK_FUNC_TYPED(Camera3D, MoveTo, (int32_t, x), (int32_t, y))
{
    (void)ctx;
    self.MoveTo(Point2D{ x, y });
}

DEFINE_WORK_FUNC_TYPED(Camera3D, ResizeTo, (uint32_t, w), (uint32_t, h))
{
    (void)ctx;
    if (!self.ResizeTo(WindowSize{ w, h }))
        ETCS_LOG("Camera3D::ResizeTo", "refused " << w << "x" << h << ".");
}

DEFINE_WORK_FUNC_TYPED(Camera3D, SetOrder, (int32_t, z))
{
    (void)ctx;
    self.SetOrder(z);
}

DEFINE_WORK_FUNC_TYPED(Camera3D, SetBackground,
                       (float, r), (float, g), (float, b), (float, a))
{
    (void)ctx;
    self.SetBackground(r, g, b, a);
}

DEFINE_WORK_FUNC_TYPED(Camera3D, LookAt, (float, ex), (float, ey), (float, ez),
                                          (float, tx), (float, ty), (float, tz))
{
    (void)ctx;
    self.LookAt(ex, ey, ez, tx, ty, tz);
}

DEFINE_WORK_FUNC_TYPED(Camera3D, SetLens, (float, fov_degrees),
                                           (float, near_plane), (float, far_plane))
{
    (void)ctx;
    self.SetLens(fov_degrees, near_plane, far_plane);
}

// Bind what this camera looks at. By RID, and resolved per render, so the
// scene may be deleted, replaced, or live in another module entirely.
DEFINE_WORK_FUNC_TYPED(Camera3D, SetScene, (ETCS::RID, scene))
{
    (void)ctx;
    if (!render_resolve<Drawable3D_>(scene))
        ETCS_LOG("Camera3D::SetScene", "RID:" << scene << " does not resolve as a "
                 "Drawable3D today -- bound anyway, it is resolved per render.");
    self.SetScene(scene);
}

/*
 * Ask this camera to project through a device instead of into its own pixels.
 *
 * RARELY NEEDED, because the default is yes: a camera uses a device as soon as
 * one is attached under it (RenderProvider/Contracts.h), so this exists to hold a camera
 * on the HOST deliberately -- comparing the two paths, or keeping one camera on
 * the CPU while another uses the GPU.
 *
 * uint32_t, because the script grammar has no bool: 0 is off, anything else on.
 * Same convention Window.CaptureMouse already uses.
 */
DEFINE_WORK_FUNC_TYPED(Camera3D, SetDeviceProjection, (uint32_t, on))
{
    (void)ctx;
    self.RequestDeviceProjection(on != 0);
}

DEFINE_WORK_FUNC(Camera3D, Render)
{
    (void)data; (void)ctx;
    if (!self.Render())
        ETCS_LOG("Camera3D::Render", "no view produced -- no scene bound, a scene "
                 "that no longer resolves, or a degenerate frustum.");
}

// Render if stale, then blit once. The same verb, with the same meaning, that
// PolygonDrawable2D and CompositeDrawable2D answer -- which is what lets a
// script put a camera anywhere either of those could go.
DEFINE_WORK_FUNC_TYPED(Camera3D, Draw, (ETCS::RID, target))
{
    (void)ctx;
    Surface_* dst = render_resolve<Surface_>(target);
    if (!dst)
    {
        ETCS_LOG("Camera3D::Draw", "target RID:" << target
                 << " does not resolve as a Surface.");
        return;
    }
    self.DrawInto(dst);
    ETCS_LOG("Camera3D::Draw", "renders so far: " << self.Renders());
}

DEFINE_WORK_FUNC_TYPED(Camera3D, Clear,
                       (float, r), (float, g), (float, b), (float, a))
{
    (void)ctx;
    self.Clear(r, g, b, a);
}

DEFINE_WORK_FUNC_TYPED(Camera3D, DrawRect,
                       (int32_t, x), (int32_t, y), (uint32_t, w), (uint32_t, h),
                       (float, r), (float, g), (float, b), (float, a))
{
    (void)ctx;
    self.DrawRect(x, y, w, h, r, g, b, a);
}

DEFINE_WORK_FUNC_TYPED(Camera3D, Blit, (ETCS::RID, source),
                       (int32_t, x), (int32_t, y), (uint32_t, w), (uint32_t, h),
                       (float, opacity))
{
    (void)ctx;
    Surface_* src = render_resolve<Surface_>(source);
    if (!src)
    {
        ETCS_LOG("Camera3D::Blit", "source RID:" << source
                 << " does not resolve as a Surface.");
        return;
    }
    self.Blit(src, x, y, w, h, opacity);
}

DEFINE_WORK_FUNC(Camera3D, Delete)
{
    (void)data; (void)ctx;
    self.DeleteConcrete();
}

// ── TextLabel ────────────────────────────────────────────────────────────

DEFINE_WORK_FUNC_TYPED(TextLabel, Create, (uint32_t, size_px))
{
    (void)ctx;
    self.Create(size_px);
}

// The whole rest of the line is the text, so it may contain spaces and commas
// without quoting -- restAsString rather than a typed field, the same shape
// HttpServer's route handlers take a path.
DEFINE_WORK_FUNC(TextLabel, SetText)
{
    (void)ctx;
    self.SetText(data.restAsString());
}

DEFINE_WORK_FUNC_TYPED(TextLabel, SetSize, (uint32_t, size_px))
{
    (void)ctx;
    self.SetSize(size_px);
    ETCS_LOG("TextLabel::SetSize", "cell scale x" << self.Scale()
             << " (a bitmap font only lands on the grid at whole multiples).");
}

DEFINE_WORK_FUNC_TYPED(TextLabel, SetPosition, (int32_t, x), (int32_t, y))
{
    (void)ctx;
    self.SetPosition(x, y);
}

DEFINE_WORK_FUNC_TYPED(TextLabel, SetOrder, (int32_t, z))
{
    (void)ctx;
    self.SetOrder(z);
}

DEFINE_WORK_FUNC_TYPED(TextLabel, SetColor, (float, r), (float, g), (float, b), (float, a))
{
    (void)ctx;
    self.SetColor(r, g, b, a);
}

DEFINE_WORK_FUNC_TYPED(TextLabel, SetBackground,
                       (float, r), (float, g), (float, b), (float, a))
{
    (void)ctx;
    self.SetBackground(r, g, b, a);
}

// SetHidden <0|1> -- the same verb the compositor answers, for the same reason:
// a caption that is only shown on hover is a label somebody else hides and
// shows, and Drawable_::Hidden is where every drawable keeps that.
DEFINE_WORK_FUNC_TYPED(TextLabel, SetHidden, (int32_t, hidden))
{
    (void)ctx;
    self.SetHidden(hidden != 0);
}

DEFINE_WORK_FUNC_TYPED(PolygonDrawable2D, SetHidden, (int32_t, hidden))
{
    (void)ctx;
    self.SetHidden(hidden != 0);
}

DEFINE_WORK_FUNC_TYPED(TextLabel, SetPadding, (uint32_t, px))
{
    (void)ctx;
    self.SetPadding(px);
}

// Show a surface's live frame rate wherever "%f" appears in the text. See
// TextLabel::BindFps for why the substitution happens at draw time and not
// through a setter somebody would have to call every frame.
DEFINE_WORK_FUNC_TYPED(TextLabel, BindFps, (ETCS::RID, surface))
{
    (void)ctx;
    self.BindFps(surface);
    ETCS_LOG("TextLabel::BindFps", (surface == 0
             ? "unbound -- back to fixed text."
             : "bound; '%f' in this label now reads the surface's rate each frame."));
}

// What the run WOULD occupy, without drawing it. The layout half of the
// family, exposed because a script placing captions needs it before it can
// decide where they go.
DEFINE_WORK_FUNC(TextLabel, Measure)
{
    (void)ctx;
    const std::string run = data.restAsString();
    const TextExtent e = self.MeasureText(run.empty() ? self.Text().c_str() : run.c_str(),
                                          0, 0);
    ETCS_LOG("TextLabel::Measure", "'" << (run.empty() ? self.Text() : run)
             << "' -> " << e.width << "x" << e.height
             << " (baseline " << e.baseline << ")");
}

// Rasterize <target_rid> <x> <y> -- draw this label's text into any surface at
// a position, without nesting it. The imperative half, for a script that wants
// one-off text rather than a node that keeps drawing itself.
DEFINE_WORK_FUNC_TYPED(TextLabel, Rasterize, (ETCS::RID, target), (int32_t, x), (int32_t, y))
{
    (void)ctx;
    self.RasterizeText(target, self.Text().c_str(), 0, 0, x, y, 1.0f, 1.0f, 1.0f, 1.0f);
}

// Draw the label as a node -- background, text, then children. The same verb
// every other 2D leaf answers, which is what lets a script put a label
// anywhere a polygon could go.
DEFINE_WORK_FUNC_TYPED(TextLabel, Draw, (ETCS::RID, target))
{
    (void)ctx;
    Surface_* dst = render_resolve<Surface_>(target);
    if (!dst)
    {
        ETCS_LOG("TextLabel::Draw", "target RID:" << target
                 << " does not resolve as a Surface.");
        return;
    }
    self.DrawInto(dst);
}

DEFINE_WORK_FUNC(TextLabel, Delete)
{
    (void)data; (void)ctx;
    self.DeleteConcrete();
}

#endif
