// The image codecs' one compiled copy -- see the include note in the header.
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#include "PaintProvider.h"

// Thin ontology layer on the existing Surface family. BASIC tags own no
// continuous pumps; PaintInput is HYBRID because ConsumeInput is the standing
// control-thread edge from Window::ProduceEvents (first detached script
// thread / OS event pump affinity).
ETCS_MODULE_EXPORT_MAIN(PaintProvider,
    "PaintDocument PaintLayer PaintTool PaintSurface PaintInput PaintPalette "
    "PaintRouter PaintLayerPanel PaintPagePanel PaintTextBar PaintColorWheel PaintRepeat PaintCanvasMenu PaintPages PaintFeed "
    "PaintShare PaintSeat")
ETCS_WEB_TAKES("kb=6100")

// SetKind is what makes one tool eight: radius/colour/hardness vary
// independently of it, and the kind is the shape of the whole gesture rather
// than which nib is loaded. See PaintToolKind.
ETCS_TAG_BLOCK_BASIC(PaintTool,
    SetRadius, SetColor, SetKind, SetMode, SetShape, SetTip, SetText, SetTextSize, SetTolerance,
    SetMotionCoalesceMs, SetAlphaPercent,
    BeginStroke, MoveStroke, EndStroke, CancelStroke, Delete)

// SetOrder is the layer's whole contribution to stacking -- the order is a
// relation on the leaf, not a container operation (see PaintLayer).
ETCS_TAG_BLOCK_BASIC(PaintLayer,
    Create, Clear, DrawPixel, DrawLine,
    SetOrder, SetName, SetVisible, ToggleVisible, SetOpacity, Report, Delete)

// The selection verbs are the document's because the selection is: one per
// document, shown by every surface onto it (PaintDocument's selection note).
// So are the file verbs: an import is a new layer of THIS stack and an export
// is its composite, and both take a path (PaintDocument::ImportImage). And the
// extent verbs: Resize re-states the page around every layer at once, and New
// is that plus a clear (PaintDocument::Resize). ImportCanvas is New sized to a
// file plus ImportImage (PaintDocument::ImportCanvas).
ETCS_TAG_BLOCK_BASIC(PaintDocument,
    Create, SetActiveLayer, ClearLayer, RenderToSurface, NewLayer,
    MoveLayerTo, RenameLayer, RemoveLayer, MergeLayer, IsolateLayer, ClearIsolate,
    AddTextBox, SetTextBoxText, SetTextBoxSize, StepTextBoxSize, SetTextBoxColor, RemoveTextBox,
    ShowTextBoxes, SelectTextBox,
    SelectRect, SelectEllipse, SelectColor, SelectPath, ClearSelection, MoveSelection,
    CopySelection, CutSelection, PasteSelection, DeleteSelection, Undo, Redo,
    ImportImage, ImportCanvas, ExportImage, ExportLayer, Resize, New,
    Report, Delete)

// The projection verbs sit beside Render because every one of them ends in a
// re-composite: pan and zoom are what Render draws WITH.
ETCS_TAG_BLOCK_BASIC(PaintSurface,
    Create, AttachDocument, SetTarget, Render,
    SetPan, PanBy, SetZoom, ZoomAt, ZoomBy, SetBackground,
    ZoomPercent, BindZoomLabel, ShowEdgeRuler, BindRulerFrame, Delete)

ETCS_TAG_BLOCK_HYBRID(PaintInput,
    (Create, BindDocument, BindTool, BindSurface, SetBrush,
     BindRoot, BindCanvas, BindPalette, BindPanel, BindPageList, SetHoldCapacity, BindPages,
     BindWheel, SetWheelPane,
     Pointer, Press, Release, Report, Delete),
    (ConsumeInput, ConsumePointer, ConsumeRouted, ConsumeRoutedPointer))

