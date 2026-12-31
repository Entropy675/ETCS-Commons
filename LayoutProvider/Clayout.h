#ifndef LAYOUTPROVIDER_CLAYOUT_H__
#define LAYOUTPROVIDER_CLAYOUT_H__

#include "../../core_defs.h"
#include "../../ontology.h"

/*
 * THE ONLY PLACE clay.h IS INCLUDED, and the only place it CAN be -- nothing
 * else in this module or any other reaches past this file. Clay computes
 * boxes; it does not draw, does not own a window, and has never heard of a
 * Drawable. See clay/VENDORED.md.
 *
 * ── THE INCLUDE IS SILENT, AND EVERYTHING BELOW IT IS NOT ─────────────────
 *
 * The list is long because it is the whole list. A build that prints warnings
 * is a build nobody reads warnings from, so the standard to hold is zero, and
 * the only way to have that AND -Wall -Wextra on our own code is to say
 * exactly which diagnostics a file we do not write is exempt from.
 *
 * Every one of these is a fine thing to write in C and a warning only because
 * a C++ compiler is reading it: unused debug locals behind Clay's own
 * CLAY_DEBUG paths, an unused parameter on a callback that keeps a uniform
 * signature, int/uint32 comparisons in loop bounds, compound literals that
 * leave trailing members zeroed. None is actionable here; all of them would be
 * actionable in Clayout's own code, which is why the pop is immediate.
 *
 * If an upgrade adds a new warning, the fix is another line HERE with a note,
 * never -w on the module.
 */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#define CLAY_IMPLEMENTATION
#include "clay/clay.h"
#pragma GCC diagnostic pop

#include <cstdlib>
#include <string>
#include <vector>

/*
 * ── Clayout ──────────────────────────────────────────────────────────────
 *
 * WHERE THE NUMBERS COME FROM.
 *
 * A node in a picture knows how to draw itself and where it sits relative to
 * its parent. What it could never work out is what those positions and sizes
 * SHOULD BE once the window stops matching the numbers a script typed in --
 * which is why a resize moved the root and left the toolbar hanging off the
 * bottom of it. That gap is layout, and layout is a solved problem we were
 * about to solve again badly.
 *
 * So this holds a tree of boxes, hands it to Clay, and tells each node the
 * answer through that node's own verbs: MoveTo <x> <y> and ResizeTo <w> <h>.
 * Nothing about drawing changes, nothing about the ontology changes, and the
 * 2D side gains grow/fixed/percent sizing, padding, gaps, alignment and
 * nesting without any of it being written here.
 *
 * IT NAMES NO RENDERER, WHICH IS WHY IT IS ITS OWN PROVIDER. A subject is an
 * RID, and what is asked of it is a verb by name on whatever tag it was
 * spawned as -- so it arranges RenderProvider's compositors, and would
 * arrange a second backend's, and depends on neither. A node with no MoveTo
 * (or no ResizeTo) is simply not moved (or not sized): which of the two it
 * answers is that node's own statement about itself.
 *
 * A CONTROLLER, NOT A NODE. It is not a Drawable and never appears in the
 * tree it arranges. The alternative -- a layout container that is also a node
 * -- forces every arrangement to become a nesting level in the DRAW tree,
 * which is a different tree with different reasons for its shape. Keeping them
 * apart means a script can lay out three siblings that are not siblings, or
 * rearrange without reparenting anything.
 *
 * IT FOLLOWS A VIEW, which is the whole point: `layout.FollowResize(@window)`
 * and every box it owns tracks the window from then on. The window's size is
 * its lens (ontology/View.h); the layout holds an Observe edge on it and
 * re-solves when it is woken (PollResize), which is where the size arrives
 * rather than on a frame tick.
 *
 * Sizes are declared per axis, and the four kinds are Clay's:
 *
 *     fixed <n>     exactly n pixels
 *     grow          share what is left over with the other growers
 *     fit           as small as the contents allow; with no box inside, the
 *                   size its own View states (a label's text)
 *     percent <f>   a fraction of the parent
 *
 * A box is in its parent's flow, or anchored to one of the parent's nine
 * points and out of the flow (Anchor). A hidden node's box takes no room.
 */
struct LayoutSize
{
    uint32_t width;
    uint32_t height;
};

