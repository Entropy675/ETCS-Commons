#ifndef KARTPROVIDER_H__
#define KARTPROVIDER_H__

#define ETCS_DLL_EXPORTS
// A host's battle keeps an Inputs open for every guest, and each holds a worker
// (core/ETCS_API.h, HOW MANY WORKERS A POOL HAS): seven guests, and four spare.
#define DEFAULT_THREAD_POOL_THREADS 11
#include "../../core_defs.h"
#include "../../ontology.h"
#include "Contract_KartProvider.h"

// ── KartBattle ───────────────────────────────────────────────────────────────
// The world, the camera on it and the card on the camera are RenderProvider
// nodes; the arena's walls, maps and pool are Scene3D nodes the course made and
// handed over. See KartBattle.h for what enters it and what a key does.

DEFINE_WORK_FUNC(KartBattle, Create)                                 { (void)ctx; (void)data; self.Create(); }
DEFINE_WORK_FUNC_TYPED(KartBattle, BindCamera, (ETCS::RID, rid))    { (void)ctx; self.BindCamera(rid); }
DEFINE_WORK_FUNC_TYPED(KartBattle, BindCard,   (ETCS::RID, rid))    { (void)ctx; self.BindCard(rid); }
// BindMenu <menu> -- the lobby, drawn: a RenderProvider::Menu over the eye.
DEFINE_WORK_FUNC_TYPED(KartBattle, BindMenu,   (ETCS::RID, rid))    { (void)ctx; self.BindMenu(rid); }
// AddKart <body> <fr> <fl> <rr> <rl> <bar back> <bar fill> -- a kart of the
// pool, its four wheels (the right ones first, as the picture shows them)
// and its HP bar.
DEFINE_WORK_FUNC_TYPED(KartBattle, AddKart, (ETCS::RID, body), (ETCS::RID, fr), (ETCS::RID, fl), (ETCS::RID, rr),
                       (ETCS::RID, rl), (ETCS::RID, bar_back), (ETCS::RID, bar_fill))
{
    (void)ctx;
    self.AddKart(body, fr, fl, rr, rl, bar_back, bar_fill);
}
// The arena: a wall of every map, and a crag of the rim (the eye keeps out of it); a map by name (or one made from a seed each
// time it is chosen), then what is on it -- blocks, ramps, hills, spawns and
// power-up spots (KartArena.h); the pools the map in play is drawn with; the
// rows of the menu and the board.
// AddWall / AddRim <node> <x> <y> <z> <w> <h> <d> -- its middle and its size.
DEFINE_WORK_FUNC_TYPED(KartBattle, AddWall, (ETCS::RID, part), (float, x), (float, y), (float, z), (float, w), (float, h), (float, d))
{ (void)ctx; self.AddWall(part, x, y, z, w, h, d); }
DEFINE_WORK_FUNC_TYPED(KartBattle, AddRim, (ETCS::RID, part), (float, x), (float, y), (float, z), (float, w), (float, h), (float, d))
{ (void)ctx; self.AddRim(part, x, y, z, w, h, d); }
DEFINE_WORK_FUNC_TYPED(KartBattle, AddMap, (std::string, name))          { (void)ctx; self.AddMap(name); }
DEFINE_WORK_FUNC_TYPED(KartBattle, AddRandomMap, (std::string, name))    { (void)ctx; self.AddRandomMap(name); }
// The vehicles a driver picks from in the lobby, after the kart: AddVehicle
// <name>, then Tune <what> <values> of it (KartBattle::Tune lists the numbers;
// kart_vehicle_*.etcs). Each "ok" or
// "refused"; a refused AddVehicle refuses what follows it until the next.
DEFINE_WORK_FUNC(KartBattle, AddVehicle)
{
    (void)ctx;
    std::string name;
    data >> name;
    const bool ok = self.AddVehicle(name);
    data.reset(); data.writeString(ok ? "ok" : "refused");
}
DEFINE_WORK_FUNC(KartBattle, Tune)
{
    (void)ctx;
    const bool ok = self.Tune(data.toString());
    data.reset(); data.writeString(ok ? "ok" : "refused");
}
// Part "<shape> <material> <x y z> <hx hy hz> <r g b a> <qw qx qy qz>" -- a part of
// the latest vehicle's look, as the modeller states one (decimals; "-" no material).
DEFINE_WORK_FUNC(KartBattle, Part)
{
    (void)ctx;
    const bool ok = self.Part(data.toString());
    data.reset(); data.writeString(ok ? "ok" : "refused");
}
// What a look is made of (kart_looks.etcs): AddPartShape <name> <mesh> <fill>,
// AddMaterial <name> <density>, LiveryKey <r> <g> <b>, AddPaint <body|0> <material>
// (a kart's team colour, or one more for the others); the nodes a kart's parts are
// drawn as, AddPart <body> <node>; and its shadow, a node and its mesh:
// AddShadow <body> <node> <mesh>.
DEFINE_WORK_FUNC(KartBattle, AddPartShape)
{
    (void)ctx;
    std::string name, fill;
    ETCS::RID mesh = 0;
    data >> name >> mesh >> fill;
    const bool ok = self.AddPartShape(name, mesh, fill);
    data.reset(); data.writeString(ok ? "ok" : "refused");
}
DEFINE_WORK_FUNC(KartBattle, AddMaterial)
{
    (void)ctx;
    std::string name, density;
    data >> name >> density;
    const bool ok = self.AddMaterial(name, density);
    data.reset(); data.writeString(ok ? "ok" : "refused");
}
DEFINE_WORK_FUNC_TYPED(KartBattle, LiveryKey, (float, r), (float, g), (float, b)) { (void)ctx; self.LiveryKey(r, g, b); }
DEFINE_WORK_FUNC_TYPED(KartBattle, AddPaint, (ETCS::RID, body), (ETCS::RID, material)) { (void)ctx; self.AddPaint(body, material); }
DEFINE_WORK_FUNC_TYPED(KartBattle, AddPart, (ETCS::RID, body), (ETCS::RID, node)) { (void)ctx; self.AddPart(body, node); }
DEFINE_WORK_FUNC(KartBattle, AddShadow)
{
    (void)ctx;
    ETCS::RID body = 0, node = 0, mesh = 0;
    data >> body >> node >> mesh;
    self.AddShadow(body, node, mesh);
}
// Build <file> -- this runtime's build, its text in the file (a line's is
// longer than an argument): a `build` input. "ok" or "refused".
DEFINE_WORK_FUNC(KartBattle, Build)
{
    (void)ctx;
    const bool ok = self.BuildFile(data.toString());
    data.reset(); data.writeString(ok ? "ok" : "refused");
}
// The host's: Accept <driver>, Reject <driver>, LockDriver <driver> <0|1>.
DEFINE_WORK_FUNC(KartBattle, Reject)
{
    (void)ctx;
    const bool ok = self.Reject(data.toString());
    data.reset(); data.writeString(ok ? "ok" : "refused");
}
DEFINE_WORK_FUNC(KartBattle, LockDriver)
{
    (void)ctx;
    const bool ok = self.LockDriver(data.toString());
    data.reset(); data.writeString(ok ? "ok" : "refused");
}
DEFINE_WORK_FUNC(KartBattle, Accept)
{
    (void)ctx;
    const bool ok = self.Accept(data.toString());
    data.reset(); data.writeString(ok ? "ok" : "refused");
}
// LockIn <0|1> -- this runtime's seat locked in for the round: an `in` line. "ok" or "refused".
DEFINE_WORK_FUNC(KartBattle, LockIn)
{
    (void)ctx;
    const std::string on = data.toString();
    const bool ok = (on == "0" || on == "1") && self.LockIn(on == "1" ? 1 : 0);
    data.reset(); data.writeString(ok ? "ok" : "refused");
}
// Standing <driver> -- "<locked in> <build accepted> <kept to the arena's>", or "-".
DEFINE_WORK_FUNC(KartBattle, Standing) { (void)ctx; const std::string q = data.toString(); data.reset(); data.writeString(self.Standing(q).c_str()); }
// LookOf <name> -- an arena vehicle's, a build's or a draft's: "<parts> <weight> <colours> <driver|-> <body>", or "-".
DEFINE_WORK_FUNC(KartBattle, LookOf) { (void)ctx; std::string name; data >> name; data.reset(); data.writeString(self.LookOf(name).c_str()); }
// The vehicles, one a line, the kart first.
DEFINE_WORK_FUNC(KartBattle, Vehicles)  { (void)ctx; data.reset(); data.writeString(self.Vehicles().c_str()); }
// Ride <vehicle> -- this runtime's, in the lobby: a `ride` input. "ok" or "refused".
// A row of the garage's page (kart_garage.etcs): GarageRow <label> <what>
// <index> <step> <least> <most>.
DEFINE_WORK_FUNC_TYPED(KartBattle, GarageRow, (std::string, label), (std::string, what), (uint32_t, index),
                       (std::string, step), (std::string, least), (std::string, most))
{ (void)ctx; self.GarageRow(label, what, index, step, least, most); }
// Garage -- "<in garage 0|1> <draft|->".
DEFINE_WORK_FUNC(KartBattle, Garage) { (void)ctx; data.reset(); data.writeString(self.Garage().c_str()); }
// GaragePress <item> [prev|next] -- the garage's page, pressed by name. "ok" or "refused".
DEFINE_WORK_FUNC(KartBattle, GaragePress)
{
    (void)ctx;
    const bool ok = self.GaragePress(data.toString());
    data.reset(); data.writeString(ok ? "ok" : "refused");
}
// TuneOf <vehicle> <what> -- its numbers for that `tune`, or "-".
DEFINE_WORK_FUNC(KartBattle, TuneOf) { (void)ctx; const std::string q = data.toString(); data.reset(); data.writeString(self.TuneOf(q).c_str()); }
DEFINE_WORK_FUNC(KartBattle, Ride)
{
    (void)ctx;
    std::string name;
    data >> name;
    const bool ok = self.Ride(name);
    data.reset(); data.writeString(ok ? "ok" : "refused");
}
// AddBlock <x> <z> <width> <depth> <height> <yaw degrees>
DEFINE_WORK_FUNC_TYPED(KartBattle, AddBlock, (float, x), (float, z), (float, w), (float, d), (float, h), (float, yaw))
{
    (void)ctx;
    self.AddBlock(x, z, w, d, h, yaw);
}
// AddRamp <x> <z> <yaw degrees> <width> <up> <flat> <down> <height>
DEFINE_WORK_FUNC_TYPED(KartBattle, AddRamp, (float, x), (float, z), (float, yaw), (float, width), (float, up),
                       (float, flat), (float, down), (float, height))
{
    (void)ctx;
    self.AddRamp(x, z, yaw, width, up, flat, down, height);
}
// AddHill <x> <z> <radius> <height>
DEFINE_WORK_FUNC_TYPED(KartBattle, AddHill, (float, x), (float, z), (float, radius), (float, height))
{
    (void)ctx;
    self.AddHill(x, z, radius, height);
}
// AddPad <x> <z> <yaw> -- a pad on the level ground, pushing karts over it
// the way it points (a ramp's yaw).
DEFINE_WORK_FUNC_TYPED(KartBattle, AddPad, (float, x), (float, z), (float, yaw)) { (void)ctx; self.AddPad(x, z, yaw); }
// AddSpring <x> <z> -- a round pad that throws a kart up.
DEFINE_WORK_FUNC_TYPED(KartBattle, AddSpring, (float, x), (float, z))     { (void)ctx; self.AddSpring(x, z); }
// AddSpringOn <x> <z> <height> -- a spring on the deck whose top is that high over the spot.
DEFINE_WORK_FUNC_TYPED(KartBattle, AddSpringOn, (float, x), (float, z), (float, height)) { (void)ctx; self.AddSpringOn(x, z, height); }
// AddDeck <x> <z> <width> <depth> <height> -- a level plane in the air: on
// it from above, under it from below, through it going up.
DEFINE_WORK_FUNC_TYPED(KartBattle, AddDeck, (float, x), (float, z), (float, width), (float, depth), (float, height))
{
    (void)ctx;
    self.AddDeck(x, z, width, depth, height);
}
// SetDeckThick <thickness> -- the deck added last, this thick [0.75 as made, to 16]: drawn and solid so.
DEFINE_WORK_FUNC_TYPED(KartBattle, SetDeckThick, (float, t)) { (void)ctx; self.SetDeckThick(t); }
// AddDeckAt <x> <z> <yaw> <width> <depth> <height> -- a deck turned to yaw:
// `width` across that way, `depth` along it.
DEFINE_WORK_FUNC_TYPED(KartBattle, AddDeckAt, (float, x), (float, z), (float, yaw), (float, width), (float, depth), (float, height))
{
    (void)ctx;
    self.AddDeckAt(x, z, yaw, width, depth, height);
}
// AddArc <x> <z> <radius> <from> <turn> <width> <up> <flat> <down> <height> --
// a ramp bent round (x, z), from bearing `from` along a circle of `radius`,
// clockwise seen from above for `turn` 1, the other way for -1 (KartArena).
DEFINE_WORK_FUNC_TYPED(KartBattle, AddArc, (float, x), (float, z), (float, radius), (float, from), (float, turn), (float, width),
                       (float, up), (float, flat), (float, down), (float, height))
{
    (void)ctx;
    self.AddArc(x, z, radius, from, turn, width, up, flat, down, height);
}
// AddPit <x> <z> <width> <depth> <deep> -- a floor sunk `deep` below the
// arena's; a ramp put in it rises from that floor.
DEFINE_WORK_FUNC_TYPED(KartBattle, AddPit, (float, x), (float, z), (float, width), (float, depth), (float, deep))
{
    (void)ctx;
    self.AddPit(x, z, width, depth, deep);
}
// AddShape <x> <z> <yaw> [<drop>] -- a shape on the map being described, its
// facets next on a stream (`shape.Facets() -> battle.TakeFacets()`): a pyramid, a
// heap, a shell (GeometryProvider's). Where it is solid the ground is there, and
// the room under an overhang is room to drive (KartArena's Shape); sunk <drop>
// into its floor (0 if not said; under 0 raises it, onto a deck). AddScenery, the
// same drawn only, outside the walls. Answers "ok" or "refused: <why>".
static inline void kart_add_shape(KartBattle& self, ETCS::Buffer& data, bool scenery)
{
    float x = 0, z = 0, yaw = 0;
    data >> x >> z >> yaw;
    std::string rest = data.restAsString();
    while (!rest.empty() && (rest.front() == ' ' || rest.front() == ',')) rest.erase(0, 1);
    const std::string why = self.AddShape(x, z, yaw, scenery, rest.empty() ? 0.0f : std::strtof(rest.c_str(), nullptr));
    if (!why.empty()) ETCS_LOG("KartBattle", (scenery ? "AddScenery" : "AddShape") << " refused: " << why);
    data.reset();
    data.writeString(why.empty() ? "ok" : ("refused: " + why).c_str());
}
DEFINE_WORK_FUNC(KartBattle, AddShape)   { (void)ctx; kart_add_shape(self, data, false); }
DEFINE_WORK_FUNC(KartBattle, AddScenery) { (void)ctx; kart_add_shape(self, data, true); }
// shape.Facets() -> battle.TakeFacets() -- the surface of the shape added last.
DEFINE_STREAM_FUNC_CONSUME(KartBattle, TakeFacets, ShapeFacet)
{
    (void)data;
    std::vector<ShapeFacet> facets;
    ETCS::Buffer slot;
    while (!kart_told(ctx) && facets.size() <= KartArena::MaxFacets() && stream.readRaw(slot))
    {
        ShapeFacet f{};
        slot.readRaw(&f, sizeof f);
        facets.push_back(f);
    }
    const std::string why = self.TakeFacets(facets);
    if (!why.empty()) ETCS_LOG("KartBattle", "TakeFacets refused: " << why);
}
// shell.Spheres() -> battle.TakeSpheres() -- the balls that fill it, next: what a kart meets of its sides.
DEFINE_STREAM_FUNC_CONSUME(KartBattle, TakeSpheres, ShapeBall)
{
    (void)data;
    std::vector<ShapeBall> balls;
    ETCS::Buffer slot;
    while (!kart_told(ctx) && balls.size() <= KartArena::MaxBalls() && stream.readRaw(slot))
    {
        ShapeBall b{};
        if (!slot.readRaw(&b, sizeof b)) break;
        balls.push_back(b);
    }
    const std::string why = self.TakeSpheres(balls);
    if (!why.empty()) ETCS_LOG("KartBattle", "TakeSpheres refused: " << why);
}
// AddLava <x> <z> <width> <depth> <deep> -- a pit of lava: a kart that comes
// down on its floor is out. What stands in it as high as it is deep (a ramp
// all level top) is an island, or a causeway.
DEFINE_WORK_FUNC_TYPED(KartBattle, AddLava, (float, x), (float, z), (float, width), (float, depth), (float, deep))
{
    (void)ctx;
    self.AddLava(x, z, width, depth, deep);
}
DEFINE_WORK_FUNC_TYPED(KartBattle, AddSpawn, (float, x), (float, z))      { (void)ctx; self.AddSpawn(x, z); }
DEFINE_WORK_FUNC_TYPED(KartBattle, AddPickup, (float, x), (float, z))     { (void)ctx; self.AddPickup(x, z); }
// AddPickupUp <x> <z> -- a box on top of the deck over the spot (AddPickup's is on the ground under it).
DEFINE_WORK_FUNC_TYPED(KartBattle, AddPickupUp, (float, x), (float, z))   { (void)ctx; self.AddPickupUp(x, z); }
DEFINE_WORK_FUNC_TYPED(KartBattle, AddBlockNode, (ETCS::RID, node))      { (void)ctx; self.AddBlockNode(node); }
DEFINE_WORK_FUNC_TYPED(KartBattle, AddSlabNode, (ETCS::RID, node))       { (void)ctx; self.AddSlabNode(node); }
DEFINE_WORK_FUNC_TYPED(KartBattle, AddWedgeNode, (ETCS::RID, node))      { (void)ctx; self.AddWedgeNode(node); }
DEFINE_WORK_FUNC_TYPED(KartBattle, AddDomeNode, (ETCS::RID, node))       { (void)ctx; self.AddDomeNode(node); }
DEFINE_WORK_FUNC_TYPED(KartBattle, AddArcNode, (ETCS::RID, node), (ETCS::RID, mesh))   { (void)ctx; self.AddArcNode(node, mesh); }
DEFINE_WORK_FUNC_TYPED(KartBattle, AddSlickNode, (ETCS::RID, node), (ETCS::RID, mesh)) { (void)ctx; self.AddSlickNode(node, mesh); }
// AddSlickFlames <blue> <blue mesh> <orange> <orange mesh> -- the last slick node's flames: drawn only.
DEFINE_WORK_FUNC_TYPED(KartBattle, AddSlickFlames, (ETCS::RID, blue), (ETCS::RID, blue_mesh), (ETCS::RID, orange), (ETCS::RID, orange_mesh)) { (void)ctx; self.AddSlickFlames(blue, blue_mesh, orange, orange_mesh); }
DEFINE_WORK_FUNC_TYPED(KartBattle, AddShapeNode, (ETCS::RID, node), (ETCS::RID, mesh)) { (void)ctx; self.AddShapeNode(node, mesh); }
DEFINE_WORK_FUNC_TYPED(KartBattle, AddPickupNode, (ETCS::RID, node))     { (void)ctx; self.AddPickupNode(node); }
DEFINE_WORK_FUNC_TYPED(KartBattle, AddShotNode, (ETCS::RID, node))       { (void)ctx; self.AddShotNode(node); }
DEFINE_WORK_FUNC_TYPED(KartBattle, AddBlastNode, (ETCS::RID, node))      { (void)ctx; self.AddBlastNode(node); }
// AddSparkNode <node> -- a shell of a burst's fire: glowing, given its tree's (bent) mesh and turned as the tree is by the battle.
DEFINE_WORK_FUNC_TYPED(KartBattle, AddSparkNode, (ETCS::RID, node))      { (void)ctx; self.AddSparkNode(node); }
// AddFireMesh <mesh> -- the next of the fire's meshes, empty: the battle bakes a part of one of its trees into it.
DEFINE_WORK_FUNC_TYPED(KartBattle, AddFireMesh, (ETCS::RID, mesh))       { (void)ctx; self.AddFireMesh(mesh); }
// AddBurstMesh <mesh> -- the next of a burst's shells' own meshes, empty: its tree, bent to the ground round it, is copied in.
DEFINE_WORK_FUNC_TYPED(KartBattle, AddBurstMesh, (ETCS::RID, mesh))      { (void)ctx; self.AddBurstMesh(mesh); }
// AddSmokeNode <node> -- a puff of the bursts' smoke: see-through, swelled, raised and thinned by the battle.
DEFINE_WORK_FUNC_TYPED(KartBattle, AddSmokeNode, (ETCS::RID, node))      { (void)ctx; self.AddSmokeNode(node); }
// AddFxNode <node> -- one of the weapons' effects: a ball, a wisp of a homing rocket's smoke or a slick of oil as the battle dresses it.
DEFINE_WORK_FUNC_TYPED(KartBattle, AddFxNode, (ETCS::RID, node))         { (void)ctx; self.AddFxNode(node); }
// AddRingNode <node> <mesh> -- a shockwave's ring: the node, and its (empty) mesh, which the battle bakes the ring into.
DEFINE_WORK_FUNC_TYPED(KartBattle, AddRingNode, (ETCS::RID, node), (ETCS::RID, mesh)) { (void)ctx; self.AddRingNode(node, mesh); }
DEFINE_WORK_FUNC_TYPED(KartBattle, AddBoardRow, (ETCS::RID, label))      { (void)ctx; self.AddBoardRow(label); }
// AddPadNode <plate> <arrow> <arrow> <arrow> -- a pad of the pool: its plate
// and the three arrows that run along it (kart_pad.etcs).
DEFINE_WORK_FUNC_TYPED(KartBattle, AddPadNode, (ETCS::RID, plate), (ETCS::RID, a), (ETCS::RID, b), (ETCS::RID, c))
{
    (void)ctx;
    self.AddPadNode(plate, a, b, c);
}
// AddSpringNode <plate> <arrow> <arrow> <arrow> <arrow> -- a spring of the
// pool: its round plate and the four arrows that close on its middle.
DEFINE_WORK_FUNC_TYPED(KartBattle, AddSpringNode, (ETCS::RID, plate), (ETCS::RID, a), (ETCS::RID, b), (ETCS::RID, c),
                       (ETCS::RID, d))
{
    (void)ctx;
    self.AddSpringNode(plate, a, b, c, d);
}
// AddGroundNode <floor> -- the arena's floor, coloured by the battle as its
// slabs and domes are: a tyre's mark fades into the ground it is on.
DEFINE_WORK_FUNC_TYPED(KartBattle, AddGroundNode, (ETCS::RID, node))     { (void)ctx; self.AddGroundNode(node); }
// AddMarkNode <node> -- a segment of a tyre's mark: twenty-four a tyre, ninety-six
// a kart, in the order the karts are made (kart_ropes.etcs).
DEFINE_WORK_FUNC_TYPED(KartBattle, AddMarkNode, (ETCS::RID, node))       { (void)ctx; self.AddMarkNode(node); }
// The arena is made: the first map out, the lobby open.
DEFINE_WORK_FUNC(KartBattle, Ready) { (void)ctx; (void)data; self.Ready(); }
// Practice <name> -- alone: nobody copies it.
DEFINE_WORK_FUNC_TYPED(KartBattle, Practice, (std::string, name))   { (void)ctx; self.Practice(name); }
// Host <name> -- the authority of a battle others may follow.
DEFINE_WORK_FUNC_TYPED(KartBattle, Host, (std::string, name)) { (void)ctx; self.Host(name); }
// Join <name> <owner> -- a copy of `owner`'s battle, seated as `name`.
DEFINE_WORK_FUNC_TYPED(KartBattle, Join, (std::string, name), (std::string, owner))
{
    (void)ctx;
    self.Join(name, owner);
}
DEFINE_WORK_FUNC(KartBattle, Leave) { (void)ctx; (void)data; self.Leave(); }
// TellHall <hall> <session> -- how full this host's battle is, and whether it is on the
// public list, said to the Lobby that lists it for as long as the session lasts, so it is
// a detached script's (kart_hall.etcs).
DEFINE_WORK_FUNC(KartBattle, TellHall)
{
    ETCS::RID hall = 0, session = 0;
    data >> hall >> session;
    self.TellHall(hall, session, ctx);
}
// Lobbies <session> <peer> <hall> <link> -- the public lobbies: the menu's list and
// the join; returns once joined (kart_lobbies.etcs).
DEFINE_WORK_FUNC(KartBattle, Lobbies)
{
    ETCS::RID session = 0, peer = 0, hall = 0, link = 0;
    data >> session >> peer >> hall >> link;
    self.Lobbies(session, peer, hall, link, ctx);
}
// The host's lobby and round, each an input (refused on a guest,
// and the settings refused outside the lobby): Configure <map> <seconds>,
// Reroll (a new seed for a map made from one), StartRound, Abandon,
// Give <driver> <weapon> [spare|pickup] (in hand outright; as the spare; or as a power-up hands it over).
DEFINE_WORK_FUNC(KartBattle, Configure)
{
    (void)ctx;
    std::string map; uint32_t secs = 0;
    data >> map >> secs;
    data.reset();
    data.writeString(self.Configure(map, secs) ? "ok" : "refused");
}
DEFINE_WORK_FUNC(KartBattle, Reroll)     { (void)ctx; data.reset(); data.writeString(self.Reroll() ? "ok" : "refused"); }
DEFINE_WORK_FUNC(KartBattle, StartRound) { (void)ctx; data.reset(); data.writeString(self.StartRound() ? "ok" : "refused"); }
DEFINE_WORK_FUNC(KartBattle, Abandon)    { (void)ctx; data.reset(); data.writeString(self.Abandon() ? "ok" : "refused"); }
DEFINE_WORK_FUNC(KartBattle, Give)
{
    (void)ctx;
    std::string who, weapon, where;
    data >> who >> weapon >> where;
    data.reset();
    data.writeString(self.Give(who, weapon, where) ? "ok" : "refused");
}
// SetInvert <on> -- this runtime's wheel keys swapped (A right, D left): the
// page's own setting, no input.
DEFINE_WORK_FUNC_TYPED(KartBattle, SetInvert, (int32_t, on)) { (void)ctx; self.SetInvert(on != 0); }
// Pedal <level> -- this runtime's pedal by level, -8 (all the brake, then reverse) to 8 (all the go),
// 0 let go: a touch pad's. W or S held is the whole pedal over it.
DEFINE_WORK_FUNC_TYPED(KartBattle, Pedal, (int32_t, level)) { (void)ctx; self.Pedal(level); }
// Wheel <level> -- this runtime's wheel by level, -8 (all the lock left) to 8 (right), 0 let go: a
// touch stick's, its way as shown (invert swaps the keys, not this). A or D held is the whole wheel over it.
DEFINE_WORK_FUNC_TYPED(KartBattle, Wheel, (int32_t, level)) { (void)ctx; self.Wheel(level); }
// Key <code> <down> -- a GLFW key, for a test or a page.
// Look <yaw> <pitch> -- this runtime's eye swung this far round its kart, to
// the picture's right, and over it, in degrees: what a drag on the arena
// (either button, or a finger), or Q and E, does. Let alone it comes back behind the kart.
DEFINE_WORK_FUNC_TYPED(KartBattle, Look, (float, yaw), (float, pitch)) { (void)ctx; self.Look(yaw, pitch); }
// "<eye x> <y> <z> <at x> <y> <z> <look yaw> <pitch>": where the eye is headed.
DEFINE_WORK_FUNC(KartBattle, Eye)       { (void)ctx; data.reset(); data.writeString(self.Eye().c_str()); }
// Frame <ms> -- the frame edge: what a surface says before it draws (Surface.BeforeFrame), or a script with no window.
DEFINE_WORK_FUNC_TYPED(KartBattle, Frame, (float, ms)) { (void)ctx; self.Frame(ms); }
// Setting <name> <value> -- one of this runtime's settings (none of them the battle's): invert 0|1,
// marks <units of road a tyre's mark keeps>, look <the look's pace, 1 as made>. "ok" or "refused".
DEFINE_WORK_FUNC(KartBattle, Setting)
{
    (void)ctx;
    const std::string line = data.toString();
    const size_t sp = line.find(' ');
    const bool ok = sp != std::string::npos && self.Setting(line.substr(0, sp), line.substr(sp + 1));
    data.reset(); data.writeString(ok ? "ok" : "refused");
}
// "invert <0|1> marks <units> look <scale>": this runtime's settings.
DEFINE_WORK_FUNC(KartBattle, Settings) { (void)ctx; data.reset(); data.writeString(self.Settings().c_str()); }
// MenuUp -- "1" while the drawn menu (the lobby's, or the settings) is over the arena, else "0".
// PointerEvent <action> <key> <buttons> <x> <y> -- an InputEvent as the window's
// pointer edge hands one over (KartBattle::Pointer), for a page or a test.
DEFINE_WORK_FUNC_TYPED(KartBattle, PointerEvent, (uint32_t, action), (uint32_t, key), (uint32_t, buttons), (int32_t, x), (int32_t, y))
{
    (void)ctx;
    InputEvent ev{};
    ev.action = static_cast<uint8_t>(action); ev.key = static_cast<uint16_t>(key); ev.buttons = static_cast<uint8_t>(buttons);
    ev.x = static_cast<int16_t>(x); ev.y = static_cast<int16_t>(y);
    self.Pointer(ev);
}
DEFINE_WORK_FUNC(KartBattle, MenuUp) { (void)ctx; data.reset(); data.writeString(self.MenuUp() ? "1" : "0"); }
// ShowSettings <0|1> -- the settings open over the arena, or shut (O does the same).
DEFINE_WORK_FUNC_TYPED(KartBattle, ShowSettings, (int32_t, on)) { (void)ctx; self.ShowSettings(on != 0); }
DEFINE_WORK_FUNC_TYPED(KartBattle, Key, (uint32_t, code), (int32_t, down))
{
    (void)ctx;
    self.Key(static_cast<uint16_t>(code), down != 0);
}
// "<tick> <seq> <mode> <me> <slot> <phase> <secs left> <map> <round secs> <layout>"
DEFINE_WORK_FUNC(KartBattle, Status)    { (void)ctx; data.reset(); data.writeString(self.Status().c_str()); }
// Scores [<from>] -- "<slot> <driver> <elims> <deaths> <hp> <weapon> <ammo> <alive|out> <assists>" per
// driver, best first (in the lobby, the last round completed): as many whole lines as one answer holds,
// or with <from> a page of them, "<total> <next>" first (<next> == <total>: no more).
DEFINE_WORK_FUNC(KartBattle, Scores)
{
    (void)ctx;
    int32_t from = -1;
    if (!data.toString().empty()) data >> from;
    data.reset(); data.writeString(self.Scores(from).c_str());
}
// Career <driver> -- "<label> <rounds> <wins> <losses> <draws> <elims> <deaths> <assists>": that seat's
// record over this session's rounds (by seat, its shown name or its label), or "-".
DEFINE_WORK_FUNC(KartBattle, Career)    { (void)ctx; std::string who; data >> who; data.reset(); data.writeString(self.Career(who).c_str()); }
// Careers [<from>] -- every seat's record, most wins first: "<total> <next>" then Career's line each.
DEFINE_WORK_FUNC(KartBattle, Careers)
{
    (void)ctx;
    int32_t from = 0;
    if (!data.toString().empty()) data >> from;
    data.reset(); data.writeString(self.Careers(from).c_str());
}
// The maps' names, one a line.
DEFINE_WORK_FUNC(KartBattle, Maps)      { (void)ctx; data.reset(); data.writeString(self.Maps().c_str()); }
// "<name> <layout> <blocks> <ramps> <hills> <spawns> <pickups> <pads> <springs> <decks> <pits>
// <digest>": the map in play.
DEFINE_WORK_FUNC(KartBattle, Layout)    { (void)ctx; data.reset(); data.writeString(self.Layout().c_str()); }
// What is wrong with the maps (KartArena::Faults), "<map>: <fault>" a line, or "none".
DEFINE_WORK_FUNC(KartBattle, Faults)    { (void)ctx; data.reset(); data.writeString(self.Faults().c_str()); }
// "<tick> <hash>": the battle now.
DEFINE_WORK_FUNC(KartBattle, Hash)      { (void)ctx; data.reset(); data.writeString(self.Hash().c_str()); }
// "<tick> <hash>": the last one a host says to its guests.
DEFINE_WORK_FUNC(KartBattle, Snapshot)  { (void)ctx; data.reset(); data.writeString(self.Snapshot().c_str()); }
// Kart <name> -- "<slot> <x> <z> <heading x> <heading z> <speed> <hp> <weapon> <ammo> <y> <air|ground> <wheel>
// <slide> <spare> <spare ammo> <oil ticks> <dagger ticks> <vehicle> <lean> <oiled>", or "-": <oiled> a
// digit a tyre (fr fl rr rl), 1 with oil on it.
// Drawn <name> -- "<x> <y> <z>": where this runtime draws that driver's kart, between two ticks; "-" if it
// draws the rows or nothing.
DEFINE_WORK_FUNC(KartBattle, Drawn)     { (void)ctx; std::string who; data >> who; data.reset(); data.writeString(self.Drawn(who).c_str()); }
DEFINE_WORK_FUNC(KartBattle, Kart)      { (void)ctx; std::string who; data >> who; data.reset(); data.writeString(self.Kart(who).c_str()); }
// Tyres <name> -- per tyre (fr fl rr rl) "<heat> <rope> <shown> <darkest>": its heat, its mark's
// rope laid behind it, the segments drawn and the darkest (0..1); or "-".
DEFINE_WORK_FUNC(KartBattle, Tyres)     { (void)ctx; std::string who; data >> who; data.reset(); data.writeString(self.Tyres(who).c_str()); }
// Run <ticks> -- the authority's clock by hand: stepped and kept.
DEFINE_WORK_FUNC_TYPED(KartBattle, Run, (uint32_t, ticks)) { (void)ctx; self.Run(ticks); }
DEFINE_WORK_FUNC(KartBattle, Note)      { (void)ctx; data.reset(); data.writeString(self.Note().c_str()); }
// The lobby from anywhere: a press on the drawn menu (window pixels), or this
// runtime's name and colour said outright (a page's controls) -- each a `look`
// line or a setting, the same state whichever way it came in.
DEFINE_WORK_FUNC_TYPED(KartBattle, MenuPress, (float, x), (float, y)) { (void)ctx; self.MenuPress(x, y); }
DEFINE_WORK_FUNC(KartBattle, Rename)
{
    (void)ctx;
    std::string name;
    data >> name;
    const bool ok = self.Rename(name);
    data.reset(); data.writeString(ok ? "ok" : "refused");
}
DEFINE_WORK_FUNC(KartBattle, Recolour)
{
    (void)ctx;
    int32_t colour = -1;
    data >> colour;
    const bool ok = self.Recolour(colour);
    data.reset(); data.writeString(ok ? "ok" : "refused");
}
// Livery -- "<colour> <name> <palette>": this runtime's kart's colour (a place
// in the palette), the name shown for it, and the palette as rrggbb,... ; "-" unseated.
DEFINE_WORK_FUNC(KartBattle, Livery)    { (void)ctx; data.reset(); data.writeString(self.Livery().c_str()); }
// Who is here: whose stream into or out of this battle is open, one a line.
// LastBurst -- "<tree> <turn degrees> <bends> <steps> <cut> <cut unbent>": the latest burst's tree, the ground's
// bends of it, its steps cut, and how many the same turn would have lost unbent.
DEFINE_WORK_FUNC(KartBattle, LastBurst) { (void)ctx; data.reset(); data.writeString(self.LastBurst().c_str()); }
// Slicks -- the slicks on the ground, a line each: position, reach, heat, lit tick and point, the heat that lights it.
DEFINE_WORK_FUNC(KartBattle, Slicks) { (void)ctx; data.reset(); data.writeString(self.Slicks().c_str()); }
DEFINE_WORK_FUNC(KartBattle, Here)      { (void)ctx; data.reset(); data.writeString(self.Here().c_str()); }
DEFINE_WORK_FUNC(KartBattle, Delete)    { (void)ctx; (void)data; data.writeString(self.Delete() ? "deleted" : "FAILED"); }

