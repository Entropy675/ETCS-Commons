#ifndef POLYGONDRAWABLE2D_H__
#define POLYGONDRAWABLE2D_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include "Contracts.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// ---------------------------------------------------------------------------
// PolygonDrawable2D — the first concrete leaf of the Drawable lineage.
//
// An arbitrary 2D polygon: give it corner points and it is a shape. A
// triangle, a quad, a star, the screen-sized rectangle at the root of a scene
// -- all the same type, differing only in how many points they were handed.
// The root is not special (RenderProvider/Contracts.h says why); it is the polygon
// nobody nested inside anything else.
//
// TWO HALVES OF ONE CONTRACT, and this class exists to make both structural
// rather than conventional:
//
//   DOWNWARD -- drawing a parent draws its children. DrawIntoConcrete fills
//               its own shape and then calls drawChildren(), which is the
//               family's own ordered walk. There is no separate "render the
//               scene" pass and no list of things to remember to draw: a
//               subtree is reachable exactly when its root is drawn.
//
//   UPWARD   -- a child's coordinates mean something only relative to its
//               parent. Points come in in the PARENT's space, Bounds() is
//               stated there, and the position on the destination surface is
//               derived by composing origins up the chain at draw time
//               (parentAbsoluteOrigin below). Nothing stores an absolute
//               position, so moving a node moves its whole subtree with
//               nothing to invalidate and no second copy of the answer.
//
// IT OWNS NO PIXELS. A polygon is not a buffer, it is a region of its
// parent's space plus a rule for which points of that region it occupies. So
// it draws THROUGH the destination surface, using only the three verbs every
// Surface already owes -- Clear, DrawRect, Blit -- which is what lets the
// same scene realise onto a window's swapchain, an offscreen CPU layer, or
// anything a future provider registers under "Surface", with no branch here
// for which one it got.
//
// FILLED BY SPANS. Scanline even-odd fill, one DrawRect per span. That is the
// honest generic implementation given the primitives available, and it is
// deliberately not a fast one: a 400px-tall polygon emits ~400 draws per
// frame. A device-side leaf would tessellate and hand the GPU a triangle fan
// instead, and would still be the same family answering the same calls --
// which is the point of the primitives being where they are.
// ---------------------------------------------------------------------------
class PolygonDrawable2D : public Drawable2DBase<PolygonDrawable2D>,
                          public LifecycleBase<PolygonDrawable2D>
{
public:
    WIRE_TYPE_IDENTITY(PolygonDrawable2D);

    // --- Orderable_ (required by Surface, which Drawable refines) ---
    //
    // Declared here and nowhere else: the other five comparisons are derived
    // from it (ontology/OrderableBase.h), and this is also what orders this
    // polygon among its siblings in the parent's typed-children list.
    int32_t m_order = 0;
    bool operator<(const PolygonDrawable2D& o) const { return m_order < o.m_order; }

    // The cross-type ordering, for a parent whose children are of several
    // concrete types -- see Drawable.h's note on why that is a scalar
    // question and the pairwise operator above is not.
    int32_t Order() const override { return m_order; }

    PolygonDrawable2D()  = default;
    ~PolygonDrawable2D() = default;

    // ── geometry ─────────────────────────────────────────────────────────
    //
    // Points are in the PARENT's coordinate space, which is the upward half
    // of the contract stated plainly: you say where the corners are ON the
    // thing that contains this one, and the polygon's own space falls out of
    // that as the bounding box of what you gave it. One source of truth --
    // there is no second, normalised copy of the points to drift.
    struct Vertex { int32_t x; int32_t y; };

    bool Create()
    {
        this->Establish();
        return true;
    }

    // The points are the geometry, so each change restates where this node
    // stands and how big it is on the View (Drawable2DBase::stateGeometry).
    void AddPoint(int32_t x, int32_t y) { m_oval = false; m_points.push_back(Vertex{x, y}); stateGeometry(); markCompositorsDirty(); }
    void ClearPoints()                  { m_oval = false; m_points.clear(); m_ops.clear(); stateGeometry(); markCompositorsDirty(); }

    /*
 * AN OVAL, INSCRIBED IN THE BOX (x, y, w, h) of the parent's space, and FILLED
 * SMOOTH: pixels the edge crosses are drawn at the fraction of them it covers.
 *
 * A curve through integer corners cannot be smooth however many of them there
 * are -- the span fill decides each pixel in or out, so the edge is a staircase
 * and a small shape (an eye, a dot) is mostly staircase. Coverage needs the
 * true curve rather than a polygon standing in for it, which is why this is a
 * verb and not a point list.
 *
 * The points are still set, to a polygon close to the curve, so every question
 * that is not "what colour is this pixel" -- Bounds, the pick, the clip of a
 * retained rect -- keeps its one implementation. AddPoint or ClearPoints ends
 * the oval and the node is a polygon again.
 */
    void SetOval(int32_t x, int32_t y, uint32_t w, uint32_t h)
    {
        m_points.clear();
        m_oval = (w > 0 && h > 0);
        m_ox = x; m_oy = y; m_ow = w; m_oh = h;
        if (m_oval)
        {
            constexpr int SIDES = 32;   // a multiple of 4, so the extremes are vertices and Bounds is the box
            const double cx = x + w * 0.5, cy = y + h * 0.5, rx = w * 0.5, ry = h * 0.5;
            for (int i = 0; i < SIDES; ++i)
            {
                const double t = 6.283185307179586 * i / SIDES;
                m_points.push_back(Vertex{ static_cast<int32_t>(std::lround(cx + rx * std::cos(t))),
                                           static_cast<int32_t>(std::lround(cy + ry * std::sin(t))) });
            }
        }
        stateGeometry();
        markCompositorsDirty();
    }
    void SetFill(float r, float g, float b, float a)
    { m_fill = {r, g, b, a}; m_filled = true; markCompositorsDirty(); }
    void SetOrder(int32_t z)            { m_order = z; Reorder(); markCompositorsDirty(); }

    // ── Drawable2D_ dispatch ─────────────────────────────────────────────

    // The bounding box, in the parent's space. Degenerate (zero-sized) until
    // there are at least two distinct points, which is the honest answer for
    // a polygon that has not been given a shape yet.
    Rect2D BoundsConcrete() override
    {
        if (m_points.empty()) return Rect2D{0, 0, 0, 0};
        int32_t minx = m_points[0].x, maxx = m_points[0].x;
        int32_t miny = m_points[0].y, maxy = m_points[0].y;
        for (const Vertex& v : m_points)
        {
            minx = std::min(minx, v.x); maxx = std::max(maxx, v.x);
            miny = std::min(miny, v.y); maxy = std::max(maxy, v.y);
        }
        return Rect2D{ minx, miny,
                       static_cast<uint32_t>(maxx - minx),
                       static_cast<uint32_t>(maxy - miny) };
    }

    // Even-odd point-in-polygon. Local coordinates in, so the inherited
    // ToLocal/ToParent (which translate by Bounds()'s origin) compose with
    // this correctly and a caller never has to know which space it is in.
    //
    // This is the ONLY thing separating a triangle from the screen-sized
    // rectangle at the root of the scene, which is the claim the family
    // makes and this is where it is either true or it is not.
    bool ContainsLocalConcrete(int32_t lx, int32_t ly) override
    {
        if (m_points.size() < 3) return false;
        const Rect2D b = BoundsConcrete();
        const double px = static_cast<double>(lx + b.x) + 0.5;
        const double py = static_cast<double>(ly + b.y) + 0.5;

        bool inside = false;
        const size_t n = m_points.size();
        for (size_t i = 0, j = n - 1; i < n; j = i++)
        {
            const double xi = m_points[i].x, yi = m_points[i].y;
            const double xj = m_points[j].x, yj = m_points[j].y;
            if (((yi > py) != (yj > py))
             && (px < (xj - xi) * (py - yi) / (yj - yi) + xi))
                inside = !inside;
        }
        return inside;
    }

    // ── Surface_ dispatch: drawing INTO this polygon's own space ─────────
    //
    // A polygon has no pixels, so these RETAIN rather than rasterise, and
    // DrawIntoConcrete replays them clipped to the shape. Same retained model
    // VulkanSurface uses, for the same reason: the thread that decides what
    // to draw is not the thread that draws it.

    void ClearConcrete(float r, float g, float b, float a) override
    {
        m_fill   = {r, g, b, a};
        m_filled = true;
        m_ops.clear();          // Clear is a new composition, as everywhere else
        markCompositorsDirty();
    }

    void DrawRectConcrete(int32_t x, int32_t y, uint32_t w, uint32_t h,
                          float r, float g, float b, float a) override
    {
        m_ops.push_back(Op{Op::Kind::Rect, x, y, w, h, r, g, b, a, 0, 1.0f});
        markCompositorsDirty();
    }

    // Placed in this polygon's space and clipped to its BOUNDING BOX, not to
    // its shape -- Surface_::Blit takes one rectangle and there is no way to
    // express a span-clipped blit through it. Said out loud rather than left
    // for someone to discover: a blit into a triangle fills the triangle's
    // box. Clipping it properly needs either a Clippable stage on the
    // destination or a masked blit primitive, and inventing either one
    // silently here would be worse than the limitation.
    void BlitConcrete(Surface_* source, int32_t x, int32_t y,
                      uint32_t w, uint32_t h, float opacity) override
    {
        if (!source) return;
        m_ops.push_back(Op{Op::Kind::Blit, x, y, w, h, 0, 0, 0, 0,
                           source->getRID(), opacity});
        markCompositorsDirty();
    }

    // ── Drawable_ dispatch: realise onto a destination ───────────────────
    //
    // Fill, then the retained local ops, then the children -- which is the
    // downward half of the contract, and the reason a scene needs no render
    // list: drawing the root reaches everything nested under it, in Order().
    void DrawIntoConcrete(Surface_* dst) override
    {
        if (!dst) return;
        const Point2D base = parentAbsoluteOrigin();
        const Rect2D  b    = BoundsConcrete();

        if (m_filled && m_oval)
            fillOval(dst, base, m_fill);
        else if (m_filled && m_points.size() >= 3)
            fillShape(dst, base, m_fill);

        for (const Op& op : m_ops)
        {
            if (op.kind == Op::Kind::Rect)
            {
                // Local -> parent -> absolute, then clipped to the shape one
                // row at a time so a rect drawn "on" a triangle stays on it.
                clipRowsToShape(dst, base,
                                op.x + b.x, op.y + b.y, op.w, op.h,
                                {op.r, op.g, op.b, op.a});
            }
            else
            {
                // Resolved through the family aggregate, not through any
                // module-local table: the blit source may live in a provider
                // this one has never heard of. Resolved at REPLAY, not at the
                // Blit call, so a source deleted between the two is simply
                // skipped instead of dereferenced.
                Surface_* src = render_resolve<Surface_>(op.source);
                if (!src) continue;
                dst->Blit(src,
                          base.x + b.x + op.x, base.y + b.y + op.y,
                          op.w, op.h, op.opacity);
            }
        }

        drawChildren(dst);
    }

    // ── Resizable_ dispatch ──────────────────────────────────────────────
    WindowSize GetSizeConcrete() override
    {
        const Rect2D b = BoundsConcrete();
        return WindowSize{ b.w, b.h };
    }

    // ── Lifecycle_ dispatch ──────────────────────────────────────────────
    bool DeleteConcrete() override
    {
        std::string conjugate_key = getSourceModule().toString() + ":" + getSourceTag().toString();
        ETCS_LOG("PolygonDrawable2D", "firing self-DestroyEvent for RID:" << getRID());
        return ETCS::DestroyEvent{conjugate_key.c_str(), this}();
    }

private:
    struct Colour { float r, g, b, a; };
    struct Op
    {
        enum class Kind { Rect, Blit } kind;
        int32_t  x, y;
        uint32_t w, h;
        float    r, g, b, a;
        ETCS::RID source;
        float    opacity;
    };

    std::vector<Vertex> m_points;
    std::vector<Op>     m_ops;
    Colour              m_fill{1.0f, 1.0f, 1.0f, 1.0f};
    bool                m_filled = false;
    // The oval's box, in the parent's space -- see SetOval.
    bool                m_oval = false;
    int32_t             m_ox = 0, m_oy = 0;
    uint32_t            m_ow = 0, m_oh = 0;

    /*
 * Where this polygon's PARENT sits on the destination, composed from every
 * Drawable2D ancestor's own origin. This is the upward half of the contract
 * doing its work: no node stores an absolute position, so a node moving
 * moves its subtree, and a subtree grafted onto a different parent lands
 * wherever that parent is with nothing rewritten.
 *
 * Stops at the first ancestor that is not a Drawable2D -- a Window, an
 * Instance, whatever else an entity may be nested under. That boundary is
 * exactly "the outermost drawable", which is the node whose coordinates are
 * the destination's own.
 *
 * AND AT THE FIRST ANCESTOR THAT IS A RASTER, without adding its origin. A
 * node with a raster of its own is a COORDINATE ORIGIN: its children state
 * their points in its space, and that raster IS that space, so the offset
 * between them is zero. Whatever that node is nested inside is its own
 * problem, resolved once, when it is blitted (CompositeDrawable2D). Without
 * this rule a composited subtree would be drawn at its screen position
 * inside a buffer that starts at its own top-left, which is the same picture
 * translated by however deep the tree happened to be.
 *
 * ASKED AS Raster, NOT Pixels, which is the point of that family existing
 * (RenderProvider/Contracts.h). "Is this node an origin" is a question about whether
 * it HAS a raster, not about whose memory the raster sits in -- and while
 * every raster in this system was CPU-backed the two had the same answer. A
 * device-resident ancestor is just as much an origin, and was walked
 * straight past.
 *
 * Walked per draw rather than cached. It is O(depth) on a chain that is
 * three or four deep in practice, and a cached transform is a second copy
 * of the answer -- the thing this whole arrangement exists to not have.
 */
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

    // Every pixel-owning ancestor cached this node, so every one of them is
    // stale (RenderProvider/Contracts.h). From the PARENT up: this leaf owns no pixels
    // of its own, so there is nothing here to mark. Note it does NOT stop at
    // the first, unlike the coordinate walk above -- coordinates are relative
    // to the nearest origin, staleness propagates to every cache.
    void markCompositorsDirty() { etcs_mark_observed(getParent()); }

    // Even-odd scanline crossings for one row, in PARENT space, sorted.
    void rowSpans(int32_t y, std::vector<int32_t>& xs) const
    {
        xs.clear();
        const size_t n = m_points.size();
        if (n < 3) return;
        const double py = static_cast<double>(y) + 0.5;
        for (size_t i = 0, j = n - 1; i < n; j = i++)
        {
            const double xi = m_points[i].x, yi = m_points[i].y;
            const double xj = m_points[j].x, yj = m_points[j].y;
            if ((yi > py) != (yj > py))
                xs.push_back(static_cast<int32_t>(
                    std::lround((xj - xi) * (py - yi) / (yj - yi) + xi)));
        }
        std::sort(xs.begin(), xs.end());
    }

    void fillShape(Surface_* dst, Point2D base, Colour c)
    {
        const Rect2D b = BoundsConcrete();
        std::vector<int32_t> xs;
        for (int32_t y = b.y; y < b.y + static_cast<int32_t>(b.h); ++y)
        {
            rowSpans(y, xs);
            for (size_t k = 0; k + 1 < xs.size(); k += 2)
            {
                const int32_t x0 = xs[k], x1 = xs[k + 1];
                if (x1 <= x0) continue;
                dst->DrawRect(base.x + x0, base.y + y,
                              static_cast<uint32_t>(x1 - x0), 1,
                              c.r, c.g, c.b, c.a);
            }
        }
    }

    /*
 * The oval by coverage. Each row splits into what the curve leaves wholly
 * inside -- one DrawRect -- and the pixels either side of it that the curve
 * crosses, each drawn at the colour's alpha times the share of it inside,
 * measured on a 4x4 grid. The destination blends source-over, so a partly
 * covered pixel is the right mix of the fill and whatever is under it: a
 * smooth edge on any background.
 */
    void fillOval(Surface_* dst, Point2D base, Colour c)
    {
        const double cx = m_ox + m_ow * 0.5, cy = m_oy + m_oh * 0.5;
        const double rx = m_ow * 0.5, ry = m_oh * 0.5;
        auto inside = [&](double px, double py)
        {
            const double dx = (px - cx) / rx, dy = (py - cy) / ry;
            return dx * dx + dy * dy <= 1.0;
        };
        auto coverage = [&](int32_t px, int32_t py)
        {
            int n = 0;
            for (int j = 0; j < 4; ++j)
                for (int i = 0; i < 4; ++i)
                    n += inside(px + (i + 0.5) / 4.0, py + (j + 0.5) / 4.0) ? 1 : 0;
            return n / 16.0f;
        };
        const int32_t x_end = m_ox + static_cast<int32_t>(m_ow);
        for (int32_t py = m_oy; py < m_oy + static_cast<int32_t>(m_oh); ++py)
        {
            int32_t run = -1;   // start of the current fully covered run
            bool    in_run = false;
            for (int32_t px = m_ox; px <= x_end; ++px)
            {
                const float k = (px < x_end) ? coverage(px, py) : 0.0f;
                if (k >= 1.0f) { if (!in_run) { run = px; in_run = true; } continue; }
                if (in_run)
                {
                    dst->DrawRect(base.x + run, base.y + py, static_cast<uint32_t>(px - run), 1,
                                  c.r, c.g, c.b, c.a);
                    in_run = false;
                }
                if (k > 0.0f)
                    dst->DrawRect(base.x + px, base.y + py, 1, 1, c.r, c.g, c.b, c.a * k);
            }
        }
    }

    // One retained rect, intersected row by row with the polygon's spans, so
    // what lands on the destination is the part of the rect that is actually
    // inside the shape. Same traversal as fillShape; a rect on a triangle is
    // a triangle-shaped rect.
    void clipRowsToShape(Surface_* dst, Point2D base,
                         int32_t rx, int32_t ry, uint32_t rw, uint32_t rh,
                         Colour c)
    {
        std::vector<int32_t> xs;
        const int32_t y_end = ry + static_cast<int32_t>(rh);
        const int32_t x_end = rx + static_cast<int32_t>(rw);
        for (int32_t y = ry; y < y_end; ++y)
        {
            rowSpans(y, xs);
            for (size_t k = 0; k + 1 < xs.size(); k += 2)
            {
                const int32_t x0 = std::max(xs[k], rx);
                const int32_t x1 = std::min(xs[k + 1], x_end);
                if (x1 <= x0) continue;
                dst->DrawRect(base.x + x0, base.y + y,
                              static_cast<uint32_t>(x1 - x0), 1,
                              c.r, c.g, c.b, c.a);
            }
        }
    }
};

#endif
