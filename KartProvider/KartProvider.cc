#include "KartProvider.h"

// One type: the battle (KartBattle.h; its weapons in KartArms.h, its maps and
// their ground in KartArena.h). The karts and the arena are RenderProvider's
// Scene3D nodes and the bumps are the Causal family's; what is a battle here
// is the trace every runtime steps its world from, and what a key means.
ETCS_MODULE_EXPORT_MAIN(KartProvider, "KartBattle")

// HYBRID for the edges, as ChessGame's: the battle's trace out (Trace) and a
// host's in (Follow), a seat out (Emit) and a guest's in (Take), and the
// window's keys and pointer (ConsumeKeys, ConsumePointer).
ETCS_TAG_BLOCK_HYBRID(KartBattle,
    (Create, BindWorld, BindCamera, BindCard, BindFps, AddKart, AddWall, AddRim, AddMap, AddRandomMap, AddVehicle, Tune, VehicleLook, Vehicles, Ride, Part, AddPartShape, AddMaterial, LiveryKey, AddLookMesh, AddTrim,
     Build, Accept, Reject, LockDriver, LockIn, Standing, LookOf, BindGarage, GarageRow, GarageDone, BindBuilderStore, Wants, Garage, GaragePress, TuneOf, AddBlock, AddRamp, AddHill,
     AddPad, AddSpring, AddSpringOn, AddDeck, AddDeckAt, AddArc, AddPit, AddLava, AddShape, AddScenery, AddShapeNode, AddSpawn, AddPickup, AddPickupUp, AddBlockNode, AddSlabNode, AddWedgeNode,
     AddDomeNode, AddArcNode, AddSlickNode, AddSlickFlames, AddPickupNode, AddShotNode, AddBlastNode, AddSparkNode, AddFireMesh, AddFireTree, AddBurstMesh, AddSmokeNode, AddFxNode, AddRingNode, AddBoardRow, AddGroundNode, AddMarkNode, AddPadNode,
     AddSpringNode, Ready, Practice, Host, Join, Leave, Tick, Configure, Reroll, StartRound, Abandon, Give, Key,
     SetInvert, Look, Frame, Run, Status, Scores, Career, Careers, SetListing, Listing, Maps, Layout, Faults, Kart, Drawn, Tyres, Eye, Hash, Snapshot, Note, Here, LastBurst, Slicks, Delete,
     BindMenu, MenuPress, Rename, Recolour, Livery, Setting, Settings, ShowSettings, MenuUp, Driving, Pedal, Wheel, PointerEvent),
    (Trace, Follow, Emit, Take, ConsumeKeys, ConsumePointer))