// ── a session's streams (KartSession.h) ──────────────────────────────────
//
// Each belongs to the session it was opened in and ends with it. One with
// nothing to say sleeps on the crossing word.

// host.Inputs() -> battle.Follow() -- what entered the host's battle, and how far it has come.
DEFINE_STREAM_FUNC_PRODUCE(KartBattle, Inputs, KartWord)
{
    (void)data;
    const uint64_t gen = self.Generation();
    KartBattle::Said said;
    std::vector<std::string> words;
    while (stream.isOpen() && !kart_told(ctx))
    {
        const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
        words.clear();
        if (!self.SayLocked(gen, said, words)) { kart_say(stream, "end"); return; }
        if (words.empty()) { ETCS::WaitCrossing(seen); continue; }
        for (const std::string& w : words) if (!kart_say(stream, w)) return;
    }
}
// host.Inputs() -> battle.Follow() -- this copy of the host's battle, once its maps are made.
DEFINE_STREAM_FUNC_CONSUME(KartBattle, Follow, KartWord)
{
    (void)data;
    const uint64_t gen = self.Generation();
    while (stream.isOpen() && !kart_told(ctx))
    {
        const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
        if (self.ReadyToFollow(gen)) break;
        ETCS::WaitCrossing(seen);
    }
    self.FollowOpened();
    bool over = false;
    std::string word;
    while (!kart_told(ctx) && kart_hear(stream, word))
    {
        if (word == "end") { over = true; break; }
        if (!self.Hear(gen, word)) break;
    }
    self.FollowEnded(gen, over);
}
// battle.Emit() -> host.Take() -- a guest's words to the host, its seat first.
DEFINE_STREAM_FUNC_PRODUCE(KartBattle, Emit, KartWord)
{
    (void)data;
    const uint64_t gen = self.Generation();
    std::string words;
    while (stream.isOpen() && !kart_told(ctx))
    {
        const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
        if (!self.NextWords(gen, words)) return;
        if (words.empty()) { ETCS::WaitCrossing(seen); continue; }
        if (!kart_say(stream, words)) return;
    }
}
// battle.Emit() -> host.Take() -- a guest's seat: here from its first words until its stream ends.
DEFINE_STREAM_FUNC_CONSUME(KartBattle, Take, KartWord)
{
    (void)data;
    const uint64_t gen = self.Generation();
    std::string words;
    if (!kart_hear(stream, words)) return;
    const std::string seat = self.Sit(gen, words);
    if (seat.empty()) return;
    while (!kart_told(ctx) && kart_hear(stream, words))
        if (!self.Heard(gen, seat, words)) break;
    self.Rise(gen, seat);
}

