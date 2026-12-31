#include "RenderProvider.h"

// Surface is HYBRID: its frame pump is a produce/consume pair, which is
// what lets a renderer run on its own thread while the window keeps the
// poll loop (scripts/render_frames.etcs, and RenderProvider.h's own comment
// on why the clock and the Vulkan work sit on the sides they do).
// Instance and ImageSurface stay BASIC -- neither has anything continuous
// to carry.
ETCS_MODULE_EXPORT_MAIN(RenderProvider, "Instance Device Surface ImageSurface PolygonDrawable2D CompositeDrawable2D Scene3D Camera3D TextLabel Mesh Material Menu Throbber")
ETCS_WEB_TAKES("kb=5600")

// The Vulkan instance/device/queue/command pool. Spawn one, Create it,
// hand its RID to every Surface.
ETCS_TAG_BLOCK_BASIC(Instance,
    Create, Delete)

// The device capability attachment: spawn one under a Camera and point it at
// an Instance, and that camera can project through the GPU. Presence is the
// capability (ontology/Device.h) -- there is always a CPU, so only the
// addition needs saying.
ETCS_TAG_BLOCK_BASIC(Device,
    Create, Delete)

// The window-bound presentable surface: spawn it as a Window's child.
// Clear/DrawRect/Blit accumulate in call order and are RETAINED until
// something composes a new frame; Present is the only call that touches the
// GPU queue, and ProduceFrames/ConsumeFrames is that same Present driven by
// a clock on another thread.
ETCS_TAG_BLOCK_HYBRID(Surface,
    (Create, SetTarget, ResizeTo, Clear, DrawRect, Blit, Compose, BeforeFrame, Present, Delete, RunDemo),
    (ProduceFrames, ConsumeFrames))

// An offscreen CPU-backed surface -- a layer. Same drawing verbs, no
// Present (it has nowhere to present to, see RenderProvider/Contracts.h), and
// its bytes are reachable as Pixels_ by anything holding its RID.
// HYBRID for ProducePixels: the producer end of a stream of its picture, which
// is how the picture leaves this provider.
ETCS_TAG_BLOCK_HYBRID(ImageSurface,
    (Create, Clear, DrawRect, Blit, Delete),
    (ProducePixels))

// The scene-graph leaf: an arbitrary polygon, nested in another polygon's
// space. Owns no pixels -- it draws through whatever Surface it is realised
// onto, so the same tree lands on the window or on a CPU layer unchanged.
// Draw is the whole subtree in one call, which is what a scene living in the
// entity tree buys over one living in a script.
ETCS_TAG_BLOCK_BASIC(PolygonDrawable2D,
    Create, AddPoint, ClearPoints, SetOval, SetFill, SetOrder, SetHidden, Draw, Clear, DrawRect, Blit, Delete)

// The merge point: a Drawable2D that owns pixels, so everything nested under
// it renders into its buffer and reaches the destination as one Blit. Drawing
// it when nothing beneath it changed costs that one blit and no subtree walk
// at all -- see CompositeDrawable2D.h on how Pixels_'s own dirty flag ends up
// serving both this and the device upload, in sequence.
// HYBRID for ConsumePixels: the consumer end of a stream of pixels and pictures,
// which is how what another provider holds arrives.
ETCS_TAG_BLOCK_HYBRID(CompositeDrawable2D,
    (Create, SetPosition, SetOrder, SetBackground, SetRetain, SetHidden, MoveTo, ResizeTo,
     SetSubject, Draw, Clear, DrawRect, Blit, Delete),
    (ConsumePixels))

// The 3D scene node: a box, self-similar with its children, which projects its
// whole subtree onto a canvas, as a camera sees it, against one depth buffer. HYBRID because of the
// input edge -- ConsumeInput is a stream consumer fed by a window's event
// producer, which is how w/a/s/d reaches the scene without this module knowing
// what a window is.
ETCS_TAG_BLOCK_HYBRID(Scene3D,
    (Create, SetPosition, Move, SetColor, SetOrder, SetSpeed, SetDamping, SetSensitivity,
     Impulse, Halt, Order, Look, SetEmissivity, SetVisible, DepthAt, Delete,
     Pose, SetMesh, SetMaterial, SetGlow, SetSmoke),
    (ConsumeInput, ConsumeLook))

// The shape a scene node is drawn with (Scene3D.SetMesh names one by RID).
ETCS_TAG_BLOCK_BASIC(Mesh,
    Create, Clear, Box, Sphere, Cylinder, Arrow, AddVertex, AddTriangle, AddBox,
    Bend, Warp, Parts, CopyBent, Delete)

// ...and its colour, by a RID likewise (Scene3D.SetMaterial).
ETCS_TAG_BLOCK_BASIC(Material, Create, SetColor, Delete)

// A panel of controls, drawn: a game's lobby.
ETCS_TAG_BLOCK_BASIC(Menu,
    Create, SetLine, SetLines, Focus, Hover, Point, SetPosition, MoveTo, SetOrder, SetHidden, Delete)

// "ETCS" in a ring of dots whose colour goes round: what is on screen while
// something is taking a while. SetHidden is its switch, and Watch hands the
// switch to a state flag on another entity (Throbber.h).
ETCS_TAG_BLOCK_BASIC(Throbber,
    Create, SetSize, SetStep, SetDots, SetColors, SetTextColor, SetText,
    SetPosition, SetOrder, SetHidden, Watch, CenterOn, SetPlate, Delete)

// The camera: a view that projects a scene onto a canvas. A compositor whose
// subject it is (SetSubject) is that canvas, and carries the UI as its children.
ETCS_TAG_BLOCK_BASIC(Camera3D,
    Create, SetBackground, LookAt, SetLens, SetScene, SetDeviceProjection,
    Draw, Delete)

// Text, as a Drawable2D that also claims Glyphs -- so a caption is a CHILD of
// whatever it labels and needs no drawing code at the call site. Its font is
// built in (TextLabel.h on why a font file would be four failure modes for a
// frame counter), and it draws through Surface_::DrawRect, so it lands on a
// compositor, a camera, an offscreen layer or the device surface identically.
ETCS_TAG_BLOCK_BASIC(TextLabel,
    Create, SetText, SetSize, SetPosition, MoveTo, SetOrder, SetColor, SetBackground,
    SetPadding, SetHidden, BindFps, Measure, Rasterize, Draw, Delete)
