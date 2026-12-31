#ifndef RENDERPROVIDER_THROBBER_H__
#define RENDERPROVIDER_THROBBER_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include "TextLabel.h"

#include <atomic>
#include <cmath>
#include <mutex>
#include <string>
#include <vector>

/*
 * ── Throbber ───────────────────────────────────────────────────────────────
 *
 * "ETCS" INSIDE A RING OF CYCLING DOTS. One entity, one raster, any size, no
 * asset. The thing you put on screen while something is taking a while.
 *
 * WHY THIS IS NOT PRE-BAKED FRAMES, which is the obvious alternative and very
 * nearly the same thing. It IS a frame sequence -- N dots at fixed positions,
 * each one's brightness a function of how far the sweep has got -- and the only
 * question is where those frames live. Baked, they are bytes: one set per size,
 * a resampler or a blur for every other size, an encoder and a decoder to get
 * them in, and a build step that can be forgotten. Computed, they are one
 * formula: the size is a parameter, the dot count is a parameter, the colours
 * are parameters, and there is nothing to ship alongside the binary. For a
 * shape this simple the formula is smaller than the asset pipeline would be.
 *
 * The honest cost of computing them: FillDisc is an exactly-round DISCRETE
 * circle with no antialiasing (Contracts.h), so at a small size the dots
 * are visibly chunky where a baked frame could have been smoothed. That is the
 * one thing baking would buy, and it is why the default size here is not tiny.
 *
 * SMOOTHNESS IS THE OPACITY CURVE, NOT THE FRAME RATE, and this is the part
 * worth getting right. The naive version lights dot k where k = floor(phase*N),
 * which steps -- N discrete states per revolution, and running the frame edge
 * faster gets you the same N states shown more times each. Here every dot's
 * opacity is a CONTINUOUS falloff in its angular distance from the sweep head,
 * so between two dots the leading one is already coming up while the trailing
 * one is still going down. The picture changes on every tick at any rate, and
 * more dots make it smoother rather than merely finer.
 *
 * AND THE SWEEP IS FRAME-COUPLED: one step each time it is drawn, and while it
 * shows it says it is Animating, so whatever holds it is drawn every frame.
 * There is no clock. Faster frame edge, faster sweep; struggling edge, visibly
 * slower. DrawIntoConcrete has why that is right for this widget.
 *
 * COLOUR: two shades, lerped across the tail, so the head and the tail are not
 * the same hue at different alphas -- that reads as a fading dot rather than as
 * a moving one. The dots stay where they are; the colour is what goes round.
 * The defaults are the canvas pane's own ruler highlight
 * (0.35, 0.55, 0.95 -- PaintProvider's in-band tick colour) and a violet shift
 * of it at the same brightness, so the throbber belongs to the same palette as
 * the window it appears over rather than introducing a third accent.
 *
 * TEXT: off-white (0.94, 0.89, 0.78), which is the value this tree already uses
 * for foreground ink on a dark pane. Off- rather than pure white on purpose: a
 * pure #ffffff label is the one thing on a dark page that can look like a
 * rendering error, and this has to read as deliberate on every background a
 * caller might put it on.
 *
 * ONE ENTITY, INCLUDING THE LABEL. The text could have been a sibling the
 * script spawns, which is the convention for a widget's look
 * (paint_wheel.etcs) -- but then a caller has to place two things relative to
 * each other and re-place both to change the size, and "ETCS in a throbber"
 * is one thing to a caller. So the label is a child of this node, driven from
 * here through the Glyphs family: a child TextLabel rasterises the run into
 * THIS raster (Glyphs_::RasterizeText takes the target by RID), so there is one
 * buffer, one composite, and the font stays in the one type that owns it.
 *
 * INSIDE THE RING, NOT ABOVE IT, and the raster is exactly one square. That
 * is what makes the widget symmetrical about its own centre: a caption above
 * the ring made the box taller than it was wide and put the ring's centre
 * below the box's, so a caller who centred the box did not centre the ring.
 * With the text in the hole, Bounds() is the square, and placing it at
 * (W-size)/2, (H-size)/2 puts the ring's centre on the canvas's -- no second
 * number to get right (boot_paint_panels.etcs).
 *
 * NO PLATE, by default: it goes straight over whatever is there, and reads as
 * belonging to it rather than as a panel dropped on it. The cost is stated
 * so a caller can decide: over white paper the off-white label and the pale
 * tail nearly vanish (measured), and a caller who shows it there can
 * SetPlate a backing square -- the ruler band at 0.85 is the one that
 * matches the paint page's furniture. A square rather than a disc because a
 * disc on an even-sized grid has no centre pixel to be symmetric about; the
 * ring is inset from the box's edge by a small margin either way.
 *
 * ON A DISCRETE GRID, symmetry is a choice of centre: a box of even size has
 * no centre pixel, so the ring is laid out about (size-1)/2 -- half a pixel
 * off the middle of the box, and the same half for every dot -- and each dot
 * position is ROUNDED to it rather than truncated. Truncating from size/2 put
 * the 12 o'clock dot one pixel further from the top edge than the 6 o'clock
 * dot from the bottom, and clipped the latter; FillDisc draws a disc symmetric
 * about its centre pixel, so with the centres placed this way the pairs are
 * mirror images.
 *
 * VISIBILITY IS THE SWITCH, and it is already the right one. SetHidden is
 * honoured in draw and in pick, skips children with the parent, and marks the
 * Observable edge so whatever holds a merged copy rebuilds without it
 * (ontology/DrawableBase.h). Animating reads it, so a hidden throbber asks for
 * no frames and advances nothing -- there is no second "is it running" fact to
 * keep in step with "is it showing".
 *
 * AND THE SWITCH CAN FOLLOW A FLAG. Watch(entity, flag) binds visibility to a
 * state tag on another entity -- `busy` on a page store, say -- and from then
 * on the throbber is shown exactly while that entity carries the tag. The
 * thing doing the work raises a flag on itself and never learns that a
 * throbber exists, and the throbber never learns what the work is. A flag
 * going up or down marks the watched entity's Observable edges (core marks
 * every state change), so the watch holds an edge and reads the flag again
 * only when that edge says something moved; the ask is made on the frame
 * edge, when the tree asks whether anything is animating or draws. So only an
 * Observable can be watched: a flag on anything else marks the nearest
 * Observable above it, which is not the entity named. Several watches may be
 * bound, one per entity, and the throbber shows while ANY of them is raised.
 */