// main.ProducePointer() -> battle.ConsumePointer() -- the menu's presses, and a
// drag that looks round the kart (KartBattle::Pointer).
DEFINE_STREAM_FUNC_CONSUME(KartBattle, ConsumePointer, InputEvent)
{
    (void)data;
    while (stream.isOpen())
    {
        if (ctx.isInterrupted() || ctx.isTerminated()) break;
        ETCS::Buffer slot;
        if (!stream.readRaw(slot)) break;
        InputEvent ev{};
        slot.readRaw(&ev, sizeof(InputEvent));
        self.Pointer(ev);
    }
}

// main.ProduceEvents() -> battle.ConsumeKeys() -- the keyboard.
DEFINE_STREAM_FUNC_CONSUME(KartBattle, ConsumeKeys, InputEvent)
{
    (void)data;
    while (stream.isOpen())
    {
        if (ctx.isInterrupted() || ctx.isTerminated()) break;
        ETCS::Buffer slot;
        if (!stream.readRaw(slot)) break;
        InputEvent ev{};
        slot.readRaw(&ev, sizeof(InputEvent));
        if (ev.action == INPUT_DOWN)    self.Key(ev.key, true);
        else if (ev.action == INPUT_UP) self.Key(ev.key, false);
    }
}

#endif // KARTPROVIDER_H__