class Clayout : public LifecycleBase<Clayout>
{
public:
    WIRE_TYPE_IDENTITY(Clayout);

    Clayout() = default;

    ~Clayout()
    {
        // The arena is ours and Clay holds no other resource, so this is the
        // whole of teardown. Freed rather than leaked because a script can
        // build and drop layouts as freely as any other entity. Clay reads its
        // current context as it starts the next one, so it lets go of this one.
        if (m_context && Clay_GetCurrentContext() == m_context) Clay_SetCurrentContext(nullptr);
        if (m_memory) { std::free(m_memory); m_memory = nullptr; }
    }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "LayoutProvider:Layout", this }(); }

    /*
 * The root box, and the arena Clay solves in.
 *
 * Clay sizes its own memory from a maximum element count, so this is the one
 * number that has to be decided up front. The default ceiling is generous for
 * a UI assembled by hand from scripts and the allocation is one block.
 */
    bool Create(uint32_t w, uint32_t h)
    {
        if (w == 0 || h == 0)
        {
            ETCS_LOG("Clayout", "Create with a zero dimension (" << w << "x" << h << ").");
            return false;
        }
        if (!m_memory)
        {
            const uint32_t need = Clay_MinMemorySize();
            m_memory = std::malloc(need);
            if (!m_memory)
            {
                ETCS_LOG("Clayout", "could not allocate " << need << " bytes for Clay.");
                return false;
            }
            Clay_Arena arena = Clay_CreateArenaWithCapacityAndMemory(need, m_memory);
            m_context = Clay_Initialize(arena,
                                        Clay_Dimensions{ static_cast<float>(w), static_cast<float>(h) },
                                        Clay_ErrorHandler{ &Clayout::onClayError, this });
        }
        m_size = LayoutSize{ w, h };
        this->Establish();
        return true;
    }

    // ── declaring the tree ───────────────────────────────────────────────
    //
    // Parent-relative like everything else here: a box names its parent by
    // RID, and the root is the box whose parent is 0. Declared once by a
    // script; re-solved as often as the size changes.

    enum class Sizing : uint8_t { Fit = 0, Grow = 1, Fixed = 2, Percent = 3 };

    void AddBox(ETCS::RID node, ETCS::RID parent,
                Sizing w_kind, float w_value,
                Sizing h_kind, float h_value)
    {
        if (node == 0) return;
        Box* b = find(node);   // declared again: the same box, elsewhere or another size
        if (!b) { m_boxes.emplace_back(); b = &m_boxes.back(); }
        b->node = node; b->parent = parent;
        b->w_kind = w_kind; b->w_value = w_value;
        b->h_kind = h_kind; b->h_value = h_value;
    }

    // Out of its parent's flow, the box's own point `by` on its parent's point
    // `at`, moved by (dx, dy). The points are Clay's nine, 0 to 8 (Layout.Anchor
    // names them); `at` under 0 puts it back in the flow.
    void Anchor(ETCS::RID node, int at, int by, float dx, float dy)
    {
        Box* b = find(node);
        if (!b || at > 8 || by < 0 || by > 8) return;
        b->at = at < 0 ? -1 : at; b->by = by;
        b->dx = dx; b->dy = dy;
    }

    // 0 = left to right, 1 = top to bottom. Only meaningful for a box with
    // children; a leaf's direction is nobody's business.
    void SetDirection(ETCS::RID node, int dir)
    { if (Box* b = find(node)) b->dir = dir ? 1 : 0; }

    void SetPadding(ETCS::RID node, float px)
    { if (Box* b = find(node)) b->padding = px < 0.0f ? 0.0f : px; }

    void SetGap(ETCS::RID node, float px)
    { if (Box* b = find(node)) b->gap = px < 0.0f ? 0.0f : px; }

    /*
 * BECOME THIS SIZE, AND MOVE EVERYTHING ACCORDINGLY.
 *
 * A resize turns into a re-solve with nothing in between. This is the piece
 * the tree was missing: the root could track the window, and its children
 * could not track the root.
 */
    bool ResizeTo(LayoutSize size)
    {
        if (size.width == 0 || size.height == 0) return false;
        m_size = size;
        return Solve();
    }

    LayoutSize GetSize() const { return m_size; }

    /*
 * TRACK `source`: when its size moves, re-solve at that size.
 *
 * The source is read as the ontology states it -- a View, whose lens says how
 * big its image is -- so it can be a window or anything else that has one.
 * The edge is an Observe on it and carries no payload: whoever wakes this,
 * whenever, PollResize reads the size as it is then.
 *
 * A layout has no loop of its own, so nobody would ever ask on its behalf.
 * It asks the source to wake it once the size has settled (the source's
 * WakeOnResize verb, which calls this one's PollResize). A source with no
 * such verb is still followed, and re-solved whenever something calls
 * PollResize.
 */
    bool FollowResize(ETCS::RID source)
    {
        ETCS::Entity* src = anywhere(source);
        ETCS::LifetimeHold hold(src);
        if (!src || !hold || !src->getInterfacePointer(ETCS::Buffer("View")))
        {
            ETCS_LOG("Clayout", "RID:" << source << " is not a live View -- nothing to follow.");
            return false;
        }
        if (ETCS::IWireObservable* o = etcs_observable_of(src)) o->Observe(getRID());
        m_source = source;

        if (hasVerb(src, "WakeOnResize"))
        {
            ETCS::Buffer me;
            me << getRID();
            callVerb(src, "WakeOnResize", me);
        }
        else
            ETCS_LOG("Clayout", "RID:" << source << " has no WakeOnResize verb -- this layout "
                     "re-solves only when something calls its PollResize.");

        // A new observer starts dirty, so this is the first solve at the
        // source's size.
        hold.release();
        PollResize();
        return true;
    }

    // Has my source's size moved, and if so become that size. True when it
    // re-solved. The size is compared as well as the bit: the bit is the
    // source's whole value surface, and a window that was only dragged marks
    // too.
    bool PollResize()
    {
        if (!m_source) return false;
        LayoutSize want{0, 0};
        {
            ETCS::Entity* src = anywhere(m_source);
            ETCS::LifetimeHold hold(src);
            void* view = (src && hold) ? src->getInterfacePointer(ETCS::Buffer("View")) : nullptr;
            if (!view) { m_source = 0; return false; }   // source gone: stop asking
            ETCS::IWireObservable* o = etcs_observable_of(src);
            if (o && !o->TakeObserved(getRID())) return false;
            const ViewLens& lens = static_cast<View_*>(view)->Lens();
            want = LayoutSize{ lens.width, lens.height };
        }
        if (want.width == m_size.width && want.height == m_size.height) return false;
        return ResizeTo(want);
    }

    /*
 * Run one pass and write the answers back.
 *
 * Two walks, and the order matters: Clay is told the whole tree first,
 * because a grow box's size is a function of its siblings, and only then is
 * anything moved. Writing back as we went would resize a node whose own
 * children had not been solved yet.
 *
 * MoveTo before ResizeTo, so a node never exists at the new size in the
 * old place -- a compositor that recomposed between the two would blit a
 * correctly-sized box to the wrong coordinates, which reads as a flicker
 * nobody can reproduce.
 */
    bool Solve()
    {
        if (!m_context || m_boxes.empty()) return false;

        Clay_SetCurrentContext(m_context);
        Clay_SetLayoutDimensions(Clay_Dimensions{ static_cast<float>(m_size.width),
                                                  static_cast<float>(m_size.height) });
        Clay_BeginLayout();
        for (Box& b : m_boxes) b.placed = false;
        for (Box& b : m_boxes)
            if (b.parent == 0) declare(b);
        Clay_EndLayout(0.0f);

        size_t moved = 0;
        for (const Box& b : m_boxes)
        {
            // Clay still answers for a box that an earlier pass had and this one left out.
            if (!b.placed) continue;
            Clay_ElementData data = Clay_GetElementData(idFor(b.node));
            if (!data.found) continue;

            // Clay answers in the ROOT's space; a node is stated in its
            // parent's. The difference is the parent's own origin, which the
            // same pass just computed -- so the conversion is a subtraction
            // rather than another walk.
            float ox = 0.0f, oy = 0.0f;
            if (b.parent != 0)
            {
                Clay_ElementData p = Clay_GetElementData(idFor(b.parent));
                if (p.found) { ox = p.boundingBox.x; oy = p.boundingBox.y; }
            }

            // Told through the node's own verbs. Held across both so the
            // node cannot be freed between being moved and being sized.
            ETCS::Entity* node = anywhere(b.node);
            ETCS::LifetimeHold hold(node);
            if (!node || !hold) continue;

            const bool moves = hasVerb(node, "MoveTo");
            const bool sizes = hasVerb(node, "ResizeTo");
            if (!moves && !sizes) continue;

            if (moves)
            {
                ETCS::Buffer at;
                at << static_cast<int32_t>(data.boundingBox.x - ox)
                   << static_cast<int32_t>(data.boundingBox.y - oy);
                callVerb(node, "MoveTo", at);
            }
            if (sizes)
            {
                ETCS::Buffer size;
                size << static_cast<uint32_t>(data.boundingBox.width)
                     << static_cast<uint32_t>(data.boundingBox.height);
                callVerb(node, "ResizeTo", size);
            }
            ++moved;
        }

        ETCS_LOG("Clayout", "solved " << m_size.width << "x" << m_size.height
                 << " over " << m_boxes.size() << " box(es), placed " << moved << ".");
        return moved > 0;
    }

    void Report() const
    {
        ETCS_LOG("Clayout", m_size.width << "x" << m_size.height << ", "
                 << m_boxes.size() << " box(es):");
        for (const Box& b : m_boxes)
            ETCS_LOG("Clayout", "  RID:" << b.node << " parent:" << b.parent
                     << "  w=" << kindName(b.w_kind) << "/" << b.w_value
                     << "  h=" << kindName(b.h_kind) << "/" << b.h_value
                     << "  dir=" << (b.dir ? "column" : "row")
                     << (b.at < 0 ? std::string() : "  anchor=" + std::to_string(b.at) + "/" + std::to_string(b.by)));
    }

