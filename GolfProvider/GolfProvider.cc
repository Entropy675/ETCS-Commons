#include "GolfProvider.h"

// One type: the match (GolfMatch.h; its courses in GolfCourse.h, its powers in
// GolfPowers.h, the world it steps in GolfWorld.h, a match shared in
// GolfSession.h). What is drawn for it is RenderProvider's, reached by its verbs.
ETCS_MODULE_EXPORT_MAIN(GolfProvider, "GolfMatch")

// HYBRID for the edges: what entered the match out (Inputs) and a host's in
// (Follow), a seat out (Emit) and a guest's in (Take), the window's pointer and
// keys, and the picture's frames.
ETCS_TAG_BLOCK_HYBRID(GolfMatch,
    (Create, BindWorld, BindCamera, BindCard, BindArrow, BindGhost, AddBoardRow, SetPower, SetOrbit,
     AddBall, AddSlabNode, AddCupNode, AddTeeNode, AddSpotNode, AddPuffNode, AddPadNode, AddSpringNode,
     AddCourse, AddRandomCourse, AddHole, AddGreen, AddWall, AddSand, AddCup, AddTee, AddPad, AddSpring, AddSpot, Ready,
     Practice, Host, Join, Leave, TellHall, Configure, Reroll, StartRound, Abandon, Give,
     Press, Drag, Release, RightPress, RightRelease, Wheel, Key, Shoot, Use, Frame, Run,
     Status, Scores, Maps, Layout, Faults, Hash, Snapshot, Note, Here, Ball, Pull, Delete,
     BindMenu, MenuPress, Rename, Recolour, Livery, BakeCup, BakeSpot, SetTheme, RightDrag, Setting, Settings, ShowSettings),
    (Inputs, Follow, Emit, Take, ConsumePointer, ConsumeKeys))