class Throbber : public Drawable2DBase<Throbber>,
                 public Pixels_,
                 public LifecycleBase<Throbber>
{
public:
    WIRE_TYPE_IDENTITY(Throbber);

    // --- Orderable_ (required by Surface, which Drawable refines) ---
    int32_t m_order = 0;   // Create sets ORDER_ON_TOP; see below
    // Hidden loses every comparison; then the stated order.
    bool operator<(const Throbber& o) const
    { return Hidden() != o.Hidden() ? Hidden() : m_order < o.m_order; }
    int32_t Order() const override { return m_order; }

    Throbber()  = default;
    ~Throbber() = default;

    // The ring's outer diameter in pixels. 96 because of the antialiasing note
    // above: below about 48 the dots stop looking round, and a throbber is
    // almost always on an otherwise empty screen where there is room.
    static constexpr uint32_t DEFAULT_SIZE = 96;
    static constexpr uint32_t DEFAULT_DOTS = 12;
    // Degrees of sweep per FRAME, not per second -- see DrawIntoConcrete. 5.4 is
    // 0.9 revolutions a second at the frame edge's default 16ms, the pace it
    // reads best at.
    static constexpr float    DEFAULT_STEP = 5.4f;

    // How much of the ring is lit behind the head, in turns. 0.45 is a bit
    // under half, which keeps a clear gap: a tail that closes the circle reads
    // as a pulsing ring rather than as something going round.
    static constexpr float    TAIL_TURNS   = 0.45f;

    /*
 * ON TOP, BY DEFAULT AND BY NATURE.
 *
 * A wait indicator that something else covers is a wait indicator that is not
 * there, and unlike every other order in a scene that is not a layout decision
 * -- it is what the thing IS. So the type carries it rather than every caller
 * remembering a big number, and a script that genuinely wants one behind
 * something still says SetOrder like anything else.
 *
 * Large rather than merely larger than today's highest: the panes in
 * boot_paint_panels.etcs sit at 29, and a default of 30 would be a number that
 * silently stops being enough the first time somebody adds a pane above them.
 */
    static constexpr int32_t  ORDER_ON_TOP = 1000000;

    bool Create(uint32_t size_px)
    {
        ensureLabel();
        SetSize(size_px ? size_px : DEFAULT_SIZE);
        SetOrder(ORDER_ON_TOP);
        this->Establish();
        return true;
    }

    /*
 * Size is the one parameter that reallocates, so it is also the one that
 * rebuilds the label. Everything else just changes what the next repaint draws.
 *
 * The label's size is derived, not separately settable: a caller asking for a
 * 96px throbber wants a 96px throbber, and a text size that has to be chosen to
 * match is a second number that can disagree with the first. It is the largest
 * whole font scale whose run fits INSIDE the dots: the run's box, at scale 1,
 * has a half-diagonal, and the scale is the hole's radius (the orbit less a dot
 * radius, less one pixel of air) over it. At the default 96 that is scale 2 --
 * a 46x14 "ETCS" in a hole of radius 28 -- which is also why the dots are 8%
 * of the size rather than 10%: at 10% the hole only fits scale 1, which is
 * unreadable. A quarter of the ring, which a caption above the ring used,
 * does not fit in the hole at any size, so the proportion is computed from
 * the geometry rather than chosen.
 */
    void SetSize(uint32_t size_px)
    {
        std::lock_guard<std::mutex> lock(m_mu);
        sizeTo(size_px);
    }

private:
    void sizeTo(uint32_t size_px)
    {
        m_ring = size_px ? size_px : DEFAULT_SIZE;
        m_w = m_h = m_ring;

        if (m_label)
        {
            const TextExtent unit = m_label->MeasureTextConcrete(m_text.c_str(), 0, TextLabel::CELL_H);
            const float half_w = static_cast<float>(unit.width) * 0.5f;
            const float half_h = static_cast<float>(unit.baseline) * 0.5f;   // the face, no descender row
            const float hole   = holeRadius();
            uint32_t scale = static_cast<uint32_t>(hole / std::sqrt(half_w * half_w + half_h * half_h));
            if (scale < 1) scale = 1;
            m_label->SetSize(scale * TextLabel::CELL_H);
        }

        this->Allocate(m_w, m_h);
        repaint();
        this->stateGeometry();
    }

public:
    void SetText(const std::string& text)
    {
        std::lock_guard<std::mutex> lock(m_mu);
        m_text = text.empty() ? std::string("ETCS") : text;
        sizeTo(m_ring);           // the run's width decides the font scale
    }

    /*
 * Degrees per frame. Clamped rather than refused: a quarter turn a frame is
 * already a throbber you cannot follow, and one that has stopped being legible
 * is worse than one slower than asked for.
 *
 * PER FRAME is the unit on purpose and the whole point of this type's timing --
 * see DrawIntoConcrete. A caller who wants to think in revolutions a second
 * multiplies by the frame interval they set on RunFrames, and gets a number
 * that stops being true the moment the edge cannot keep up, which is the
 * honest situation rather than a hidden one.
 */
    void SetStep(float degrees_per_frame)
    {
        if (degrees_per_frame < 0.05f) degrees_per_frame = 0.05f;
        if (degrees_per_frame > 90.0f) degrees_per_frame = 90.0f;
        m_step = degrees_per_frame;
    }

    // More dots is smoother, not finer -- see the header. Two is the least that
    // can express a direction; above about twenty-four they overlap at any size
    // this draws at and the extra ones are cost with no picture in them.
    void SetDots(uint32_t count)
    {
        if (count < 2)  count = 2;
        if (count > 24) count = 24;
        std::lock_guard<std::mutex> lock(m_mu);
        m_dots = count;
        repaint();
    }

    void SetColors(float ar, float ag, float ab,
                   float br, float bg, float bb)
    {
        std::lock_guard<std::mutex> lock(m_mu);
        m_head[0] = ar; m_head[1] = ag; m_head[2] = ab;
        m_tail[0] = br; m_tail[1] = bg; m_tail[2] = bb;
        repaint();
    }

    void SetTextColor(float r, float g, float b, float a)
    {
        std::lock_guard<std::mutex> lock(m_mu);
        m_ink[0] = r; m_ink[1] = g; m_ink[2] = b; m_ink[3] = a;
        repaint();
    }

    // A square behind the ring -- see the header. Alpha 0, the default, is none.
    void SetPlate(float r, float g, float b, float a)
    {
        std::lock_guard<std::mutex> lock(m_mu);
        m_plate[0] = r; m_plate[1] = g; m_plate[2] = b; m_plate[3] = a;
        repaint();
    }

    void SetPosition(int32_t x, int32_t y)
    {
        m_x = x; m_y = y;
        this->stateGeometry();
        etcs_mark_observed(this);
    }

    void SetOrder(int32_t z) { m_order = z; this->Reorder(); etcs_mark_observed(this); }

    /*
 * Follow a state tag on another entity -- see the header. The entity is named
 * by RID and resolved on every ask rather than held: the store may be
 * retired while the throbber lives, and a pointer kept across that is the
 * failure lifetime holds exist to prevent. What is kept is an edge to it, so
 * its flag is read again only after it has changed. A bare RID resolves
 * through the loader's lists (etcs_hold_rid_anywhere), and a RID is unique in
 * the runtime, so the first list that answers is the one meant. Watching an
 * entity again replaces its flag; an empty flag unbinds that entity, and with
 * none left the throbber stays wherever SetHidden last put it. False, and
 * nothing bound, when there is no such entity or it is not Observable.
 */
    bool Watch(ETCS::RID entity, const std::string& flag)
    {
        const bool bound = bind(entity, flag);
        etcs_mark_observed(this);
        return bound;
    }

private:
    bool bind(ETCS::RID entity, const std::string& flag)
    {
        std::lock_guard<std::mutex> lock(m_watch_mu);
        for (size_t i = 0; i < m_watches.size(); ++i)
            if (m_watches[i].entity == entity)
            {
                unobserve(entity);
                m_watches.erase(m_watches.begin() + static_cast<std::ptrdiff_t>(i));
                break;
            }
        bool bound = true;
        if (!flag.empty())
        {
            const ETCS::LifetimeHold e = hold(entity);
            ETCS::IWireObservable* seen = e ? etcs_observable_of(e.get()) : nullptr;
            if (seen)
            {
                // Edge first, read second: a change between the two is still
                // on the edge for the next ask.
                const ETCS::ObserverEdge edge = seen->Observe(edgeName());
                seen->TakeObserved(edge);
                m_watches.push_back(Watched{ entity, flag, edge, e.get()->hasTag(ETCS::Buffer(flag.c_str())) });
            }
            else bound = false;
        }
        if (m_watches.empty()) m_watch.store(WATCH_NONE, ::std::memory_order_release);
        return bound;
    }

public:

    /*
 * Keep the ring centred on another node, re-read every frame it shows.
 *
 * A position typed into a script is the centre of the size the script was
 * written against; the layout resizes the panes afterwards (FollowResize), so
 * a throbber placed once sat where the middle of a 1024x768 sheet used to be
 * rather than over the canvas it was waiting on. Reading the node's bounds on
 * the frame edge, as Watch reads its flag, follows every resize with no one
 * having to tell the throbber one happened -- and costs nothing while hidden.
 *
 * The node has to be in this throbber's parent's subtree: its box is summed up
 * to that parent, which is the space SetPosition is in. A node elsewhere is
 * ignored rather than guessed at, and 0 unbinds.
 */
    void CenterOn(ETCS::RID node) { m_center_on = node; if (!this->Hidden()) follow_center(); }

    // ── Drawn_ ───────────────────────────────────────────────────────────
    //
    // Hidden is the whole answer -- and with a watch bound, Hidden follows
    // the flag. One more frame is asked for when it has just gone, so what
    // holds it draws once without it. That is asked rather than marked: a
    // mark made from inside the walk that asks stops the frame.
    bool Animating() override
    {
        const bool shown = !Hidden();
        const bool was = m_was_shown.exchange(shown, ::std::memory_order_acq_rel);
        return shown || was;
    }

    /*
     * WATCHED, IT IS NOT ITS OWN FACT. While a watch is bound the ring shows
     * exactly while the watched flag is up -- and that flag is already recorded
     * state on the entity that owns it. Writing a `hidden` flag here to mirror
     * it would be the same fact twice, one of them a copy that can lag the
     * other. So the answer is derived where it is read, which is here: every
     * walk that draws, picks or asks who is animating comes through this.
     * Unwatched, the ring's own flag governs, as it does for every drawable.
     */
    bool Hidden() const override
    {
        const int8_t w = const_cast<Throbber*>(this)->readWatches();
        if (w == WATCH_NONE) return DrawableBase<Throbber>::Hidden();
        return w == WATCH_HIDDEN;
    }

    // ── Drawable2D_ / Surface_ dispatch ──────────────────────────────────
    Rect2D BoundsConcrete() override { return Rect2D{ m_x, m_y, m_w, m_h }; }

    bool ContainsLocalConcrete(int32_t x, int32_t y) override
    {
        return x >= 0 && y >= 0
            && x < static_cast<int32_t>(m_w) && y < static_cast<int32_t>(m_h);
    }

    WindowSize GetSizeConcrete() override { return WindowSize{ m_w, m_h }; }

    void ClearConcrete(float r, float g, float b, float a) override
    { this->ClearTo(r, g, b, a); }

    void DrawRectConcrete(int32_t x, int32_t y, uint32_t w, uint32_t h,
                          float r, float g, float b, float a) override
    { this->FillRect(x, y, w, h, r, g, b, a); }

    /*
 * Blit into this node is 1:1 and w/h are discarded, for the reason
 * CompositeDrawable2D states for the same override: a scaling blit INTO a
 * buffer would resample twice, once here and once when this buffer reaches the
 * destination. Nothing blits into a throbber in practice; it is written because
 * the family requires an answer and a silently wrong one is worse than a stated
 * limitation.
 */
    void BlitConcrete(Surface_* source, int32_t x, int32_t y,
                      uint32_t w, uint32_t h, float opacity) override
    {
        (void)w; (void)h;
        if (!source) return;
        if (Pixels_* px = render_as<Pixels_>(source)) this->Composite(*px, x, y, opacity);
    }

    /*
 * ONE STEP EACH TIME IT IS DRAWN, and no interval is measured. A THROBBER
 * MODELS NOTHING: it is not showing the progress of anything, only that the
 * runtime is still turning, so there is no duration for it to get wrong -- and
 * counting frames makes it a READOUT instead: raise the frame edge and it
 * picks up with everything else, and an edge that is struggling shows as a
 * sweep visibly slowing down. A caller who wants another pace has the frame
 * interval (Surface::RunFrames).
 *
 * fmod, not a while-loop subtract: SetStep's ceiling is a quarter turn, so one
 * visit can never cross a whole revolution -- but a loop bounded by somebody
 * else's parameter is a loop with no bound stated here.
 *
 * The raster goes out; the children do not draw themselves into the
 * destination. The label IS a child, but it is rasterised into this buffer by
 * repaint() rather than drawn past it -- one buffer, and the label cannot land
 * at a screen position inside a buffer that starts at its own top-left.
 */
    void DrawIntoConcrete(Surface_* dst) override
    {
        if (!dst) return;
        follow_center();
        std::lock_guard<std::mutex> lock(m_mu);
        m_phase += m_step * (1.0f / 360.0f);
        m_phase = std::fmod(m_phase, 1.0f);
        repaint();
        const Point2D base = parentAbsoluteOrigin();
        if (Pixels_* to = render_host_pixels(dst)) to->Composite(*this, base.x + m_x, base.y + m_y, 1.0f);
        else dst->Blit(this, base.x + m_x, base.y + m_y, 0, 0, 1.0f);
    }

    // ── Lifecycle_ ───────────────────────────────────────────────────────
    bool DeleteConcrete() override
    {
        const std::string key = getSourceModule().toString() + ":" + getSourceTag().toString();
        return ETCS::DestroyEvent{key.c_str(), this}();
    }

    // The edges this node holds on others go with it.
    void ReleaseConcrete()
    {
        std::lock_guard<std::mutex> lock(m_watch_mu);
        for (const Watched& w : m_watches) unobserve(w.entity);
        m_watches.clear();
        m_watch.store(WATCH_NONE, ::std::memory_order_release);
    }

    // ── Resizable_ ───────────────────────────────────────────────────────
    //
    // A layout solver writing a box back onto a throbber means "be this big",
    // and for this node size is one number -- so the smaller side wins and the
    // ring fits either way round.
    bool ResizeTo(WindowSize s) override
    {
        const uint32_t side = (s.width < s.height) ? s.width : s.height;
        if (!side) return false;
        SetSize(side);
        return true;
    }

    bool MoveTo(Point2D p) override { SetPosition(p.x, p.y); return true; }

    float Step() const     { return m_step; }
    uint32_t Dots() const  { return m_dots; }
    uint32_t RingPx() const { return m_ring; }

private:
    /*
 * The label, made once and kept. addTag rather than a member: it has to be a
 * real entity for RasterizeText to reach it by RID and for the font to stay in
 * the type that owns it, and a child of this node is where its lifetime
 * belongs -- deleting the throbber takes it.
 *
 * SetHidden on it immediately, because it is a Drawable2D child of a Drawable2D
 * node and would otherwise also be drawn the ordinary way, on top of the raster
 * it was already rasterised into -- the same run twice, once in this buffer at
 * this node's origin and once in the destination at the screen position.
 */
    void ensureLabel()
    {
        if (m_label) return;
        m_label = this->template addTag<TextLabel>();
        if (!m_label) return;
        m_label->Create(TextLabel::CELL_H);
        m_label->SetHidden(true);
    }

    static float lerp(float a, float b, float t) { return a + (b - a) * t; }

    // Who this node is on an edge of somebody else's. RIDs are unique, and the
    // constant keeps this edge apart from any other this entity might hold.
    static constexpr uint64_t kWatchEdge = 0x5448524F00000000ull;   // "THRO"
    uint64_t edgeName() const { return this->getRID() ^ kWatchEdge; }

    static ETCS::LifetimeHold hold(ETCS::RID rid)
    { return ETCS::etcs_hold_rid_anywhere(ETCS::etcs_loader_event_node(), rid); }

    void unobserve(ETCS::RID entity)
    {
        const ETCS::LifetimeHold e = hold(entity);
        if (!e) return;
        if (ETCS::IWireObservable* seen = etcs_observable_of(e.get())) seen->Unobserve(edgeName());
    }

    // What the watches say now: each flag is read again only where its edge was
    // marked, and a watched entity that has gone counts as down.
    int8_t readWatches()
    {
        std::lock_guard<std::mutex> lock(m_watch_mu);
        if (m_watches.empty()) return WATCH_NONE;
        bool raised = false;
        for (Watched& w : m_watches)
        {
            const ETCS::LifetimeHold e = hold(w.entity);
            ETCS::IWireObservable* seen = e ? etcs_observable_of(e.get()) : nullptr;
            if (!seen) { w.up = false; continue; }
            if (seen->TakeObserved(w.edge)) w.up = e.get()->hasTag(ETCS::Buffer(w.flag.c_str()));
            raised = raised || w.up;
        }
        const int8_t want = raised ? WATCH_SHOWN : WATCH_HIDDEN;
        m_watch.store(want, ::std::memory_order_release);
        return want;
    }

    // The ring's geometry, stated once for SetSize and repaint. Dots sit on a
    // circle inside the box, pulled in by their own radius plus a margin from
    // the box's edge; the hole is what is left inside them.
    uint32_t dotRadius() const
    {
        const float r = static_cast<float>(m_ring) * 0.08f;
        return static_cast<uint32_t>(r < 1.0f ? 1.0f : r);
    }
    uint32_t margin() const  { return m_ring / 24; }
    float centre() const     { return static_cast<float>(m_ring - 1) * 0.5f; }
    float orbit() const      { return centre() - static_cast<float>(dotRadius() + margin()); }
    float holeRadius() const
    {
        const float h = orbit() - static_cast<float>(dotRadius()) - 1.0f;
        return h < 1.0f ? 1.0f : h;
    }

    /*
 * ONE PASS, ONE MARK. ClearTo, N discs, one text run, and the Observable mark
 * that FillDisc/FillRect each raise is coalesced by the batch scope -- unbatched,
 * a 40-point stroke cost a compositor 23,746 marks (ontology/ObservableBase.h),
 * and this runs every frame forever.
 *
 * Transparent clear, not a background fill: a throbber goes over whatever is
 * already there. The plate, when a caller asked for one, is drawn rather than
 * cleared to so that alpha 0 leaves the corners see-through as well as the
 * middle.
 */
    void repaint()
    {
        if (m_w == 0 || m_h == 0) return;
        etcs_observed_batch _batch(this);

        this->ClearTo(0.0f, 0.0f, 0.0f, 0.0f);
        if (m_plate[3] > 0.0f)
            this->FillRect(0, 0, m_w, m_h, m_plate[0], m_plate[1], m_plate[2], m_plate[3]);

        const uint32_t dot_r = dotRadius();
        const float    orbit = this->orbit();
        const float    c     = centre();       // see the header: (size-1)/2, rounded to

        const float TWO_PI = 6.28318530718f;
        for (uint32_t i = 0; i < m_dots; ++i)
        {
            const float at = static_cast<float>(i) / static_cast<float>(m_dots);

            /*
         * Angular distance from the sweep head, the SHORT way round, in turns
         * -- so a dot just behind the head and a dot just ahead of it are both
         * near. Taking the short way is what makes the tail continuous across
         * the wrap at phase 1.0 instead of every dot going dark for one frame.
         */
            float d = m_phase - at;
            d = d - std::floor(d);              // into [0, 1)
            if (d > 0.5f) d = 1.0f - d;         // short way: [0, 0.5]

            // t: 1 at the head, 0 at the end of the tail. Squared so the head
            // is distinctly the head rather than a gentle gradient across
            // half the ring -- the eye reads the peak as the direction.
            float t = 1.0f - (d / TAIL_TURNS);
            if (t < 0.0f) t = 0.0f;
            t = t * t;

            const float a = lerp(0.14f, 1.0f, t);
            const float r = lerp(m_tail[0], m_head[0], t);
            const float g = lerp(m_tail[1], m_head[1], t);
            const float b = lerp(m_tail[2], m_head[2], t);

            const float ang = at * TWO_PI - 1.57079632679f;   // 12 o'clock start
            const int32_t px = static_cast<int32_t>(std::lround(c + orbit * std::cos(ang)));
            const int32_t py = static_cast<int32_t>(std::lround(c + orbit * std::sin(ang)));
            this->FillDisc(px, py, dot_r, r, g, b, a);
        }

        // The run, centred in the hole about the same centre as the dots: its
        // face (baseline rows, not the descender row) is what the eye centres.
        // Through the Glyphs family into THIS raster by RID -- see the header
        // on why the label is a child rather than a sibling.
        if (m_label)
        {
            const TextExtent e = m_label->MeasureTextConcrete(m_text.c_str(), 0, 0);
            const int32_t tx = static_cast<int32_t>(std::lround(c - static_cast<float>(e.width - 1) * 0.5f));
            const int32_t ty = static_cast<int32_t>(std::lround(c - static_cast<float>(e.baseline - 1) * 0.5f));
            m_label->RasterizeTextConcrete(this->getRID(), m_text.c_str(), 0, 0,
                                           tx, ty,
                                           m_ink[0], m_ink[1], m_ink[2], m_ink[3]);
        }
    }

    TextLabel* m_label = nullptr;
    std::string m_text = "ETCS";

    mutable std::mutex m_mu;           // the raster and what it is painted from
    mutable std::mutex m_watch_mu;     // the watches: bound by a script, asked by the frame edge and the pick

    struct Watched { ETCS::RID entity; std::string flag; ETCS::ObserverEdge edge; bool up; };
    std::vector<Watched> m_watches;    // see Watch
    // What the watches last said.
    static constexpr int8_t WATCH_NONE = -1, WATCH_SHOWN = 0, WATCH_HIDDEN = 1;
    ::std::atomic<int8_t> m_watch{WATCH_NONE};
    ::std::atomic<bool>   m_was_shown{false};   // see Animating
    ETCS::RID   m_center_on = 0;       // see CenterOn

    void follow_center()
    {
        if (m_center_on == 0) return;
        const ETCS::Held<Drawable2D_> t = render_held<Drawable2D_>(m_center_on);
        if (!t) return;
        const Rect2D b = t->Bounds();
        int32_t ox = b.x, oy = b.y;
        ETCS::Entity* const stop = this->getParent();
        ETCS::Entity* e = static_cast<ETCS::Entity*>(t.get())->getParent();
        for (; e && e != stop; e = e->getParent())
        {
            Drawable2D_* d2 = render_as<Drawable2D_>(e);
            if (!d2) return;
            const Rect2D pb = d2->Bounds();
            ox += pb.x; oy += pb.y;
        }
        if (e != stop) return;
        const int32_t x = ox + (static_cast<int32_t>(b.w) - static_cast<int32_t>(m_w)) / 2;
        const int32_t y = oy + (static_cast<int32_t>(b.h) - static_cast<int32_t>(m_h)) / 2;
        if (x != m_x || y != m_y) SetPosition(x, y);
    }

    // Where this node's PARENT sits, stopping at the first ancestor that is a
    // raster: the other 2D leaves' rule, so they are interchangeable as
    // children.
    Point2D parentAbsoluteOrigin()
    {
        Point2D acc{0, 0};
        for (ETCS::Entity* node = getParent(); node; node = node->getParent())
        {
            Drawable2D_* d2 = render_as<Drawable2D_>(node);
            if (!d2) break;
            if (render_as<Raster_>(node)) break;  // origin
            const Rect2D pb = d2->Bounds();
            acc.x += pb.x;
            acc.y += pb.y;
        }
        return acc;
    }

    int32_t  m_x = 0, m_y = 0;
    uint32_t m_w = 0, m_h = 0;        // always m_ring square -- see the header
    uint32_t m_ring   = DEFAULT_SIZE;

    uint32_t m_dots  = DEFAULT_DOTS;
    float    m_step  = DEFAULT_STEP;   // degrees per FRAME -- DrawIntoConcrete
    float    m_phase = 0.0f;

    // The canvas pane's in-band ruler highlight, and a violet shift of it at
    // the same brightness. See the header.
    float m_head[3]  = { 0.35f, 0.55f, 0.95f };
    float m_tail[3]  = { 0.58f, 0.40f, 0.95f };
    float m_ink[4]   = { 0.94f, 0.89f, 0.78f, 1.0f };
    float m_plate[4] = { 0.0f, 0.0f, 0.0f, 0.0f };   // none unless SetPlate -- see the header
};

#endif
