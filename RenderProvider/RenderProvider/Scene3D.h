#ifndef SCENE3D_H__
#define SCENE3D_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include "Contracts.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

// ---------------------------------------------------------------------------
// Scene3D — the Drawable3D leaf, and the counterpart of PolygonDrawable2D one
// dimension up.
//
// SELF-SIMILAR, exactly as the 2D tree is. There is no "scene" class and no
// "object" class: a scene IS a box, and the box you call Project on is simply
// the one nobody nested inside anything else. A child states its extent
// relative to its parent's min corner, which is the 3D reading of the same
// rule Drawable2D states about Bounds -- so moving a container moves its
// subtree with nothing to recompute, and that is the entire mechanism behind
// WASD moving the whole scene by translating one box.
//
// WHAT PROJECTION MEANS HERE. Project fills the camera -- it does not return
// a picture of the scene, it returns the camera, because the camera IS the
// image plane (RenderProvider/Contracts.h). Everything this class does with pixels it
// does through the camera's own Pixels_, reached by family name, so a camera
// from another module would be filled identically.
//
// DEPTH IS THIS FAMILY'S, and this is where it is actually paid for. The
// buffer below resolves occlusion between boxes with NO tree relationship at
// all -- two siblings, or a child of one subtree in front of the root of
// another -- which the graph cannot answer and a painter's-order sort can
// only approximate. DepthFor and DepthAt read out of the same projection that
// produced the frame, which is what makes the three answers agree rather than
// merely resemble each other.
//
// ONE WALK, NOT A RECURSION THROUGH Project. The node Project is called on
// collects its whole Scene3D subtree with absolute origins and rasterises the
// lot against one depth buffer. Recursing through the family's own Project
// would give each node its own buffer and therefore its own private idea of
// what is in front, which is precisely the thing depth exists to prevent. A
// FOREIGN Drawable3D child -- a leaf from a module this one has never heard
// of -- is projected through the family interface instead, and it owns its
// own occlusion; that is a real limitation, stated rather than hidden.
//
// THE KEY BITSET is a TBuffer<NUM_KEYS/8>: one bit per key a key event can
// name (RenderProvider/Contracts.h), set on a down event and
// cleared on an up. It is deliberately a bitset rather than a "current
// direction", because holding W and A is two facts, not a third one, and a
// consumer that stored the resultant could not answer which key released.
// The stream edge writes it; StepFromHeld reads it and integrates. See
// RenderProvider.h's ConsumeInput for the edge itself.
// ---------------------------------------------------------------------------
class Scene3D : public Drawable3DBase<Scene3D>,
                public LifecycleBase<Scene3D>
{
public:
    WIRE_TYPE_IDENTITY(Scene3D);

    // --- Orderable_ (required by Surface, which Drawable refines) ---
    int32_t m_order = 0;
    bool operator<(const Scene3D& o) const { return m_order < o.m_order; }
    int32_t Order() const override { return m_order; }

    Scene3D()  = default;
    ~Scene3D() = default;

    // The centre, read out of row 0. Every reader below goes through this
    // rather than holding its own copy -- one position, one writer.
    Point3D Pos() const { return Point3D{ m_ov.x.ToFloat(), m_ov.y.ToFloat(), m_ov.z.ToFloat() }; }

    // The body this scene integrates, in the ontology's own arithmetic
    // (ontology/OrderVector.h). Not Causal_::Order4: see m_ov.
    const OrderVector& Body() const { return m_ov; }

    // THE BOUNDARY. A body's rows are fixed-point, and a picture is made in
    // floats on the provider's side of it (ontology/OrderVector.h).
    static Fixed fxd(float v) { return Fixed::From(v); }

    // A box centred on its own origin, so SetPosition places the CENTRE --
    // which is what a script means by "put the cube here", and what keeps
    // rotating or scaling it later from also moving it.
    bool Create(float w, float h, float d)
    {
        if (w <= 0.0f || h <= 0.0f || d <= 0.0f)
        {
            ETCS_LOG("Scene3D", "Create with a non-positive extent ("
                     << w << "x" << h << "x" << d << ").");
            return false;
        }
        m_half = Point3D{ w * 0.5f, h * 0.5f, d * 0.5f };
        // Row 0's fourth slot: identity is a coordinate, so it is filled in
        // where the point starts existing rather than derived at each read.
        m_ov.rid = getRID();
        // Row 2's fourth slot. A box is not a point -- it is already an
        // aggregate over the volume it occupies -- so its reach is its own
        // bounding sphere, and it is an aggregate from the moment it exists.
        // Only a node with no extent is a leaf here.
        m_ov.radius = fxd(std::sqrt(m_half.x * m_half.x + m_half.y * m_half.y + m_half.z * m_half.z));
        this->addTag("active");
        /*
 * The symmetric half of ReleaseConcrete's, and needed for the same reason: a
 * node ARRIVING changes what the scene projects, and the addTag above marks
 * only the parent chain -- which a camera is not on.
 *
 * It worked by accident until it didn't. A spawn is normally followed by
 * SetPosition/SetColor, and those already fan out, so the new node appeared;
 * a bare spawn + Create left the compositor's recompose count unchanged.
 * Measured both ways.
 */
        markViewersDirty();
        return true;
    }

    // A teleport, and deliberately not a motion: it moves the point without
    // touching what the point is carrying (OrderVector::PlaceAt).
    void SetPosition(float x, float y, float z)
    {
        m_ov.PlaceAt(fxd(x), fxd(y), fxd(z));
        markViewersDirty();
    }
    void Move(float dx, float dy, float dz)
    {
        m_ov.PlaceAt(m_ov.x + fxd(dx), m_ov.y + fxd(dy), m_ov.z + fxd(dz));
        markViewersDirty();
    }

    // Energy in and energy out, exposed because they are the primitive the
    // input edge drives and the only honest way to script a push.
    void Push(float dx, float dy, float dz, float joules)
    {
        m_ov.Impulse(fxd(dx), fxd(dy), fxd(dz), fxd(joules));
    }
    void Halt() { m_ov.Rest(); }

    // How fast heat leaves this point into whatever contains it, per second.
    // Zero means a perfect insulator, which is a legitimate thing to be and
    // the reason this is not hardcoded: a scene root modelling open air and a
    // sealed box in it are the same class with different numbers.
    void SetEmissivity(float per_sec)
    {
        if (per_sec >= 0.0f) m_emissivity = per_sec;
    }
    float Emissivity() const { return m_emissivity; }
    float EmittedToEnvironment() const { return m_emitted_out; }

    // THIS NODE'S OWN CLOCK: the number of entropy emissions it has committed.
    // Not a diagnostic counter -- it is the entity's local time, emitted
    // rather than received (ontology/OrderVector.h). A node holding still with
    // nothing left to shed stops ticking, which is the right answer for a
    // thing to which nothing is happening.
    uint64_t BodyTicks() const { return m_ticks; }

    // The most recent crossing, as the OrderVector it is. What a guard nesting
    // a generator capture inside this node's emission would read -- reserved,
    // and readable from the shell today (Scene3D.Order).
    const OrderVector& LastEmission() const { return m_last_emission; }
    void SetColor(float r, float g, float b, float a)
    {
        m_color[0] = r; m_color[1] = g; m_color[2] = b; m_color[3] = a;
        markViewersDirty();
    }
    void SetOrder(int32_t z) { m_order = z; Reorder(); markViewersDirty(); }

    // Terminal speed, in scene units per SECOND -- not per tick. The right
    // value is a property of the scene's scale, which the script knows and
    // this class cannot guess; per-second is what makes it independent of how
    // often the input edge happens to run.
    void SetSpeed(float units_per_sec)
    {
        if (units_per_sec > 0.0f) m_speed = units_per_sec;
    }
    float Speed() const { return m_speed; }

    // How fast motion bleeds off, per second. It sets BOTH halves of the feel
    // at once and that is not a coincidence: with a fixed terminal speed, the
    // acceleration needed to reach it is speed * damping, so one number gives
    // you the coast and the responsiveness together. High damping is crisp and
    // stops dead; low damping drifts.
    void SetDamping(float per_sec)
    {
        if (per_sec > 0.0f) m_damping = per_sec;
    }
    float Damping() const { return m_damping; }

    // Whether this node is drawn at all. A node with no extent still has
    // children, and turning one off is how a script hides a subtree without
    // destroying it -- the children's coordinates stay relative to a box
    // that is still there.
    void SetVisible(bool on) { m_visible = on; markViewersDirty(); }

    // ── the held-key bitset ──────────────────────────────────────────────
    //
    // One bit per key, indexed by the key code itself. No mapping table and
    // no bounds surprise: a code outside the spectrum is dropped here rather
    // than reaching an array.

    void KeyDown(uint16_t key)
    {
        if (key >= NUM_KEYS) return;
        m_held.buf[key >> 3] |= static_cast<char>(1u << (key & 7u));
        publishMotionBits();
    }
    void KeyUp(uint16_t key)
    {
        if (key >= NUM_KEYS) return;
        m_held.buf[key >> 3] &= static_cast<char>(~(1u << (key & 7u)));
        publishMotionBits();
    }
    bool Held(uint16_t key) const
    {
        if (key >= NUM_KEYS) return false;
        return (m_held.buf[key >> 3] & static_cast<char>(1u << (key & 7u))) != 0;
    }
    void ClearHeld() { m_held.clear(); publishMotionBits(); }

    /*
 * THE LOOK, from the pointer's POSITION -- absolute, not accumulated.
 *
 * THE MODEL. The camera's frame is the plane bisecting its view cone, so the
 * frame's bounding box IS the field of view. Where the pointer sits on that
 * box therefore names a direction, directly: its offset from the frame centre
 * is a position on a rotational axis, one per dimension. Across the width that
 * axis is the full circle -- 2*pi, so the left edge is half a turn one way and
 * the right edge half a turn the other. Across the height it is the same
 * construction with a limited range, because up is not a circle you come back
 * around (clampPitch).
 *
 * NOTHING ACCUMULATES. The angle is a function of where the pointer is, so it
 * is right the moment it is read and cannot drift, lag or double-count. Put
 * the pointer back where it was and the view is exactly back where it was.
 * There is no state to re-prime and nothing that can be one event behind.
 *
 * WHY THIS AND NOT DELTAS. A relative look needs the pointer to have somewhere
 * to keep going, so it needs the pointer LOCKED -- hidden, and teleported back
 * to the centre as it strays. That is a request the display may refuse: Qubes
 * proxies windows from another domain, XWayland answers to a compositor,
 * remote X has no local pointer to move. A refused warp does not degrade, it
 * INVERTS THE MEANING of the input: the toolkit sets its own last-position to
 * the centre before warping, so when the warp does not land the next report
 * yields "distance from the centre" where a delta should be. The screen
 * silently becomes a joystick -- enormous apparent gain, and a view that keeps
 * turning after the hand stops, which is what read as inertia.
 *
 * Asking for no warping makes that unreachable rather than handled. The cost
 * is honest and small: one frame width is one full turn, so a fast spin is a
 * flick to the edge rather than an unbounded sweep.
 *
 * The orientation still lives on the scene's OWN row 3 (ontology/OrderVector.h)
 * and is applied to whichever camera projects it -- what the input names is the
 * RELATION between viewer and world, the same quantity whether you turn the
 * head or turn the room.
 *
 * RECORDED HERE, COMPOSED AT THE OBSERVER, as before: this stores a position,
 * Project turns it into row 3 on the frame thread, and what crosses threads is
 * two relaxed atomics.
 */
    void PointerPosition(int32_t x, int32_t y)
    {
        m_ptr_x.store(x, std::memory_order_relaxed);
        m_ptr_y.store(y, std::memory_order_relaxed);
        m_ptr_seen.store(true, std::memory_order_relaxed);
        m_look_dirty.store(true, std::memory_order_relaxed);
    }


    /*
 * SENSITIVITY IS THE YAW SPAN: how many full turns the frame's width covers.
 * 1.0 means the width is exactly one turn, so the pointer's position over the
 * view names a direction and every direction is reachable without the pointer
 * leaving the frame.
 *
 * YAW ONLY, and the asymmetry is the axes', not an oversight. Compression
 * means going round an axis more than once inside the frame, and only a circle
 * can do that. Pitch is bounded, so multiplying its span pushes the ends of
 * the range inside the frame and everything past them is a dead zone -- at 2.0
 * the top and bottom quarters of the frame did nothing. The height maps onto
 * the pitch range exactly once, always.
 *
 * IT IS A RANGE, NOT A RATE, and that distinction is what makes it tunable at
 * last. Nothing accumulates in an absolute control, so this cannot compound,
 * cannot drift, and means the same thing after an hour as in the first second.
 * Above 1.0 the axis is compressed -- you reach a half turn before the pointer
 * reaches the edge, and the outer part of the frame is past the stop; below
 * 1.0 it is stretched, and the frame's edge is less than a half turn.
 *
 * WHAT THIS UNIT REPLACES, twice, and why both failed. Turns-per-pass and then
 * view-pixels-per-pointer-pixel were both RATES, multiplying a delta, and a
 * rate is only meaningful if the deltas are trustworthy -- which they were not
 * on a display that refuses to move a pointer (see PointerPosition). Worse, a
 * rate has no natural value: turns-per-pass ignored the lens, and the pixel
 * ratio needed the lens measured to mean anything. A span has an obvious one.
 * The frame covering exactly one turn is the setting a first-person view
 * wants, and every other value is a stated preference against it.
 *
 * The lens does not enter this at all any more, which is the right outcome
 * rather than a loss: field of view decides how much of the world the frame
 * SHOWS, and the span decides how much of it the frame REACHES. They were
 * conflated while the rate was derived from tan(fov/2), and separating them is
 * why changing SetLens no longer changes how far a movement turns you.
 */
    void SetSensitivity(float span)  { if (span  > 0.0f) m_sens_scale = span; }

    // The look's state, as the two angles it actually is. Reported rather than
    // inferred: the previous limit was a rejection test on a rotated vector's
    // y component, so "how far up is this looking" had no answer anywhere and
    // the only way to check a bound was to look at the screen and guess. A
    // constraint nothing can read is a constraint nothing can test.
    float Yaw() const   { return m_yaw; }
    // The VIEW's elevation, not the rotation applied to reach it -- the
    // question this exists to answer is how far up the camera is looking, and
    // the rotation answers it only for a scene seeded on the horizon.
    float Pitch() const { return m_pitch; }

    float Sensitivity() const    { return m_sens_scale; }
    uint32_t FrameWidth() const  { return m_frame_w ? m_frame_w : NOMINAL_FRAME_W; }
    uint32_t FrameHeight() const { return m_frame_h ? m_frame_h : NOMINAL_FRAME_H; }

    // What the frame's two axes cover, which is the whole of the mapping.
    // Reported rather than stored: both are the sensitivity applied to a fixed
    // span, so there is one setting and these are its two consequences.
    float YawSpanTurns()  const { return m_sens_scale; }
    // Fixed, and not a consequence of the sensitivity: a bounded axis cannot
    // be compressed without putting part of the frame past its own stop. See
    // applyLookTo's pitch mapping.
    float PitchSpanDeg()  const { return 2.0f * PITCH_LIMIT_RAD * 57.2957795f; }
    // Where the view is aimed when the pointer is at the middle of the frame's
    // height -- the seeded direction's own elevation, in degrees. The pitch
    // range is centred on the horizon, NOT on this.
    float ReferenceElevationDeg() const { return m_ref_elev * 57.2957795f; }

    // Restart the pipeline after a key change. A scene at rest marks nothing,
    // so nothing re-renders, so nothing calls Interact and the first keypress
    // would never take effect -- one mark is what closes that loop back up.
    // After it, the motion sustains its own frames until it settles.
    void WakeObservers() { markViewersDirty(); }

    /*
 * Is this subtree still producing new images?
 *
 * True while a key is held or the point still carries kinetic energy -- so it
 * covers the coast after release, not just the push, which is the half a
 * dirty flag alone gets wrong.
 *
 * IT EXISTS BECAUSE A FLAG CANNOT SAY THIS. The dirty flag answers "something
 * changed since you last looked", and its one consumer per mark is what makes
 * it cheap. A scene in motion changes DURING the look: the projection moves
 * the point, marks the compositor, and the surface's own Blit then consumes
 * that mark as its upload signal in the same frame -- correct for both of
 * them, and it leaves nothing behind to schedule the next frame with. So a
 * moving scene has to be asked, not flagged, and being asked is cheap: it is
 * a load and a compare against a number the motion already maintains.
 */
    bool InMotion() const
    {
        return m_motion.load(std::memory_order_relaxed) != 0
            || m_look_dirty.load(std::memory_order_relaxed)
            || m_ov.KineticEnergy().IsPositive();
    }

    /*
 * ADVANCE THE MOTION AT THE MOMENT IT IS OBSERVED.
 *
 * Integration happens here rather than on a clock of its own, and the reason
 * is not economy: a step taken between two frames is a step nobody can see,
 * and a step taken at projection time is sampled at exactly the rate the
 * result is looked at. dt is the interval since the last projection, so
 * position is a continuous function of elapsed time and a frame that took
 * longer covers proportionally more ground -- which IS the interpolation,
 * done by measuring instead of by guessing between two fixed ticks.
 *
 * It also closes the loop that keeps frames coming. Moving marks the viewers
 * dirty, which is what makes the next frame render, which advances the motion
 * again; when the keys are released and the velocity decays to rest,
 * StepFromHeld stops returning true, nothing is marked, and the whole
 * pipeline goes quiet on its own. No idle spin anywhere, and no thread whose
 * job is to ask whether anything happened.
 */
    /*
 * ONE CAUSAL INTERACTION for this node and everything under it: settle the
 * entropy owed since the last one, then advance the motion.
 *
 * That order is the whole of the lazy-commit contract. Emission is charged
 * for the interval that just ENDED, over a heat total nothing touched during
 * it; drag then adds the heat that the NEXT interval will be charged for. Do
 * it the other way round and every commit bills for heat that had not
 * happened yet when the interval started.
 *
 * Called from Project and nowhere else, because being observed is the causal
 * interaction this system actually has: a node nobody looked at has had no
 * interaction to commit on, and it owes exactly the same amount whenever
 * somebody finally does -- which is what EmissionOver's exponential form
 * guarantees (ontology/OrderVector.h). Queries like DepthFor deliberately do
 * NOT interact: asking how far away something is should not warm the room.
 */
    void Interact()
    {
        commitEntropy();
        AdvanceForObserver();
        for (Scene3D* kid : ownChildren()) kid->Interact();
    }

    void AdvanceForObserver()
    {
        const auto now = std::chrono::steady_clock::now();
        if (m_stepped)
        {
            float dt = std::chrono::duration<float>(now - m_last_step).count();
            // Capped for the same reason any measured timestep is: a stall --
            // a swapped-out thread, a lid closing, a breakpoint -- would
            // otherwise arrive as one enormous step and throw the scene across
            // the map. A capped dt loses time rather than sanity.
            if (dt > 0.1f) dt = 0.1f;
            StepFromHeld(dt);
        }
        m_last_step = now;
        m_stepped   = true;
    }

    /*
 * THE ONE THING THAT CROSSES THREADS, and the reason it is not the bitset
 * itself. The full-spectrum bitset is written by the input edge and read by
 * nothing else; what the PROJECTION needs is six bits of it, and it reads
 * them from another thread entirely (the frame edge). So the six are
 * republished into one atomic word whenever a key changes, and the wide
 * record stays an ordinary array with a single writer.
 *
 * Making the whole 128-byte bitset atomic would be answering a question
 * nobody asked -- no reader wants all of it -- and leaving it plain while
 * two threads touched it would be a data race whose symptom is a key that
 * occasionally sticks. One word is the actual shared state; this is it.
 */
    static constexpr uint32_t MOVE_FWD = 1u << 0;   // W
    static constexpr uint32_t MOVE_BCK = 1u << 1;   // S
    static constexpr uint32_t MOVE_LFT = 1u << 2;   // A
    static constexpr uint32_t MOVE_RGT = 1u << 3;   // D
    static constexpr uint32_t MOVE_UP  = 1u << 4;   // Q
    static constexpr uint32_t MOVE_DWN = 1u << 5;   // E

    /*
 * Advance the motion by dt seconds. Returns true if the node actually moved,
 * so the caller can leave a settled scene alone rather than marking it dirty
 * sixty times a second for a displacement of zero.
 *
 * THE SCENE MOVES, NOT THE CAMERA, and that is the whole trick: what a
 * projection can see is the RELATIVE position of the two, and moving the
 * scene means one translation at the root relocates every box in the tree
 * for free (the coordinate rule), with no second copy of anyone's position
 * to keep in step. W/S is depth, A/D lateral, Q/E vertical -- the scene
 * going one way reads as the viewer going the other, which is why W pushes
 * the scene AWAY.
 *
 * HELD KEYS ARE AN ACCELERATION, NOT A DISPLACEMENT. Adding a fixed step per
 * tick is teleportation dressed as movement: the scene jumps the instant a
 * key goes down, jumps to a dead stop the instant it comes up, and moves at
 * whatever speed the tick rate happens to be. So a held key applies an
 * impulse, velocity carries, and drag brings it back down -- which is both
 * the acceleration and the interpolation, since position becomes a
 * continuous function of elapsed time rather than a sum of tick-sized
 * jumps. Release a key and it coasts to rest instead of stopping mid-air.
 *
 * DRAG IS INTEGRATED EXACTLY, exp(-k*dt) rather than v -= v*k*dt. The
 * difference matters here because dt is measured, not assumed: the explicit
 * form is only stable while k*dt < 1, and one scheduling hiccup on a
 * loaded machine is enough to make it overshoot into oscillation. The exact
 * form is unconditionally stable and costs one exp per tick.
 *
 * THE DIRECTION IS NORMALISED, so W+A is the same speed as W. Summing unit
 * steps per axis makes every diagonal 1.41x faster, which is invisible in a
 * screenshot and immediately obvious to anyone holding two keys.
 */
    bool StepFromHeld(float dt)
    {
        if (!(dt > 0.0f)) return false;

        /*
     * THE SCENE MOVES OPPOSITE THE VIEWER, and that sign is the whole of
     * what W means. W is "the viewer goes forward", so the scene goes
     * BACKWARD along the view -- things get closer and larger. Written the
     * other way it looks equally plausible and is immediately wrong on
     * screen, which is how the two were found swapped: holding W made the
     * world recede.
     *
     * RELATIVE TO THE FACING, not to the world axes. Once the mouse can
     * turn the view, a fixed-axis W walks sideways the moment you look
     * anywhere but down +z. So the input is built in the viewer's own frame
     * and rotated by yaw into the scene's.
     *
     * YAW ONLY, deliberately: looking up should not make W climb. Pitch
     * aims the view; the feet stay on the plane, which is what every ground
     * control does and the reason Q/E exist for the axis it leaves out.
     */
        const uint32_t bits = m_motion.load(std::memory_order_relaxed);
        float fwd_in = 0.0f, right_in = 0.0f, up_in = 0.0f;
        if (bits & MOVE_FWD) fwd_in   += 1.0f;
        if (bits & MOVE_BCK) fwd_in   -= 1.0f;
        if (bits & MOVE_RGT) right_in += 1.0f;
        if (bits & MOVE_LFT) right_in -= 1.0f;
        if (bits & MOVE_UP)  up_in    += 1.0f;
        if (bits & MOVE_DWN) up_in    -= 1.0f;

        // The viewer's GROUND frame: the current facing (row 3 applied to the
        // reference forward) flattened onto the horizontal plane, and right =
        // up x forward, the same handedness buildView uses.
        //
        // Flattened rather than used whole, which is the pitch exclusion made
        // concrete: looking up should aim the view, not lift the feet. When
        // the facing is near-vertical the horizontal part vanishes and the
        // last usable frame is kept, so walking while staring at the sky is
        // still walking somewhere.
        float fx = m_ref_fwd.x, fyv = m_ref_fwd.y, fz = m_ref_fwd.z;
        rotateByBody(fx, fyv, fz);
        const float fl = std::sqrt(fx * fx + fz * fz);
        if (fl > 1e-4f) { fx /= fl; fz /= fl; m_ground_fx = fx; m_ground_fz = fz; }
        else            { fx = m_ground_fx;   fz = m_ground_fz; }
        const float rx = fz, rz = -fx;

        float dx = -(fx * fwd_in + rx * right_in);
        float dy = -up_in;
        float dz = -(fz * fwd_in + rz * right_in);

        const float mag = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (mag > 0.0f)
        {
            /*
     * The impulse that lands exactly on SetSpeed's terminal and no higher.
     *
     * Kinetic energy at the terminal speed is 1/2 m v_max^2, and drag takes
     * a fraction (1 - exp(-k dt)) ~ k dt of it away each tick, so an
     * impulse of 1/2 m v_max^2 * k * dt is what replaces exactly what drag
     * removes at that speed -- the fixed point of the two operations, which
     * is what a terminal speed IS.
     */
            const float joules = 0.5f * m_mass * m_speed * m_speed * m_damping * dt;
            m_ov.Impulse(fxd(dx), fxd(dy), fxd(dz), fxd(joules));
        }

        // Drag is a TRANSFER, not a subtraction: kinetic goes down, E stays,
        // and the difference is heat by definition (ontology/OrderVector.h).
        // So the energy this scene has spent being pushed around is still on
        // the point and readable, rather than having quietly left the model.
        m_ov.Dissipate(fxd(std::exp(-m_damping * dt)));

        // Below this the point is not coasting, it is dithering the last ulps
        // of a decaying float forever -- and every one of those ticks would
        // mark a camera dirty and re-project a frame identical to the last.
        // Coming to rest is what lets a released key actually settle, and it
        // is a real state change rather than a threshold hack: all of the
        // remaining kinetic energy becomes heat.
        Fixed bvx, bvy, bvz;
        m_ov.Velocity(fxd(m_mass), bvx, bvy, bvz);
        const float vx = bvx.ToFloat(), vy = bvy.ToFloat(), vz = bvz.ToFloat();
        const float v2   = vx * vx + vy * vy + vz * vz;
        const float rest = m_speed * 1e-3f;
        if (mag == 0.0f && v2 < rest * rest)
        {
            m_ov.Rest();
            return false;
        }
        if (v2 == 0.0f) return false;

        m_ov.Advance(fxd(dt), fxd(m_mass));
        markViewersDirty();
        return true;
    }

    // ── Drawable3D_ dispatch ─────────────────────────────────────────────

    Box3D Bounds3DConcrete() override
    {
        const Point3D p = Pos();
        return Box3D{ Point3D{ p.x - m_half.x, p.y - m_half.y, p.z - m_half.z },
                      Point3D{ p.x + m_half.x, p.y + m_half.y, p.z + m_half.z } };
    }

    bool ContainsLocal3DConcrete(Point3D p) override
    {
        return std::fabs(p.x) <= m_half.x
            && std::fabs(p.y) <= m_half.y
            && std::fabs(p.z) <= m_half.z;
    }

    // The whole-node span, over the eight corners of the WHOLE SUBTREE --
    // not just this box. A container's depth is the depth of what is in it,
    // which is what makes this usable as the ordering key the family's
    // comment describes: sorting containers by their contents' extent is the
    // only sort that says anything about what is actually in front.
    DepthSpan DepthForConcrete(Camera_* camera) override
    {
        View v;
        if (!buildView(camera, v)) return DepthSpan{-1.0f, -1.0f};

        std::vector<Node> nodes;
        collectSubtree(Point3D{0,0,0}, nodes);

        float lo = 0.0f, hi = 0.0f;
        bool first = true;
        for (const Node& n : nodes)
            for (int i = 0; i < 8; ++i)
            {
                const Point3D c = corner(n, i);
                const float d = (c.x - v.eye.x) * v.fwd.x
                              + (c.y - v.eye.y) * v.fwd.y
                              + (c.z - v.eye.z) * v.fwd.z;
                if (first) { lo = hi = d; first = false; }
                else if (d < lo) lo = d;
                else if (d > hi) hi = d;
            }
        if (first) return DepthSpan{-1.0f, -1.0f};
        return DepthSpan{lo, hi};
    }

    /*
 * Per-pixel depth, read straight out of the buffer the last projection
 * filled -- so it is the depth of what is actually VISIBLE there, after
 * occlusion, not of whichever box happens to be asked first.
 *
 * Negative for a pixel nothing occupies, for a pixel outside the frame, and
 * for a camera this node has not projected into. That last one is the honest
 * answer rather than a silent zero: a depth for a view that was never
 * rendered is not a number this node has.
 */
    float DepthAtConcrete(Camera_* camera, int32_t x, int32_t y) override
    {
        if (!camera || camera->getRID() != m_depth_cam) return -1.0f;
        if (x < 0 || y < 0) return -1.0f;
        if (static_cast<uint32_t>(x) >= m_depth_w || static_cast<uint32_t>(y) >= m_depth_h)
            return -1.0f;
        const float d = m_depth[static_cast<size_t>(y) * m_depth_w + x];
        return (d == kFar) ? -1.0f : d;
    }

    /*
 * THE PROJECTION. Fills the camera's pixels and hands the camera back as
 * the Drawable2D it already is.
 *
 * Order of operations, and each step is load-bearing:
 *   1. read the pose and lens off the camera, build an orthonormal basis
 *   2. size the depth buffer to the camera's own frame -- the camera says
 *      how big its image plane is, which is why nothing here takes a size
 *   3. clear colour and depth together, because a stale depth value with a
 *      fresh colour is how a frame ends up with holes in it
 *   4. rasterise every box in the subtree against ONE depth buffer
 *   5. register the camera as a viewer, so a later move marks it dirty
 */
    Drawable2D_* ProjectConcrete(Camera_* camera) override
    {
        applyLookTo(camera);
        Interact();

        View v;
        if (!buildView(camera, v)) return nullptr;

        /*
 * WHERE THE SPANS GO, and it is the ONLY thing that differs between a host
 * projection and a device one.
 *
 * Everything above this line and everything below it -- the view, the flatten,
 * the corner transform, the near clip, the perspective divide, the fan, the
 * depth test -- is arithmetic about a scene and a lens, and none of it knows
 * or needs to know whose memory the answer lands in. What varies is one
 * question asked once per surviving run of pixels: write these bytes, or emit
 * this rectangle through the destination.
 *
 * A CAMERA THAT OWNS PIXELS gets the first, unchanged and byte-for-byte.
 * A camera that owns NONE gets the second, and that is not a fallback: it is
 * the same thing PolygonDrawable2D already does one dimension down, in its own
 * words -- "it draws THROUGH the destination surface, using only the three
 * verbs every Surface already owes ... which is what lets the same scene
 * realise onto a window's swapchain, an offscreen CPU layer, or anything a
 * future provider registers under Surface, with no branch here for which one
 * it got". Every Camera_ IS a Surface_, so the camera itself is that
 * destination, and what it does with a DrawRect is its own business:
 * GpuCamera3D records it and replays it onto whatever it is drawn into, so on
 * a VulkanSurface the frame is produced by the device and never exists as host
 * pixels at all.
 *
 * DEPTH STAYS HERE EITHER WAY. m_depth is the scene's, not the camera's --
 * DepthAt and DepthFor are answered off it (Drawable3D.h: the three
 * granularities "are the SAME camera question ... and their answers have to
 * agree"), so resolving occlusion on the host and emitting only the runs that
 * survived is what keeps all three agreeing on both paths.
 */
        /*
 * THE CAMERA DECIDES, not the presence of a buffer.
 *
 * A camera that owns pixels can still be asked to project through a device --
 * Camera3D keeps its buffer across the toggle rather than freeing it, because
 * the toggle is meant to be flipped while running and a reallocation per flip
 * is exactly what its MoveTo comment is careful about. So "has Pixels" and
 * "wants the host" are different questions, and only the second is this one.
 *
 * DeviceProjection() is the request AND a device still being there
 * (RenderProvider/Contracts.h), derived rather than stored, so a Device deleted
 * mid-flight lands here as a quiet fall back to the buffer the camera never
 * gave up.
 */
        Sink sink;
        if (cameraOnDevice(camera)) sink.dst = cameraSurface(camera);
        else                            sink.px  = cameraPixels(camera);

        if (!sink.dst && !sink.px)
        {
            // Neither: a camera on the host path that owns no buffer. Nothing
            // to write into and nothing to draw through.
            sink.dst = cameraSurface(camera);
            if (!sink.dst)
            {
                ETCS_LOG("Scene3D", "camera RID:" << camera->getRID()
                         << " owns no pixels and is not a surface either -- a "
                            "projection has nowhere to land.");
                return nullptr;
            }
        }

        m_depth.assign(static_cast<size_t>(v.w) * v.h, kFar);
        m_depth_w   = v.w;
        m_depth_h   = v.h;
        m_depth_cam = camera->getRID();

        std::vector<Node> nodes;
        collectSubtree(Point3D{0,0,0}, nodes);
        coverSubtree(nodes);
        for (const Node& n : nodes) rasterBox(sink, v, n);

        // The camera now holds an image of me, so it is an observer of me in
        // the literal sense -- registered here rather than in a setter, so a
        // camera that has never rendered is never marked (it has no image to
        // invalidate). Marking it is what tells its own uploader to re-take.
        this->Observe(camera->getRID());
        etcs_mark_observed(camera);
        ++m_projections;

        // The foreign case, and the reason it is separate: a 3D leaf from
        // another module has its own geometry this walk cannot read, so it
        // is asked to project itself. It gets the same camera and therefore
        // lands in the same pixels, but it brings its own occlusion.
        for (Drawable3D_* alien : foreignChildren())
            alien->Project(camera);

        return cameraPlane(camera);
    }

    // ── Surface_ / Resizable_ dispatch ───────────────────────────────────
    //
    // A scene node has no pixels of its own -- it is geometry, and the only
    // place it becomes an image is a camera's plane. So the surface verbs
    // are honest no-ops rather than an emulation: calling Clear on a box has
    // no meaning that is not already the camera's answer.
    //
    // It is still a Surface, and that is not a formality: it is what lets a
    // scene sit in the same tree, be ordered by the same relation, and be
    // reached by the same family lookups as everything else.

    void ClearConcrete(float, float, float, float) override {}
    void DrawRectConcrete(int32_t, int32_t, uint32_t, uint32_t,
                          float, float, float, float) override {}
    void BlitConcrete(Surface_*, int32_t, int32_t, uint32_t, uint32_t, float) override {}

    // The extent of a box is Box3D, not a width and a height. Reporting a
    // pixel size it does not have would be a number every caller could use
    // and none could trust.
    WindowSize GetSizeConcrete() override { return WindowSize{0, 0}; }

    // Asked to draw itself onto a 2D surface with no camera named, a scene
    // has nothing to say -- which camera's view would it be? The screen sees
    // a scene by drawing the CAMERA, and the camera is an ordinary
    // Drawable2D that nests wherever any other one does.
    void DrawIntoConcrete(Surface_*) override
    {
        ETCS_LOG("Scene3D", "DrawInto on RID:" << getRID()
                 << " -- a scene reaches a 2D surface through a camera; draw the camera.");
    }

    // The same answer a camera gives, from the node the motion is actually on
    // -- so a scene reached through any path reports honestly, not only
    // through the camera that happens to be watching it.
    bool Animating() override { return InMotion(); }

    /*
 * Lifecycle_: stop being a thing other entities are still pointing at.
 *
 * The viewer list is the point. A camera registers itself here when it
 * projects, and this node marks those cameras dirty whenever it moves -- so a
 * scene reclaimed by a closure while a frame edge is still running would keep
 * reaching for cameras that are themselves being torn down. Dropping the list
 * and coming to rest is how it stops participating, and it has to happen while
 * the node is still whole enough to do it.
 */
    void ReleaseConcrete()
    {
        /*
 * TELL THE VIEWERS FIRST, before this node stops being part of the scene.
 *
 * The generic machinery marks correctly and it is still not enough here: a
 * node leaving marks the nearest Observable at or above its parent
 * (Entity::markStateChange), which bubbles to the scene root -- and a camera
 * is NOT above the root, so nothing that bubbles reaches it. Its own
 * DrawInto, where it would read the edge it holds, only runs if the
 * compositor ABOVE it decided to walk that far, and the compositor decides
 * that from its own bit, which nothing has set. See markViewersDirty's own
 * comment: the bit alone leaves the camera holding a correct answer nobody
 * ever asks it for.
 *
 * So the same fan-out every setter on this type already does, on the way out.
 * Measured before and after: deleting a Scene3D node left the compositor's
 * recompose count unchanged until a mouse move woke it for unrelated reasons.
 *
 * BEFORE the Unobserve loop below, which drops this node's own edges -- the
 * walk to the root has to happen while the parent link is still whole.
 */
        markViewersDirty();
        { std::vector<uint64_t> cams; ObserverRids(cams);
          for (uint64_t c : cams) Unobserve(c); }
        m_ov.Rest();
        ClearHeld();
    }

    // ── Lifecycle_ ───────────────────────────────────────────────────────
    bool DeleteConcrete() override
    {
        std::string conjugate_key = getSourceModule().toString() + ":" + getSourceTag().toString();
        ETCS_LOG("Scene3D", "firing self-DestroyEvent for RID:" << getRID());
        return ETCS::DestroyEvent{conjugate_key.c_str(), this}();
    }

    uint64_t Projections() const { return m_projections; }

private:
    // A box flattened out of the tree: absolute centre, half-extent, colour.
    struct Node
    {
        Point3D pos;
        Point3D half;
        float   color[4];
    };

    // The camera's pose and lens, resolved once per projection into the form
    // the rasteriser actually uses.
    struct View
    {
        Point3D  eye, fwd, right, up;
        float    tan_half, aspect, near_p, far_p;
        uint32_t w, h;
    };

    static constexpr float kFar = std::numeric_limits<float>::infinity();

    /*
 * The raster sink -- see ProjectConcrete for why this is the only thing that
 * varies. Exactly one of the two is set.
 *
 * A RUN, NOT A PIXEL, is what both are asked for. The host path wrote each
 * pixel as it passed the depth test, which is the same bytes either way; the
 * device path could not be expressed at all at that granularity, because a
 * DrawRect per pixel is not a drawing, it is a denial of service. So the
 * scanline accumulates a run of consecutive survivors and flushes it once,
 * which is the same "one DrawRect per span" PolygonDrawable2D fills with.
 */
    struct Sink
    {
        Pixels_*  px  = nullptr;   // host: write the bytes
        Surface_* dst = nullptr;   // no buffer: emit the run through the surface

        void run(int32_t y, int32_t x0, int32_t x1, const float col[4]) const
        {
            const uint32_t w = static_cast<uint32_t>(x1 - x0 + 1);
            if (w == 0) return;

            if (dst)
            {
                // In the camera's OWN space. Where that lands on a destination
                // is composed at DrawInto time by the camera, exactly as it is
                // for every other 2D node -- nothing here states an absolute
                // position, which is the upward half of the 2D contract.
                dst->DrawRect(x0, y, w, 1, col[0], col[1], col[2], col[3]);
                return;
            }

            uint8_t* base = px->PixelData();
            if (!base) return;
            uint8_t* d = base + static_cast<size_t>(y) * px->PixelStride()
                              + static_cast<size_t>(x0) * 4;
            // REPLACE, not blend -- the depth test already decided this run is
            // what is visible here, which is what the byte-write always meant.
            const uint8_t c[4] = { toByte(col[0]), toByte(col[1]),
                                   toByte(col[2]), toByte(col[3]) };
            for (uint32_t i = 0; i < w; ++i, d += 4) std::memcpy(d, c, 4);
        }
    };

    // ── camera access, always by contract ────────────────────────────────
    //
    // Camera_ declares the view and the scene and nothing else; its pixels,
    // its extent and its 2D membership are other contracts' answers. Crossing
    // between them is a lookup through this provider's own leaf table
    // (render_as), never a cast written here.

    // Does this camera project through a device right now? The preference
    // and the device are the ontology's (View::DeviceProjection).
    static bool cameraOnDevice(Camera_* c)
    {
        void* v = c ? c->getInterfacePointer(ETCS::Buffer("View")) : nullptr;
        return v && static_cast<View_*>(v)->DeviceProjection();
    }

    // Turn a float vector by the body's facing (row 3).
    void rotateByBody(float& x, float& y, float& z) const
    {
        Fixed bx = fxd(x), by = fxd(y), bz = fxd(z);
        m_ov.RotateVector(bx, by, bz);
        x = bx.ToFloat(); y = by.ToFloat(); z = bz.ToFloat();
    }

    static Pixels_* cameraPixels(Camera_* c)
    {
        if (!c) return nullptr;
        return render_as<Pixels_>(c);
    }
    // Every camera is a Surface (CameraBase composes it through Drawable2D),
    // but Camera_ does not INHERIT Surface_ -- the lineage is in the base, so
    // reaching it is a lookup like every other family crossing here.
    static Surface_* cameraSurface(Camera_* c)
    {
        if (!c) return nullptr;
        return render_as<Surface_>(c);
    }
    static Drawable2D_* cameraPlane(Camera_* c)
    {
        if (!c) return nullptr;
        return render_as<Drawable2D_>(c);
    }

    bool buildView(Camera_* camera, View& out) const
    {
        if (!camera) return false;
        Drawable2D_* plane = cameraPlane(camera);
        if (!plane) return false;

        const Rect2D frame = plane->Bounds();
        if (frame.w == 0 || frame.h == 0) return false;

        const ViewFrustum v = camera->GetView();
        if (v.far_plane <= v.near_plane || v.near_plane <= 0.0f) return false;
        if (v.fov_y_radians <= 0.0f || v.fov_y_radians >= 3.14159265f) return false;

        Point3D f{ v.look_at.x - v.position.x,
                   v.look_at.y - v.position.y,
                   v.look_at.z - v.position.z };
        if (!normalise(f)) return false;

        // right = up x forward, NOT forward x up. Both produce an orthonormal
        // basis and only one produces the right-handed one: standing at the
        // origin looking down +z with +y overhead, your right hand points at
        // +x, and up x forward is the product that says so. The other order
        // mirrors the image left-to-right -- which looks plausible in a
        // symmetric scene and turns A and D into each other in every other
        // one. Caught exactly that way.
        Point3D r = cross(v.up, f);
        if (!normalise(r)) return false;          // up parallel to forward: no basis
        Point3D u = cross(f, r);                  // already unit: two unit vectors, perpendicular

        out.eye      = v.position;
        out.fwd      = f;
        out.right    = r;
        out.up       = u;
        out.tan_half = std::tan(v.fov_y_radians * 0.5f);
        out.aspect   = static_cast<float>(frame.w) / static_cast<float>(frame.h);
        out.near_p   = v.near_plane;
        out.far_p    = v.far_plane;
        out.w        = frame.w;
        out.h        = frame.h;
        return true;
    }

    // ── the subtree walk ─────────────────────────────────────────────────
    //
    // A child's position is stated relative to its parent's CENTRE, which is
    // the 3D reading of Drawable2D's parent-relative rule, and is why one
    // translation at the root relocates everything below it.
    void collectSubtree(Point3D origin, std::vector<Node>& out)
    {
        const Point3D here = Pos();
        const Point3D abs{ origin.x + here.x, origin.y + here.y, origin.z + here.z };
        if (m_visible)
        {
            Node n;
            n.pos  = abs;
            n.half = m_half;
            n.color[0] = m_color[0]; n.color[1] = m_color[1];
            n.color[2] = m_color[2]; n.color[3] = m_color[3];
            out.push_back(n);
        }
        for (Scene3D* kid : ownChildren()) kid->collectSubtree(abs, out);
    }

    // Children of this module's own 3D leaf, which are the ones whose
    // geometry this walk can read. Identified by tag rather than by a cast:
    // the family pointer says "a 3D node", it does not say "one of mine",
    // and reading another module's fields off a family pointer is exactly
    // the mistake the interface-pointer discipline exists to prevent.
    std::vector<Scene3D*> ownChildren()
    {
        std::vector<Scene3D*> out;
        for (ETCS::Entity* e : drawable3DChildren())
            if (isOwnLeaf(e)) out.push_back(static_cast<Scene3D*>(e->getTrueType()));
        return out;
    }
    std::vector<Drawable3D_*> foreignChildren()
    {
        std::vector<Drawable3D_*> out;
        for (ETCS::Entity* e : drawable3DChildren())
            if (!isOwnLeaf(e))
                out.push_back(render_as<Drawable3D_>(e));
        return out;
    }
    static bool isOwnLeaf(ETCS::Entity* e)
    {
        return e && e->getSourceTag() == ETCS::Buffer("Scene3D");
    }
    std::vector<ETCS::Entity*> drawable3DChildren()
    {
        std::vector<ETCS::Entity*> out;
        std::vector<std::pair<ETCS::Buffer, ETCS::RID>> kids;
        getOrderedTypedChildren(kids);
        for (const auto& entry : kids)
        {
            ETCS::Entity* child = getTypedChild(entry.first, entry.second);
            if (!child) continue;
            if (!render_as<Drawable3D_>(child)) continue;
            out.push_back(child);
        }
        return out;
    }

    // ── dirty propagation ────────────────────────────────────────────────
    //
    // The 3D counterpart of PolygonDrawable2D's markCompositorsDirty, and it
    // has to walk a different edge: a camera is not an ancestor of the scene
    // it views, it NAMES one. So the scene records who has projected it and
    // marks those, walking to the top of its own subtree first because it is
    // the root of a projection that cameras register against.
    //
    // Registration happens in Project rather than in a setter, which means a
    // camera that has never rendered is never marked -- correct, since it has
    // no image to invalidate.
    void markViewersDirty()
    {
        Scene3D* root = this;
        for (ETCS::Entity* node = getParent(); node; node = node->getParent())
        {
            if (!render_as<Drawable3D_>(node)) break;
            if (!isOwnLeaf(node)) break;
            root = static_cast<Scene3D*>(node->getTrueType());
        }

        // Where this scene stands and which way it faces, stated on the
        // View for anyone reading it through the ontology (pose rows 0 and 3).
        this->SetPose(m_ov);

        // The general statement first: everything watching the root is stale.
        root->MarkObserved(root->getRID());

        /*
 * Then wake the PATH to each camera, which the bit alone cannot do. A camera
 * is not below me, so nothing I mark bubbles to it -- and its own DrawInto,
 * where it would read its bit, only runs if the compositor ABOVE it decided
 * to walk that far. Marking only the bit leaves the camera holding a correct
 * answer nobody ever asks it for.
 *
 * This is the one place the observer list itself is needed rather than the
 * answer, which is what ObserverRids exists for.
 */
        std::vector<uint64_t> cams;
        root->ObserverRids(cams);
        for (uint64_t cam : cams)
            if (Camera_* c = render_resolve<Camera_>(cam))
                markPixelPath(c);
    }

    // Mark a camera and every observer above it (ontology/Observable.h). Taken
    // as Entity because the chain crosses families: a camera's parent is a
    // compositor, whose parent may be anything at all.
    static void markPixelPath(ETCS::Entity* node) { etcs_mark_observed(node); }

    // ── geometry helpers ─────────────────────────────────────────────────

    static Point3D cross(const Point3D& a, const Point3D& b)
    {
        return Point3D{ a.y * b.z - a.z * b.y,
                        a.z * b.x - a.x * b.z,
                        a.x * b.y - a.y * b.x };
    }
    static bool normalise(Point3D& v)
    {
        const float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        if (!(len > 1e-6f)) return false;
        v.x /= len; v.y /= len; v.z /= len;
        return true;
    }
    static Point3D corner(const Node& n, int i)
    {
        return Point3D{ n.pos.x + ((i & 1) ? n.half.x : -n.half.x),
                        n.pos.y + ((i & 2) ? n.half.y : -n.half.y),
                        n.pos.z + ((i & 4) ? n.half.z : -n.half.z) };
    }

    // A point in the camera's own frame: x right, y up, z straight ahead.
    // The projection is a division by z, so this is the space where "in front
    // of the eye" is a question with an answer, and it is where the near-plane
    // clip below has to happen -- after the divide there is nothing left to
    // clip against, and a point behind the eye has already been mapped to a
    // mirrored position on the plane as if it were in front.
    static Point3D toView(const View& v, Point3D p)
    {
        const float ex = p.x - v.eye.x, ey = p.y - v.eye.y, ez = p.z - v.eye.z;
        return Point3D{ ex * v.right.x + ey * v.right.y + ez * v.right.z,
                        ex * v.up.x    + ey * v.up.y    + ez * v.up.z,
                        ex * v.fwd.x   + ey * v.fwd.y   + ez * v.fwd.z };
    }

    // Pixel x/y plus the view-space distance that IS the depth.
    struct Vertex { float x, y, z; };

    static Vertex toScreen(const View& v, Point3D p)
    {
        const float ndc_x = (p.x / p.z) / (v.tan_half * v.aspect);
        const float ndc_y = (p.y / p.z) / v.tan_half;
        return Vertex{ (ndc_x * 0.5f + 0.5f) * static_cast<float>(v.w),
                       (0.5f - ndc_y * 0.5f) * static_cast<float>(v.h),
                       p.z };
    }

    /*
 * Sutherland-Hodgman against the single plane z = near, in view space.
 *
 * Written because dropping a triangle with any vertex behind the eye is not
 * a small approximation: it deletes exactly the surfaces you are standing
 * on. A ground plane large enough to reach past the camera has two of its
 * four corners behind it, so BOTH of its triangles go, and a floor
 * disappears entirely the moment you walk onto it -- which is how this got
 * found, with a 30x30 slab rendering as a horizon line.
 *
 * One plane is all that is needed. The other five frustum planes clip
 * against the SCREEN, and the rasteriser's bounding box already does that
 * for free; z = near is the only one whose violation the projection cannot
 * survive, because it is the only one that divides by a number of the wrong
 * sign.
 *
 * Convex in, convex out: three vertices in gives three or four out, which
 * is why the fan below is at most two triangles.
 */
    static int clipNear(const Point3D in[3], float near_p, Point3D out[4])
    {
        int n = 0;
        for (int i = 0; i < 3; ++i)
        {
            const Point3D& a = in[i];
            const Point3D& b = in[(i + 1) % 3];
            const bool a_in = a.z >= near_p;
            const bool b_in = b.z >= near_p;

            if (a_in) out[n++] = a;
            if (a_in != b_in)
            {
                const float t = (near_p - a.z) / (b.z - a.z);
                out[n++] = Point3D{ a.x + (b.x - a.x) * t,
                                    a.y + (b.y - a.y) * t,
                                    near_p };
            }
        }
        return n;   // 0 (wholly behind), 3, or 4
    }

    /*
 * A box as six faces, each two triangles, each depth-tested per pixel.
 *
 * No back-face culling and none wanted: the depth buffer already answers
 * "which surface is in front", and it answers it for faces of DIFFERENT
 * boxes too, which culling never could. The shade per face is what makes a
 * cube read as a solid rather than a silhouette -- flat lighting, one
 * constant per face, because a scene of axis-aligned boxes has exactly six
 * distinct normals and nothing here needs a light to be a thing.
 */
    void rasterBox(const Sink& sink, const View& v, const Node& n)
    {
        Point3D c[8];
        for (int i = 0; i < 8; ++i) c[i] = toView(v, corner(n, i));

        // Corner index bits: 1=+x, 2=+y, 4=+z. Faces wound as two triangles.
        static const int faces[6][4] = {
            {0, 2, 6, 4},   // -x
            {1, 5, 7, 3},   // +x
            {0, 4, 5, 1},   // -y
            {2, 3, 7, 6},   // +y
            {0, 1, 3, 2},   // -z
            {4, 6, 7, 5},   // +z
        };
        static const float shade[6] = { 0.62f, 0.78f, 0.48f, 1.00f, 0.70f, 0.86f };

        for (int f = 0; f < 6; ++f)
        {
            const float s = shade[f];
            const float col[4] = { n.color[0] * s, n.color[1] * s, n.color[2] * s, n.color[3] };
            const int* q = faces[f];
            clipAndFill(sink, v, c[q[0]], c[q[1]], c[q[2]], col);
            clipAndFill(sink, v, c[q[0]], c[q[2]], c[q[3]], col);
        }
    }

    // Clip in view space, project what survives, fan it. The two steps are
    // separate because they answer different questions and only one of them
    // can be done after the divide -- see clipNear.
    void clipAndFill(const Sink& sink, const View& v,
                     Point3D a, Point3D b, Point3D c, const float col[4])
    {
        const Point3D tri[3] = {a, b, c};
        Point3D poly[4];
        const int n = clipNear(tri, v.near_p, poly);
        if (n < 3) return;

        Vertex s[4];
        for (int i = 0; i < n; ++i)
        {
            if (poly[i].z > v.far_p) return;   // wholly past the far plane
            s[i] = toScreen(v, poly[i]);
        }
        for (int i = 1; i + 1 < n; ++i)
            triangle(sink, v, s[0], s[i], s[i + 1], col);
    }

    /*
 * One depth-tested triangle, barycentric over its bounding box.
 *
 * Depth is interpolated as 1/z and inverted per pixel rather than
 * interpolated directly: screen space is a perspective divide away from
 * scene space, so a linear blend of z along an edge is simply the wrong
 * number, and the error is largest exactly where two surfaces are close
 * enough for it to matter.
 *
 * Every vertex reaching here is already in front of the near plane
 * (clipAndFill), so there is no sign check left to make and no vertex whose
 * divide can go the wrong way.
 */
    void triangle(const Sink& sink, const View& v,
                  const Vertex& a, const Vertex& b, const Vertex& c, const float col[4])
    {
        const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (std::fabs(area) < 1e-6f) return;

        int32_t x0 = static_cast<int32_t>(std::floor(std::min({a.x, b.x, c.x})));
        int32_t x1 = static_cast<int32_t>(std::ceil (std::max({a.x, b.x, c.x})));
        int32_t y0 = static_cast<int32_t>(std::floor(std::min({a.y, b.y, c.y})));
        int32_t y1 = static_cast<int32_t>(std::ceil (std::max({a.y, b.y, c.y})));
        x0 = std::max<int32_t>(x0, 0);
        y0 = std::max<int32_t>(y0, 0);
        x1 = std::min<int32_t>(x1, static_cast<int32_t>(v.w) - 1);
        y1 = std::min<int32_t>(y1, static_cast<int32_t>(v.h) - 1);
        if (x1 < x0 || y1 < y0) return;

        const float inv_area = 1.0f / area;
        const float iza = 1.0f / a.z, izb = 1.0f / b.z, izc = 1.0f / c.z;

        if (!sink.dst && !sink.px->PixelData()) return;

        for (int32_t y = y0; y <= y1; ++y)
        {
            const float py = static_cast<float>(y) + 0.5f;

            // The open run on this scanline. A pixel that fails the coverage
            // or depth test ENDS it -- flushing there rather than at the end
            // of the line is what keeps a run a run: the survivors of one
            // triangle are contiguous per scanline only between rejections.
            int32_t run_x0 = 0;
            int32_t run_x1 = -1;
            auto flush = [&]() { if (run_x1 >= run_x0) sink.run(y, run_x0, run_x1, col);
                                 run_x1 = -1; };

            for (int32_t x = x0; x <= x1; ++x)
            {
                const float pxf = static_cast<float>(x) + 0.5f;

                float w0 = (b.x - a.x) * (py - a.y) - (b.y - a.y) * (pxf - a.x);
                float w1 = (c.x - b.x) * (py - b.y) - (c.y - b.y) * (pxf - b.x);
                float w2 = (a.x - c.x) * (py - c.y) - (a.y - c.y) * (pxf - c.x);
                if (area < 0.0f) { w0 = -w0; w1 = -w1; w2 = -w2; }
                if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) { flush(); continue; }

                // w1 belongs to a, w2 to b, w0 to c -- each weight is the
                // area of the triangle OPPOSITE its vertex.
                const float la = w1 * std::fabs(inv_area);
                const float lb = w2 * std::fabs(inv_area);
                const float lc = w0 * std::fabs(inv_area);

                const float inv_z = la * iza + lb * izb + lc * izc;
                if (!(inv_z > 0.0f)) { flush(); continue; }
                const float z = 1.0f / inv_z;

                float& slot = m_depth[static_cast<size_t>(y) * v.w + x];
                if (z >= slot) { flush(); continue; }
                slot = z;

                if (run_x1 < run_x0) run_x0 = x;   // opening a new run
                run_x1 = x;
            }
            flush();   // the line ended while a run was still open
        }
    }

    /*
 * Commit every joule of entropy owed since this node's last interaction,
 * into the node that CONTAINS it.
 *
 * The environment of a point is its parent, and heat crossing that boundary
 * is the only energy transfer in this model that is not caused by something
 * doing work: a warm box in a cold room warms the room by being in it. The
 * parent absorbs exactly what the child emits -- one number, moved -- so
 * energy is conserved across the boundary rather than approximately tracked
 * on both sides of it.
 *
 * AT THE ROOT THE HEAT LEAVES THE MODEL, and that is stated rather than
 * hidden: there is no parent, so the emission is counted into a running
 * total and dropped. A scene root emitting into a world this system does not
 * represent is exactly what an open system is, and the counter is what makes
 * the leak an observable quantity instead of a silent non-conservation.
 */
    void commitEntropy()
    {
        const auto now = std::chrono::steady_clock::now();
        if (!m_interacted) { m_last_interaction = now; m_interacted = true; return; }

        float dt = std::chrono::duration<float>(now - m_last_interaction).count();
        m_last_interaction = now;
        if (dt > 1.0f) dt = 1.0f;   // same cap, same reason, as the motion step

        // The EVENT, and it is an OrderVector like any other: where it left,
        // whose boundary it crossed, how much energy, all of it unordered
        // (ontology/OrderVector.h). Kept as the node's last crossing so a
        // guard capturing a generator during this step has it to read.
        const OrderVector e = m_ov.EmitEvent(m_ov.EmissionOver(fxd(dt), fxd(m_emissivity)), fxd(dt));
        if (!e.energy.IsPositive()) return;
        m_last_emission = e;

        // The emitter keeps its own step's meta: the span it just settled and
        // the uncertainty of the crossing it just made. Not a copy of the
        // emission -- the emission is what LEFT, these are the current state
        // of the thing that emitted it, and they are what an entity is asked
        // for when something wants to know where its causality is now.
        m_ov.interval    = e.interval;
        m_ov.uncertainty = e.uncertainty;

        // The tick. Counted on emissions that ACTUALLY happened, never on
        // interactions that found nothing owed -- a node with no heat to shed
        // has had no time pass for it, and incrementing here anyway would make
        // this a count of how often somebody looked, which is the observer's
        // clock and not this node's.
        ++m_ticks;

        // The whole vector moves: heat lands as heat, and anything ordered it
        // carried would land as an impulse. One transfer, no conversion.
        if (Scene3D* env = ownParent()) env->m_ov.Absorb(e);
        else                            m_emitted_out += e.energy.ToFloat();
    }

    // The containing node, when there is one of this module's own leaves
    // above -- the environment a point emits into. A foreign 3D parent is not
    // one: this module cannot put heat into a representation it cannot read,
    // and pretending otherwise would be inventing the number.
    Scene3D* ownParent()
    {
        ETCS::Entity* p = getParent();
        if (!p || !isOwnLeaf(p)) return nullptr;
        return static_cast<Scene3D*>(p->getTrueType());
    }

    /*
 * Fold the pending look into row 3, and point the camera where it says.
 *
 * THE REFERENCE FORWARD IS THE ONE THE SCRIPT SET. Row 3 is a rotation, and a
 * rotation is only an orientation once there is something to rotate FROM. The
 * first time through, the direction the script framed with LookAt is captured
 * as that reference and row 3 is the identity -- so a scene that has never
 * seen a mouse renders exactly what was asked for, and the first delta nudges
 * from there rather than snapping to an axis.
 *
 * YAW ABOUT WORLD UP, PITCH ABOUT THE CURRENT RIGHT. Both composed onto row 3
 * from the left (OrderVector::RotateBy), which is what makes the two behave
 * as a head turning rather than as a body rolling: yaw in world space keeps
 * the horizon level at any pitch, and pitch in the view's own frame is the
 * one axis that stays meaningful as yaw changes. Euler order and gimbal lock
 * do not arise, because there are no Euler angles.
 *
 * THE STATE IS TWO ANGLES, AND ROW 3 IS REBUILT FROM THEM. Not composed onto
 * -- rebuilt, every time, from a yaw and a pitch this type owns. That is the
 * change that makes both of the limits below expressible at all, and it is
 * worth being explicit about why the incremental version could not have them.
 *
 * Composing each delta onto row 3 leaves the accumulated angles nowhere. The
 * orientation is a quaternion, which is a fine thing to hold a rotation in and
 * a useless thing to ask "how far up is this looking" -- so a pitch limit had
 * to be enforced by ROTATING FIRST AND INSPECTING THE RESULT, dropping the
 * whole delta if the answer came out past the pole. Two costs followed. The
 * limit was a cliff: near the top, a delta the size of an ordinary flick was
 * discarded entire, so the view stopped dead rather than easing into the stop.
 * And yaw had no bounded representation anywhere, so nothing could wrap it.
 *
 * With the angles held, both are arithmetic:
 *
 *   YAW WRAPS. It is an angle on a circle, so its range is the circle:
 *   accumulated and folded back into [-pi, pi). Turning right forever is the
 *   same few numbers recurring rather than a float32 growing without bound --
 *   which is not merely untidy, it is a loss of precision that shows up as the
 *   view getting coarser the longer you play, since a float carries far fewer
 *   fractional bits at 40,000 radians than at 3.
 *
 *   PITCH CLAMPS, and does not reach the axis. Up and down are NOT a circle:
 *   looking past straight up does not continue, it inverts the world. So pitch
 *   saturates at PITCH_LIMIT_RAD, short of the pole by a real margin rather
 *   than by an epsilon -- at the pole the forward vector is parallel to world
 *   up, the camera's right is undefined, and buildView correctly refuses to
 *   produce a basis, which is a blank frame. Clamping the scalar also DISCARDS
 *   the surplus, so holding the mouse up at the stop and then pulling down
 *   moves immediately, instead of first unwinding an invisible debt.
 *
 * YAW ABOUT WORLD UP, PITCH ABOUT THE REFERENCE RIGHT, applied pitch-then-yaw.
 * That order is what makes the two behave as a head turning rather than a body
 * rolling: the horizon stays level at any pitch, and pitch stays meaningful as
 * yaw changes. Euler order and gimbal lock do not arise -- there are two
 * angles and one composition, not a chain of three.
 */
    void applyLookTo(Camera_* camera)
    {
        if (!camera) return;
        ViewFrustum v = camera->GetView();

        float rx = v.look_at.x - v.position.x;
        float ry = v.look_at.y - v.position.y;
        float rz = v.look_at.z - v.position.z;
        float dist = std::sqrt(rx * rx + ry * ry + rz * rz);
        if (!(dist > 0.0f)) { dist = 1.0f; rz = 1.0f; }

        if (!m_look_seeded)
        {
            m_ref_fwd = Point3D{ rx / dist, ry / dist, rz / dist };

            // The axis pitch turns about, fixed at seeding rather than
            // recomputed per delta: it is the reference frame's right, and the
            // reference frame does not move. Flattened (y dropped) because
            // pitch about anything with a vertical component is roll.
            float rgx = m_ref_fwd.z, rgz = -m_ref_fwd.x;
            const float rl = std::sqrt(rgx * rgx + rgz * rgz);
            if (rl > 1e-5f) { m_ref_right = Point3D{ rgx / rl, 0.0f, rgz / rl }; }
            else
            {
                // The scene was pointed straight up or down to begin with, so
                // "right" is not determined by the look direction. Any
                // horizontal axis is as good as any other; naming one beats
                // leaving the first pitch undefined.
                m_ref_right = Point3D{ 1.0f, 0.0f, 0.0f };
                ETCS_LOG("Scene3D", "initial look is vertical -- pitch axis defaulted to "
                         "world +X. Point the camera off the pole to choose it.");
            }

            /*
             * HOW HIGH THE REFERENCE ALREADY LOOKS, and the whole reason the
             * limit needs it. m_ref_fwd is wherever the scene was pointed at
             * seeding -- scene3d.etcs seeds it 8.9 degrees below the horizon --
             * and the pitch applied below is a rotation FROM it, not an
             * elevation. Bounding the rotation therefore bounded the wrong
             * quantity: +-85 degrees about a reference already tilted down 8.9
             * put the actual view between +76.1 and -93.9, and -93.9 is past
             * straight down, where the world comes back the other way up. That
             * inversion is the view flipping on the way down the frame.
             *
             * Exact rather than approximate: m_ref_right is horizontal by
             * construction (y dropped above), so the rotation stays in the
             * plane of the horizontal direction and world up, and elevations
             * simply add.
             */
            m_ref_elev = std::asin(m_ref_fwd.y < -1.0f ? -1.0f
                                 : (m_ref_fwd.y > 1.0f ? 1.0f : m_ref_fwd.y));

            // Row 2: what the look turns about is the eye, in the scene's
            // frame -- a first-person look is a rotation about the viewer, and
            // that is exactly what a pivot is for.
            m_ov.SetPivot(fxd(v.position.x) - m_ov.x, fxd(v.position.y) - m_ov.y, fxd(v.position.z) - m_ov.z);
            m_ov.Orient(Fixed::Zero(), Fixed::Zero(), Fixed::Zero(), Fixed::Zero());
            m_yaw = 0.0f;
            // The view's elevation, which at seeding is the reference's. Yaw
            // has no such absolute zero worth naming -- it is a circle -- so
            // the two angles are deliberately in different frames: the one
            // with a limit is stated where the limit means something.
            m_pitch = m_ref_elev;
            m_look_seeded = true;
            return;
        }
        if (!m_ptr_seen.load(std::memory_order_relaxed)) return;
        if (!m_look_dirty.exchange(false, std::memory_order_relaxed)) return;

        /*
     * THE ANGLES ARE READ, NOT INTEGRATED. Offset from the frame centre, as a
     * fraction of the frame, scaled onto each axis's range.
     *
     * Yaw needs no wrap and pitch needs no clamp applied afterwards: the
     * pointer cannot leave the frame, so the fractions are bounded, so the
     * angles are bounded by construction. clampPitch is still called because
     * it is where the limit is DEFINED -- the span below is stated in terms of
     * it -- and a value that is already inside a range costs nothing to check.
     */
        const float w = static_cast<float>(m_frame_w ? m_frame_w : NOMINAL_FRAME_W);
        const float h = static_cast<float>(m_frame_h ? m_frame_h : NOMINAL_FRAME_H);
        const float fx = (static_cast<float>(m_ptr_x.load(std::memory_order_relaxed)) / w) - 0.5f;
        const float fy = (static_cast<float>(m_ptr_y.load(std::memory_order_relaxed)) / h) - 0.5f;

        m_yaw   = wrapAngle(fx * 6.28318530718f * m_sens_scale);
        /*
     * THE FRAME'S HEIGHT READ AS AN ELEVATION: top edge +85 degrees, bottom
     * edge -85, horizon exactly halfway down. Negated because screen y grows
     * downward.
     *
     * NO SPAN MULTIPLIER ON THIS AXIS, and that is not an omission.
     * Compressing an axis means going round it more than once before the
     * pointer reaches the edge, which a circle can do and a bounded range
     * cannot: multiplying pitch only pushed the ends of the range inside the
     * frame, so at 2.0 the top and bottom quarters were past the stop and did
     * nothing at all. Sensitivity is turns across the WIDTH, which is what it
     * has always claimed to be.
     *
     * The height therefore maps onto the pitch range exactly, so clampPitch is
     * finally the no-op check its own comment describes rather than the thing
     * doing the work.
     */
        m_pitch = clampPitch(-fy * 2.0f * PITCH_LIMIT_RAD);

        // Rebuilt from the two angles, never accumulated onto. RotateBy
        // composes from the left, so the pitch written first is applied first
        // and the yaw written second wraps around it -- pitch in the reference
        // frame, yaw in the world's, which is the level-horizon order.
        //
        // m_pitch is where the view should END UP; what is applied is the
        // rotation that gets there from where the reference already was.
        // ref_elev MINUS the target, not plus, and the direction was measured
        // rather than reasoned: a positive rotation about m_ref_right tilts
        // the forward vector DOWN, so composing it the other way round both
        // left the result unbounded and pointed the control the wrong way --
        // the pointer at the top of the frame aimed the camera at the ground.
        // Written this way the identity is exact: the view's elevation comes
        // out as m_pitch, whatever the reference was.
        const float pitch_rot = m_ref_elev - m_pitch;
        m_ov.Orient(Fixed::Zero(), Fixed::Zero(), Fixed::Zero(), Fixed::Zero());
        if (pitch_rot != 0.0f)
            m_ov.RotateBy(fxd(m_ref_right.x), fxd(m_ref_right.y), fxd(m_ref_right.z), fxd(pitch_rot));
        if (m_yaw != 0.0f)
            m_ov.RotateBy(Fixed::Zero(), Fixed::One(), Fixed::Zero(), fxd(m_yaw));

        float fx2 = m_ref_fwd.x, fy2 = m_ref_fwd.y, fz2 = m_ref_fwd.z;
        rotateByBody(fx2, fy2, fz2);
        v.look_at = Point3D{ v.position.x + fx2 * dist,
                             v.position.y + fy2 * dist,
                             v.position.z + fz2 * dist };
        camera->SetView(v);

        // The frame's extent is what the mapping is stated against, and it can
        // change under us (a resize of the camera's plane), so it is
        // re-measured every look rather than sampled once at seeding.
        m_frame_w = cameraWidth(camera);
        m_frame_h = cameraHeight(camera);
    }

    /*
 * THE LENS NO LONGER FEEDS THE LOOK, and radiansPerPixel/radPerViewPixel are
 * gone with it. An absolute mapping is stated against the FRAME, not against
 * what the frame shows: the pointer's position over the box is the angle, and
 * how wide a cone that box represents is a separate question. Deriving the
 * rate from tan(fov/2) conflated the two, which is why changing SetLens used
 * to change how far a movement turned you.
 */

    static uint32_t cameraWidth(Camera_* c)
    {
        Drawable2D_* plane = cameraPlane(c);
        return plane ? plane->Bounds().w : 0u;
    }

    static uint32_t cameraHeight(Camera_* c)
    {
        Drawable2D_* plane = cameraPlane(c);
        return plane ? plane->Bounds().h : 0u;
    }

    /*
 * Fold an angle back onto the circle, into [-pi, pi).
 *
 * SUBTRACTING MULTIPLES RATHER THAN fmod-ing ONCE, because the input is an
 * accumulated angle plus one frame's worth of delta -- so it is already in
 * range or a single turn outside it, and a loop that almost never runs beats a
 * division. The bound on iterations is the caller's: no single frame's pending
 * yaw is more than a few turns.
 *
 * The range is half-open on purpose. Exactly -pi and exactly +pi are the same
 * direction, and letting both exist means a value that is arithmetically
 * bounded but still has two spellings -- which is the sort of thing that reads
 * as a flicker when something compares them.
 */
    static float wrapAngle(float a)
    {
        constexpr float TWO_PI = 6.28318530718f;
        constexpr float PI     = 3.14159265359f;
        while (a >= PI)  a -= TWO_PI;
        while (a < -PI)  a += TWO_PI;
        return a;
    }

    /*
 * Saturate pitch short of the pole. See applyLookTo's header for why this is a
 * clamp and yaw is a wrap -- up is not a circle you come back around.
 *
 * THE MARGIN IS FIVE DEGREES, not an epsilon, and the size of it is the whole
 * decision. What fails at the pole is not the arithmetic, it is the BASIS:
 * forward becomes parallel to world up, their cross product goes to zero, and
 * the camera has no right vector to build a view from. Approaching that, the
 * basis does not fail so much as become badly CONDITIONED -- the horizon's
 * direction is decided by an ever-smaller cross product, so it swings further
 * and further for the same tiny movement. The last couple of degrees are
 * visibly unstable well before anything actually breaks, which is why a limit
 * set just shy of the singularity does not feel like a limit at all, it feels
 * like the control coming apart at the top of its range.
 *
 * The previous limit was 87.4 degrees, and it was expressed as a rejection
 * test on the forward vector's y (|y| < 0.999) rather than as an angle -- so
 * what it actually bounded was hard to see, and it sat inside the unstable
 * band. Five degrees is a margin you can state, and one that leaves the sky
 * and the floor both comfortably in view.
 */
    // 85 degrees. sin(85 deg) = 0.9962, so the forward vector keeps a
    // horizontal component of ~0.087 -- small, but two orders of magnitude
    // clear of the zero that collapses the basis. At class scope because the
    // vertical axis's SPAN is stated in terms of it (applyLookTo): the frame's
    // height maps onto exactly this range, so the limit and the mapping cannot
    // drift apart.
    static constexpr float PITCH_LIMIT_RAD = 1.48353f;

    static float clampPitch(float p)
    {
        if (p >  PITCH_LIMIT_RAD) return  PITCH_LIMIT_RAD;
        if (p < -PITCH_LIMIT_RAD) return -PITCH_LIMIT_RAD;
        return p;
    }

    // (addPending/takePending are gone: an absolute look accumulates nothing,
    // so there is no pending angle to add onto or take away.)

    /*
 * Bring row 2's radius up to date over the whole subtree.
 *
 * Cover rather than Reduce, and that is the distinction the two calls exist
 * for: this node's POSITION is fixed by the script or by w/a/s/d, and reducing
 * it would drag the container around every time something inside it moved --
 * a scene root that follows its own contents is not a container. So the
 * position stays and only the reach is recomputed.
 *
 * PARENT AND CHILD GO THROUGH THE SAME CALL, which is the whole reason the
 * rows are on OrderVector rather than on an aggregate type: each box's own
 * radius is its bounding sphere, each container's is the reach over its
 * members' positions PLUS their radii, and the recursion bottoms out wherever
 * a radius is zero. A coarse level over a fine one is exact rather than a
 * bound over bounds that has quietly lost the guarantee.
 *
 * What this buys, today: world.Order() reports a reach that means something,
 * and OrderVector::GapTo between two scenes is a one-comparison proof that
 * nothing in either could have touched anything in the other.
 */
    void coverSubtree(const std::vector<Node>& nodes)
    {
        if (nodes.empty()) { m_ov.radius = Fixed::Zero(); return; }
        std::vector<OrderVector> parts;
        parts.reserve(nodes.size());
        for (const Node& n : nodes)
        {
            OrderVector p;
            p.x = fxd(n.pos.x); p.y = fxd(n.pos.y); p.z = fxd(n.pos.z);
            p.radius = fxd(std::sqrt(n.half.x * n.half.x + n.half.y * n.half.y + n.half.z * n.half.z));
            parts.push_back(p);
        }
        m_ov.Cover(parts.data(), parts.size());
    }

    // Reduce the wide bitset to the six bits the projection reads. Called on
    // the input thread only, once per key change -- not per tick, and not on
    // the reader's side, which is the whole point of publishing it.
    void publishMotionBits()
    {
        uint32_t bits = 0;
        if (Held('W')) bits |= MOVE_FWD;
        if (Held('S')) bits |= MOVE_BCK;
        if (Held('A')) bits |= MOVE_LFT;
        if (Held('D')) bits |= MOVE_RGT;
        if (Held('Q')) bits |= MOVE_UP;
        if (Held('E')) bits |= MOVE_DWN;
        m_motion.store(bits, std::memory_order_relaxed);
    }

    static uint8_t toByte(float f)
    {
        if (f <= 0.0f) return 0;
        if (f >= 1.0f) return 255;
        return static_cast<uint8_t>(f * 255.0f + 0.5f);
    }

    // Row 0 of the order vector IS this node's centre, in the PARENT's space.
    // Not a copy of it and not kept in step with it -- there is one position
    // here, and the motion integrator writes the same three floats the
    // projection reads (ontology/OrderVector.h).
    OrderVector m_ov;
    Point3D m_half{0.5f, 0.5f, 0.5f};
    float   m_color[4] = {0.8f, 0.8f, 0.85f, 1.0f};
    bool    m_visible  = true;
    float   m_speed    = 6.0f;    // terminal, scene units per second
    float   m_damping  = 8.0f;    // kinetic -> heat, per second
    float   m_mass     = 1.0f;

    ETCS::TBuffer<NUM_KEYS / 8> m_held;   // one bit per key in the spectrum
    std::atomic<uint32_t>       m_motion{0};   // the six bits that cross threads

    // The look. Atomics for the same reason the motion bits are: written by
    // the input edge, read by the projection, on different threads. The
    // ORIENTATION itself is not here -- it is row 3 of m_ov, where an angle
    // belongs; these are only the deltas waiting to be folded into it.
    // Where the pointer is, in the camera frame's own pixels. Written by the
    // input edge, read by the frame thread. Relaxed on both sides: the two
    // components are read one frame at a time and a mismatched pair would be
    // a sub-pixel disagreement in a value that is about to be turned into an
    // angle, which is not a hazard worth a fence.
    std::atomic<int32_t> m_ptr_x{0};
    std::atomic<int32_t> m_ptr_y{0};
    // Until the pointer has been seen once, the look holds whatever LookAt
    // set -- so a scene renders as authored rather than snapping to whatever
    // corner the cursor happens to be in.
    std::atomic<bool>  m_ptr_seen{false};
    std::atomic<bool>  m_look_dirty{false};
    bool               m_look_seeded = false;
    Point3D            m_ref_fwd{0.0f, 0.0f, 1.0f};   // what row 3 rotates FROM
    Point3D            m_ref_right{1.0f, 0.0f, 0.0f}; // and what pitch turns about

    // THE LOOK'S ACTUAL STATE. Row 3 is derived from these every time, not the
    // other way round -- see applyLookTo. Held here rather than read back out
    // of the quaternion because a bounded yaw and a clamped pitch are
    // questions a quaternion cannot answer without being taken apart.
    // Frame-thread only, like the rest of applyLookTo; the atomics above are
    // the input edge's side of the handoff.
    float              m_yaw   = 0.0f;   // wrapped to [-pi, pi)
    float              m_pitch = 0.0f;   // clamped short of the pole
    // What the rate falls back to before any camera has been looked through.
    // A starting value only: the first frame measures the real lens and
    // replaces it, so nothing in the model rests on these.
    static constexpr uint32_t NOMINAL_FRAME_W    = 1024u;
    static constexpr uint32_t NOMINAL_FRAME_H    = 768u;

    uint32_t           m_frame_w    = 0;
    uint32_t           m_frame_h    = 0;

    float              m_ground_fx  = 0.0f;   // last usable horizontal facing
    float              m_ground_fz  = 1.0f;
    /*
 * ONE view pixel of scene movement per pixel of pointer movement.
 *
 * The default is 1.0 because 1.0 is the only value in this unit that means
 * something on its own: the world tracks the cursor. Every other number is a
 * preference stated as a multiple of that, which is what makes this a knob
 * worth handing over -- 0.5 is "half as fast as my hand", and that is a
 * sentence, where "0.5 turns per pass" was a measurement of the wrong thing.
 *
 * For scale against what this replaces: the old rate, at the 60-degree lens
 * render_scene3d.etcs uses, worked out to 4.08 in these units. Measured
 * directly -- 40 pixels of pointer travel slid the image 167 pixels.
 */
