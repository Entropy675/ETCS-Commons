#ifndef LAYOUTPROVIDER_H__
#define LAYOUTPROVIDER_H__

#define ETCS_DLL_EXPORTS
#include "../../core_defs.h"
#include "../../ontology.h"
#include "Contract_LayoutProvider.h"

/*
 * LayoutProvider -- one tag, and deliberately one.
 *
 *   Layout    -- a layout solver [Lifecycle]. Holds a tree of boxes, solves
 *                it, and tells each node the answer through that node's own
 *                MoveTo and ResizeTo verbs. Implemented by `Clayout`, over
 *                vendored Clay -- the contract name says the role, not the
 *                ingredient (Contract_LayoutProvider.h).
 *
 * It arranges nodes it reaches by RID and asks by verb, so it has no
 * link-time relationship with the provider those nodes came from and could
 * arrange a second renderer's tree unchanged. That independence is the reason
 * it is a provider rather than a file inside RenderProvider, and the reason
 * the whole module can be handed to someone else intact.
 *
 * The script-facing surface is small on purpose: declare boxes, say how they
 * size, solve. Everything expressive about a layout is in WHICH boxes you
 * declare and how, not in the number of verbs.
 */

// ── Layout ───────────────────────────────────────────────────────────────
//
// A layout is DECLARED once and re-solved whenever the size changes, so these
// are setup verbs plus one trigger. Clayout.h has the reasoning on why it is
// not a node in the tree it arranges, and why it names no renderer.

DEFINE_WORK_FUNC_TYPED(Layout, Create, (uint32_t, w), (uint32_t, h))
{
    (void)ctx;
    if (!self.Create(w, h))
        ETCS_LOG("Layout::Create", "layout not created.");
}

/*
 * AddBox <node> <parent> <w_kind> <w_value> <h_kind> <h_value>
 *
 * kinds: 0 fit (with nothing in it, the node's own size), 1 grow, 2 fixed, 3 percent. Numbers rather than four verbs
 * that differ in one word, and a script says which it means in a comment
 * beside the call -- see scripts/paint_editor.etcs for the shape of that.
 *
 * parent 0 means "this is the root of the layout".
 */
DEFINE_WORK_FUNC_TYPED(Layout, AddBox,
    (ETCS::RID, node), (ETCS::RID, parent),
    (int32_t, w_kind), (float, w_value),
    (int32_t, h_kind), (float, h_value))
{
    (void)ctx;
    self.AddBox(node, parent,
                static_cast<Layout::Sizing>(w_kind), w_value,
                static_cast<Layout::Sizing>(h_kind), h_value);
}

// SetDirection <node> <0 row | 1 column>
DEFINE_WORK_FUNC_TYPED(Layout, SetDirection, (ETCS::RID, node), (int32_t, dir))
{
    (void)ctx;
    self.SetDirection(node, dir != 0);
}

DEFINE_WORK_FUNC_TYPED(Layout, SetPadding, (ETCS::RID, node), (float, px))
{
    (void)ctx;
    self.SetPadding(node, px);
}

DEFINE_WORK_FUNC_TYPED(Layout, SetGap, (ETCS::RID, node), (float, px))
{
    (void)ctx;
    self.SetGap(node, px);
}

/*
 * Anchor <node> <at> <by> <dx> <dy> -- the box takes no room in its parent and
 * sits with its own point <by> on its parent's point <at>, moved by (dx, dy).
 * The points: 0 left top, 1 left middle, 2 left bottom, 3 middle top, 4 the
 * middle, 5 middle bottom, 6 right top, 7 right middle, 8 right bottom. An <at>
 * under 0 puts it back in the flow. After its AddBox.
 */
DEFINE_WORK_FUNC_TYPED(Layout, Anchor, (ETCS::RID, node), (int32_t, at), (int32_t, by), (float, dx), (float, dy))
{
    (void)ctx;
    self.Anchor(node, at, by, dx, dy);
}

// Solve once, now -- for the first pass, and for a script that has just
// changed the declaration, or hidden or shown a node of it. FollowResize does
// this on every size change.
DEFINE_WORK_FUNC(Layout, Solve)
{
    (void)ctx; (void)data;
    self.Solve();
}

// ResizeTo <w> <h> -- the root is this size from now on: solve for it. For
// whoever hears of the size itself; FollowResize is for a layout that asks.
DEFINE_WORK_FUNC_TYPED(Layout, ResizeTo, (uint32_t, w), (uint32_t, h))
{
    (void)ctx;
    if (!self.ResizeTo(LayoutSize{ w, h }))
        ETCS_LOG("Layout::ResizeTo", "not solved: a dimension is zero, or there is no box.");
}

/*
 * FollowResize <rid> -- track a View's size and re-solve when it changes.
 *
 * The whole type in one line: `layout.FollowResize(@main)` and every box it
 * owns follows the window from then on, with the re-solve happening where the
 * size arrives rather than on a frame tick. Both ends name the other by RID
 * and resolve it at the moment of use, so deleting either mid-drag is fine.
 *
 * Woken, because a layout has no clock. Everything else that follows a size
 * is inside a frame loop and can ask; a solver sits outside every loop, so
 * it asks the source to call its PollResize once the size has settled
 * (Clayout::FollowResize). A drag is then one solve rather than one per event.
 */
DEFINE_WORK_FUNC_TYPED(Layout, FollowResize, (ETCS::RID, source))
{
    (void)ctx;
    if (self.FollowResize(source))
        ETCS_LOG("Layout::FollowResize", "now tracking RID:" << source << ".");
}

// PollResize -- has the followed View's size moved? If so, re-solve at it.
// What the followed source calls to wake this layout, and callable by hand.
DEFINE_WORK_FUNC(Layout, PollResize)
{
    (void)ctx; (void)data;
    self.PollResize();
}

DEFINE_WORK_FUNC(Layout, Report)
{
    (void)ctx; (void)data;
    self.Report();
}

DEFINE_WORK_FUNC(Layout, Delete)
{
    (void)ctx; (void)data;
    self.Delete();
}

#endif // LAYOUTPROVIDER_H__