// A mapping from picked node to tool setting, and nothing else -- it owns no
// pixels, because the 2D tree it points into already does. See PaintPalette.
// EVERY Add*/Set* DEFINED ABOVE IS LISTED HERE, and the list is the whole
// contract: a DEFINE_WORK_FUNC that the block does not name still compiles, is
// still linked into the module, and is simply not reachable -- the executor
// answers "does not provide requested action" and carries on. A script calling
// it therefore FAILS SILENTLY, which is how AddRadiusDelta / AddCoalesceDelta /
// SetRadiusReadout / SetCoalesceReadout shipped: paint_toolbar.etcs drew the
// +/- nibs and the numbers beside them, ten calls were refused at boot, and the
// controls were dead while every other control on the same bar worked.
ETCS_TAG_BLOCK_BASIC(PaintPalette,
    BindTool, BindSurface, AddColor, AddSize, AddTool, AddZoom,
    AddRadiusDelta, AddAlphaDelta, SetRadiusReadout, SetAlphaReadout,
    BindWheel, AddWheelArrow, AddModeArrow, SetModeReadout, SetShapeReadout, SetTipReadout, SetHoldCapacity, AddHoverLabel,
    BindHint, AddHint,
    AddCall, AddPopup, OpenPopup, ClosePopup, BindRouter,
    SetColorOf, Report, Delete)

// The pages of this session -- see PaintPages.
ETCS_TAG_BLOCK_BASIC(PaintPages,
    Create, Save, Rename, Load, New, Next, Prev, List, Delete, Destroy)

// The held steppers, on the surface's frame time -- see PaintRepeat.
ETCS_TAG_BLOCK_BASIC(PaintRepeat,
    BindPalette, Frame, Delete)

// What Paint shows and the images it uses, sent down a stream -- see PaintFeed.
ETCS_TAG_BLOCK_HYBRID(PaintFeed,
    (Delete),
    (ProducePixels))

// A mapping from picked node to layer action, and nothing else -- it owns no
// pixels for the same reason PaintPalette owns none. See PaintLayerPanel.
ETCS_TAG_BLOCK_BASIC(PaintLayerPanel,
    Create, BindDocument, AddRow, RowNode, BindAdd, BindFold, BindGhost, BindTitle, BindWindow,
    SetHoverDim, SetEyeColors, SetIrisColors, SetRowColors,
    Scroll, Refresh, CommitRename,
    SelectRow, ToggleRow, RemoveRow, MoveRow, ArmRename, HoverRow,
    Report, Delete)

// The pages as rows of nodes, as PaintLayerPanel is the layers.
ETCS_TAG_BLOCK_BASIC(PaintPagePanel, Create, AddRow, BindPages, Scroll, Delete)

// What stands over the text box that is typed into.
ETCS_TAG_BLOCK_BASIC(PaintTextBar, Create, Delete)

// A region where POSITION means colour, rather than a node meaning one -- which
// is why it is not a PaintPalette entry. See PaintColorWheel.
ETCS_TAG_BLOCK_BASIC(PaintColorWheel,
    Create, BindTool, BindPalette, BindRouter, BindPane, SetValue,
    Open, OpenAt, SetTargetSlot, Close, Pick, Report, Delete)

// The settings menu's PENDING extent and anchor, and the two verbs that hand
// them to the document; and the import prompt, which is the same shape -- a
// pending path and the verbs that answer for it. Its controls are script
// nodes bound through PaintPalette::AddCall, which is why nothing here is a
// pick. See PaintCanvasMenu.
ETCS_TAG_BLOCK_BASIC(PaintCanvasMenu,
    Create, StepWidth, StepHeight, SetAnchor,
    BindWidthReadout, BindHeightReadout, BindAnchorCell, BindAnchorArrow,
    ApplyResize, ApplyNew, Save, Load,
    BindTool, BindPages,
    BindImportPrompt, OfferImport, ImportAsLayer, ImportAsCanvas, ImportCancel,
    Report, Delete)

// HYBRID for the same reason PaintInput is: its consume edges are the standing
// control-thread ends of the window's producers, not one-shot calls.
ETCS_TAG_BLOCK_HYBRID(PaintRouter,
    (Create, AddPane, RemovePane, SetPassBudget,
     Pointer, Press, Release, PressButton, ReleaseButton, Key, ReleaseKey,
     FollowResize, PollResize, Report, Delete),
    (ConsumePointer, ConsumeInput))

// One page for several runtimes: the verbs that begin and end it, and the two
// pairs of streams between a host's and a guest's -- see PaintShare.h.
ETCS_TAG_BLOCK_HYBRID(PaintShare,
    (Create, Host, Join, Begin, Leave, Here, Stands, Delete),
    (Inputs, Follow, Emit, Take))

// Somebody at that page. PaintShare makes it; no script does.
ETCS_TAG_BLOCK_BASIC(PaintSeat, Delete)