/*
 * TWO full turns across the frame's width, not one.
 *
 * One turn is the tidier number and the worse control. It puts a half turn --
 * the commonest thing anybody asks a look for, turning to face behind them --
 * at the very edge of the frame, so the pointer spends its time at the borders.
 * Two turns puts a half turn at a QUARTER of the width from centre, which keeps
 * ordinary use in the middle of the frame with room either side.
 *
 * The axis is compressed rather than clipped: every direction is still
 * reachable, twice over, and the frame's own edges both land back at the
 * starting direction. Nothing is lost by it.
 *
 * PITCH IS COMPRESSED BY THE SAME FACTOR, so its stops arrive a quarter of the
 * way up and down from centre. That follows the same reasoning, and it is why
 * one knob scales both: a diagonal drag should not change meaning halfway
 * through. Decoupling them is a one-line change if the wasted vertical band
 * turns out to matter more than the uniformity.
 */
    float              m_sens_scale = 2.0f;
    // The seeded direction's elevation. Frame-thread only, written once at
    // seeding -- see applyLookTo's seeding block for what it is for.
    float              m_ref_elev   = 0.0f;

    std::chrono::steady_clock::time_point m_last_step{};
    bool                                  m_stepped = false;

    // The entropy ledger: when this node last interacted, how fast it sheds
    // heat, and what has left the model entirely through the root.
    std::chrono::steady_clock::time_point m_last_interaction{};
    bool                                  m_interacted  = false;
    float                                 m_emissivity  = 0.5f;
    float                                 m_emitted_out = 0.0f;
    uint64_t                              m_ticks       = 0;
    OrderVector                           m_last_emission{};

    std::vector<float>     m_depth;
    uint32_t               m_depth_w   = 0;
    uint32_t               m_depth_h   = 0;
    ETCS::RID              m_depth_cam = 0;
    uint64_t               m_projections = 0;
};

#endif
