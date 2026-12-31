#include "KartProvider.h"

// One type: the battle (KartBattle.h; its weapons in KartArms.h, its maps and
// their ground in KartArena.h, its fire in KartFire.h, the world it steps in
// KartWorld.h, a battle shared in KartSession.h). What is drawn for it is
// RenderProvider's, reached by its verbs.
ETCS_MODULE_EXPORT_MAIN(KartProvider, "KartBattle")

// HYBRID for the edges: what entered the battle out (Inputs) and a host's in
// (Follow), a seat out (Emit) and a guest's in (Take), a shape's surface
// (TakeFacets) and what fills it (TakeSpheres), the window's pointer and keys, and the picture's frames.
ETCS_TAG_BLOCK_HYBRID(KartBattle,
    (Create, BindCamera, BindCard, AddKart, AddWall, AddRim, AddMap, AddRandomMap, AddVehicle, Tune, Vehicles, Ride, Part, AddPartShape, AddMaterial, LiveryKey, AddPaint, AddPart, AddShadow,
     Build, Accept, Reject, LockDriver, LockIn, Standing, LookOf, GarageRow, Garage, GaragePress, TuneOf, AddBlock, AddRamp, AddHill,
     AddPad, AddSpring, AddSpringOn, AddDeck, AddDeckAt, SetDeckThick, AddArc, AddPit, AddLava, AddShape, AddScenery, AddShapeNode, AddSpawn, AddPickup, AddPickupUp, AddBlockNode, AddSlabNode, AddWedgeNode,
     AddDomeNode, AddArcNode, AddSlickNode, AddSlickFlames, AddPickupNode, AddShotNode, AddBlastNode, AddSparkNode, AddFireMesh, AddBurstMesh, AddSmokeNode, AddFxNode, AddRingNode, AddBoardRow, AddGroundNode, AddMarkNode, AddPadNode,
     AddSpringNode, Ready, Practice, Host, Join, Leave, TellHall, Lobbies, Configure, Reroll, StartRound, Abandon, Give, Key,
     SetInvert, Look, Frame, Run, Status, Scores, Career, Careers, Maps, Layout, Faults, Kart, Drawn, Tyres, Eye, Hash, Snapshot, Note, Here, LastBurst, Slicks, Delete,
     BindMenu, MenuPress, Rename, Recolour, Livery, Setting, Settings, ShowSettings, MenuUp, Pedal, Wheel, PointerEvent),
    (Inputs, Follow, Emit, Take, TakeFacets, TakeSpheres, ConsumePointer, ConsumeKeys))