private:
    struct Box
    {
        ETCS::RID node    = 0;
        ETCS::RID parent  = 0;
        Sizing    w_kind  = Sizing::Fit;  float w_value = 0.0f;
        Sizing    h_kind  = Sizing::Fit;  float h_value = 0.0f;
        int       dir     = 1;
        float     padding = 0.0f;
        float     gap     = 0.0f;
        int       at      = -1;       // Anchor: the parent's point, -1 in the flow
        int       by      = 0;        // ...and the box's own
        float     dx      = 0.0f, dy = 0.0f;
        bool      placed  = false;    // in the pass under way: shown, and so is what it is in
    };

    Box* find(ETCS::RID node)
    {
        for (Box& b : m_boxes) if (b.node == node) return &b;
        return nullptr;
    }

    // ── another provider's node: found by RID, asked by verb ─────────────
    //
    // The loader's view, because a subject is usually another provider's.
    static ETCS::Entity* anywhere(ETCS::RID rid)
    {
        if (rid == 0) return nullptr;
        return ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), rid);
    }

    // "<SourceTag>.<verb>": the verb on whatever tag the node was spawned as.
    static ETCS::Buffer verbOf(ETCS::Entity* target, const char* verb)
    {
        ETCS::Buffer name;
        name.write(target->getSourceTag().c_str());
        name.write(".");
        name.write(verb);
        return name;
    }

    static bool hasVerb(ETCS::Entity* target, const char* verb)
    {
        const ETCS::Buffer want = verbOf(target, verb);
        std::vector<ETCS::Buffer> actions;
        target->getAllActions(actions);
        for (const ETCS::Buffer& a : actions) if (a == want) return true;
        return false;
    }

    static void callVerb(ETCS::Entity* target, const char* verb, ETCS::Buffer& io)
    {
        target->call(verbOf(target, verb), io);
    }

    // A Drawable's own flag, read as the ontology states it.
    static bool hidden(ETCS::RID rid)
    {
        ETCS::Entity* node = anywhere(rid);
        ETCS::LifetimeHold hold(node);
        void* d = (node && hold) ? node->getInterfacePointer(ETCS::Buffer("Drawable")) : nullptr;
        return d && static_cast<Drawable_*>(d)->Hidden();
    }

    // How big a node says it is: its View's lens, as a followed window's is.
    static LayoutSize ownSize(ETCS::RID rid)
    {
        ETCS::Entity* node = anywhere(rid);
        ETCS::LifetimeHold hold(node);
        void* view = (node && hold) ? node->getInterfacePointer(ETCS::Buffer("View")) : nullptr;
        if (!view) return LayoutSize{ 0, 0 };
        const ViewLens& lens = static_cast<View_*>(view)->Lens();
        return LayoutSize{ lens.width, lens.height };
    }

    static const char* kindName(Sizing s)
    {
        switch (s)
        {
            case Sizing::Fit:     return "fit";
            case Sizing::Grow:    return "grow";
            case Sizing::Fixed:   return "fixed";
            case Sizing::Percent: return "percent";
        }
        return "?";
    }

    // The RID IS the id. Clay keys elements on a uint32 hash and never needs
    // the string back, so a truncated RID serves directly -- no name to invent,
    // no table to keep in step with the entities.
    static Clay_ElementId idFor(ETCS::RID rid)
    {
        Clay_ElementId id{};
        id.id = static_cast<uint32_t>(rid ^ (rid >> 32));
        return id;
    }

    static Clay_SizingAxis axis(Sizing kind, float value)
    {
        Clay_SizingAxis a{};
        switch (kind)
        {
            case Sizing::Fixed:
                a.type = CLAY__SIZING_TYPE_FIXED;
                a.size.minMax = Clay_SizingMinMax{ value, value };
                break;
            case Sizing::Percent:
                a.type = CLAY__SIZING_TYPE_PERCENT;
                a.size.percent = value;
                break;
            case Sizing::Fit:
                a.type = CLAY__SIZING_TYPE_FIT;
                break;
            case Sizing::Grow:
            default:
                a.type = CLAY__SIZING_TYPE_GROW;
                break;
        }
        return a;
    }

    /*
 * Built by hand rather than through the CLAY({...}) macro, which is the one
 * part of Clay that needs C++20 (clay/VENDORED.md). Open, configure, recurse,
 * close -- exactly what the macro expands to, minus the designated
 * initializers.
 *
 * A HIDDEN NODE IS LEFT OUT, with everything in it, so two that take turns at
 * one row each have the whole of it. Whoever shows or hides one solves again.
 */
    void declare(Box& b)
    {
        if (hidden(b.node)) return;
        b.placed = true;

        Clay_ElementDeclaration decl{};
        decl.layout.sizing.width   = axis(b.w_kind, b.w_value);
        decl.layout.sizing.height  = axis(b.h_kind, b.h_value);
        if (b.w_kind == Sizing::Fit || b.h_kind == Sizing::Fit)
        {
            bool empty = true;
            for (const Box& child : m_boxes) if (child.parent == b.node) { empty = false; break; }
            if (empty)
            {
                const LayoutSize own = ownSize(b.node);
                if (b.w_kind == Sizing::Fit) decl.layout.sizing.width  = axis(Sizing::Fixed, static_cast<float>(own.width));
                if (b.h_kind == Sizing::Fit) decl.layout.sizing.height = axis(Sizing::Fixed, static_cast<float>(own.height));
            }
        }
        if (b.at >= 0)
        {
            decl.floating.attachTo     = CLAY_ATTACH_TO_PARENT;
            decl.floating.attachPoints = Clay_FloatingAttachPoints{ static_cast<Clay_FloatingAttachPointType>(b.by),
                                                                    static_cast<Clay_FloatingAttachPointType>(b.at) };
            decl.floating.offset       = Clay_Vector2{ b.dx, b.dy };
        }
        decl.layout.layoutDirection = b.dir ? CLAY_TOP_TO_BOTTOM : CLAY_LEFT_TO_RIGHT;
        decl.layout.childGap        = static_cast<uint16_t>(b.gap);
        const uint16_t p = static_cast<uint16_t>(b.padding);
        decl.layout.padding = Clay_Padding{ p, p, p, p };

        Clay__OpenElementWithId(idFor(b.node));
        Clay__ConfigureOpenElement(decl);
        for (Box& child : m_boxes)
            if (child.parent == b.node) declare(child);
        Clay__CloseElement();
    }

    static void onClayError(Clay_ErrorData e)
    {
        ETCS_LOG("Clayout", "clay: " << std::string(e.errorText.chars,
                                                       static_cast<size_t>(e.errorText.length)));
    }

    void*         m_memory  = nullptr;
    Clay_Context* m_context = nullptr;
    std::vector<Box> m_boxes;
    LayoutSize    m_size{0, 0};
    ETCS::RID     m_source = 0;   // the View this layout follows, if any
};

#endif
