#ifndef KARTPROVIDER_KARTBATTLE_H__
#define KARTPROVIDER_KARTBATTLE_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include "KartArms.h"
#include "KartArena.h"
#include "KartFire.h"
#include "KartSeam.h"
#include "KartSession.h"
#include "KartWorld.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

/*
 * ── KartBattle: karts in an arena, one per player, between runtimes ───────
 *
 * WHAT ENTERED IT IS THE BATTLE (Environmental, KartSession.h). Every runtime
 * holds its own copy of the world -- the same arena script built it -- and
 * steps it from what entered the host's, each input at the step it came to:
 *
 *   join                     the author takes the next free kart, at a spawn
 *                            (a seat's first line, taken as it sits)
 *   leave                    the author's kart back in the pit (its seat's
 *                            stream ended, however it did)
 *   ride <vehicle>, in <0|1>   (in the lobby) what the author drives, and
 *                            that it is locked in for the round
 *   more <text>, build <text>  (in the lobby) the author's own vehicle: a text
 *                            longer than one input is said in pieces first
 *   accept|reject <who>, lock <who> <0|1>   (the host's, in the lobby) of a
 *                            seat's build, and whether it may bring one
 *   drive <t> <s> <f>        the author's pedal, wheel and trigger: the pedal a level
 *                            -8..8 (go up, brake/reverse down), the wheel a level -8..8
 *                            (+ right) -- a key is 8 of either, a touch stick any --
 *                            the trigger 0 1
 *   config <map> <secs> [<layout>]   (the host's, in the lobby only) the next
 *                            round's map and length; a map made from a seed
 *                            carries its seed, so it is the same everywhere
 *   round <seed>             (the host's, in the lobby) the round starts:
 *                            scores to nothing, everyone respawned, the dice
 *                            seeded
 *   abandon                  (the host's, in a round) back to the lobby, the
 *                            round's scores discarded
 *   give <who> <weapon> [spare|pickup]   (the host's) a weapon in hand
 *                            outright; as the spare; or as a power-up hands
 *                            one over (KartArms.h, two are carried)
 *   look <colour|=> [<name>|=]   (in the lobby) the author's colour -- a
 *                            place in the palette, -1 its kart's own -- and
 *                            the name shown for it (none: its label); "="
 *                            keeps what it has
 *
 * An AUTHOR is a seat: the host's own, or the one it gave a guest's stream.
 *
 * An input carries the step it entered at, so where it falls between two steps
 * is the same everywhere. The karts' bodies (KartWorld.h), the ground under
 * them, the shots, the damage and the dice are all in Fixed (KartArms.h,
 * KartArena.h), so two runtimes given the same inputs are the same battle. The
 * picture's nodes are told where the bodies are, and are asked nothing.
 *
 * THE HOST'S BATTLE IS THE ONE THE OTHERS COPY. A guest's keys go to it on the
 * guest's own seat (`battle.Emit() -> host.Take()`): the stream is who said it,
 * and the order the host takes them in is the order. The host's frame edge
 * steps the world in real time. A guest's battle copies the host's
 * (`host.Inputs() -> battle.Follow()`): it sees the arena one trip behind the
 * host, and its own keys a round trip late. Alone (Practice) there is nobody
 * to copy it.
 *
 * A COPY THAT DIFFERS PUTS ITSELF RIGHT: every kSnapEvery steps the host says
 * its hash, and a guest at that step whose own is another starts again as made
 * and takes its inputs again; only one that still differs says so. A guest
 * takes no input until its arena is made (Ready): they wait on the stream.
 *
 * THE GAME. Between rounds is the LOBBY: the karts wait parked at their
 * spawns, and the host sets the next round on the menu (the map, the length,
 * start) -- every runtime shows the menu, only the host's moves it. Once a
 * round starts its settings are locked until it is completed or the host
 * abandons it (Esc), which discards its scores. A kart has 100 points (10.0);
 * a power-up gives a random weapon (KartArms.h), replacing one not yet used
 * up. Space fires it. A kart brought to nothing is eliminated -- one to the
 * attacker, one against the kart -- and comes back at the spawn furthest from
 * everyone after three seconds, whole and unarmed. Tab holds up the scores.
 * A kart that hurt one in the ten seconds before someone else took it out
 * has an ASSIST. Each seat's CAREER -- rounds, wins, losses, draws,
 * eliminations, deaths, assists over the session's rounds (careersLocked) --
 * follows from the same lines, so every runtime keeps the same one.
 *
 * THE KART IS A BICYCLE ON THE GROUND. W and S are the pedal, A and D turn
 * the WHEELS -- slowly at first, gathering pace while held, toward a lock
 * that is smaller the faster the kart goes -- and back when let go; the
 * heading turns by speed x wheel angle / wheelbase, so a kart standing still
 * does not turn, and one at speed carves an arc rather than spinning. THE
 * TYRES GRIP only so hard: across the heading they pull the kart's way round
 * with it, up to grip() (half that with the brake on), and a turn that asks
 * more -- too fast, too much lock -- leaves the rest a slide: the kart
 * drifts, keeping most of its speed, and steering against it brings it back.
 * What the brake and the slide take from the motion is heat, and the tyres --
 * the body's members, anchored in its frame -- take it, each its share, and
 * shed it into the body; what a tyre sheds per unit of road is its MARK, a
 * rope of fixed length drawn behind it, dark where it braked or slid, wiped
 * from the far end as it goes on. The ground is the map's (KartArena.h): a
 * kart rides on it, slows going up and gains going down, leaves it where it
 * falls away faster than gravity follows (a ramp's lip) and lands where it
 * meets it again. What stands up in its way it slides along (KartWalls.h).
 * The ground has levels -- a pit's floor below the arena's, a deck in
 * the air that a kart is on from above, under from below and through going up
 * -- so which ground is a kart's follows from how high it is; a spring throws
 * it up, a pad pushes it along, both harder the faster it comes. A kart that
 * comes down in lava is out, and so is one that goes over the arena's wall
 * and falls outside it. A kart is SOLID, its body and its wheels as they
 * stand (KartHull.h, hullOf) to walls, karts and shots alike, and drawn as a
 * body on its four tyres, tilted to the ground, which this battle turns with
 * it after every step (frames are translations). What is drawn for one runtime
 * alone -- its
 * camera, its card, the menu and the board, the HP bars turned to face its
 * eye -- is set on the frame edge and is not a line.
 */
class KartBattle : public KartSession<KartBattle>,
                   public EnvironmentalBase<KartBattle>,
                   public LifecycleBase<KartBattle>
{
    using Session = KartSession<KartBattle>;
public:
    WIRE_TYPE_IDENTITY(KartBattle);

    KartBattle() = default;
    bool DeleteConcrete() override
    {
        const std::string key = getSourceModule().toString() + ":" + getSourceTag().toString();
        return ETCS::DestroyEvent{key.c_str(), this}();
    }
    void ReleaseConcrete() { Leave(); }

    bool Create() { this->Establish(); return true; }

    void BindCamera(ETCS::RID r) { Lock g(mu()); m_camera = r; m_eye_set = false; }
    void BindCard(ETCS::RID r)   { Lock g(mu()); m_card = r; m_card_text.clear(); }
    // The lobby, drawn: a RenderProvider::Menu over the eye (kart_play.etcs).
    void BindMenu(ETCS::RID r)   { Lock g(mu()); m_menu_rid = r; m_menu_sent.clear(); m_menu_lines = 0; m_menu_focus.clear(); m_menu_shown = -1; }

    // ── the arena: what the scripts hand over ────────────────────────────

    // A kart of the pool, its four wheels (front right, front left, rear
    // right, rear left: +x first, the picture's right) and its HP bar (the back and the fill): coloured by its
    // slot, waiting in the pit until someone joins.
    void AddKart(ETCS::RID body, ETCS::RID fr, ETCS::RID fl, ETCS::RID rr, ETCS::RID rl,
                 ETCS::RID bar_back, ETCS::RID bar_fill)
    {
        Lock g(mu());
        if (!body || m_slots.size() >= kMaxKarts) return;
        Slot s;
        s.body = body;
        verb(body, "SetVisible", "0");   // a frame: its parts are what is drawn
        s.wheels[0] = fr; s.wheels[1] = fl; s.wheels[2] = rr; s.wheels[3] = rl;
        s.bar_back = bar_back; s.bar_fill = bar_fill;
        s.made_body = "0.77, 0.28, 1.4"; s.made_tyre = "0.322, 0.168, 0.322";   // what every kart begins with
        Fixed w, h, d;
        if (extentWords(s.made_body, w, h, d)) s.made_volume = w * h * d;
        if (!m_kart_volume.IsPositive()) m_kart_volume = s.made_volume;
        KartBody& k = *this->body(body);
        m_bodies.Kart(k, F(35, 100));
        for (ETCS::RID t : s.wheels) if (KartBody* q = this->body(t)) m_bodies.Rides(*q, k, F(20));
        m_slots.push_back(s);
        m_builds.emplace_back();
        m_locked.push_back(0); m_accepted.push_back(0); m_in.push_back(0);
        pitLocked(m_slots.size() - 1);
        // Practice asked for before the arena had made the karts (a page is
        // quicker than its boot): the driver takes the first one made.
        if (!m_me.empty() && !m_session && slotOf(m_me) < 0) takeLocked(m_me, "join");
    }
    // A wall of the arena, met by shots; a kart meets its inside (KartWalls).
    void AddWall(ETCS::RID part, float x, float y, float z, float w, float h, float d)
    {
        Lock g(mu());
        KartBody* b = body(part);
        if (!b) return;
        b->PlaceAt(Fixed::From(x), Fixed::From(y), Fixed::From(z));
        sizeNode(part, Fixed::From(w), Fixed::From(h), Fixed::From(d));
        b->shape = KartBody::Box;
        m_walls.push_back(part);
    }
    // A crag of the rim (kart_rim.etcs): drawn only, but the eye keeps out of it.
    void AddRim(ETCS::RID part, float x, float y, float z, float w, float h, float d)
    {
        Lock g(mu());
        KartBody* b = body(part);
        if (!b) return;
        b->PlaceAt(Fixed::From(x), Fixed::From(y), Fixed::From(z));
        sizeNode(part, Fixed::From(w), Fixed::From(h), Fixed::From(d));
        m_crags.push_back(Crag{ x, y, z, 0.5f * w, 0.5f * h, 0.5f * d });
    }

    // A map by name, then what is on it (KartArena.h), each of the latest
    // map: blocks, ramps, hills, spawns and power-up spots.
    void AddMap(const std::string& name)
    {
        Lock g(mu());
        if (name.empty()) return;
        KartArena::Map m; m.name = name;
        m_defs.push_back(m);
    }
    // A vehicle by name, the kart's numbers to begin with; Tune is of the
    // latest (kart_vehicle_*.etcs). A name taken is refused, and so is the
    // kart's -- and then Tune is refused too.
    bool AddVehicle(const std::string& name)
    {
        Lock g(mu());
        m_tuning = false;
        if (name.empty() || name.find(' ') != std::string::npos || vehicleNamedLocked(name) >= 0) return false;
        Vehicle v; v.name = name;
        m_vehicles.push_back(v);
        m_tuning = true;
        return true;
    }
    // "<what> <values...>" of the latest vehicle: top, boost <top> <push>,
    // push <start> <launch> <pull>, brake, reverse <acc> <top>, coast,
    // steer <lock> <jump> <ease> <back>, wheelbase, grip <rolling> <braking>,
    // slide <free> <least>, tyres <2|4> <side> <ahead>, body <w> <h> <d>,
    // tyre <diameter> <width> <drop>, reach, lean, ram <hp>; and box <x> <y> <z>
    // <w> <h> <d>, one of the boxes its body is, in the body's unit box: what it
    // is hit on, and drawn as (partsOf). With none, all of it.
    // Decimals read exactly (no float), so every runtime tunes the same.
    bool Tune(const std::string& line)
    {
        Lock g(mu());
        if (!m_tuning) return false;
        Vehicle& v = m_vehicles.back();
        return tuneLocked(v, line);
    }
    // "<shape> <material> <x y z> <hx hy hz> <r g b a> <qw qx qy qz>" -- a part
    // of the latest vehicle's look, as the modeller states one (in metres, y
    // 0 the ground, +z ahead), its numbers decimals read exactly.
    bool Part(const std::string& line)
    {
        Lock g(mu());
        if (!m_tuning) return false;
        std::istringstream in(line);
        VPart pt;
        Fixed n[14];
        in >> pt.shape >> pt.material;
        for (Fixed& f : n) { std::string w; if (!(in >> w) || !decimal(w, f)) return false; }
        if (!partFromLocked(pt, n)) return false;
        m_vehicles.back().parts.push_back(pt);
        measureLocked(m_vehicles.back());
        return true;
    }
    // A shape a part can be drawn as: a Mesh in the unit box, and how much of
    // that box it fills (a part weighs its fill of its box). "box" needs none, and
    // each "round" is one more Mesh to fill as a box with its corners round
    // (dressLocked). They are said last: who is driving already is dressed in them.
    bool AddPartShape(const std::string& name, ETCS::RID mesh, const std::string& fill)
    {
        Lock g(mu());
        Fixed f;
        if (name.empty() || name == "box" || !mesh || !decimal(fill, f) || !f.IsPositive()) return false;
        if (name == "round")
        {
            m_rounds.push_back(Pooled{ mesh });
            for (Slot& s : m_slots) if (alive(s)) { dressLocked(s); seenAsLocked(s, true); }
            return true;
        }
        for (PartShape& sh : m_part_shapes) if (sh.name == name) { sh.mesh = mesh; sh.fill = f; return true; }
        m_part_shapes.push_back(PartShape{ name, mesh, f });
        return true;
    }
    // A material: how heavy a part of it is, as a share of the kart's own
    // density (its body's weight over its volume). A part of none is the kart's.
    bool AddMaterial(const std::string& name, const std::string& density)
    {
        Lock g(mu());
        Fixed d;
        if (name.empty() || name == "-" || !decimal(density, d) || !d.IsPositive()) return false;
        for (Material& m : m_materials) if (m.name == name) { m.density = d; return true; }
        m_materials.push_back(Material{ name, d });
        return true;
    }
    // The team colour: a part painted it is drawn in its driver's colour.
    void LiveryKey(float r, float g, float b)
    {
        Lock lk(mu());
        m_key[0] = Fixed::From(r); m_key[1] = Fixed::From(g); m_key[2] = Fixed::From(b);
    }
    // A Material under the world: with a kart's body, the one its team colour is,
    // its driver's; with none (0), one more a part's own colour is made with (dressLocked).
    bool AddPaint(ETCS::RID body, ETCS::RID material)
    {
        Lock g(mu());
        if (!material) return false;
        if (!body) { m_paints.push_back(Pooled{ material }); return true; }
        for (size_t i = 0; i < m_slots.size(); ++i)
            if (m_slots[i].body == body) { m_slots[i].team = material; paintKartLocked(i); return true; }
        return false;
    }
    // A node held in a kart's body's frame, for one part of whatever it is driving (dressLocked).
    bool AddPart(ETCS::RID body, ETCS::RID node)
    {
        Lock g(mu());
        for (Slot& s : m_slots)
            if (s.body == body && node) { s.parts.push_back(node); verb(node, "SetVisible", "0"); return true; }
        return false;
    }
    // A kart's shadow: a node and its own mesh, filled with the plan of what it is driving (shadeLocked).
    bool AddShadow(ETCS::RID body, ETCS::RID node, ETCS::RID mesh)
    {
        Lock g(mu());
        for (size_t i = 0; i < m_slots.size(); ++i)
            if (m_slots[i].body == body && node && mesh)
            {
                m_slots[i].shadow = node; m_slots[i].shadow_mesh = mesh;
                verb(node, "SetVisible", "0");
                shadeLocked(i);
                return true;
            }
        return false;
    }
    // The vehicles, one a line, the kart first.
    std::string Vehicles()
    {
        Lock g(mu());
        std::string out = kart().name + "\n";
        for (const Vehicle& v : m_vehicles) out += v.name + "\n";
        return out;
    }
    // This runtime's build from a file holding its text (buildText's), as
    // the garage's "use it" sends a draft: a `build` input.
    bool BuildFile(const std::string& path)
    {
        std::ifstream f(path);
        std::string text;
        if (!f || !std::getline(f, text) || text.empty()) return false;
        Lock g(mu());
        if (slotOf(m_me) < 0 || m_phase != Lobby) return false;
        sayBuildLocked(text);
        return true;
    }
    // The host's, of a seat by its driver: Reject <driver> (its build gone, back
    // in the kart) and LockDriver <driver> <0|1> (kept to the arena's vehicles).
    bool Reject(const std::string& who)
    {
        Lock g(mu());
        if (!m_authority || slotNamedLocked(who) < 0) return false;
        proposeLocked("reject " + who);
        return true;
    }
    bool LockDriver(const std::string& line)
    {
        Lock g(mu());
        std::istringstream in(line);
        std::string who;
        int on = -1;
        in >> who >> on;
        if (!m_authority || slotNamedLocked(who) < 0 || (on != 0 && on != 1)) return false;
        proposeLocked("lock " + who + " " + std::to_string(on));
        return true;
    }
    // LookOf <name> -- an arena vehicle's, a seat's build's or this runtime's
    // draft's: "<parts> <weight in karts> <colours> <driver|-> <body w, h, d>", or "-".
    std::string LookOf(const std::string& name)
    {
        Lock g(mu());
        std::string driver = "-";
        const Vehicle* v = namedLocked(name, &driver);
        if (!v) return "-";
        const Fixed mass = v->mass.IsPositive() ? v->mass : v->volume.IsPositive() && m_kart_volume.IsPositive() ? v->volume / m_kart_volume : Fixed::One();
        return std::to_string(v->parts.size()) + " " + fmt3(mass.ToFloat()) + " " + std::to_string(coloursLocked(*v)) + " "
             + driver + " " + (v->body.empty() ? std::string("as-made") : v->body);
    }
    // TuneOf <name> <what> -- the numbers a `tune` <what> of it would say, or "-".
    std::string TuneOf(const std::string& line)
    {
        Lock g(mu());
        std::istringstream in(line);
        std::string name, what;
        in >> name >> what;
        const Vehicle* v = namedLocked(name, nullptr);
        const std::vector<Fixed> n = v ? tuneValuesOf(*v, what) : std::vector<Fixed>();
        if (n.empty()) return "-";
        std::string out;
        for (Fixed f : n) out += (out.empty() ? "" : " ") + decimalText(f);
        return out;
    }
    // Accept <driver> -- the host's: their build may be locked in on.
    bool Accept(const std::string& who)
    {
        Lock g(mu());
        if (!m_authority || slotNamedLocked(who) < 0) return false;
        proposeLocked("accept " + who);
        return true;
    }
    // LockIn <0|1> -- this runtime's seat locked in for the round, or not: an `in` line.
    bool LockIn(int on)
    {
        Lock g(mu());
        if (slotOf(m_me) < 0 || m_phase != Lobby || (on != 0 && on != 1)) return false;
        proposeLocked("in " + std::to_string(on));
        return true;
    }
    // Standing <driver> -- "<locked in> <build accepted> <kept to the arena's>", each 0 or 1; "-" no such seat.
    std::string Standing(const std::string& who)
    {
        Lock g(mu());
        const int i = slotNamedLocked(who);
        if (i < 0) return "-";
        const size_t k = static_cast<size_t>(i);
        return std::string(m_in[k] ? "1" : "0") + " " + (m_accepted[k] ? "1" : "0") + " " + (m_locked[k] ? "1" : "0");
    }
    // This runtime's vehicle, in the lobby: a `ride` input -- an arena vehicle, or its build by name.
    bool Ride(const std::string& name)
    {
        Lock g(mu());
        const int i = slotOf(m_me);
        if (i < 0 || m_phase != Lobby || (vehicleNamedLocked(name) < 0 && m_builds[static_cast<size_t>(i)].name != name)) return false;
        proposeLocked("ride " + name);
        return true;
    }

    // ── the garage: this runtime's own vehicles, made in the lobby ───────

    // A row of the garage's page: a `tune` <what>'s <index>th number, stepped
    // by <step> from <least> to <most> (decimals, read exactly).
    bool GarageRow(const std::string& label, const std::string& what, uint32_t index,
                   const std::string& step, const std::string& least, const std::string& most)
    {
        Lock g(mu());
        TuneRow r;
        r.label = label; r.what = what; r.index = index;
        if (label.empty() || index >= tuneValuesOf(kart(), what).size() || !decimal(step, r.step) || !r.step.IsPositive()
            || !decimal(least, r.least) || !decimal(most, r.most) || r.most < r.least) return false;
        m_tune_rows.push_back(r);
        return true;
    }
    // "<in garage 0|1> <draft|->", for a page and a test.
    std::string Garage()
    {
        Lock g(mu());
        const Vehicle* v = draftLocked();
        return std::string(m_in_garage ? "1" : "0") + " " + (v ? v->name : std::string("-"));
    }
    // The garage's page, or the host's drivers page, pressed by name as the
    // keys and pointer press it: "<item> [prev|next]" (garage, g_pick, g_new,
    // g_r<k>, g_shape, g_use, g_back; drivers, d_pick, d_reject, d_lock, d_back).
    bool GaragePress(const std::string& line)
    {
        Lock g(mu());
        std::istringstream in(line);
        std::string id, part = "next";
        in >> id >> part;
        if (id.empty() || slotOf(m_me) < 0 || m_phase != Lobby) return false;
        menuActLocked(id, part, 0);
        return true;
    }

    // A map made from a seed each time it is chosen (KartArena::Generate).
    void AddRandomMap(const std::string& name)
    {
        Lock g(mu());
        if (name.empty()) return;
        KartArena::Map m; m.name = name; m.generated = true;
        m_defs.push_back(m);
    }
    void AddBlock(float x, float z, float w, float d, float h, float yaw)
    {
        Lock g(mu());
        if (m_defs.empty() || w <= 0 || d <= 0 || h <= 0) return;
        KartArena::Block b;
        b.x = Fixed::From(x); b.z = Fixed::From(z); b.w = Fixed::From(w); b.d = Fixed::From(d); b.h = Fixed::From(h);
        b.yaw = static_cast<int>(std::lround(yaw));
        m_defs.back().blocks.push_back(b);
    }
    void AddRamp(float x, float z, float yaw, float width, float up, float flat, float down, float height)
    {
        Lock g(mu());
        if (m_defs.empty() || width <= 0 || up < 0 || flat < 0 || down < 0 || up + flat + down <= 0 || height <= 0) return;
        KartArena::Ramp r;
        r.x = Fixed::From(x); r.z = Fixed::From(z); r.yaw = static_cast<int>(std::lround(yaw));
        r.width = Fixed::From(width); r.up = Fixed::From(up); r.flat = Fixed::From(flat);
        r.down = Fixed::From(down); r.height = Fixed::From(height);
        m_defs.back().ramps.push_back(r);
    }
    void AddHill(float x, float z, float radius, float height)
    {
        Lock g(mu());
        if (m_defs.empty() || radius <= 0 || height <= 0) return;
        KartArena::Hill k;
        k.x = Fixed::From(x); k.z = Fixed::From(z); k.radius = Fixed::From(radius); k.height = Fixed::From(height);
        m_defs.back().hills.push_back(k);
    }
    // A pad on the level ground of the map being described, pushing toward
    // `yaw` (a ramp's convention).
    void AddPad(float x, float z, float yaw)
    {
        Lock g(mu());
        if (m_defs.empty()) return;
        KartArena::Pad p;
        p.x = Fixed::From(x); p.z = Fixed::From(z); p.yaw = static_cast<int>(std::lround(yaw));
        m_defs.back().pads.push_back(p);
    }
    // A spring on the ground of the map being described; a deck, its top
    // `height` up, `width` along x and `depth` along z; a pit, its floor
    // `deep` down (what is put in it stands on that floor).
    void AddSpring(float x, float z)
    {
        Lock g(mu());
        if (!m_defs.empty()) m_defs.back().springs.push_back({ Fixed::From(x), Fixed::From(z), Fixed::Zero() });
    }
    // A spring on the deck whose top is `height` up over (x, z).
    void AddSpringOn(float x, float z, float height)
    {
        Lock g(mu());
        if (!m_defs.empty() && height > 0)
            m_defs.back().springs.push_back({ Fixed::From(x), Fixed::From(z), Fixed::Zero(), Fixed::From(height) });
    }
    void AddDeck(float x, float z, float width, float depth, float height) { AddDeckAt(x, z, 0.0f, width, depth, height); }
    // The deck added last, this thick [0.75 as made; to 16]: drawn so, and solid so [the slab a shot meets].
    void SetDeckThick(float t)
    {
        Lock g(mu());
        if (m_defs.empty() || m_defs.back().decks.empty() || !(t > 0.0f) || t > 16.0f) return;
        m_defs.back().decks.back().thick = Fixed::From(t);
    }
    // A deck turned to `yaw`: `width` across that way, `depth` along it.
    void AddDeckAt(float x, float z, float yaw, float width, float depth, float height)
    {
        Lock g(mu());
        if (m_defs.empty() || width <= 0 || depth <= 0 || height <= 0) return;
        KartArena::Deck d{ Fixed::From(x), Fixed::From(z), Fixed::From(width), Fixed::From(depth), Fixed::From(height) };
        d.yaw = static_cast<int>(std::lround(yaw));
        m_defs.back().decks.push_back(d);
    }
    // A ramp bent round (x, z): see KartArena's arc.
    void AddArc(float x, float z, float radius, float from, float turn, float width, float up, float flat, float down, float height)
    {
        Lock g(mu());
        if (m_defs.empty() || radius <= 0 || width <= 0 || height <= 0 || up < 0 || flat < 0 || down < 0 || up + flat + down <= 0) return;
        KartArena::Arc c;
        c.x = Fixed::From(x); c.z = Fixed::From(z); c.radius = Fixed::From(radius);
        c.from = static_cast<int>(std::lround(from)); c.turn = turn < 0 ? -1 : 1;
        c.width = Fixed::From(width); c.up = Fixed::From(up); c.flat = Fixed::From(flat); c.down = Fixed::From(down);
        c.height = Fixed::From(height);
        m_defs.back().arcs.push_back(c);
    }
    /*
     * A SHAPE OF ANOTHER MODULE'S on the map being described (KartArena's
     * Shape): put at (x, z), turned to `yaw` (a ramp's), sunk `drop` into its
     * floor (under 0 raised). Its top is ground; scenery is drawn only, outside
     * the walls. Its facets come next, on a stream (TakeFacets), and are kept as
     * they came: the map is the same whatever is done to the shape afterwards.
     * "" when taken; why not, otherwise.
     */
    std::string AddShape(float x, float z, float yaw, bool scenery, float drop)
    {
        if (!(drop >= -64.0f) || drop > 64.0f) return "a drop is -64 to 64: how far into its floor it is sunk [under 0: raised]";
        Lock g(mu());
        if (m_defs.empty()) return "no map to put it on (AddMap first)";
        if (m_defs.back().generated) return "a map from a seed is made by its seed, not by hand";
        KartArena::Shape s;
        s.x = Fixed::From(x); s.z = Fixed::From(z); s.yaw = static_cast<int>(std::lround(yaw)); s.scenery = scenery; s.drop = Fixed::From(drop);
        m_defs.back().shapes.push_back(std::move(s));
        return "";
    }
    // The facets of the shape added last. One with none, too many or some out of reach is not on the map.
    std::string TakeFacets(const std::vector<ShapeFacet>& facets)
    {
        Lock g(mu());
        if (m_defs.empty() || m_defs.back().shapes.empty() || !m_defs.back().shapes.back().local.empty()) return "no shape waits for its facets (AddShape first)";
        KartArena::Shape& s = m_defs.back().shapes.back();
        if (KartArena::ReadFacets(facets, s.local))
        {
            s.digest = XXH3_64bits(facets.data(), facets.size() * sizeof(ShapeFacet));
            return "";
        }
        m_defs.back().shapes.pop_back();
        return "its surface is empty, past " + std::to_string(KartArena::MaxFacets()) + " facets, or out of reach";
    }
    // The balls that fill it, after its facets: what a kart meets of its sides
    // (KartWalls). Refused, it is on the map without them.
    std::string TakeSpheres(const std::vector<ShapeBall>& balls)
    {
        Lock g(mu());
        if (m_defs.empty() || m_defs.back().shapes.empty() || !m_defs.back().shapes.back().balls.empty()) return "no shape waits for its balls (AddShape and TakeFacets first)";
        KartArena::Shape& s = m_defs.back().shapes.back();
        if (s.local.empty()) return "its facets come first (TakeFacets)";
        if (!KartArena::ReadBalls(balls, s.balls)) return "none, past " + std::to_string(KartArena::MaxBalls()) + ", or one is out of reach or has no size";
        s.digest = XXH3_64bits_withSeed(balls.data(), balls.size() * sizeof(ShapeBall), s.digest);
        return "";
    }
    void AddPit(float x, float z, float width, float depth, float deep)
    {
        Lock g(mu());
        if (m_defs.empty() || width <= 0 || depth <= 0 || deep <= 0) return;
        m_defs.back().pits.push_back({ Fixed::From(x), Fixed::From(z), Fixed::From(width), Fixed::From(depth), Fixed::From(deep) });
    }
    // A pit of lava: a kart that comes down on its floor is out.
    void AddLava(float x, float z, float width, float depth, float deep)
    {
        Lock g(mu());
        if (m_defs.empty() || width <= 0 || depth <= 0 || deep <= 0) return;
        m_defs.back().pits.push_back({ Fixed::From(x), Fixed::From(z), Fixed::From(width), Fixed::From(depth), Fixed::From(deep), true });
    }
    void AddSpawn(float x, float z)  { Lock g(mu()); if (!m_defs.empty()) m_defs.back().spawns.push_back({ Fixed::From(x), Fixed::From(z) }); }
    void AddPickup(float x, float z) { Lock g(mu()); if (!m_defs.empty()) m_defs.back().pickups.push_back({ Fixed::From(x), Fixed::From(z) }); }
    // A box on top of the deck over the spot: AddPickup's is on the ground under it.
    void AddPickupUp(float x, float z) { Lock g(mu()); if (!m_defs.empty()) m_defs.back().pickups.push_back({ Fixed::From(x), Fixed::From(z), true }); }

    // The pools the map in play is drawn with: solid blocks, the ground's
    // slabs (a ramp's slope or top) and domes (a hill), power-up boxes, shots,
    // bursts, and the rows of the menu and the board on the camera.
    void AddBlockNode(ETCS::RID r)  { Lock g(mu()); m_block_nodes.push_back(r); verb(r, "SetOrder", std::to_string(kBlockOrder)); parkNode(r); }
    void AddSlabNode(ETCS::RID r)   { Lock g(mu()); m_slab_nodes.push_back(r); groundColour(r, KartArena::OnRamp); parkNode(r); }
    // A wedge of the pool: a ramp's slope, solid down to the ground (its mesh
    // rises toward its own +z: kart_wedge_shape.etcs).
    void AddWedgeNode(ETCS::RID r)  { Lock g(mu()); m_wedge_nodes.push_back(r); groundColour(r, KartArena::OnRamp); verb(r, "SetOrder", std::to_string(kRampOrder)); parkNode(r); }
    void AddDomeNode(ETCS::RID r)   { Lock g(mu()); m_dome_nodes.push_back(r); groundColour(r, KartArena::OnHill); verb(r, "SetOrder", std::to_string(kRampOrder)); parkNode(r); }
    // An arc of the pool: a node and the mesh it alone draws, filled with the
    // arc it is given when the map is drawn (arcMeshLocked).
    void AddArcNode(ETCS::RID node, ETCS::RID mesh)
    {
        Lock g(mu());
        m_arc_nodes.push_back({ node, mesh });
        groundColour(node, KartArena::OnRamp);
        verb(node, "SetOrder", std::to_string(kRampOrder));
        parkNode(node);
    }
    // A shape of the pool: as an arc's, a node and the mesh it alone draws,
    // filled with the facets of the shape it is given when the map is drawn
    // (shapeMeshLocked) -- the same facets its ground is.
    void AddShapeNode(ETCS::RID node, ETCS::RID mesh)
    {
        Lock g(mu());
        m_shape_nodes.push_back({ node, mesh });
        m_shape_baked.push_back(0);
        m_shape_named.push_back(mesh);   // kart_shape.etcs names its own
        groundColour(node, KartArena::OnRamp);
        parkNode(node);
    }
    // A slick of the pool: as an arc's, a node and its own mesh -- the oil
    // laid over the ground it was spilled on (drapeLocked).
    // A slick's flames: two nodes and their meshes, the blue and the orange, for the
    // slick node added last (kart_slick.etcs). Drawn only.
    void AddSlickFlames(ETCS::RID blue, ETCS::RID blue_mesh, ETCS::RID orange, ETCS::RID orange_mesh)
    {
        Lock g(mu());
        if (m_slick_nodes.empty()) return;
        m_flames.resize(m_slick_nodes.size());
        m_flames.back() = { { blue, blue_mesh }, { orange, orange_mesh } };
        verb(blue, "SetColor", "0.25, 0.5, 1.0, 0.55");
        verb(blue, "SetGlow", "0.9");
        verb(orange, "SetColor", "1.0, 0.55, 0.15, 0.85");
        verb(orange, "SetGlow", "1.0");
        parkNode(blue); parkNode(orange);
    }
    void AddSlickNode(ETCS::RID node, ETCS::RID mesh)
    {
        Lock g(mu());
        m_slick_nodes.push_back({ node, mesh });
        m_slick_busy.push_back(false);
        verb(node, "SetColor", kOilColour);
        parkNode(node);
    }
    // The arena's whole floor: coloured here, as the slabs and domes are, so a
    // mark fades into the ground it is on; put away when the map has a pit,
    // for a floor of slabs laid round it.
    void AddGroundNode(ETCS::RID r) { Lock g(mu()); m_floor = r; groundColour(r, KartArena::Floor); verb(r, "SetOrder", std::to_string(kFloorOrder)); }
    // A spring of the pool: its round plate and the four arrows that close on
    // its middle, sized and coloured here.
    void AddSpringNode(ETCS::RID plate, ETCS::RID a, ETCS::RID b, ETCS::RID c, ETCS::RID d)
    {
        Lock g(mu());
        m_spring_nodes.push_back({ plate, { a, b, c, d } });
        const float wide = KartArena::SpringRadius().ToFloat() * 2.0f;
        verb(plate, "Create", fmt3(wide) + ", 0.012, " + fmt3(wide));
        verb(plate, "SetColor", f4(kSpring[0], kSpring[1], kSpring[2], 1.0f));
        parkNode(plate);
        for (ETCS::RID r : { a, b, c, d })
        {
            verb(r, "Create", "0.9, 0.7, 0.02");
            verb(r, "SetColor", f4(kSpringArrow[0], kSpringArrow[1], kSpringArrow[2], 1.0f));
            parkNode(r);
        }
    }
    // A pad of the pool: its plate, coloured and sized here (the size is the
    // arena's), and the three arrows that run along it.
    void AddPadNode(ETCS::RID plate, ETCS::RID a, ETCS::RID b, ETCS::RID c)
    {
        Lock g(mu());
        m_pad_nodes.push_back({ plate, { a, b, c } });
        groundColour(plate, KartArena::OnPad);
        verb(plate, "Create", fmt3(KartArena::PadWidth().ToFloat()) + ", 0.01, " + fmt3(KartArena::PadLength().ToFloat()));
        parkNode(plate);
        // An arrow lies flat: its mesh's length (+y) along the pad, its depth up.
        for (ETCS::RID r : { a, b, c }) { verb(r, "Create", "1.7, " + fmt3(padArrow().ToFloat()) + ", 0.02"); parkNode(r); }
    }
    // A segment of a tyre's mark: a thin strip on the ground, sized when it
    // is laid; twenty-four to a tyre, ninety-six to a kart, in the order the
    // karts are made.
    void AddMarkNode(ETCS::RID r)
    {
        Lock g(mu());
        m_mark_nodes.push_back(r);
        verb(r, "Create", "0.18, 0.01, 1.0");
        parkNode(r);
    }
    void AddPickupNode(ETCS::RID r) { Lock g(mu()); m_pickup_nodes.push_back(r); parkNode(r); }
    void AddShotNode(ETCS::RID r)   { Lock g(mu()); m_shot_nodes.push_back(r); m_shot_busy.push_back(false); parkNode(r); traceNode(r); }
    void AddBlastNode(ETCS::RID r)  { Lock g(mu()); m_blast_nodes.push_back(r); parkNode(r); }
    void AddSparkNode(ETCS::RID r)  { Lock g(mu()); m_spark_nodes.push_back(r); parkNode(r); traceNode(r); }
    // The next of the fire's meshes, empty: the trees are baked into it (meshFireLocked).
    void AddFireMesh(ETCS::RID r)   { Lock g(mu()); m_fire_meshes.push_back(r); meshFireLocked(m_fire_meshes.size() - 1); }
    // The next shell's own mesh, empty: a burst's tree, bent to its ground, is copied into it (bentCopyLocked).
    void AddBurstMesh(ETCS::RID r)  { Lock g(mu()); m_burst_meshes.push_back(r); }
    // "<tree> <turn degrees> <bends> <steps> <cut> <cut unbent>": the latest burst's tree, for a test.
    std::string LastBurst()         { Lock g(mu()); return m_last_burst.empty() ? std::string("-") : m_last_burst; }
    // The slicks on the ground, a line each: "<x> <z> <reach> <heat> <lit tick, -1 not lit>
    // <lit x> <lit z> <flash heat>" -- its heat against what lights it (THE OIL'S FIRE).
    // "-" when there are none.
    std::string Slicks()
    {
        Lock g(mu());
        std::string out;
        for (const Shot& s : m_shots)
        {
            if (s.kind != KartArms::OilShot) continue;
            out += fmt3(s.x.ToFloat()) + " " + fmt3(s.z.ToFloat()) + " " + fmt3(s.reach.ToFloat()) + " " + fmt3(s.heat.ToFloat()) + " "
                 + std::to_string(s.lit) + " " + fmt3((s.x + s.lx).ToFloat()) + " " + fmt3((s.z + s.lz).ToFloat()) + " "
                 + fmt3((oilMassOf(s) * oilFlash()).ToFloat()) + "\n";
        }
        return out.empty() ? std::string("-") : out;
    }
    void AddSmokeNode(ETCS::RID r)  { Lock g(mu()); m_smoke_nodes.push_back(r); parkNode(r); traceNode(r); }
    // The weapons' effects (fxLocked's comment): a ball each, and a ring with the mesh this battle bakes for it.
    void AddFxNode(ETCS::RID r)     { Lock g(mu()); m_fx_nodes.push_back(r); m_fx_busy.push_back(false); parkNode(r); traceNode(r); }
    void AddRingNode(ETCS::RID r, ETCS::RID mesh)
    {
        Lock g(mu());
        bakeRingLocked(mesh);
        m_ring_nodes.push_back(r); m_ring_busy.push_back(false); parkNode(r);
    }
    void AddBoardRow(ETCS::RID r)
    {
        Lock g(mu());
        verb(r, "SetPosition", std::to_string(80) + ", " + std::to_string(96 + 26 * static_cast<int>(m_board.size())));
        verb(r, "SetHidden", "1");
        m_board.push_back({ r, std::string(), false });
    }
    // The arena is made: the first map out, the lobby open. Until then the
    // battle has no maps to offer (Maps) and takes no settings: a page that
    // lists them the moment the first is added would let a round start on an
    // arena half made, and this would then put the first map back under it.
    void Ready()
    {
        Lock g(mu());
        m_ready = true;
        mapLocked(0, firstLayout(0));
        respawnAllLocked();
        ETCS::Cross();   // a stream of the host's waits for the arena (ReadyConcrete)
    }

    // ── sessions (KartSession.h); a battle adds its note ─────────────────

    void Practice(const std::string& name) { Session::Practice(name); Lock g(mu()); m_note.clear(); }
    bool Host(const std::string& name)
    {
        if (!Session::Host(name)) return false;
        Lock g(mu()); m_note.clear();
        ETCS_LOG("KartBattle", "hosting a battle as " << name);
        return true;
    }
    bool Join(const std::string& name, const std::string& owner)
    {
        if (!Session::Join(name, owner)) return false;
        Lock g(mu()); m_note.clear();
        ETCS_LOG("KartBattle", "joining " << owner << "'s battle as " << name);
        return true;
    }
    void Leave() { Session::Leave(); Lock g(mu()); m_note.clear(); }

    // ── the public lobbies, and this one among them ──────────────────────
    //
    // The list is the hall's (NetworkProvider/Lobby.h: the names that carry
    // `kart` and `open`), asked for when the menu's page opens or is refreshed
    // and drawn on that page. Searching it is this runtime's alone. The hall is
    // reached and asked by verbs on entities the script made, on the script's
    // own thread (kart_lobbies.etcs): a frame never waits on the network.

    struct Hosted { std::string name; int players = 0, places = 0; };

    // The menu's dealings with the public lobbies: it serves the list, and returns
    // once this battle has joined one on it, linked by `link` and seated, or when
    // it is told to stop. A lobby that does not answer leaves this battle as it
    // was, alone.
    void Lobbies(ETCS::RID session, ETCS::RID peer, ETCS::RID hall, ETCS::RID link, const ETCS::SignalContext& ctx)
    {
        // The list's links say a made-up name of their own: a server takes one link
        // of a name, and a guest taken before may still hold the session's.
        std::random_device rd;
        char mine[16];
        std::snprintf(mine, sizeof mine, "driver-%04x", static_cast<unsigned>(rd() & 0xFFFF));
        bool met = false;
        while (!kart_told(ctx))
        {
            const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
            bool fetch = false;
            std::string pick;
            {
                Lock g(mu());
                pick = std::exchange(m_pick, std::string());
                fetch = std::exchange(m_fetch, false);
            }
            if (!pick.empty())
            {
                if (joinPicked(pick, mine, session, hall, link, ctx)) return;   // the links are the guest's now
                continue;
            }
            if (!fetch) { ETCS::WaitCrossing(seen); continue; }
            std::vector<Hosted> open;
            std::string trouble;
            if (!met)
            {
                const std::string was = ask(session, "Name", "", ctx);
                ask(session, "SetName", mine, ctx);
                met = !ask(session, "Hall", std::to_string(peer) + " " + std::to_string(hall), ctx).empty();
                ask(session, "SetName", was, ctx);
            }
            if (!met) trouble = "no hall answered -- sign in, then refresh";
            for (size_t from = 0; met && open.size() < kListed; )
            {
                std::istringstream in(ask(hall, "Find", std::to_string(from) + " kart open", ctx));
                size_t all = 0;
                const size_t had = from;
                if (!(in >> all)) { trouble = "the hall did not answer -- refresh"; break; }
                for (Hosted o; in >> o.name; ++from)
                {
                    std::string address;
                    if (!(in >> address >> o.players >> o.places)) break;
                    open.push_back(o);
                }
                if (from >= all || from == had) break;
            }
            Lock g(mu());
            m_open = std::move(open);
            m_browse_said = trouble;
            m_asked = true;
        }
        verb(peer, "Close", "");   // the list's link to the hall
    }
private:
    bool joinPicked(const std::string& owner, const std::string& mine, ETCS::RID session, ETCS::RID lobby, ETCS::RID link,
                    const ETCS::SignalContext& ctx)
    {
        std::string label = mine;
        {
            Lock g(mu());
            const int i = slotOf(m_me);
            const std::string own = i >= 0 ? m_slots[static_cast<size_t>(i)].name : std::string();
            if (!own.empty() && own != owner) label = own;
        }
        // The link says that name too: a host takes one guest of a name.
        ask(session, "SetName", mine, ctx);
        if (said(ask(session, "Join", owner + " " + std::to_string(lobby) + " " + std::to_string(link), ctx))
            && Join(label, owner)) return true;
        verb(link, "Close", "");
        Lock g(mu());
        noteLocked(owner + " did not answer");
        return false;
    }
public:
    // ── what a session asks of a battle ──────────────────────────────────

    static constexpr int kHz = 50, kMaxCatchUp = 12, kSnapEvery = 250;   // steps a second; at once; between hashes

    bool EnterConcrete(const ETCS::Buffer& input) { return TakeInputLocked(input); }
    bool ApplyConcrete(const std::string& author, const std::string& line) { return applyLocked(author, line); }
    void RestartConcrete() { resetLocked(replayingLocked()); }
    void StepConcrete() { stepLocked(); }
    std::string HashConcrete() { return hashLocked(); }
    // Nothing of a host's before the arena is made: it would be read against no maps and no vehicles.
    bool ReadyConcrete() const { return m_ready; }
    void ResyncedConcrete(uint64_t at)
    {
        ETCS_LOG("KartBattle", "this battle differed from the host's at " << at << " -- replayed, and the same again");
        noteLocked("the battle differed from the host's -- put right");
    }
    void DiffersConcrete(uint64_t at, const std::string& mine, const std::string& theirs)
    {
        ETCS_LOG("KartBattle", "this battle (" << mine << ") is not the host's (" << theirs << ") at " << at);
        noteLocked("the battle differs from the host's at " + std::to_string(at));
    }
    void EndedConcrete() { noteLocked("the battle is over -- " + m_owner + " closed it"); }
    void FullConcrete(const std::string& who) { noteLocked(who + " found no place left"); }
    void LostConcrete()  { noteLocked("lost " + m_owner + "'s battle"); }
    void ArrivedConcrete(const std::string& who) { noteLocked(labelLocked(who) + " is here"); }
    void DepartedConcrete(const std::string& who) { if (who != m_owner) noteLocked(labelLocked(who) + " left"); }

    // ── the host's lobby and round, as lines ─────────────────────────────

    // The next round's map (by name) and length in seconds -- in the lobby
    // only. Choosing a map made from a seed gives it a new seed; the same map
    // again keeps the one it has (Reroll gives a new one).
    bool Configure(const std::string& map, uint32_t secs)
    {
        Lock g(mu());
        const int m = mapIndex(map);
        if (!m_authority || !m_ready || m < 0) return false;
        return configLocked(m, secs, m != m_map);
    }
    bool Reroll()
    {
        Lock g(mu());
        if (!m_authority || !m_ready || m_defs.empty() || !m_defs[m_map].generated) return false;
        return configLocked(m_map, m_round_secs, true);
    }
    bool StartRound()
    {
        Lock g(mu());
        return m_authority && m_ready && roundLocked();
    }
    bool Abandon()
    {
        Lock g(mu());
        return m_authority && takeLocked(m_me, "abandon");
    }
    bool Give(const std::string& who, const std::string& weapon, const std::string& where)
    {
        Lock g(mu());
        // Named as people name them; the line names the seat.
        const int i = slotNamedLocked(who);
        if (!m_authority || i < 0) return false;
        return takeLocked(m_me, "give " + m_slots[i].driver + " " + weapon + (where.empty() ? "" : " " + where));
    }

    /*
     * A KEY from the window (GLFW codes). In a round: W/S (or up/down) the
     * pedal, A/D (or left/right) the wheel, Space the trigger -- a change of
     * any is a `drive` input -- and, for the host, Esc abandons the round. A
     * turns the kart to the picture's left and D to its right, which is the
     * wheel's -1 and +1 (the camera's right is up x forward: +x for a kart
     * heading +z); SetInvert swaps the two keys for this runtime alone. Tab
     * holds up the board and Q and E look round the kart (lookLocked), this
     * runtime's alone and no input. In the lobby the keys move
     * the menu instead (menuKeyLocked): up/down choose, left/right change,
     * Enter starts or edits -- the host's the round's settings, everyone's
     * their own colour and name; each change is an input.
     */
    void Key(uint16_t key, bool down)
    {
        Lock g(mu());
        if (key == 258) { m_board_held = down; return; }
        const bool typing = (m_editing || browsingLocked()) && !m_settings && m_phase == Lobby;
        if (!typing && (key == 'Q' || key == 'E'))
        {
            const unsigned bit = key == 'Q' ? 1u : 2u;
            if (down) m_look_keys |= bit; else m_look_keys &= ~bit;
            return;
        }
        if (down && key == kSettingsKey && m_menu_rid && !typing) { m_settings = !m_settings; m_editing = false; return; }
        if (down && m_settings && settingsKeyLocked(key)) return;
        if (down && m_ready && !m_defs.empty() && !m_me.empty())
        {
            if (m_phase == Lobby && menuKeyLocked(key)) return;
            if (m_authority && m_phase == Playing && key == 256) { takeLocked(m_me, "abandon"); return; }
        }
        int bit = key == 0 ? 5 : -1;   // no key: the held ones read again (SetInvert)
        if (key == 'W' || key == 265) bit = 0;
        else if (key == 'S' || key == 264) bit = 1;
        else if (key == 'A' || key == 263) bit = 2;
        else if (key == 'D' || key == 262) bit = 3;
        else if (key == ' ') bit = 4;
        if (bit < 0) return;
        if (bit < 5) { if (down) m_keys |= (1u << bit); else m_keys &= ~(1u << bit); }
        sendKeysLocked();
    }
    // The keys held, said as a `drive` input when what they ask has changed:
    // W or S is the whole pedal, A or D HALF the wheel [his, 2026-12-08: the whole wheel was too twitchy to aim
    // on the light karts] (swapped by invert); a touch stick still reaches all of it;
    // with neither, the page's (Pedal, Wheel -- a stick's, its way as shown).
    void sendKeysLocked()
    {
        int t = ((m_keys & 1) ? kPedalFull : 0) - ((m_keys & 2) ? kPedalFull : 0);
        if (t == 0) t = m_pedal;
        const int right = ((m_keys & 8) ? kKeyWheel : 0) - ((m_keys & 4) ? kKeyWheel : 0);
        int s = m_invert ? -right : right;
        if (s == 0) s = m_wheel;
        const int f = (m_keys & 16) ? 1 : 0;
        if (t == m_sent_t && s == m_sent_s && f == m_sent_f) return;
        m_sent_t = t; m_sent_s = s; m_sent_f = f;
        if (m_me.empty()) return;
        const std::string line = driveLine(t, s, f);
        proposeLocked(line);
    }

    // The wheel's keys swapped, for this runtime alone: the keys held are
    // read again, so a change mid-turn is a `drive` input like any other.
    void SetInvert(bool on)
    {
        Lock g(mu());
        if (m_invert == on) return;
        m_invert = on;
        sendKeysLocked();
    }
    bool Inverted() { Lock g(mu()); return m_invert; }
    // THE PEDAL BY LEVEL, this runtime's: -kPedalFull (all the brake, then
    // reverse) to kPedalFull (all the go), 0 let go -- a touch pad's, where
    // the finger is on it says how far down. W or S held is the whole pedal
    // over it. A `drive` input like the keys'.
    void Pedal(int level)
    {
        Lock g(mu());
        m_pedal = std::max(-kPedalFull, std::min(kPedalFull, level));
        sendKeysLocked();
    }
    // THE WHEEL BY LEVEL, the same: -kWheelFull (all the lock left) to
    // kWheelFull (right), 0 let go -- a touch stick's, how far over it is.
    // Its way is the way it shows: invert swaps the keys, not this.
    void Wheel(int level)
    {
        Lock g(mu());
        m_wheel = std::max(-kWheelFull, std::min(kWheelFull, level));
        sendKeysLocked();
    }

    /*
     * THE SETTINGS: this runtime's own, and none of them the battle's -- no
     * line, nothing hashed: which way the wheel's keys turn, how much road a
     * tyre's mark keeps (drawn only), how fast the look turns, how much smoke
     * a burst leaves (drawn only: thinned, puffsLocked). O opens them
     * over the arena, in a round or in the lobby (whose menu has a button
     * for them too), drawn on the lobby's menu; Setting and Settings are the
     * same for a page, which keeps them for the tab.
     */
    bool Setting(const std::string& name, const std::string& value)
    {
        Lock g(mu());
        return settingLocked(name, value);
    }
    // "invert <0|1> marks <units> look <scale> smoke <share>"
    std::string Settings()
    {
        Lock g(mu());
        return "invert " + std::string(m_invert ? "1" : "0") + " marks " + std::to_string(m_mark_len.ToInt())
             + " look " + fmt3(m_look_speed) + " smoke " + fmt3(m_smoke_share);
    }
    void ShowSettings(bool on) { Lock g(mu()); m_settings = on && m_menu_rid; m_editing = false; }
    // Whether the drawn menu (the lobby's, or the settings) is over the arena: a page hides its pads under it.
    bool MenuUp() { Lock g(mu()); return menuShownLocked(); }
    // Do this runtime's keys drive a kart now: seated in a round under way, no menu over it?
    bool Driving() { Lock g(mu()); return m_ready && !m_me.empty() && m_phase == Playing && !menuShownLocked(); }

    /*
     * LOOKING ROUND THE KART. The eye rides behind the kart; a drag on the
     * arena -- either button, or a finger (the window's left button) -- or Q
     * and E held, swings it round the kart (and a drag up or down, over it):
     * to see beside or behind, or out of a hole the view behind is no good
     * in. Let alone a while -- no drag moving it, though the button or finger
     * is still down -- it drifts back behind the kart (lookLocked). This
     * runtime's alone: where a driver looks is no part of the battle, so no
     * line and nothing hashed.
     */
    void Pointer(const InputEvent& ev)
    {
        Lock g(mu());
        const bool lobby = menuShownLocked();
        switch (ev.action)
        {
            case INPUT_BUTTON_DOWN:
                if (lobby && ev.key == 0) { menuPressLocked(ev.x, ev.y); break; }
                if (lobby || m_look_drag || (ev.key != kLookButton && ev.key != kDragButton)) break;
                m_look_drag = true; m_look_button = ev.key; m_look_x = ev.x; m_look_y = ev.y;
                break;
            case INPUT_MOTION:
                if (lobby) verb(m_menu_rid, "Hover", std::to_string(ev.x) + " " + std::to_string(ev.y));
                if (!m_look_drag) break;
                // Let go outside the window: the platform says it is up.
                if (input_button_state(ev, m_look_button) == 0) { m_look_drag = false; break; }
                turnLookLocked((ev.x - m_look_x) * kLookTurn * m_look_speed, (ev.y - m_look_y) * kLookTurn * m_look_speed);
                m_look_x = ev.x; m_look_y = ev.y;
                break;
            case INPUT_BUTTON_UP:
                if (m_look_drag && ev.key == m_look_button) m_look_drag = false;
                break;
            default: break;
        }
    }
    // A press on the lobby's panel, as a verb (window pixels): what a click does.
    void MenuPress(float x, float y)
    {
        Lock g(mu());
        if (menuShownLocked()) menuPressLocked(static_cast<int>(x), static_cast<int>(y));
    }
    // This runtime's name in the battle, from the page: its `look`, in the lobby.
    bool Rename(const std::string& name)
    {
        Lock g(mu());
        const int i = slotOf(m_me);
        // No name is the seat's label again.
        if (i < 0 || m_phase != Lobby || (!name.empty() && (!validName(name) || nameTakenLocked(i, name)))) return false;
        proposeLocked("look =" + (name.empty() ? std::string() : " " + name));
        return true;
    }
    // "<colour> <name> <palette>", or "-": this runtime's look, for a page.
    std::string Livery()
    {
        Lock g(mu());
        const int i = slotOf(m_me);
        if (i < 0) return "-";
        const Slot& s = m_slots[static_cast<size_t>(i)];
        std::string pal;
        for (int c = 0; c < kPaletteN; ++c) pal += (c ? "," : "") + hexOf(kPalette[c]);
        return std::to_string(s.colour >= 0 ? s.colour : i % static_cast<int>(kMaxKarts)) + " " + nameOfLocked(static_cast<size_t>(i)) + " " + pal;
    }
    // A colour of the palette (-1: the kart's own), for this runtime's kart, in the lobby.
    bool Recolour(int colour)
    {
        Lock g(mu());
        const int i = slotOf(m_me);
        if (i < 0 || m_phase != Lobby || colour < -1 || colour >= kPaletteN) return false;
        proposeLocked("look " + std::to_string(colour) + " =");
        return true;
    }

    // The look as a verb: this far round the kart and over it, in degrees
    // (to the picture's right, and up), as a drag would leave it.
    void Look(float yaw_deg, float pitch_deg)
    {
        Lock g(mu());
        m_look_yaw = m_look_pitch = 0.0f;
        turnLookLocked(yaw_deg * kPi / 180.0f, pitch_deg * kPi / 180.0f);
    }
    // "<eye x> <y> <z> <at x> <y> <z> <look yaw> <pitch> ...": where this
    // runtime's eye is headed (the frame edge eases it there) and the look, in
    // degrees; then "<eye x> <y> <z> <at x> <y> <z>" again, as last shown.
    std::string Eye()
    {
        Lock g(mu());
        float eye[3], at[3];
        viewLocked(eye, at);
        return fmt3(eye[0]) + " " + fmt3(eye[1]) + " " + fmt3(eye[2]) + " " + fmt3(at[0]) + " " + fmt3(at[1]) + " " + fmt3(at[2]) + " "
             + fmt3(m_look_yaw * 180.0f / kPi) + " " + fmt3(m_look_pitch * 180.0f / kPi) + " "
             + fmt3(m_eye[0]) + " " + fmt3(m_eye[1]) + " " + fmt3(m_eye[2]) + " " + fmt3(m_at[0]) + " " + fmt3(m_at[1]) + " " + fmt3(m_at[2]);
    }
    // The frame edge, or a script with no window by hand: what a frame
    // `ms` long does (the host's clock runs with it, as a window's does).
    void Frame(float ms) { Advance(static_cast<double>(ms)); }

    // ── reads ────────────────────────────────────────────────────────────

    // "<tick> <lines> <mode> <me> <slot> <phase> <secs left> <map> <round secs> <layout>"
    // mode: host | guest | practice | idle; phase: lobby | playing | results;
    // layout: the seed of a map made from one, 0 for a hand-made map.
    std::string Status()
    {
        Lock g(mu());
        const char* mode = m_me.empty() ? "idle" : !m_session ? "practice" : m_authority ? "host" : "guest";
        return std::to_string(m_tick) + " " + std::to_string(inputsLocked()) + " " + mode + " "
             + (m_me.empty() ? "-" : labelLocked(m_me)) + " " + std::to_string(slotOf(m_me)) + " " + phaseName() + " "
             + std::to_string(secsLeft()) + " " + mapName(m_map) + " " + std::to_string(m_round_secs) + " "
             + std::to_string(m_layout);
    }
    // One line per kart with a driver, best first:
    // "<slot> <driver> <elims> <deaths> <hp> <weapon> <ammo> <alive|out> <assists>"
    // -- the round's, or in the lobby the last round completed. Eight drivers'
    // lines are more than one answer holds: as many whole lines as fit, and
    // with `from` (>= 0) a page of them from that one on, "<total> <next>"
    // first (<next> == <total>: no more).
    std::string Scores(int from = -1)
    {
        Lock g(mu());
        std::vector<std::string> rows;
        for (size_t i : rankLocked())
        {
            const Slot& s = m_slots[i];
            rows.push_back(std::to_string(i) + " " + nameOfLocked(i) + " " + std::to_string(elimsOf(s)) + " " + std::to_string(deathsOf(s))
                 + " " + std::to_string(s.hp) + " " + KartArms::Name(s.weapon) + " " + std::to_string(s.ammo)
                 + " " + (s.dead_until < 0 ? "alive" : "out") + " " + std::to_string(assistsOf(s)));
        }
        return pageOf(rows, from);
    }
    // A seat's career in this session (Careers' order: the one asked for):
    // "<label> <rounds> <wins> <losses> <draws> <elims> <deaths> <assists>",
    // by seat, by the name shown for it, or by its label; "-" if none.
    std::string Career(const std::string& who)
    {
        Lock g(mu());
        if (who.empty()) return "-";
        auto it = m_careers.find(who);
        if (it == m_careers.end())
        {
            const int i = slotNamedLocked(who);
            if (i >= 0) it = m_careers.find(m_slots[static_cast<size_t>(i)].driver);
        }
        if (it == m_careers.end())
            for (auto c = m_careers.begin(); c != m_careers.end(); ++c) if (c->second.label == who) { it = c; break; }
        return it == m_careers.end() ? std::string("-") : careerRow(it->second);
    }
    // Every career this session has, most wins first (then eliminations less
    // deaths, then rounds, then label), a page from `from`: "<total> <next>\n"
    // then Career's line for each.
    std::string Careers(int from)
    {
        Lock g(mu());
        std::vector<const Tally*> all;
        for (const auto& c : m_careers) all.push_back(&c.second);
        std::stable_sort(all.begin(), all.end(), [](const Tally* a, const Tally* b) {
            if (a->wins != b->wins) return a->wins > b->wins;
            if (a->elims - a->deaths != b->elims - b->deaths) return a->elims - a->deaths > b->elims - b->deaths;
            if (a->rounds != b->rounds) return a->rounds > b->rounds;
            return a->label < b->label;
        });
        std::vector<std::string> rows;
        for (const Tally* c : all) rows.push_back(careerRow(*c));
        return pageOf(rows, from < 0 ? 0 : from);
    }
    // The maps, one name a line, in their order: none until the arena is made (Ready).
    std::string Maps()
    {
        Lock g(mu());
        std::string out;
        if (m_ready) for (const KartArena::Map& m : m_defs) out += m.name + "\n";
        return out;
    }
    // The map in play: "<name> <layout> <blocks> <ramps> <hills> <spawns> <pickups> <pads>
    // <springs> <decks> <pits> <digest>", the digest over every number on it.
    std::string Layout()
    {
        Lock g(mu());
        std::string st;
        auto put = [&st](const Fixed& f) { st += std::to_string(f.raw) + " "; };
        for (const auto& b : m_live.blocks) { put(b.x); put(b.z); put(b.w); put(b.d); put(b.h); st += std::to_string(b.yaw) + "|"; }
        for (const auto& r : m_live.ramps)  { put(r.x); put(r.z); put(r.width); put(r.up); put(r.flat); put(r.down); put(r.height); st += std::to_string(r.yaw) + "|"; }
        for (const auto& k : m_live.hills)  { put(k.x); put(k.z); put(k.radius); put(k.height); st += "|"; }
        for (const auto& p : m_live.pads)   { put(p.x); put(p.z); st += std::to_string(p.yaw) + "|"; }
        for (const auto& p : m_live.springs) { put(p.x); put(p.z); put(p.on); st += "|"; }
        for (const auto& d : m_live.decks)  { put(d.x); put(d.z); put(d.w); put(d.d); put(d.h); st += std::to_string(d.yaw) + "|"; }
        for (const auto& c : m_live.arcs)
        {
            put(c.x); put(c.z); put(c.radius); put(c.width); put(c.up); put(c.flat); put(c.down); put(c.height);
            st += std::to_string(c.from) + " " + std::to_string(c.turn) + "|";
        }
        for (const auto& p : m_live.pits)   { put(p.x); put(p.z); put(p.w); put(p.d); put(p.depth); st += "|"; }
        for (const auto& s : m_live.shapes) { put(s.x); put(s.z); put(s.drop); st += std::to_string(s.yaw) + (s.scenery ? "s " : " ") + std::to_string(s.digest) + "|"; }
        for (const auto& p : m_live.spawns) { put(p.x); put(p.z); }
        for (const auto& p : m_live.pickups) { put(p.x); put(p.z); if (p.up) st += "u"; }
        char d[17];
        std::snprintf(d, sizeof d, "%016llx", static_cast<unsigned long long>(XXH3_64bits(st.data(), st.size())));
        return m_live.name + " " + std::to_string(m_layout) + " " + std::to_string(m_live.blocks.size()) + " "
             + std::to_string(m_live.ramps.size()) + " " + std::to_string(m_live.hills.size()) + " "
             + std::to_string(m_live.spawns.size()) + " " + std::to_string(m_live.pickups.size()) + " "
             + std::to_string(m_live.pads.size()) + " " + std::to_string(m_live.springs.size()) + " "
             + std::to_string(m_live.decks.size()) + " " + std::to_string(m_live.pits.size()) + " " + d;
    }
    // What is wrong with the maps, "<map>: <fault>" a line (KartArena::Faults,
    // and what a map has more of than the pools draw), or "none": the
    // hand-made ones as given, one from a seed as it is in
    // play. A verb's answer is 255 characters: past the lines that fit,
    // "+<n> more".
    std::string Faults()
    {
        Lock g(mu());
        // Every map's, what is wrong before what is only bare: the answer holds a few lines (the log has all).
        std::vector<std::string> all;
        for (size_t i = 0; i < m_defs.size(); ++i)
        {
            KartArena::Map m = m_defs[i];
            if (!m.generated) KartArena::Prepare(m);
            else if (static_cast<int>(i) == m_map) m = m_live;
            else continue;
            std::istringstream lines(KartArena::Faults(m) + "\n" + shortLocked(m));
            for (std::string line; std::getline(lines, line);)
            {
                if (line.empty()) continue;
                ETCS_LOG("KartBattle", "fault: " << m.name << ": " << line);
                all.push_back(m.name + ": " + line + "\n");
            }
        }
        std::stable_partition(all.begin(), all.end(), [](const std::string& l) { return l.find(": bare ") == std::string::npos; });
        std::string out;
        int more = 0;
        for (const std::string& line : all) { if (more == 0 && out.size() + line.size() <= 240) out += line; else ++more; }
        if (out.empty()) return "none";
        if (more) return out + "+" + std::to_string(more) + " more";
        out.pop_back();
        return out;
    }
    std::string Hash()     { Lock g(mu()); return std::to_string(m_tick) + " " + hashLocked(); }
    std::string Note()     { Lock g(mu()); return m_note; }
    // "<x> <y> <z>": where this runtime draws a driver's kart -- between two
    // ticks (showLocked) -- or "-" while it draws the rows or nothing.
    std::string Drawn(const std::string& who)
    {
        Lock g(mu());
        const int i = slotOf(who);
        if (i < 0 || !m_slots[i].shown) return "-";
        const Slot& s = m_slots[i];
        return fmt3(s.drawn[0]) + " " + fmt3(s.drawn[1]) + " " + fmt3(s.drawn[2]);
    }
    // "<slot> <x> <z> <heading x> <heading z> <speed> <hp> <weapon> <ammo> <y> <air|ground> <wheel> <slide>",
    // or "-"; the wheel and the slide (the way across the heading) are + to
    // the picture's right.
    std::string Kart(const std::string& who)
    {
        Lock g(mu());
        const int i = slotNamedLocked(who);
        KartBody* k = i < 0 ? nullptr : body(m_slots[i].body);
        if (!k) return "-";
        const Slot& s = m_slots[i];
        float x, y, z, slide;
        {
            const KartBody& r = *k;
            x = r.x.ToFloat(); y = r.y.ToFloat(); z = r.z.ToFloat();
            Fixed vx, vy, vz;
            r.Velocity(vx, vy, vz);
            slide = (vx * s.hz - vz * s.hx).ToFloat();   // along the heading's across, (hz, -hx)
        }
        return std::to_string(i) + " " + fmt3(x) + " " + fmt3(z) + " " + fmt3(s.hx.ToFloat()) + " " + fmt3(s.hz.ToFloat()) + " "
             + fmt1(speedOf(static_cast<size_t>(i))) + " " + std::to_string(s.hp) + " " + KartArms::Name(s.weapon)
             + " " + std::to_string(s.ammo) + " " + fmt3(y) + " " + (s.air ? "air" : "ground") + " " + fmt3(s.wheel.ToFloat())
             + " " + fmt3(slide) + " " + KartArms::Name(s.spare) + " " + std::to_string(s.spare_ammo) + " " + std::to_string(std::max({ s.slip, s.oil[0], s.oil[1], s.oil[2], s.oil[3] }))
             + " " + std::to_string(s.dagger) + " " + vehicleOf(s).name + " " + fmt3(s.lean.ToFloat()) + " "
             + (s.oil[0] ? "1" : "0") + (s.oil[1] ? "1" : "0") + (s.oil[2] ? "1" : "0") + (s.oil[3] ? "1" : "0");
    }
    // Tyres <name> -- per tyre, fr fl rr rl, "<heat> <rope> <shown> <darkest>": its heat (J), how
    // long its mark's rope is laid behind it, how many segments are drawn,
    // and the darkest (0..1). "-" for nobody.
    std::string Tyres(const std::string& who)
    {
        Lock g(mu());
        const int i = slotNamedLocked(who);
        if (i < 0) return "-";
        const Slot& s = m_slots[i];
        std::string out;
        for (int t = 0; t < 4; ++t)
        {
            const Trail& tr = s.trail[t];
            Fixed rope = tr.run_d;
            int shown = 0, darkest = 0;
            for (const MarkSeg& g : tr.segs)
            {
                rope += g.len;
                if (g.node >= 0) { ++shown; darkest = std::max(darkest, g.level); }
            }
            KartBody* c = body(s.wheels[t]);
            const float heat = c ? c->Heat().ToFloat() : 0.0f;
            out += (t ? " " : "") + fmt3(heat) + " " + fmt3(rope.ToFloat()) + " " + std::to_string(shown) + " "
                 + fmt3(static_cast<float>(darkest) / 8.0f);
        }
        return out;
    }
    // ── the frame edge ──────────────────────────────────────────────────

    void Advance(double dt_ms)
    {
        Lock g(mu());
        clockLocked(dt_ms);   // the host's time is the battle's: on a guest, nothing
        showLocked(dt_ms);
        cameraLocked(dt_ms);
        barsLocked();
        sayPosesLocked();
        cardLocked(dt_ms);
        boardLocked();
        garageLocked();
        menuLocked();
    }

private:
    static constexpr int kMarkNodes = 32;   // a tyre's drawn segments at most: bits of a 64-bit mask
    static_assert(kMarkNodes > 0 && kMarkNodes < 64, "a tyre's nodes are bits of Trail::used");
    // Every node of a tyre in use. Not (1u << kMarkNodes) - 1: at 32 that shift
    // is past a 32-bit word, undefined, and a compiler may drop the code it guards
    // (the web's did: no mark was ever drawn).
    static constexpr uint64_t kMarkAll = (uint64_t(1) << kMarkNodes) - 1u;
    // THE OPEN RUN'S OWN NODE [his ask 2026-12-08: the mark ended a segment behind the tyre, a gap that flickered]:
    // the last of a tyre's nodes is never laid; it is redrawn every step from the open run's start to just past the tyre.
    static constexpr int kMarkLive = kMarkNodes - 1;
    static constexpr uint64_t kMarkLaid = kMarkAll & ~(uint64_t(1) << kMarkLive);
    /*
     * A TYRE'S MARK: the road it ran, as segments laid where it ran them and
     * left there, newest first, each as dark as what the tyre shed over it
     * (a level, 0..8; 0 is laid but not drawn). A segment is laid when the
     * way turns, the darkness changes, the tyre leaves or meets the ground,
     * or it is long enough -- so a reversal is a segment's end, and nothing
     * already laid moves. A rope of fixed length: past the settings' length of road
     * the oldest goes, so going on, either way, wipes it from the far end.
     * Derived from the rows (the tyres' heat), so the same everywhere, but
     * drawn only: not in the hash.
     */
    struct MarkSeg { Fixed x0, y0, z0, x1, y1, z1, len; int level = 0; int node = -1; };
    struct Trail
    {
        std::deque<MarkSeg> segs;
        Fixed    sx, sy, sz;                       // where the open run starts: the last segment's end
        Fixed    hx, hy, hz;                       // where the tyre touched last tick
        Fixed    run_e, run_d;                     // shed and road in the open run
        Fixed    dx, dz;                           // the open run's way, as its first step went
        int      run_level = 0;
        bool     touched = false, air = false;
        uint32_t seq = 0;                          // segments laid: which lift a new one takes
        uint64_t used = 0;                         // the tyre's drawn segments' nodes in use, a bit each (kMarkNodes < 64)
    };
    // A kart's pose as one tick left it -- the body's (x y z, qw qx qy qz),
    // each wheel's (in the body's frame), the heading -- for drawing between
    // ticks (showLocked). Floats: a picture's numbers.
    static constexpr int kSeen = 32;   // a guest may draw this far behind (half a second): ticks come as the wire brings them
    static constexpr double kSlackWant = 1.25;     // ...the least lead it keeps on the newest tick
    static constexpr double kSlackRise = 0.0005;   // ...and how fast that lead creeps back up, ticks a millisecond
    struct Seen { uint64_t tick = 0; float body[7] = {}, wheel[4][7] = {}; float hx = 0.0f, hz = 1.0f; };
    // A shot's, a spark's, an effect's or a puff's node, drawn between ticks
    // as a kart is (showLocked): the poses its last ticks left it in.
    struct Traced { ETCS::RID node = 0; uint64_t tick[kSeen] = {}; float pose[kSeen][7] = {}; bool shown = false; };
    struct Slot
    {
        ETCS::RID   body = 0;
        ETCS::RID   wheels[4] = { 0, 0, 0, 0 };   // fr fl rr rl: drawn, placed by the battle
        ETCS::RID   bar_back = 0, bar_fill = 0;   // the HP bar: this runtime's to turn
        std::string driver;
        int         colour = -1;                   // its `look`: a place in the palette, -1 its own
        std::string name;                          // its `look`: shown for it; empty, its label
        int         ride = 0;                      // its vehicle: a place in m_vehicles, or kOwnRide its build
        Fixed       lean;                          // its body's roll into the turn, rad (+ to the picture's right)
        Fixed       lean_hold;                     // 0..1: up while a wheel is held, down while none (leanBuild, leanSettle)
        std::string made_body, made_tyre;          // the pool's extents, "w, h, d": the kart's
        std::vector<ETCS::RID> parts;              // nodes held in the body's frame, one a part of what it drives (dressLocked)
        size_t      dressed = 0;                   // ...how many of them are in use
        ETCS::RID   team = 0;                      // the material of its driver's colour
        ETCS::RID   shadow = 0, shadow_mesh = 0;       // its shadow and what that alone draws (shadeLocked)
        bool        shadow_shown = false;              // drawn, not state
        Fixed       shadow_wheel;                      // how far its front wheels were turned when it was filled
        Fixed       made_volume;                   // the pool's body's: a vehicle's mass is its volume over this
        int         thr = 0, steer = 0, fire = 0;   // the pedal's level (kPedalFull a key), the wheel's (kWheelFull), the trigger
        int         press = 0;                     // a press of the trigger the tick has not yet seen
        Fixed       wheel;                         // radians, + turns toward (hz, -hx): the picture's right
        Fixed       wheel_ease;                    // how far a held wheel has eased: 0 at the press, 1 at twice the lock
        int         steer_held = 0;                // the way the wheel was being turned last tick
        Fixed       hx, hz;                        // the heading, level (the body is tilted to the ground)
        Fixed       vy;                            // up: the ground's pace under it, or a flight's
        bool        air = false;                   // off the ground
        Fixed       sgx, sgz;                      // the slope it last stood on: its tilt in the air
        Fixed       px, pz;                        // where the step found it: a wall of ground puts it back
        int         hp = kFullHp;
        uint8_t     weapon = KartArms::None, ammo = 0;
        uint8_t     spare = KartArms::None, spare_ammo = 0;   // the second one carried (KartArms.h)
        int         cooldown = 0, boost = 0;
        int         slip = 0;                      // ticks of no grip at all (the rim's scree): every tyre as oiled
        int         oil[4] = { 0, 0, 0, 0 };       // ticks of oil still on each tyre, fr fl rr rl
        int         out_ticks = 0;                 // ticks beyond the walls, on end
        int         dagger = 0;                    // ticks of the smoke's dagger left
        int         dagger_fx = -1;                // its blade: drawn, not state
        int         drips = 0, drip_in = 0;        // oil still to drip behind it, and the ticks to the next drop
        Fixed       kx, kz;                        // a shockwave's throw the drive has not yet taken
        int         elims = 0, deaths = 0;         // this round's
        int         last_elims = 0, last_deaths = 0;   // the last round completed's: the lobby's
        int         assists = 0, last_assists = 0;     // ...and its assists: another's elimination it hurt toward
        int64_t     hurt[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };   // by slot: the tick each last hurt this kart, -1 never (kAssistTicks)
        int64_t     dead_until = -1;               // the tick it comes back; -1 alive
        int64_t     ram_safe = 0;                  // rammed: not again before this tick
        int         killer = -1;                   // who took it out last
        int         shown_hp = -1, shown_band = -1; bool bar_shown = false;   // drawn, not state
        // The tyres: Causal members of the body (kart_car.etcs), anchored in
        // its frame; their rows as made, every restart starts there.
        Fixed       tyre_heat[4];                  // each tyre's heat as the drive left it: the tick emits from it
        Trail       trail[4];                      // each tyre's mark: drawn, not state
        // The poses its last few ticks left, to draw it between two of them
        // (showLocked): drawn, not state.
        Seen        seen[kSeen];
        bool        shown = false;                 // drawn at a blend (ShowAt), not its rows
        float       drawn[3] = { 0.0f, 0.0f, 0.0f }, drawn_hx = 0.0f, drawn_hz = 1.0f;   // ...where, and facing
        uint64_t    drawn_at = 0;                  // ...as of this tick (a stale one is not followed: drawnFresh)
    };
    struct Pickup { Fixed x, y, z; int64_t back = 0; ETCS::RID node = 0; };
    // A seat's record over a session's rounds (careersLocked), or what it did
    // in one it left (m_round_gone): the label last shown for it, and counts.
    struct Tally { std::string label; int rounds = 0, wins = 0, losses = 0, draws = 0, elims = 0, deaths = 0, assists = 0; };
    static constexpr int kSmokePuffs = 10;         // a smoke bomb's ring
    struct Shot
    {
        uint8_t kind = 0; int owner = -1;
        Fixed x, y, z, vx, vy, vz;
        int life = 0, armed = 0, node = -1;
        int fx = -1, ring = -1, slick = -1;        // a slick's node (flat, or draped), a shockwave's: drawn, not state
        Fixed reach;                               // a slick's: how far out it is oil
        Fixed bed;                                 // a slick's: the ground at its middle
        // A slick's fire (THE OIL'S FIRE): the heat it holds, the tick it lit at (-1 not
        // lit) and where, off its middle -- state, in the hash. When its flames were
        // last drawn: drawn, not state.
        Fixed heat;
        int64_t lit = -1;
        Fixed lx, lz;
        int64_t flamed = -1;
        int cloud[kSmokePuffs];                    // a smoke's ring of puffs: drawn, not state
        Shot() { for (int& c : cloud) c = -1; }
    };
    struct BoardRow { ETCS::RID rid; std::string text; bool shown; };
    struct PadNodes { ETCS::RID plate = 0; ETCS::RID arrow[3] = { 0, 0, 0 }; };
    struct SpringNodes { ETCS::RID plate = 0; ETCS::RID arrow[4] = { 0, 0, 0, 0 }; };
    enum Phase { Lobby, Playing, Results };
    static constexpr int kPaletteN = 10;
    // The palette a `look` picks from: the karts' own eight, then two more.
    static constexpr float kPalette[kPaletteN][3] = {
        { 0.86f, 0.18f, 0.16f }, { 0.18f, 0.42f, 0.88f }, { 0.95f, 0.80f, 0.15f }, { 0.20f, 0.70f, 0.30f },
        { 0.95f, 0.50f, 0.10f }, { 0.60f, 0.30f, 0.80f }, { 0.20f, 0.80f, 0.85f }, { 0.92f, 0.92f, 0.90f },
        { 0.93f, 0.40f, 0.66f }, { 0.20f, 0.20f, 0.23f } };

    static constexpr size_t   kMaxKarts   = 8;
    static constexpr uint64_t kBatch      = 2;
    static constexpr int      kFullHp     = 100;
    static constexpr int      kRespawn    = 3 * kHz;
    static constexpr int      kPickupBack = 8 * kHz;
    static constexpr int      kResults    = 6 * kHz;
    // AN ASSIST: having hurt a kart in the ten seconds before someone else
    // took it out (or the arena did).
    static constexpr int      kAssistTicks = 10 * kHz;
    static_assert(kMaxKarts <= 8, "Slot::hurt holds a tick per kart");
    // The careers this battle keeps (Career): this many seats at most; past
    // it, the one with the fewest rounds that is not seated makes room.
    static constexpr size_t   kCareers    = 64;
    // The eye's boom behind and over the kart, and the look that swings it.
    static constexpr float    kPi         = 3.14159265f;
    static constexpr float    kBoom       = 8.32f * 0.7f;   // its length: 7.5 behind and 3.6 over a full-sized kart, at kartScale()
    static constexpr float    kBoomRise   = 0.4475f;   // and that angle over the ground
    static constexpr int      kBoomSteps  = 32;        // the points along it tried against the ground: a quarter unit apart
    static constexpr double   kSwingMs = 120.0;                    // the boom's swing after the kart
    static constexpr double   kEyeInMs = 60.0, kEyeOutMs = 250.0;   // the boom's clear share eased in, and back out
    static constexpr float    kBoomGap    = 0.25f;     // what it keeps between it and anything solid
    static constexpr float    kEyeRoom    = 0.09f;     // ...and never less: the eye to the corners of its near edge (kart_play.etcs's lens, in a wide window)
    static constexpr float    kBoomFoot   = 0.9f * 0.7f;    // where it starts over the kart's middle: its top, at kartScale()
    static constexpr float    kClearInPerMs = 1.0f / 200.0f;   // the most of it the eye comes in a millisecond: never a jolt
    static constexpr float    kBoomFew    = 0.4f;      // less clear than this, and the boom lifts instead...
    static constexpr float    kLiftMost   = 1.1f;      // ...by up to this (radians: from straight over the kart)
    static constexpr double   kLiftUpMs = 90.0, kLiftDownMs = 500.0;
    static constexpr float    kLiftSpare  = 0.03f;     // ...and a little more than it needs, not grazing what it clears   // ...eased up quickly, and back down slowly
    static constexpr uint16_t kLookButton = 1;         // the right button
    static constexpr uint16_t kDragButton = 0;         // the left, and a finger on a touch screen
    static constexpr float    kLookTurn   = 0.006f;    // radians a pixel dragged (golf's orbit)
    static constexpr uint16_t kSettingsKey = 'O';      // opens and shuts the settings
    static constexpr double   kLookKeyRate = 2.0;      // radians a second, Q or E held
    static constexpr float    kLookDown   = -0.35f, kLookUp = 0.95f;   // the boom from nearly level to nearly overhead
    static constexpr double   kLookHoldMs = 700.0, kLookBackMs = 1500.0;
    // The ground's colours, the battle's to give (AddGroundNode, AddSlabNode,
    // AddDomeNode): a mark is drawn between the ground's own and the tyre's.
    static constexpr float kGround[6][3] = { { 0.30f, 0.31f, 0.33f }, { 0.72f, 0.52f, 0.30f }, { 0.33f, 0.52f, 0.27f },
                                             { 0.13f, 0.20f, 0.36f }, { 0.50f, 0.55f, 0.66f }, { 0.22f, 0.21f, 0.24f } };
                                             // floor, ramp, hill, pad, deck, a pit's floor
    // ...and which of two is seen where they are level, as a floor's edge is with
    // the pit's wall under it: the higher. None is over 0, so what is laid on them
    // (a pad, a mark, a shadow) is seen on every one.
    enum GroundOrder { kFloorOrder = -5, kPitWallOrder = -4, kDeckOrder = -3, kBlockOrder = -2, kRampOrder = -1, kShapeOrder = 0 };
    static constexpr float kPitWall[3] = { 0.15f, 0.15f, 0.17f };
    static constexpr float kShell[3]   = { 0.93f, 0.84f, 0.76f };   // scenery shapes (AddScenery): shell, bone
    static constexpr float kLava[3]    = { 0.95f, 0.36f, 0.08f };
    static constexpr float kSpring[3] = { 0.42f, 0.12f, 0.34f }, kSpringArrow[3] = { 1.0f, 0.82f, 0.25f };
    static constexpr float kTyre[3] = { 0.06f, 0.06f, 0.07f };
    static constexpr float kColors[kMaxKarts][3] = {
        { 0.86f, 0.18f, 0.16f }, { 0.18f, 0.42f, 0.88f }, { 0.95f, 0.80f, 0.15f }, { 0.20f, 0.70f, 0.30f },
        { 0.95f, 0.50f, 0.10f }, { 0.60f, 0.30f, 0.80f }, { 0.20f, 0.80f, 0.85f }, { 0.92f, 0.92f, 0.90f } };

    static Fixed F(int64_t n, int64_t d = 1) { return Fixed::FromInt(n) / Fixed::FromInt(d); }
    static Fixed dt()        { return F(1, kHz); }
    struct Vehicle;   // below: what the numbers that follow are the kart's of
    // A part of a vehicle's look, as the modeller states one: a shape, a
    // material, where (metres, y 0 the ground, +z ahead), its half extents,
    // its colour, its turn.
    struct VPart
    {
        std::string shape = "box", material = "-";
        Fixed x, y, z, hx, hy, hz, r, g, b, a, qw = Fixed::One(), qx, qy, qz;
        bool  team = false;      // in the team's colour, whatever its own says
        Fixed round;             // its corners as drawn and as hit; 0 a plain box, or its own shape
    };
    // A modeller's part at the karts' scale: kept as said (a full-sized kart's
    // metres), taken at kartScale() where it is measured, drawn or pictured.
    static VPart atScale(const VPart& p)
    {
        VPart s = p;
        s.x = p.x * kartScale(); s.y = p.y * kartScale(); s.z = p.z * kartScale();
        s.hx = p.hx * kartScale(); s.hy = p.hy * kartScale(); s.hz = p.hz * kartScale();
        return s;
    }
    struct PartShape { std::string name; ETCS::RID mesh = 0; Fixed fill; };   // AddPartShape
    struct Material { std::string name; Fixed density; };                     // AddMaterial
    // One of a pool, and what it is made as now: a Material's r g b a, or a round
    // box's half extents and its corners' round (pooledLocked).
    using Made = std::array<Fixed, 4>;
    struct Pooled { ETCS::RID rid = 0; Made as{ F(-1), F(-1), F(-1), F(-1) }; };
    /*
     * THE PEDAL: slow off the line, then as it always was -- quick, and less
     * the nearer the top, the launch's push falling with speed, never below
     * pull(). Over the first 30% of the top the push eases (smoothstep) from
     * startPush up to that curve, so the first few units of speed take about
     * a second; from there on it is the old pedal, a little over half a
     * second later: the slide speed of a full lock (16 or so) at about 3.5 s,
     * the top at about 6.4 s and 83 units -- reached, and drifted at.
     */
    static Fixed launch()    { return F(10); }
    static Fixed pull()      { return F(2); }
    static Fixed startPush() { return F(5, 2); }
    static Fixed topSpeed()  { return F(22); }
    static Fixed boostSpeed(){ return F(30); }
    static Fixed boostPush() { return F(18); }
    static Fixed pushAt(const Vehicle& c, Fixed v, Fixed top)
    {
        const Fixed u = v.IsPositive() ? v / top : Fixed::Zero();
        const Fixed p = c.launch * (Fixed::One() - u);
        const Fixed full = p > c.pull ? p : c.pull;
        if (!(u < F(3, 10))) return full;
        const Fixed e = u / F(3, 10), ease = e * e * (F(3) - F(2) * e);
        return c.start + (full - c.start) * ease;
    }
    static Fixed brake()     { return F(20); }
    static Fixed reverseAcc(){ return F(5); }
    static Fixed reverseTop(){ return F(6); }
    static Fixed coast()     { return F(6, 10); }
    static Fixed wheelLock() { return F(45, 100); }   // the lock standing still: where a press puts the wheel at once
    static Fixed steerJump() { return F(1, 2); }      // of the lock: where a press puts the wheel at once
    static Fixed steerEase() { return F(3, 2); }      // s: a hold eases the wheel on from there to twice the lock in this long
    static Fixed steerBack() { return F(3); }         // rad/s: back toward the middle, let go
    // The lock at a speed: the full lock standing still, less the faster the
    // kart goes, so the turn a press gives at speed (speed x lock /
    // wheelbase) stays near 1.7 to 1.9 rad/s from 16 u/s up instead of
    // growing with it. A long hold doubles it.
    static Fixed lockAt(const Vehicle& c, Fixed speed) { return c.lock / (Fixed::One() + speed.Abs() / F(10)); }
    /*
     * THE KART'S SCALE, against the world it drives in. Every vehicle's own
     * numbers (Tune's body, tyre, tyres, wheelbase, reach; a modeller's parts)
     * are said in a full-sized kart's metres and taken at this share, and so
     * are the defaults below; the pool's bodies and wheels are made at it
     * (kart_car.etcs, kart_wheel.etcs). So the maps are as they were -- every
     * jump, gap and deck tuned to the karts' speeds in the world's units still
     * is -- and every road, ramp and tunnel is wider to a kart by its inverse.
     * Speeds, weapons and the world are not scaled.
     */
    static Fixed kartScale() { return F(7, 10); }
    // ...and back: a length as a vehicle keeps it, said again in a full-sized kart's metres --
    // what every writer of a vehicle's numbers says (tuneValuesOf, partsText), so reading them again does not take the share twice.
    static Fixed fullSized(Fixed f) { return f / kartScale(); }
    static Fixed wheelbase() { return F(16, 10) * kartScale(); }
    // The tyres across: the most they pull a slide out (u/s/s), and less
    // with the brake on -- past it the kart slides. A full lock at 16 u/s
    // asks ~28, at the top ~42, so it drifts; at 12 u/s it still bites.
    static Fixed grip()      { return F(20); }
    static Fixed brakeGrip() { return F(10); }
    // What a slide costs, of the speed the tyres' pull would take with it:
    // a quarter while the way is up to ~35 degrees off the heading (`off`
    // is that angle's sine), rising to all of it full sideways -- so a drift
    // keeps its speed and a kart knocked sideways still stops.
    static Fixed slideCost(const Vehicle& c, Fixed off)
    {
        const Fixed free = c.slide_free, least = c.slide_least;
        if (off <= free) return least;
        return Fixed::Min(Fixed::One(), least + (Fixed::One() - least) * (off - free) / (Fixed::One() - free));
    }
    /*
     * A VEHICLE: every number the drive reads. The first is the kart, the
     * numbers above as they always were; a vehicle script adds another and
     * tunes it (kart_vehicle_*.etcs: AddVehicle, Tune), and a
     * driver picks one in the lobby -- a `ride` input, so every runtime drives
     * the same. The boxes its body is drawn with, and its tyres, are what it
     * meets the world with (hullOf).
     */
    struct VBox { Fixed x, y, z, w, h, d; };   // in the body's unit box
    struct Vehicle
    {
        std::string name = "kart";
        Fixed start = startPush(), launch = KartBattle::launch(), pull = KartBattle::pull(), top = topSpeed();
        Fixed boost_top = boostSpeed(), boost_push = boostPush();
        Fixed brake = KartBattle::brake(), rev_acc = reverseAcc(), rev_top = reverseTop(), coast = KartBattle::coast();
        Fixed lock = wheelLock(), jump = steerJump(), ease = steerEase(), back = steerBack();
        Fixed base = wheelbase();
        Fixed grip = KartBattle::grip(), brake_grip = brakeGrip();
        Fixed slide_free = F(574, 1000), slide_least = F(1, 4);
        int   tyres = 4;                       // 2: in line, the front pair and the rear pair one each
        Fixed side = tyreSide(), ahead = tyreAhead();
        std::string body, tyre;                // "w, h, d" Created on the body and each tyre; empty: as the pool made them
        Fixed wide = F(11, 10) * kartScale(), high = F(4, 10) * kartScale(), deep = F(2) * kartScale();   // the body, as `body` said or its parts make it
        Fixed tyre_d = F(46, 100) * kartScale(), tyre_w = F(24, 100) * kartScale();   // the tyre's diameter and width, as `tyre` said
        Fixed volume;                          // the body's; it weighs its share of the pool's (0: the pool's own)
        Fixed drop = F(3, 100) * kartScale(); // the tyres' centres below the body's
        Fixed ride = kartY();                  // the body's centre over the ground: on its tyres
        Fixed reach = kartR();                 // how far from its centre a blast's edge or a shockwave's finds it
        Fixed mass;                            // what it weighs, from its parts; 0: its body's volume at the kart's density
        std::string from;                      // a build's: the arena vehicle it is made from
        std::vector<VPart> parts;              // its look as modelled (partsOf)
        Fixed lean;                            // of the turn's lean, 0 none: a rolled body (poseLocked)
        int   ram = 20;                        // a ram's damage, boosting at speed
        std::vector<VBox> boxes;               // the boxes its body is; none: all of it
        Fixed rounded;                         // ...with corners this round (the kart's own)
        KartHull hull;                         // of all that (hullLocked)
    };
    // The most a body leans, and how quickly it can move (rad, per s): a
    // swing from one side to the other. How far it may lean grows with how
    // long a wheel is held -- none to all of it over leanBuild() s, eased --
    // and with none held falls back over leanSettle().
    static Fixed leanMost() { return F(85, 100); }
    static constexpr int kWheelFull = 8;   // the wheel's levels each way: a stick reaches all of them
    static constexpr int kKeyWheel  = kWheelFull / 2;   // what A or D gives: half the lock [his, 2026-12-08]
    static constexpr int kPedalFull = 8;   // the pedal's levels each way: a key is all of them
    // How much of a kart is on oil, 0..1: its tyres with oil on them over
    // the tyres it has (a bike's two: the pair each stands for), all of
    // them on the scree.
    static Fixed oiledLocked(const Slot& s, const Vehicle& c)
    {
        if (s.slip > 0) return Fixed::One();
        int n = 0, of = 0;
        for (int t = 0; t < 4; ++t) if (tyreShown(c, t)) { ++of; n += s.oil[t] > 0; }
        return F(n, of);
    }
    static Fixed leanPace() { return F(8); }
    static Fixed leanBuild() { return F(1, 5); }
    static Fixed leanSettle() { return F(1, 2); }

    // A PAD pushes the way it points while a kart's middle is over it:
    // padPush() (u/s/s) whatever the kart is doing -- a nudge -- and
    // padGain() times its speed that way a second on top, so one taken at
    // speed gives a lot: 60 standing, 140 at 20 u/s -- until the kart is
    // going padTop() that way, the fastest anything goes. Its arrows run its
    // length in padBeat() ticks, one behind the other.
    static Fixed padPush()   { return F(60); }
    static Fixed padGain()   { return F(4); }
    static Fixed padTop()    { return F(40); }
    // A SPRING throws a kart up: as hard as a pad pushes one along in an
    // eighth of a second, standing (7.5 u/s, a hop of 2.8), and springGain()
    // of the kart's speed over the ground on top -- 15 at 15 u/s, which is
    // eleven high and onto a third storey; 18.5 at the top speed, seventeen
    // high: over the arena's wall, or onto anything a map has. Again when it
    // comes down on it. Its four arrows close on its middle.
    static Fixed springKick(Fixed speed) { return padPush() / F(8) + speed * springGain(); }
    static Fixed springGain(){ return Fixed::Half(); }
    static Fixed padArrow()  { return F(9, 10); }    // an arrow's length
    static constexpr int padBeat() { return 40; }
    // The tyres at the body's corners, in its frame: across, ahead.
    static Fixed tyreSide()  { return F(70, 100) * kartScale(); }
    static Fixed tyreAhead() { return F(64, 100) * kartScale(); }
    // A MARK, from the heat a tyre sheds per unit of road (a force: its
    // share of the friction against its speed) over its quarter of the
    // kart's mass -- a deceleration. Nothing below markFrom(); full black
    // at markFull(): the brake on (20) is full, a drift's slide (what it
    // costs: a quarter of the grip times how far the way is off the heading)
    // part way, deepening as it opens.
    static Fixed markFrom()  { return F(1, 5); }
    static Fixed markFull()  { return F(2); }
    // The rope -- this much road, and the segment over -- is the settings'
    // (marks): kMarkLength unless this runtime says otherwise.
    static constexpr int kMarkLength = 80;
    static Fixed markSegMax(){ return F(5, 2); }    // a dark segment at most; an unmarked run...
    static Fixed markRunMax(){ return F(4); }       // ...at most this
    static Fixed markTurn()  { return F(99, 100); } // a way turned past ~8 degrees ends a segment...
    static Fixed markMin()   { return F(1, 4); }    // ...this long at least
    static Fixed kartY()     { return F(25, 100) * kartScale(); }   // the kart's ride height: its body's centre over the ground
    static Fixed kartR()     { return kartScale(); }   // the kart's reach (Vehicle::reach)
    static Fixed ramGap()    { return F(58, 100); }   // this near counts as hit: the two have bounced apart within the step
    static Fixed gravity()   { return F(10); }        // light: half of what it was -- air is where the fun is
    static Fixed climb()     { return KartWalls::Climb(); }   // more ground than this in one step is a wall
    static Fixed noseRise()  { return F(7, 10); }     // ...of a shape: and this much at a tyre, or noseFar() ahead
    static Fixed noseFar()   { return F(9, 10); }     // (a slope of ~0.75)
    /*
     * WHAT A VEHICLE IS MADE OF, one list for everything that asks: its hull,
     * its shadow (the hull laid flat), the nodes it is drawn with and the
     * lobby's picture of it. In the karts' metres, y from the ground: a build's
     * parts, or the boxes its body is, in the team's colour.
     */
    static std::vector<VPart> partsOf(const Vehicle& v)
    {
        std::vector<VPart> out;
        for (const VPart& p : v.parts) out.push_back(atScale(p));
        if (!out.empty()) return out;
        const Fixed half = Fixed::Half(), one = Fixed::One(), zero = Fixed::Zero();
        for (const VBox& b : v.boxes.empty() ? std::vector<VBox>{ VBox{ zero, zero, zero, one, one, one } } : v.boxes)
        {
            VPart p;
            p.x = b.x * v.wide; p.y = v.ride + b.y * v.high; p.z = b.z * v.deep;
            p.hx = b.w * v.wide * half; p.hy = b.h * v.high * half; p.hz = b.d * v.deep * half;
            p.team = true;
            p.round = Fixed::Min(v.boxes.empty() ? Fixed::Max(edgeRound(), v.rounded) : edgeRound(), Fixed::Min(p.hx, p.hz));
            out.push_back(p);
        }
        return out;
    }
    /*
     * A VEHICLE'S HULL: every part of it and every tyre, each where it is
     * drawn. A part turned is taken by the box round it, a ball as round as it is.
     */
    static const KartHull& hullOf(const Vehicle& c) { return c.hull; }
    static Fixed edgeRound() { return F(1, 20); }   // a drawn box's corner is this round to what it meets
    static void hullLocked(Vehicle& v)
    {
        const Fixed two = F(2);
        v.hull = KartHull();
        for (const VPart& p : partsOf(v))
        {
            Fixed e[3];
            boundsOf(p, e);
            v.hull.Add(KartHull::Box(p.x, p.z, e[0] * two, e[2] * two, p.y - e[1], p.y + e[1], p.shape == "sphere" ? e[0] : Fixed::Max(edgeRound(), p.round)));
        }
        for (int t = 0; t < 4; ++t)
        {
            if (!tyreShown(v, t)) continue;
            KartHull::Part w = KartHull::Box(t % 2 ? -v.side : v.side, t < 2 ? v.ahead : -v.ahead, v.tyre_w, v.tyre_d, Fixed::Zero(), v.tyre_d, F(1));
            w.wheel = true; w.steers = t < 2;
            v.hull.Add(w);
        }
        v.hull.Close();
    }
    // ...with its front wheels turned as a kart has them.
    static KartHull turnedHull(const Vehicle& c, Fixed wheel)
    {
        KartHull h = c.hull;
        if (wheel.IsZero()) return h;
        Fixed sn, cs;
        wheel.SinCos(sn, cs);
        for (int i = 0; i < h.count; ++i) if (h.parts[i].steers) { h.parts[i].s = sn; h.parts[i].c = cs; }
        return h;
    }
    // The furthest out a kart's middle can be inside the arena's walls: its side along one.
    static Fixed bound(const Vehicle& c) { return KartArena::Half() - hullOf(c).Width(); }
    // OVER THE WALL. The walls stop a kart whose feet are below wallRide():
    // their top (KartArena::WallTop) less what of the kart is under its feet.
    // One higher goes over -- off a spring, a jump, a storey's edge -- and
    // comes down on THE RIM: mountains round the arena (kart_rim.etcs draws
    // them), ground that climbs from the wall's top to rimRise() over it,
    // rimDeep() out. Nothing stays up there: it is scree, with no grip, and
    // a kart on it slides back down and in off the wall. Only one that
    // clears the whole rim has no ground under it, and at lostAt() is out, as
    // one that comes down in lava is -- and one that is somehow still beyond
    // the walls after kOutTicks is out too, so nobody waits out a round there.
    static Fixed wallRide(const Vehicle& c) { return KartArena::WallTop() + c.reach - c.ride; }
    static Fixed rimDeep()   { return F(8); }
    static Fixed rimRise()   { return F(12); }
    static Fixed wallOut()   { return KartArena::Half() + rimDeep(); }   // past the rim's far side
    static constexpr int kOutTicks = 3 * kHz;
    // The long arms reach across the arena, however big it is: the sniper
    // corner to corner at once, and a rocket or a round of the minigun lives
    // until it has flown as far (crossLife), so a shot from one corner can
    // still land in the other -- a long shot is a tactic, not a waste.
    static Fixed sniperReach() { return KartArena::Half() * F(283, 100); }
    static Fixed homingSpeed() { return F(22); }
    static Fixed homingSight() { return F(70); }      // how far a homing rocket sees a kart
    // Oil: one big slick where it is dropped, then kDrips drops behind the
    // kart as it goes on, each smaller than the last (dripReach), kDripTicks apart.
    static Fixed oilReach()    { return F(9, 2); }
    static constexpr int kDrips = 3, kDripTicks = kHz / 3;
    static Fixed dripReach(int k) { return k == 0 ? F(5, 2) : k == 1 ? F(7, 4) : F(6, 5); }
    // A mine's burst: well past a bomb's (4.5), so one left lying, or driven
    // onto, clears round it -- and as red as a bomb's.
    static Fixed mineReach()   { return F(7); }
    static Fixed waveReach()   { return F(9); }
    static Fixed waveThrow()   { return F(18); }
    static Fixed daggerReach() { return F(26, 10); }   // up against: a kart's length, middle to middle
    // A smoke bomb's ring: thick five seconds, dissipating fifteen, dressed
    // kSmokeSteps times over its life (each a verb a puff); its dagger, eight.
    static constexpr int kSmokeThick = 5 * kHz, kSmokeTicks = 20 * kHz, kSmokeSteps = 30, kDaggerTicks = 8 * kHz;
    static constexpr int kOilTicks = 12 * kHz, kSlipTicks = kHz, kWaveTicks = 16, kWispTicks = 36, kMineTicks = 20 * kHz;
    static int crossLife(Fixed speed) { return static_cast<int>((sniperReach() / speed * F(kHz)).ToInt()) + 1; }
    static Fixed voidAt()    { return F(-40); }        // where a fall outside ends, between rounds
    static Fixed skyAt()     { return F(80); }         // above this a kart is out [his find 2026-12-08: thrown up from under a shell, it never came down]
    static Fixed lostAt()    { return F(-6); }

    // ── what enters it ──────────────────────────────────────────────────

    // The host's own inputs for the lobby: a config -- a map made from a seed
    // carrying a new seed when `reroll`, or when it was not the map out, and
    // its own otherwise -- and a round, with its dice.
    bool configLocked(int m, uint32_t secs, bool reroll)
    {
        std::string line = "config " + std::to_string(m) + " " + std::to_string(secs);
        if (m_defs[m].generated)
            line += " " + std::to_string(reroll || m != m_map || !m_layout ? rollLocked() : m_layout);
        return takeLocked(m_me, line);
    }
    bool roundLocked() { return takeLocked(m_me, "round " + std::to_string(rollLocked())); }
    // A seed: rolled here, on the host, before it enters: every runtime plays it.
    uint64_t rollLocked()
    {
        std::random_device rd;
        return ((static_cast<uint64_t>(rd()) << 32) ^ rd() ^ m_tick) | 1;
    }

    // One input, as its author's: taken or refused, the same on every runtime.
    // Refused, it changes nothing at all -- a guest is never sent it.
    bool applyLocked(const std::string& author, const std::string& line)
    {
        std::istringstream in(line);
        std::string verb;
        in >> verb;
        const bool host = author == m_owner;
        if (verb == "drive")
        {
            const int i = slotOf(author);
            int t = 0, s = 0, f = 0;
            if (i < 0 || !(in >> t >> s)) return false;
            in >> f;
            m_slots[i].thr   = std::max(-kPedalFull, std::min(kPedalFull, t));
            m_slots[i].steer = std::max(-kWheelFull, std::min(kWheelFull, s));
            // A press is kept until a tick sees it: a tap whose down and up
            // both land between two ticks (a busy host's frame) still fires.
            if (f > 0 && !m_slots[i].fire) m_slots[i].press = 1;
            m_slots[i].fire  = f > 0 ? 1 : 0;
            return true;
        }
        if (verb == "more")
        {
            if (slotOf(author) < 0 || line.size() < 6) return false;
            std::string& said = m_saying[author];
            if (said.size() + line.size() > kLongest) said.clear();   // too long to be a build: dropped, on every copy
            else said += line.substr(5);
            return true;
        }
        if (verb == "join")
        {
            if (slotOf(author) >= 0) return false;
            for (size_t i = 0; i < m_slots.size(); ++i)
                if (m_slots[i].driver.empty())
                {
                    Slot& s = m_slots[i];
                    s.driver = author;
                    s.elims = s.deaths = s.last_elims = s.last_deaths = s.assists = s.last_assists = 0;
                    if (m_phase == Playing) m_round_seats.insert(author);   // in the round from here
                    rideLookLocked(i);
                    spawnLocked(i);
                    noteLocked(labelLocked(author) + " drives kart " + std::to_string(i + 1));
                    if (author == m_me && !m_authority && (m_sent_t || m_sent_s || m_sent_f))
                        proposeLocked(driveLine(m_sent_t, m_sent_s, m_sent_f));
                    return true;
                }
            return false;   // a full arena: watching
        }
        if (verb == "leave")
        {
            const int i = slotOf(author);
            if (i < 0) return false;
            // Gone from a round under way: what it did there is kept, and is
            // a loss once the round is over (abandoned, nothing).
            if (m_phase == Playing) goneLocked(static_cast<size_t>(i));
            pitLocked(static_cast<size_t>(i));
            return true;
        }
        if (verb == "look")
        {
            // The lobby's only, as the round's settings are: a kart does not
            // change colour under fire.
            // `look <colour|=> [<name>|=]`: each part said, or kept ("=") -- a
            // colour and a name changed one after the other are two lines that
            // do not undo each other. No name at all is the label again.
            const int i = slotOf(author);
            std::string colour, name;
            if (i < 0 || m_phase != Lobby || !(in >> colour)) return false;
            Slot& s = m_slots[static_cast<size_t>(i)];
            int c = s.colour;
            if (colour != "=") { char* end = nullptr; c = static_cast<int>(std::strtol(colour.c_str(), &end, 10)); if (!end || *end || c < -1 || c >= kPaletteN) return false; }
            in >> name;
            if (name == "=") name = s.name;
            // A name is one seat's: not another's, nor another's label.
            else if (!name.empty() && (!validName(name) || nameTakenLocked(i, name))) return false;
            s.colour = c; s.name = name;
            paintKartLocked(static_cast<size_t>(i));
            return true;
        }
        if (verb == "ride")
        {
            // `ride <vehicle>`: the lobby's only, as a look is.
            const int i = slotOf(author);
            std::string name;
            if (i < 0 || m_phase != Lobby || !(in >> name)) return false;
            const Vehicle& own = m_builds[static_cast<size_t>(i)];
            int v = vehicleNamedLocked(name);
            if (v < 0 && !own.name.empty() && name == own.name) v = kOwnRide;
            else if (v < 0) return false;
            m_slots[static_cast<size_t>(i)].ride = v;
            m_in[static_cast<size_t>(i)] = 0;
            rideLookLocked(static_cast<size_t>(i));
            return true;
        }
        // `build <name>;<base>;<what values>;...;parts <n> <parts>` -- a seat's
        // own vehicle, made whole in its garage and sent once: the base's (an
        // arena vehicle's) numbers and look, then each `tune`, then its parts.
        // Every runtime builds it from the line, and its seat rides it. The
        // lobby's only, and not a seat the host has kept to the arena's.
        if (verb == "build")
        {
            const int i = slotOf(author);
            if (i < 0) return false;
            // Taken even when nothing can be built from it: a refused input never
            // crosses, and a copy would keep the pieces said so far.
            const std::string text = std::exchange(m_saying[author], std::string()) + (line.size() > 6 ? line.substr(6) : std::string());
            Vehicle v;
            if (m_phase != Lobby || m_locked[static_cast<size_t>(i)] || !buildFromTextLocked(text, v)) return true;
            dropBuildLocked(static_cast<size_t>(i));
            m_builds[static_cast<size_t>(i)] = std::move(v);
            measureLocked(m_builds[static_cast<size_t>(i)]);
            m_slots[static_cast<size_t>(i)].ride = kOwnRide;
            m_accepted[static_cast<size_t>(i)] = host ? 1 : 0;   // the host's own needs no one's word
            m_in[static_cast<size_t>(i)] = 0;
            rideLookLocked(static_cast<size_t>(i));
            if (author == m_me) m_rejected = false;
            return true;
        }
        // `in <0|1>`: a seated driver locked in for the round, or not -- on an
        // arena vehicle or a build the host has accepted, nothing else.
        if (verb == "in")
        {
            const int i = slotOf(author);
            int on = -1;
            if (i < 0 || m_phase != Lobby || !(in >> on) || (on != 0 && on != 1)) return false;
            if (on && m_slots[static_cast<size_t>(i)].ride == kOwnRide && !m_accepted[static_cast<size_t>(i)]) return false;
            m_in[static_cast<size_t>(i)] = static_cast<uint8_t>(on);
            return true;
        }
        if (!host) return false;   // the rest are the host's
        // `accept <seat>`: its build may be locked in on; `reject <seat>`: its
        // build gone and the seat in the kart; `lock <seat> <0|1>`: kept to
        // the arena's vehicles (its build gone too) or let go.
        if (verb == "accept" || verb == "reject" || verb == "lock")
        {
            std::string who;
            int on = 1;
            in >> who;
            if (verb == "lock" && !(in >> on)) return false;
            const int i = slotNamedLocked(who);
            if (i < 0 || m_phase != Lobby) return false;
            if (verb == "accept")
            {
                if (m_builds[static_cast<size_t>(i)].name.empty()) return false;
                m_accepted[static_cast<size_t>(i)] = 1;
                return true;
            }
            if (verb == "lock") m_locked[static_cast<size_t>(i)] = on ? 1 : 0;
            if (verb == "reject" || on)
            {
                if (m_slots[static_cast<size_t>(i)].driver == m_me && !m_builds[static_cast<size_t>(i)].name.empty()) m_rejected = true;
                dropBuildLocked(static_cast<size_t>(i));
            }
            return true;
        }
        if (verb == "config")
        {
            // The lobby's only: a round's settings are locked until it ends.
            int m = -1; uint32_t secs = 0; uint64_t layout = 0;
            if (m_phase != Lobby || !(in >> m >> secs) || m < 0 || m >= static_cast<int>(m_defs.size())
                || secs < 30 || secs > 900) return false;
            in >> layout;
            if (m_defs[m].generated != (layout != 0)) return false;
            m_round_secs = secs;
            mapLocked(m, layout);
            respawnAllLocked();
            noteLocked("next round: " + mapName(m_map) + ", " + clock(static_cast<int64_t>(m_round_secs) * kHz));
            return true;
        }
        if (verb == "round")
        {
            uint64_t seed = 0;
            // Not until every seated driver is locked in (`in`).
            if (m_phase != Lobby || !(in >> seed) || !seed || notInLocked()) return false;
            m_rng = seed;
            bakeFiresLocked(seed);   // fresh fire for the round
            mapLocked(m_map, m_layout);   // the boxes out afresh, the shots gone
            for (Slot& s : m_slots) s.elims = s.deaths = s.assists = 0;
            m_round_seats.clear(); m_round_gone.clear();
            for (const Slot& s : m_slots) if (!s.driver.empty()) m_round_seats.insert(s.driver);
            for (uint8_t& b : m_in) b = 0;   // each lobby is locked into afresh
            m_phase = Playing;
            m_end = static_cast<int64_t>(m_tick) + static_cast<int64_t>(m_round_secs) * kHz;
            respawnAllLocked();
            noteLocked("the round is on: " + mapName(m_map) + ", " + clock(static_cast<int64_t>(m_round_secs) * kHz));
            return true;
        }
        if (verb == "abandon")
        {
            if (m_phase != Playing) return false;
            for (Slot& s : m_slots) s.elims = s.deaths = s.assists = 0;   // discarded: the lobby keeps the last round completed
            m_round_seats.clear(); m_round_gone.clear();                  // ...and no career counts it
            lobbyLocked();
            noteLocked(labelLocked(author) + " abandoned the round");
            return true;
        }
        if (verb == "give")
        {
            // In hand outright, whatever was there -- or, said so, as the
            // spare, or as a power-up hands one over (armLocked).
            std::string who, w, how;
            in >> who >> w >> how;
            const int i = slotNamedLocked(who);
            const uint8_t weapon = KartArms::ByName(w);
            if (i < 0 || weapon == KartArms::None || (!how.empty() && how != "spare" && how != "pickup")) return false;
            if (how == "pickup") armLocked(m_slots[i], weapon);
            else if (how == "spare") { m_slots[i].spare = weapon; m_slots[i].spare_ammo = KartArms::Ammo(weapon); }
            else { m_slots[i].weapon = weapon; m_slots[i].ammo = KartArms::Ammo(weapon); m_slots[i].cooldown = 0; }
            return true;
        }
        return false;
    }

    // ── the careers ─────────────────────────────────────────────────────
    //
    // A SEAT'S RECORD ACROSS THE ROUNDS, kept from the inputs as the scores
    // are, so every runtime keeps the same: rounds, wins, losses, draws,
    // eliminations, deaths, assists. A round counts once it is over and if two
    // seats or more drove in it -- one alone is practice -- and an abandoned
    // one not at all. The winner is the one ranked ahead of everyone (as the
    // card says it); level at the top, each of those level has a draw; the
    // rest a loss. One that left the round under way has a loss, with what it
    // did before it went; come back before the end, it is ranked as anyone.
    // By seat -- the key its link proved -- so a name taken by another is not
    // their record; the label is the one last shown for it.

    Tally& careerLocked(const std::string& seat)
    {
        auto it = m_careers.find(seat);
        if (it != m_careers.end()) return it->second;
        if (m_careers.size() >= kCareers)
        {
            // Room for one: the least played not seated (the first by seat on a tie).
            auto out = m_careers.end();
            for (auto c = m_careers.begin(); c != m_careers.end(); ++c)
                if (slotOf(c->first) < 0 && (out == m_careers.end() || c->second.rounds < out->second.rounds)) out = c;
            if (out != m_careers.end()) m_careers.erase(out);
        }
        return m_careers[seat];
    }
    // `leave` in a round: what the seat did there, kept for the round's end.
    void goneLocked(size_t i)
    {
        const Slot& s = m_slots[i];
        Tally& g = m_round_gone[s.driver];
        g.label = nameOfLocked(i);
        g.elims += s.elims; g.deaths += s.deaths; g.assists += s.assists;
    }
    // The round is over: each seat that drove in it, its outcome and its numbers.
    void careersLocked(const std::vector<size_t>& rank, bool clear)
    {
        if (m_round_seats.size() >= 2)
        {
            const Slot* top = rank.empty() ? nullptr : &m_slots[rank[0]];
            for (size_t k = 0; k < rank.size(); ++k)
            {
                const Slot& s = m_slots[rank[k]];
                Tally& c = careerLocked(s.driver);
                c.label = nameOfLocked(rank[k]);
                ++c.rounds;
                c.elims += s.elims; c.deaths += s.deaths; c.assists += s.assists;
                if (clear) ++(k == 0 ? c.wins : c.losses);
                else if (s.elims == top->elims && s.deaths == top->deaths) ++c.draws;
                else ++c.losses;
                // What it did before it left and came back is its too.
                auto g = m_round_gone.find(s.driver);
                if (g != m_round_gone.end()) { c.elims += g->second.elims; c.deaths += g->second.deaths; c.assists += g->second.assists; m_round_gone.erase(g); }
            }
            for (const auto& g : m_round_gone)
            {
                Tally& c = careerLocked(g.first);
                if (c.label.empty() || !g.second.label.empty()) c.label = g.second.label;
                ++c.rounds; ++c.losses;
                c.elims += g.second.elims; c.deaths += g.second.deaths; c.assists += g.second.assists;
            }
        }
        m_round_seats.clear(); m_round_gone.clear();
    }
    static std::string careerRow(const Tally& c)
    {
        return c.label + " " + std::to_string(c.rounds) + " " + std::to_string(c.wins) + " " + std::to_string(c.losses) + " "
             + std::to_string(c.draws) + " " + std::to_string(c.elims) + " " + std::to_string(c.deaths) + " " + std::to_string(c.assists);
    }

    // ── the world ───────────────────────────────────────────────────────

    // Back to the start: every kart in the pit as made, the shots gone, the
    // lobby on the first map, the dice as made. What a session begins from on
    // every runtime, so two of them start the same.
    // `replay`: the inputs are about to be taken again (KartSession.h),
    // so what is this runtime's alone -- its keys and what it last sent, its
    // eye, its menu and garage -- is kept; the inputs put the rest back.
    void resetLocked(bool replay = false)
    {
        for (size_t i = 0; i < m_slots.size(); ++i) pitLocked(i);   // the seats' builds and locks with them
        for (Shot& s : m_shots) dropShotLocked(s);
        m_shots.clear();
        clearWispsLocked();
        for (Burst& b : m_bursts) endBurstLocked(b);
        if (!replay)
        {
            m_keys = 0; m_pedal = m_wheel = 0; m_sent_t = m_sent_s = m_sent_f = 0;
            m_eye_set = false; m_menu = 0; m_editing = false;
            m_in_garage = false; m_in_drivers = false; m_rejected = false;
        }
        m_phase = Lobby; m_end = 0; m_round_secs = 180;
        m_rng = 0x9E3779B97F4A7C15ull;
        m_saying.clear();
        // The careers are the session's lines' too: a replay makes them again.
        m_careers.clear(); m_round_seats.clear(); m_round_gone.clear();
        bakeFiresLocked(kLobbyFire);   // the lobby's own
        if (!m_defs.empty()) mapLocked(0, firstLayout(0));
    }
    // A map made from a seed, out before anyone chose a seed: one from its place.
    uint64_t firstLayout(int m) const { return m < static_cast<int>(m_defs.size()) && m_defs[m].generated ? 0x5EEDull + static_cast<uint64_t>(m) : 0; }

    void lobbyLocked()
    {
        m_phase = Lobby;
        m_end = 0;
        for (Shot& s : m_shots) dropShotLocked(s);
        m_shots.clear();
        clearWispsLocked();
        respawnAllLocked();
    }
    void placeLocked(size_t i, Fixed x, Fixed z, Fixed dx, Fixed dz)
    {
        Slot& s = m_slots[i];
        KartBody* k = body(s.body);
        if (!k) return;
        const Fixed l = Fixed::Length(dx, Fixed::Zero(), dz);
        if (l.IsPositive()) { s.hx = dx / l; s.hz = dz / l; } else { s.hx = Fixed::Zero(); s.hz = Fixed::One(); }
        Fixed gx, gz;
        const Fixed y = KartArena::Solid(m_live, x, z, &gx, &gz) + vehicleOf(s).ride;   // on the ground, under any deck
        s.sgx = gx; s.sgz = gz; s.vy = Fixed::Zero(); s.air = false;
        KartBody& r = *k;
        r.Rest(); r.energy = Fixed::Zero(); r.met = false;
        r.PlaceAt(x, y, z);
        poseLocked(s, r);
        k->said = false;
    }
    // The pit: hidden, held, out of everyone's way.
    void pitLocked(size_t i)
    {
        m_slots[i].driver.clear();
        m_slots[i].colour = -1; m_slots[i].name.clear();
        m_slots[i].ride = 0; m_slots[i].lean = m_slots[i].lean_hold = Fixed::Zero();
        if (i < m_builds.size()) { m_builds[i] = Vehicle(); m_builds[i].name.clear(); m_locked[i] = m_accepted[i] = m_in[i] = 0; }
        rideLookLocked(i);
        paintKartLocked(i);
        parkLocked(i);
    }
    void parkLocked(size_t i)
    {
        Slot& s = m_slots[i];
        s.thr = s.steer = s.fire = s.press = 0; s.wheel = s.wheel_ease = Fixed::Zero(); s.steer_held = 0;
        s.hp = kFullHp; s.weapon = s.spare = KartArms::None; s.ammo = s.spare_ammo = 0; s.cooldown = s.boost = s.slip = s.out_ticks = s.dagger = s.drips = s.drip_in = 0; for (int& o : s.oil) o = 0;
        s.kx = s.kz = Fixed::Zero();
        freeFx(s.dagger_fx); s.dagger_fx = -1;
        s.dead_until = -1; s.ram_safe = 0;
        for (int64_t& h : s.hurt) h = -1;   // out or parked: nobody's hurt of it counts toward the next
        seenAsLocked(s, false);
        if (KartBody* k = body(s.body)) k->held = true;
        tyresAfreshLocked(s);
        clearMarksLocked(i);
        placeLocked(i, F(200) + F(4) * F(static_cast<int64_t>(i)), Fixed::Zero(), Fixed::Zero(), Fixed::One());
        wheelsLocked(s);
    }
    /*
     * A SPAWN: of the map's spawns, the one furthest from every other kart in
     * play (the largest nearest distance; the first on a tie), facing the
     * arena's middle, on the ground there. Whole, unarmed -- and in the lobby
     * held where it stands until the round starts.
     */
    void spawnLocked(size_t i)
    {
        Slot& s = m_slots[i];
        Fixed bx = Fixed::Zero(), bz = Fixed::Zero(), best = F(-1);
        for (const KartArena::Spot& p : m_live.spawns)
        {
            Fixed nearest = F(1000000);
            for (size_t j = 0; j < m_slots.size(); ++j)
            {
                if (j == i || m_slots[j].driver.empty() || m_slots[j].dead_until >= 0) continue;
                Fixed jx, jy, jz;
                if (!where(j, jx, jy, jz)) continue;
                const Fixed d = (jx - p.x) * (jx - p.x) + (jz - p.z) * (jz - p.z);
                if (d < nearest) nearest = d;
            }
            if (nearest > best) { best = nearest; bx = p.x; bz = p.z; }
        }
        s.thr = s.steer = 0; s.press = 0; s.wheel = s.wheel_ease = Fixed::Zero(); s.steer_held = 0;
        s.hp = kFullHp; s.weapon = s.spare = KartArms::None; s.ammo = s.spare_ammo = 0; s.cooldown = s.boost = s.slip = s.out_ticks = s.dagger = s.drips = s.drip_in = 0; for (int& o : s.oil) o = 0;
        s.kx = s.kz = Fixed::Zero(); s.lean = s.lean_hold = Fixed::Zero();
        freeFx(s.dagger_fx); s.dagger_fx = -1;
        s.dead_until = -1;
        Fixed dx = -bx, dz = -bz;
        if (dx.IsZero() && dz.IsZero()) dz = Fixed::One();
        placeLocked(i, bx, bz, dx, dz);
        tyresAfreshLocked(s);
        clearMarksLocked(i);
        wheelsLocked(s);
        if (KartBody* k = body(s.body)) k->held = m_phase == Lobby;
        seenAsLocked(s, true);
    }
    // Everyone afresh (a new map, a round, the lobby): out of play first,
    // then back in slot order, each at the spawn furthest from those already
    // back -- not from where the others stood before.
    void respawnAllLocked()
    {
        for (Slot& s : m_slots) if (!s.driver.empty()) s.dead_until = 0;
        for (size_t i = 0; i < m_slots.size(); ++i) if (!m_slots[i].driver.empty()) spawnLocked(i);
    }

    /*
     * A MAP OUT, drawn with the pools: each block a pooled solid box sized
     * and placed, each ramp's slopes a pooled wedge and its top a slab, each hill a
     * pooled dome; what a pool has left over waits far below, hidden. The
     * boxes are set out on the ground, and the shots go.
     */
    void mapLocked(int m, uint64_t layout)
    {
        if (m_defs.empty()) return;
        if (m < 0 || m >= static_cast<int>(m_defs.size())) m = 0;
        m_map = m;
        m_live = m_defs[m];
        m_layout = m_live.generated ? layout : 0;
        if (m_live.generated) KartArena::Generate(m_layout, m_live);
        else KartArena::Prepare(m_live);
        drawMapLocked();
        for (Shot& s : m_shots) dropShotLocked(s);
        m_shots.clear();
        clearWispsLocked();
        m_pickups.clear();
        size_t n = 0;
        for (const KartArena::Spot& sp : m_live.pickups)
            if (n < m_pickup_nodes.size())
            {
                Pickup p; p.x = sp.x; p.z = sp.z; p.y = (sp.up ? topAt(sp.x, sp.z) : groundUnderLocked(sp.x, sp.z)) + F(7, 10); p.back = 0; p.node = m_pickup_nodes[n++];
                m_pickups.push_back(p);
                placeNode(p.node, p.x, p.y, p.z);
                verb(p.node, "SetVisible", "1");
            }
        for (; n < m_pickup_nodes.size(); ++n) parkNode(m_pickup_nodes[n]);
    }
    // The arena's floor round a map's pits: every piece each pit cuts into
    // leaves what is left of it, in up to four.
    struct Rect { Fixed x0, z0, x1, z1; };
    static std::vector<Rect> floorPieces(const KartArena::Map& m)
    {
        const Fixed half = Fixed::Half();
        const Fixed edge = KartArena::Half() + F(4);   // the floor runs on a little past the walls
        std::vector<Rect> floor{ { -edge, -edge, edge, edge } };
        for (const KartArena::Pit& p : m.pits)
        {
            const Fixed x0 = p.x - p.w * half, x1 = p.x + p.w * half, z0 = p.z - p.d * half, z1 = p.z + p.d * half;
            std::vector<Rect> next;
            for (const Rect& r : floor)
            {
                if (r.x1 <= x0 || r.x0 >= x1 || r.z1 <= z0 || r.z0 >= z1) { next.push_back(r); continue; }
                if (r.x0 < x0) next.push_back({ r.x0, r.z0, x0, r.z1 });
                if (r.x1 > x1) next.push_back({ x1, r.z0, r.x1, r.z1 });
                const Fixed a = Fixed::Max(r.x0, x0), b = Fixed::Min(r.x1, x1);
                if (r.z0 < z0) next.push_back({ a, r.z0, b, z0 });
                if (r.z1 > z1) next.push_back({ a, z1, b, r.z1 });
            }
            floor.swap(next);
        }
        return floor;
    }
    // What a map needs of each pool to be drawn whole, "" when it has it: a
    // thing past a pool's end is not drawn, and a block not drawn is not there.
    std::string shortLocked(const KartArena::Map& m) const
    {
        size_t wedges = 0, slabs = m.decks.size() + m.pits.size() * 5 + (m.pits.empty() ? 0 : floorPieces(m).size());
        for (const KartArena::Ramp& r : m.ramps) { wedges += r.up.IsPositive() + r.down.IsPositive(); slabs += r.flat.IsPositive(); }
        std::string out;
        auto need = [&out](const char* what, size_t n, size_t pool) {
            if (pool != 0 && n > pool) out += std::to_string(n) + " " + what + ", the pool has " + std::to_string(pool) + "\n";
        };
        need("blocks", m.blocks.size(), m_block_nodes.size());
        need("wedges", wedges, m_wedge_nodes.size());
        need("slabs", slabs, m_slab_nodes.size());
        need("domes", m.hills.size(), m_dome_nodes.size());
        need("arcs", m.arcs.size(), m_arc_nodes.size());
        need("shapes", m.shapes.size(), m_shape_nodes.size());
        need("pads", m.pads.size(), m_pad_nodes.size());
        need("springs", m.springs.size(), m_spring_nodes.size());
        need("boxes", m.pickups.size(), m_pickup_nodes.size());
        return out;
    }
    void drawMapLocked()
    {
        m_live_walls.Of(m_live);
        m_live_blocks.clear();
        size_t nb = 0, ns = 0, nd = 0;
        for (const KartArena::Block& b : m_live.blocks)
        {
            if (nb >= m_block_nodes.size()) break;
            const ETCS::RID node = m_block_nodes[nb++];
            sizeNode(node, b.w, b.h, b.d);
            body(node)->shape = KartBody::Box;   // a shot stops on it (solidAt)
            poseNode(node, b.x, b.base + b.h * Fixed::Half(), b.z, b.yaw, Fixed::Zero(), Fixed::One());
            verb(node, "SetVisible", "1");
            m_live_blocks.push_back(node);
        }
        // A ramp, solid to the ground it stands on (a pit's floor, for one in
        // a pit): its slope up a wedge, its top a box, its slope down a wedge
        // turned about; a jump has no slope down -- its lip is a wall's top.
        // Nothing is hollow, so nothing is under one.
        size_t nw = 0;
        for (const KartArena::Ramp& r : m_live.ramps)
        {
            const Fixed len = r.length();
            auto part = [&](std::vector<ETCS::RID>& pool, size_t& n, Fixed from, Fixed run, int turn) {
                if (n >= pool.size() || !run.IsPositive()) return;
                const ETCS::RID node = pool[n++];
                const Fixed mid = from + run * Fixed::Half() - len * Fixed::Half();
                verb(node, "Create", fmt3(r.width.ToFloat()) + ", " + fmt3(r.height.ToFloat()) + ", " + fmt3(run.ToFloat()));
                poseNode(node, r.x + r.sx * mid, r.base + r.height * Fixed::Half(), r.z + r.cz * mid, r.yaw + turn, Fixed::Zero(), Fixed::One());
                groundColour(node, KartArena::OnRamp);
                verb(node, "SetOrder", std::to_string(kRampOrder));
                verb(node, "SetVisible", "1");
            };
            part(m_wedge_nodes, nw, Fixed::Zero(), r.up, 0);
            part(m_slab_nodes, ns, r.up, r.flat, 0);
            part(m_wedge_nodes, nw, r.up + r.flat, r.down, 180);
        }
        for (; nw < m_wedge_nodes.size(); ++nw) parkNode(m_wedge_nodes[nw]);
        // The levels, of slabs: a deck a plate in the air; a pit its floor and
        // four walls down to it -- and the arena's floor then laid round the
        // pits in pieces, the whole one put away.
        auto slab = [&](Fixed x, Fixed y, Fixed z, Fixed w, Fixed h, Fixed d, const float* c, GroundOrder order, int yaw = 0) {
            if (ns >= m_slab_nodes.size() || !w.IsPositive() || !d.IsPositive()) return;
            const ETCS::RID node = m_slab_nodes[ns++];
            verb(node, "Create", fmt3(w.ToFloat()) + ", " + fmt3(h.ToFloat()) + ", " + fmt3(d.ToFloat()));
            poseNode(node, x, y, z, yaw, Fixed::Zero(), Fixed::One());
            verb(node, "SetColor", f4(c[0], c[1], c[2], 1.0f));
            verb(node, "SetOrder", std::to_string(order));
            verb(node, "SetVisible", "1");
        };
        const Fixed half = Fixed::Half();
        for (const KartArena::Deck& d : m_live.decks)
            slab(d.x, d.h - KartArena::ThickOf(d) * half, d.z, d.w, KartArena::ThickOf(d), d.d, kGround[KartArena::OnDeck], kDeckOrder, d.yaw);
        for (const KartArena::Pit& p : m_live.pits)
        {
            const Fixed x0 = p.x - p.w * half, x1 = p.x + p.w * half, z0 = p.z - p.d * half, z1 = p.z + p.d * half;
            const Fixed mid = -p.depth * half - F(1, 100), wall = F(3, 10);
            slab(p.x, -p.depth - F(1, 4), p.z, p.w, F(1, 2), p.d, p.lava ? kLava : kGround[KartArena::InPit], kFloorOrder);
            slab(p.x, mid, z1 + wall * half, p.w + wall * F(2), p.depth, wall, kPitWall, kPitWallOrder);
            slab(p.x, mid, z0 - wall * half, p.w + wall * F(2), p.depth, wall, kPitWall, kPitWallOrder);
            slab(x1 + wall * half, mid, p.z, wall, p.depth, p.d, kPitWall, kPitWallOrder);
            slab(x0 - wall * half, mid, p.z, wall, p.depth, p.d, kPitWall, kPitWallOrder);
        }
        const std::vector<Rect> floor = floorPieces(m_live);
        if (m_live.pits.empty()) { if (m_floor) verb(m_floor, "SetVisible", "1"); }
        else
        {
            if (m_floor) hide(m_floor);
            for (const Rect& r : floor)
                slab((r.x0 + r.x1) * half, F(-1, 4), (r.z0 + r.z1) * half, r.x1 - r.x0, F(1, 2), r.z1 - r.z0, kGround[KartArena::Floor], kFloorOrder);
        }
        for (const KartArena::Hill& k : m_live.hills)
        {
            if (nd >= m_dome_nodes.size()) break;
            const ETCS::RID node = m_dome_nodes[nd++];
            const std::string a = fmt3((k.a * F(2)).ToFloat()), b = fmt3((k.b * F(2)).ToFloat());
            verb(node, "Create", a + ", " + b + ", " + a);
            poseNode(node, k.x, k.base + k.y0, k.z, 0, Fixed::Zero(), Fixed::One());
            verb(node, "SetVisible", "1");
        }
        size_t na = 0;
        for (const KartArena::Arc& c : m_live.arcs)
        {
            if (na >= m_arc_nodes.size()) break;
            const MeshNode& an = m_arc_nodes[na++];
            arcMeshLocked(an.mesh, c);
            poseNode(an.node, c.x, c.base, c.z, 0, Fixed::Zero(), Fixed::One());
            verb(an.node, "SetVisible", "1");
        }
        for (; na < m_arc_nodes.size(); ++na) parkNode(m_arc_nodes[na].node);
        // The shapes: each drawn with its own facets, turned and stood as its
        // ground was (KartArena::Prepare) -- the ground is what is drawn.
        // One shape put down in several places is one mesh: a later one names
        // the earlier one's (every pool mesh is the holder's, an ancestor of
        // every pool node -- Scene3D::SetMesh), and a mesh is filled only
        // when it holds another shape than the one it is wanted for.
        size_t nsh = 0;
        for (const KartArena::Shape& s : m_live.shapes)
        {
            if (nsh >= m_shape_nodes.size()) break;
            const size_t k = nsh++;
            ETCS::RID use = 0;
            for (size_t j = 0; j < k && !use; ++j)
                if (m_live.shapes[j].digest == s.digest) use = m_shape_named[j];
            if (!use)
            {
                if (m_shape_baked[k] != s.digest) { shapeMeshLocked(m_shape_nodes[k].mesh, s); m_shape_baked[k] = s.digest; }
                use = m_shape_nodes[k].mesh;
            }
            if (m_shape_named[k] != use) { verb(m_shape_nodes[k].node, "SetMesh", std::to_string(use)); m_shape_named[k] = use; }
            poseNode(m_shape_nodes[k].node, s.x, s.base, s.z, s.yaw, Fixed::Zero(), Fixed::One());
            if (s.scenery) verb(m_shape_nodes[k].node, "SetColor", f4(kShell[0], kShell[1], kShell[2], 1.0f));
            else           groundColour(m_shape_nodes[k].node, KartArena::OnRamp);
            verb(m_shape_nodes[k].node, "SetVisible", "1");
        }
        for (; nsh < m_shape_nodes.size(); ++nsh) parkNode(m_shape_nodes[nsh].node);
        for (; nb < m_block_nodes.size(); ++nb) parkNode(m_block_nodes[nb]);
        for (; ns < m_slab_nodes.size(); ++ns) parkNode(m_slab_nodes[ns]);
        for (; nd < m_dome_nodes.size(); ++nd) parkNode(m_dome_nodes[nd]);
        // The pads: each plate on its ground -- tilted to a bank's slope --
        // under any tyre's mark; the arrows run on it in the picture
        // (arrowsLocked).
        for (size_t n = 0; n < m_pad_nodes.size(); ++n)
        {
            const PadNodes& pn = m_pad_nodes[n];
            if (n < m_live.pads.size())
            {
                const KartArena::Pad& p = m_live.pads[n];
                poseNode(pn.plate, p.x, p.y + F(3, 1000), p.z, p.yaw, Fixed::Zero(), Fixed::One(), p.gx, p.gz);
                verb(pn.plate, "SetVisible", "1");
                for (ETCS::RID a : pn.arrow) verb(a, "SetVisible", "1");
            }
            else { parkNode(pn.plate); for (ETCS::RID a : pn.arrow) parkNode(a); }
        }
        for (size_t n = 0; n < m_spring_nodes.size(); ++n)
        {
            const SpringNodes& sn = m_spring_nodes[n];
            if (n < m_live.springs.size())
            {
                const KartArena::Spring& p = m_live.springs[n];
                poseNode(sn.plate, p.x, p.y + F(4, 1000), p.z, 0, Fixed::Zero(), Fixed::One());
                verb(sn.plate, "SetVisible", "1");
                for (ETCS::RID a : sn.arrow) verb(a, "SetVisible", "1");
            }
            else { parkNode(sn.plate); for (ETCS::RID a : sn.arrow) parkNode(a); }
        }
        arrowsLocked(Fixed::Zero(), false);
    }

    // ── one tick ────────────────────────────────────────────────────────

    void stepLocked()
    {
        for (Slot& s : m_slots)
            if (alive(s))
                if (KartBody* k = body(s.body))
                {
                    s.px = k->x; s.pz = k->z;
                    if (m_phase != Lobby) driveLocked(s, k);
                    heatsLocked(s);
                    standLocked(s, *k);
                }
        m_bodies.Step(dt(), m_live_walls, kBlockBounce());
        for (Slot& s : m_slots)
            if (alive(s)) { groundLocked(s); if (KartBody* k = body(s.body)) k->said = false; }
        if (m_phase != Lobby)
        {
            for (size_t i = 0; i < m_slots.size(); ++i) if (alive(m_slots[i])) touchLocked(i);
            for (size_t i = 0; i < m_slots.size(); ++i) if (alive(m_slots[i])) { daggerLocked(i); dripLocked(i); }
            for (size_t i = 0; i < m_slots.size(); ++i) if (alive(m_slots[i])) fireLocked(i);
        }
        shotsLocked();
        for (size_t i = 0; i < m_slots.size(); ++i)
        {
            Slot& s = m_slots[i];
            if (s.driver.empty()) continue;
            if (s.dead_until >= 0 && static_cast<int64_t>(m_tick) >= s.dead_until) spawnLocked(i);
            if (alive(s)) { wheelsLocked(s); marksLocked(i); }
        }
        if (m_phase != Lobby) pickupsLocked();
        burstsLocked();
        seenLocked();
        if (m_phase == Playing && static_cast<int64_t>(m_tick) >= m_end)
        {
            m_phase = Results;
            m_end = static_cast<int64_t>(m_tick) + kResults;
            for (Slot& s : m_slots) { s.last_elims = s.elims; s.last_deaths = s.deaths; s.last_assists = s.assists; }
            // A winner is one ahead of everyone; level at the top is a draw.
            const std::vector<size_t> rank = rankLocked();
            const bool clear = !rank.empty() && (rank.size() == 1
                || m_slots[rank[0]].elims != m_slots[rank[1]].elims || m_slots[rank[0]].deaths != m_slots[rank[1]].deaths);
            careersLocked(rank, clear);
            noteLocked(rank.empty() ? "the round is over" : clear ? "the round is over -- " + nameOfLocked(rank[0]) + " wins"
                                                                 : std::string("the round is over -- a draw"));
        }
        else if (m_phase == Results && static_cast<int64_t>(m_tick) >= m_end) lobbyLocked();
    }

    // The bicycle, on the rows, under the tree's lock; a boost lifts the top
    // speed and doubles the pedal, and the ground's slope pulls along the
    // heading. In the air there is nothing to push on; between rounds'
    // results nobody drives.
    void driveLocked(Slot& s, KartBody* k)
    {
        KartBody& r = *k;
        const Fixed m = k->mass;
        const Fixed step = dt();
        const int thr = m_phase == Results ? 0 : s.thr, steer = m_phase == Results ? 0 : s.steer;
        const Fixed hx = s.hx, hz = s.hz;
        Fixed vx, vy, vz;
        r.Velocity(vx, vy, vz);
        // A shockwave's throw, taken on the ground like a pad's push: across
        // the heading it is a slide for the tyres. In the air it passes under.
        if (!s.air) { vx += s.kx; vz += s.kz; }
        s.kx = s.kz = Fixed::Zero();
        // A pad under it pushes the way the pad points, whichever way the
        // kart does: along its heading that is speed, across it a slide for
        // the tyres. The work is the Impulse below, with the pedal's.
        if (!s.air)
            if (const KartArena::Pad* pad = KartArena::PadAt(m_live, r.x, r.z))
                if ((groundFor(s, r, r.x, r.z) - KartArena::Solid(m_live, r.x, r.z)).Abs() < F(5, 100))   // on its ground, not on a deck over it
                {
                    const Fixed along = vx * pad->sx + vz * pad->cz;
                    if (along < padTop())
                    {
                        const Fixed push = (padPush() + (along.IsPositive() ? along * padGain() : Fixed::Zero())) * step;
                        const Fixed add = Fixed::Min(push, padTop() - along);
                        vx += pad->sx * add; vz += pad->cz * add;
                    }
                }
        Fixed speed = vx * hx + vz * hz;
        const Vehicle& c = vehicleOf(s);
        wheelTurnLocked(c, s, steer, speed, step);
        if (s.boost > 0) --s.boost;
        if (s.slip > 0) --s.slip;
        for (int& o : s.oil) if (o > 0) --o;
        if (s.air) return;
        Fixed lx = vx - hx * speed, lz = vz - hz * speed;
        const Fixed rolled = speed;
        const bool braking = (thr > 0 && speed.raw < 0) || (thr < 0 && speed.raw > 0);
        const Fixed top = s.boost > 0 ? c.boost_top : c.top;
        Fixed push = pushAt(c, speed, top);
        if (s.boost > 0 && push < c.boost_push) push = c.boost_push;
        // Oil: by the share of its tyres that have it on them, the pedal
        // does down to a third of what it did (the tyres spin) and the grip
        // holds down to a sixth.
        const Fixed oiled = oiledLocked(s, c);
        if (oiled.IsPositive()) push = push * (Fixed::One() - oiled * F(2, 3));
        // The pedal's level is its share of the push, the brake and the
        // reverse: a key is all of each.
        const Fixed level = F(thr < 0 ? -thr : thr, kPedalFull);
        if (thr > 0)
        {
            if (speed.raw < 0) speed = Fixed::Min(speed + c.brake * level * step, Fixed::Zero());
            else if (speed < top) speed = Fixed::Min(speed + push * level * step, top);
        }
        else if (thr < 0)
        {
            if (speed.raw > 0) speed = Fixed::Max(speed - c.brake * level * step, Fixed::Zero());
            else               speed = Fixed::Max(speed - c.rev_acc * level * step, -c.rev_top);
        }
        else
        {
            speed -= speed * c.coast * step;
            if (speed.Abs() < F(1, 100)) speed = Fixed::Zero();
        }
        // What the brake took is the tyres' work against the road.
        const Fixed braked = braking ? Fixed::Half() * m * (rolled * rolled - speed * speed) : Fixed::Zero();
        // The slope: gravity's share along the heading (the sine of the rise).
        Fixed gx, gz;
        groundFor(s, r, r.x, r.z, &gx, &gz);
        const Fixed along = gx * hx + gz * hz;
        if (!along.IsZero()) speed -= gravity() * along / (Fixed::One() + along * along).Sqrt() * step;
        // Past the kart's own top (a boost run out, a pad taken, a hill run
        // down) it eases back on the level; nothing goes past a pad's top.
        if (speed > top && along.raw >= 0) speed = Fixed::Max(top, speed - c.brake * Fixed::Half() * step);
        if (speed > padTop()) speed = padTop();
        // The heading turns by speed x wheel / wheelbase, about +y: a turn of
        // +a takes +z toward +x, which with +z ahead is to the picture's right.
        const Fixed yaw = speed * s.wheel / c.base * step;
        turnLocked(s, yaw);
        // The tyres: what the kart's way is across its new heading they pull
        // out, as hard as they grip -- a turn within that bends the way with
        // the heading; past it (too fast, too much lock, the brake on) the
        // rest stays a slide across, and the kart drifts. The pull turns the
        // way; of the speed it would take with it, a slide keeps most
        // (slideCost): a drift carries its speed round a corner.
        const Fixed wx = hx * speed + lx, wz = hz * speed + lz;
        const Fixed on = wx * s.hx + wz * s.hz;
        Fixed ax = wx - s.hx * on, az = wz - s.hz * on;
        const Fixed across = Fixed::Length(ax, Fixed::Zero(), az);
        Fixed most = (braking ? c.brake_grip : c.grip) * step;
        if (oiled.IsPositive()) most = most * (Fixed::One() - oiled * F(5, 6));
        // Its end was on a wall: the wall leads it (ledLocked), and the tyres skid.
        if (k->met && (rolled * k->lever).IsPositive()) most = Fixed::Zero();
        const Fixed right = ax * s.hz - az * s.hx;   // the way's across, to the heading's right (hz, -hx)
        // The lean: toward the pull the tyres give (the turn's inside) by it
        // over gravity -- a slide leans as far as the grip holds -- as far as
        // the held wheel lets it (lean_hold, eased): a press leans in
        // gradually, a let-go settles upright though the slide goes on. In
        // the air nothing pulls and it holds. The kart's is none.
        if (!c.lean.IsZero())
        {
            if (steer != 0) s.lean_hold = Fixed::Min(s.lean_hold + step / leanBuild(), Fixed::One());
            else            s.lean_hold = Fixed::Max(s.lean_hold - step / leanSettle(), Fixed::Zero());
            const Fixed e = s.lean_hold * s.lean_hold * (F(3) - F(2) * s.lean_hold);
            const Fixed pull = across.IsPositive() ? -right / across * Fixed::Min(across, most) / step : Fixed::Zero();
            Fixed want = c.lean * pull / gravity();
            if (want > leanMost()) want = leanMost(); else if (want < -leanMost()) want = -leanMost();
            want = want * e;
            const Fixed pace = leanPace() * step;
            Fixed d = want - s.lean;
            if (d > pace) d = pace; else if (d < -pace) d = -pace;
            s.lean += d;
        }
        if (across > most) { const Fixed keep = (across - most) / across; ax *= keep; az *= keep; }
        else               { ax = az = Fixed::Zero(); }
        Fixed nx = s.hx * on + ax, nz = s.hz * on + az;
        const Fixed was = Fixed::Length(wx, Fixed::Zero(), wz), pulled = Fixed::Length(nx, Fixed::Zero(), nz);
        Fixed now = pulled;
        if (pulled.IsPositive() && was > pulled)
        {
            now = was - slideCost(c, across / was) * (was - pulled);
            nx = nx * now / pulled; nz = nz * now / pulled;
        }
        const Fixed scrubbed = Fixed::Half() * m * (was * was - now * now);
        // THE LEDGER: the pedal's work is what the motion gained plus what
        // the tyres took (an Impulse, from outside); what the motion lost
        // beyond that is heat in the body (SetVelocity), and the tyres' part
        // of it -- the brake, the scrub -- crosses into the tyres that did it.
        const Fixed after = Fixed::Half() * m * (nx * nx + nz * nz);
        const Fixed before = r.KineticEnergy();
        const Fixed friction = braked + scrubbed;
        if (after + friction > before) k->Impulse(nx, Fixed::Zero(), nz, after + friction - before);
        r.SetVelocity(nx, Fixed::Zero(), nz);
        tyresTakeLocked(s, r, braked, scrubbed, wx, wz, yaw / step);
    }

    /*
     * THE TYRES TAKE THE FRICTION, as heat out of the body: the brake's part
     * a quarter each, the scrub's by how fast each tyre's patch of road
     * slides across the way that tyre rolls (the body's turn adds to its
     * way; the front two roll where the wheel points). Each tyre sheds it
     * again at its emissivity (kart_wheel.etcs), up into the body -- and what
     * it sheds per unit of road is its mark (marksLocked).
     */
    void tyresTakeLocked(Slot& s, OrderVector& r, Fixed braked, Fixed scrubbed, Fixed wx, Fixed wz, Fixed spin)
    {
        Fixed total = braked + scrubbed;
        if (!total.IsPositive()) return;
        if (total > r.Heat()) { const Fixed f = r.Heat() / total; braked *= f; scrubbed *= f; total = r.Heat(); }
        // Shared among the tyres it has (tyreShown); a hidden one takes none.
        const Vehicle& c = vehicleOf(s);
        const Fixed tyres = F(c.tyres);
        Fixed slide[4], sum = Fixed::Zero();
        Fixed dsn, dcs;
        s.wheel.SinCos(dsn, dcs);
        for (int t = 0; t < 4; ++t)
        {
            slide[t] = Fixed::Zero();
            if (!tyreShown(c, t)) continue;
            // The tyre's place off the body's middle, level: across (hz, -hx), ahead (hx, hz).
            const Fixed sx = (t % 2) ? -c.side : c.side, sz = (t < 2) ? c.ahead : -c.ahead;
            const Fixed ox = s.hz * sx + s.hx * sz, oz = -s.hx * sx + s.hz * sz;
            // Its patch's way: the body's, and the turn's (+spin takes +x toward -z).
            const Fixed px = wx + spin * oz, pz = wz - spin * ox;
            Fixed rx = s.hx, rz = s.hz;
            if (t < 2) { rx = s.hx * dcs + s.hz * dsn; rz = s.hz * dcs - s.hx * dsn; }
            slide[t] = (px * rz - pz * rx).Abs();
            sum += slide[t];
        }
        r.energy -= total;
        for (int t = 0; t < 4; ++t)
        {
            if (!tyreShown(c, t)) continue;
            const Fixed share = braked / tyres + (sum.IsPositive() ? scrubbed * slide[t] / sum : scrubbed / tyres);
            if (!share.IsPositive()) continue;
            KartBody* w = body(s.wheels[t]);
            if (!w) { r.energy += share; continue; }   // no tyre: the body keeps it
            w->TakeHeat(share);
        }
    }

    /*
     * THE WHEEL, turned by A and D. A press puts it at steerJump of the lock
     * for the kart's speed (lockAt) at once -- the wheel answers the key, not
     * a moment after it -- and held, it eases on from there to twice the
     * lock over steerEase: a tap is a gentle turn, and most of the turn is
     * in the hold, a long one a hard turn. Turned the other way it is at
     * that side's jump at once and eases again from there. Let go, it goes back to the middle at steerBack; and past where
     * it should be (the kart speeding up with the wheel turned, so the lock
     * shrinking) it comes back at that pace too.
     */
    // `steer` is a level, -kWheelFull..kWheelFull: its way turns the wheel,
    // and its size is the share of the lock (a key all of it). The ease runs
    // while the way is held, however the level moves within it.
    static void wheelTurnLocked(const Vehicle& c, Slot& s, int steer, Fixed speed, Fixed step)
    {
        const int way = (steer > 0) - (steer < 0);
        if (way != s.steer_held) s.wheel_ease = Fixed::Zero();
        s.steer_held = way;
        Fixed target = Fixed::Zero();
        if (way != 0)
        {
            s.wheel_ease = Fixed::Min(s.wheel_ease + step / c.ease, Fixed::One());
            target = lockAt(c, speed) * (c.jump + (F(2) - c.jump) * s.wheel_ease) * F(steer, kWheelFull);
            // Short of it: there at once (the press's jump, and the ease after it).
            if (((target - s.wheel) * F(way)).IsPositive()) { s.wheel = target; return; }
        }
        const Fixed turn = c.back * step;
        Fixed d = target - s.wheel;
        if (d > turn) d = turn; else if (d < -turn) d = -turn;
        s.wheel += d;
    }

    // What the step needs to know of a kart (KartWorld): its hull, the way it
    // points and how it stands.
    void standLocked(const Slot& s, KartBody& k) const
    {
        const Vehicle& c = vehicleOf(s);
        k.hull = turnedHull(c, s.wheel);
        k.sh = s.hx; k.ch = s.hz;
        k.air = s.air;
        k.stance.feet = k.y - c.ride;
        k.stance.gx = s.air ? Fixed::Zero() : s.sgx;
        k.stance.gz = s.air ? Fixed::Zero() : s.sgz;
        k.stance.over = wallRide(c) - climb();
        k.stance.x = k.x; k.stance.z = k.z;
    }

    /*
     * A KART'S END AGAINST A WALL TURNS IT ALONG THE WALL: the end the way it
     * goes is led along by the wall and the axle behind follows, the bicycle's
     * own turn -- its speed across the heading over the wheelbase. So it comes
     * off a wall it was driven into, the sooner the faster it slides.
     */
    static void ledLocked(Slot& s, const KartBody& k, const Vehicle& c, Fixed step)
    {
        if (!k.met || s.air) return;
        Fixed vx, vy, vz;
        k.Velocity(vx, vy, vz);
        const Fixed out = vx * k.nx + vz * k.nz;   // what it bounces off with is not along the wall
        vx -= k.nx * out; vz -= k.nz * out;
        if (!((vx * s.hx + vz * s.hz) * k.lever).IsPositive()) return;
        const Fixed across = vx * s.hz - vz * s.hx;
        turnLocked(s, (k.lever.raw > 0 ? across : -across) / c.base * step);
    }
    // The heading turned by `yaw`, about +y: +a takes +z toward +x.
    static void turnLocked(Slot& s, Fixed yaw)
    {
        if (yaw.IsZero()) return;
        Fixed sn, cs;
        yaw.SinCos(sn, cs);
        const Fixed nx = s.hx * cs + s.hz * sn, nz = s.hz * cs - s.hx * sn;
        const Fixed l = Fixed::Length(nx, Fixed::Zero(), nz);
        s.hx = nx / l; s.hz = nz / l;
    }

    /*
     * THE GROUND UNDER A KART, after the step moved it: on the ground it
     * rides at the ground's height and keeps its pace up and down; where the
     * ground falls away faster than gravity can follow (a lip) it flies, and
     * lands where it meets the ground again. What of the ground is a wall the
     * step has kept it out of, all but that of a shape with no balls (steepLocked). The arena's
     * walls bound it all -- for a kart below their top; one over it has left
     * (wallRide).
     */
    void groundLocked(Slot& s)
    {
        KartBody* k = body(s.body);
        if (!k) return;
        KartBody& r = *k;
        Fixed vx, vy, vz;
        r.Velocity(vx, vy, vz);
        Fixed gx, gz;
        Fixed g = groundFor(s, r, r.x, r.z, &gx, &gz) + vehicleOf(s).ride;
        if (steepLocked(s, r, vx, vz)) g = groundFor(s, r, r.x, r.z, &gx, &gz) + vehicleOf(s).ride;
        ledLocked(s, r, vehicleOf(s), dt());
        const Fixed sp = Fixed::Length(vx, Fixed::Zero(), vz), inside = bound(vehicleOf(s));
        // Past the walls' inside: over them (high enough, or out already) or stopped by them.
        const Fixed far = Fixed::Max(r.x.Abs(), r.z.Abs());
        const bool over = far > inside
                       && (r.y - vehicleOf(s).ride >= wallRide(vehicleOf(s)) - climb() || Fixed::Max(s.px.Abs(), s.pz.Abs()) > inside + F(1, 100));
        if (over)
        {
            // On the wall's top -- or a deck laid to it, if that is higher -- or past it all.
            const bool on_wall = far < wallOut() && r.y - vehicleOf(s).ride >= wallRide(vehicleOf(s)) - climb();
            const bool deck = on_wall && far <= KartArena::Half() && g > wallRide(vehicleOf(s)) + vehicleOf(s).ride;
            if (!deck)
            {
                // The rim: up from the wall's top the further out, and the
                // way down it is in. Scree: no grip (as oil), and a pull
                // down the slope whichever way the kart points.
                const Fixed out = Fixed::Max(Fixed::Zero(), far - KartArena::Half());
                const Fixed slope = rimRise() / rimDeep();
                g = (on_wall ? wallRide(vehicleOf(s)) + slope * out : voidAt()) + vehicleOf(s).ride;
                gx = gz = Fixed::Zero();
                if (on_wall)
                {
                    const bool along_x = r.x.Abs() > r.z.Abs();
                    const Fixed way = F((along_x ? r.x : r.z).raw > 0 ? 1 : -1);
                    (along_x ? gx : gz) = slope * way;
                    if (!s.air && !(r.y > g + F(5, 100)))
                    {
                        s.slip = std::max(s.slip, 3);
                        (along_x ? s.kx : s.kz) -= way * gravity() * F(2) * slope * dt();
                    }
                }
            }
        }
        // Beyond the walls too long, however it got there or stays: out.
        s.out_ticks = far > KartArena::Half() ? s.out_ticks + 1 : 0;
        // NEVER UP MORE THAN A CLIMB IN ONE STEP, over what the slope it is on
        // rises by itself: ground higher than that is the top of a roof too low
        // for the kart -- a coil whose underside comes within Headroom of its
        // feet (KartArena::ShapeUnder: no room under it). It stays at its
        // height, and nothing throws it.
        // The slope is the steeper of what it leaves and what it comes to, as a
        // kart can climb at most.
        const Fixed steep = Fixed::Min(noseRise() / noseFar(), Fixed::Max(Fixed::Length(gx, Fixed::Zero(), gz), Fixed::Length(s.sgx, Fixed::Zero(), s.sgz)));
        if (!s.air && g - r.y > climb() + steep * Fixed::Length(r.x - s.px, Fixed::Zero(), r.z - s.pz)) g = r.y;
        Fixed y = r.y;
        const Fixed step = dt();
        // A spring under it throws it up, whatever way it was going.
        if (!s.air)
            if (KartArena::SpringAt(m_live, r.x, r.z, g - vehicleOf(s).ride)) { s.air = true; s.vy = springKick(sp); }
        if (!s.air)
        {
            const Fixed flying = y + s.vy * step - gravity() * step * step * Fixed::Half();
            if (g < flying - F(2, 100)) { s.air = true; y = flying; s.vy -= gravity() * step; }
            else
            {
                // Its pace up is the slope's: a kerb lifts it and does not throw it.
                s.vy = Fixed::Min((g - y) / step, sp * steep); y = g; s.sgx = gx; s.sgz = gz;
            }
        }
        else
        {
            s.vy -= gravity() * step;
            y += s.vy * step;
            if (s.vy.IsPositive())
            {
                // Up under a tube it stops, and falls from there.
                const Fixed ride = vehicleOf(s).ride;
                Fixed roof = y;
                for (int i = 0; i < r.hull.count; ++i) roof = Fixed::Min(roof, m_live_walls.Roof(r.hull.At(i, r.x, r.z, s.hx, s.hz), r.stance, y - ride) + ride);
                if (roof < y) { y = Fixed::Max(r.y, roof); s.vy = Fixed::Zero(); }
            }
            if (!(y > g)) { y = g; s.air = false; s.vy = Fixed::Zero(); s.sgx = gx; s.sgz = gz; }
        }
        Fixed x = r.x, z = r.z;
        const bool cx = !over && x.Abs() > inside, cz = !over && z.Abs() > inside;
        if (cx) x = x.raw > 0 ? inside : -inside;
        if (cz) z = z.raw > 0 ? inside : -inside;
        if (cx || cz)
        {
            Fixed ux, uy, uz;
            r.Velocity(ux, uy, uz);
            r.SetVelocity(cx ? Fixed::Zero() : ux, Fixed::Zero(), cz ? Fixed::Zero() : uz);
        }
        r.PlaceAt(x, y, z);
        poseLocked(s, r);
        // Out: down on a lava pit's floor, or far enough down outside the walls.
        const KartArena::Pit* pit = s.air || over ? nullptr : KartArena::PitAt(m_live, x, z);
        const bool molten = pit && pit->lava && (y - vehicleOf(s).ride + pit->depth).Abs() < F(5, 100);
        const bool sky = y > skyAt();
        if (molten || sky || (over && y - vehicleOf(s).ride < lostAt()) || s.out_ticks > kOutTicks)
            damageLocked(static_cast<size_t>(&s - m_slots.data()), -1, kFullHp, molten ? "the lava" : sky ? "the sky" : s.out_ticks > kOutTicks ? "the mountains" : "the drop");
    }
    /*
     * THE WALLS OF A SHAPE WITH NO BALLS: its ground where it rises more than a step can climb
     * under the kart, or from there on steeper than noseRise() over noseFar()
     * ahead of it, or higher than noseRise() at a tyre. The kart is put back
     * out of it, along it: the way out is where the ground round that place is
     * not a wall. On the ground it loses the speed it has into it; in the air
     * it keeps it, and goes on once it is over it (thrown up beside a wall it
     * clears it as it rises).
     */
    bool steepLocked(const Slot& s, KartBody& r, Fixed& vx, Fixed& vz) const
    {
        if (m_live.shapes.empty()) return false;
        const Vehicle& c = vehicleOf(s);
        const Fixed zero = Fixed::Zero(), feet = r.y - c.ride, reach = s.air && s.vy.IsPositive() ? zero : climb();
        auto rises = [&](Fixed x, Fixed z, Fixed most) {
            Fixed h, gx, gz;
            for (const KartArena::Shape& sh : m_live.shapes)
                if (sh.balls.empty() && KartArena::ShapeUnder(sh, x, z, feet, reach, h, gx, gz) && h - feet > most) return true;
            return false;
        };
        // The first place of the kart's, its middle at (x, z), that is in one.
        Fixed ax, az, limit;
        auto in = [&](Fixed x, Fixed z) {
            ax = x; az = z; limit = climb();
            if (rises(ax, az, limit)) return true;
            if (s.air) return false;
            const Fixed on = Fixed::Max(zero, groundFor(s, r, x, z) - feet);   // what the step has risen already
            const Fixed sp = Fixed::Length(vx, zero, vz);
            if (sp.IsPositive())
            {
                const Fixed ux = vx / sp, uz = vz / sp;
                const Fixed e = KartRect{ zero, zero, s.hx, s.hz, r.hull.across, r.hull.along }.Reach(ux, uz) + r.hull.round;
                ax = x + ux * e; az = z + uz * e; limit = on + Fixed::Max(climb(), noseRise() * e / noseFar());
                if (rises(ax, az, limit)) return true;
            }
            limit = on + noseRise();
            for (int t = 0; t < 4; ++t)
            {
                if (!tyreShown(c, t)) continue;
                const Fixed sx = t % 2 ? -c.side : c.side, sz = t < 2 ? c.ahead : -c.ahead;
                ax = x + s.hz * sx + s.hx * sz; az = z - s.hx * sx + s.hz * sz;
                if (rises(ax, az, limit)) return true;
            }
            return false;
        };
        if (!in(r.x, r.z)) return false;
        Fixed mx = r.x - s.px, mz = r.z - s.pz, x = r.x, z = r.z;
        for (int i = 0; i < 3; ++i)
        {
            // The way out: where round it is free, a ball of the hull's away.
            Fixed nx, nz;
            for (int k = 0; k < 16; ++k)
            {
                Fixed sn, cs;
                (Fixed::TwoPi() * F(k, 16)).SinCos(sn, cs);
                if (!rises(ax + sn * r.hull.round, az + cs * r.hull.round, limit)) { nx += sn; nz += cs; }
            }
            Fixed l = Fixed::Length(nx, zero, nz);
            if (l < F(1, 100)) { nx = -mx; nz = -mz; l = Fixed::Length(nx, zero, nz); }
            if (!l.IsPositive()) break;
            nx /= l; nz /= l;
            const Fixed into = mx * nx + mz * nz, v = vx * nx + vz * nz;
            if (into.raw < 0) { mx -= nx * into; mz -= nz * into; }
            if (v.raw < 0 && !s.air) { vx -= nx * v; vz -= nz * v; }
            x = s.px + mx + nx * F(1, 50); z = s.pz + mz + nz * F(1, 50);
            r.met = true; r.nx = nx; r.nz = nz;
            r.lever = (ax - r.x) * s.hx + (az - r.z) * s.hz;
            if (!in(x, z)) break;
            if (i == 2) { x = s.px; z = s.pz; }
        }
        if (!s.air) r.SetVelocity(vx, zero, vz);
        r.PlaceAt(x, r.y, z);
        return true;
    }
    // Up turned onto the normal of ground that slopes (gx, gz): the half-way
    // spinor (w, x, 0, z).
    static void tiltTo(Fixed gx, Fixed gz, Fixed& tw, Fixed& tx, Fixed& tz)
    {
        const Fixed nl = Fixed::Length(-gx, Fixed::One(), -gz);
        const Fixed nx = -gx / nl, ny = Fixed::One() / nl, nz = -gz / nl;
        tw = Fixed::One() + ny; tx = nz; tz = -nx;
        const Fixed tl = Fixed::Length(tw, tx, tz);
        tw = tw / tl; tx = tx / tl; tz = tz / tl;
    }
    // The body's turn: level to the heading, then tilted to the slope it
    // stands on (or last stood on, in the air), then rolled into its lean.
    static void poseLocked(const Slot& s, OrderVector& r)
    {
        turnTo(r, s.hx, s.hz, s.sgx, s.sgz);
        if (s.lean.IsZero()) return;
        // x roll about its own +z by -lean: its top toward +x, the turn's inside.
        Fixed sn, cs;
        (-s.lean / F(2)).SinCos(sn, cs);
        const Fixed w = r.qw, x = r.qx, y = r.qy, z = r.qz;
        r.qw = w * cs - z * sn;
        r.qx = x * cs + y * sn;
        r.qy = y * cs - x * sn;
        r.qz = z * cs + w * sn;
    }
    // Turned to a heading, then tilted to ground that slopes.
    static void turnTo(OrderVector& r, Fixed hx, Fixed hz, Fixed gx, Fixed gz)
    {
        Fixed yw, yy;   // the heading's turn about +y: +z onto (hx, hz)
        halfTurn(hx, hz, yw, yy);
        Fixed tw, tx, tz;
        tiltTo(gx, gz, tw, tx, tz);
        // tilt x yaw: (tw, tx, 0, tz) x (yw, 0, yy, 0).
        r.qw = tw * yw;
        r.qx = tx * yw - tz * yy;
        r.qy = tw * yy;
        r.qz = tz * yw + tx * yy;
    }
    // +z turned about +y onto (dx, dz), as a half-angle pair (w, y); straight
    // back is a half turn.
    static void halfTurn(Fixed dx, Fixed dz, Fixed& w, Fixed& y)
    {
        const Fixed l = Fixed::Length(dx, Fixed::Zero(), dz);
        if (!l.IsPositive()) { w = Fixed::One(); y = Fixed::Zero(); return; }
        const Fixed ux = dx / l, uz = dz / l;
        const Fixed a = Fixed::One() + uz;
        if (a.raw <= (Fixed::ONE >> 20)) { w = Fixed::Zero(); y = Fixed::One(); return; }
        const Fixed n = Fixed::Length(a, ux, Fixed::Zero());
        w = a / n; y = ux / n;
    }
    // The ground under a kart at (x, z): the solid ground, or a deck it is on
    // or over -- rising it goes through one, falling it lands on it
    // (KartArena::Height).
    Fixed groundFor(const Slot& s, const OrderVector& r, Fixed x, Fixed z, Fixed* gx = nullptr, Fixed* gz = nullptr) const
    {
        const Fixed reach = s.air && s.vy.IsPositive() ? Fixed::Zero() : climb();
        return KartArena::Height(m_live, x, z, r.y - vehicleOf(s).ride, reach, gx, gz);
    }
    // ...under a shot at height y, and the top of everything at a point.
    Fixed groundAt(Fixed x, Fixed z, Fixed y) const { return KartArena::Height(m_live, x, z, y, Fixed::Zero()); }
    Fixed topAt(Fixed x, Fixed z, Fixed* gx = nullptr, Fixed* gz = nullptr) const { return KartArena::Top(m_live, x, z, gx, gz); }
    // The ground a thing on the floor is on there: under a deck or a shape's
    // overhang, what is under it (a box AddPickup put in a pyramid's hole).
    Fixed groundUnderLocked(Fixed x, Fixed z) const
    {
        return KartArena::Height(m_live, x, z, KartArena::Solid(m_live, x, z, nullptr, nullptr, nullptr, false), climb());
    }

    // What a kart touches after the step: a kart it rams.
    void touchLocked(size_t i)
    {
        Slot& s = m_slots[i];
        // A ram: boosting, at speed, into a kart not rammed a moment ago.
        if (s.boost > 0 && speedFixed(i) > F(14))
            for (size_t j = 0; j < m_slots.size(); ++j)
            {
                if (j == i || !alive(m_slots[j]) || m_slots[j].ram_safe > static_cast<int64_t>(m_tick)) continue;
                const KartBody *me = body(s.body), *other = body(m_slots[j].body);
                if (me && other && KartWorld::Abreast(*me, *other) && KartWorld::Apart(*me, *other) < ramGap())
                {
                    m_slots[j].ram_safe = static_cast<int64_t>(m_tick) + 25;
                    damageLocked(j, static_cast<int>(i), vehicleOf(s).ram);
                }
            }
    }

    // ── the weapons ─────────────────────────────────────────────────────

    // The trigger: on its press, or for as long as it is held (the minigun).
    void fireLocked(size_t i)
    {
        Slot& s = m_slots[i];
        const bool pressed = s.press != 0;
        s.press = 0;
        if (s.cooldown > 0) --s.cooldown;
        if (s.weapon == KartArms::None || m_phase == Results) return;
        const bool held = s.weapon == KartArms::Minigun ? ((s.fire || pressed) && s.cooldown == 0) : pressed;
        if (!held) return;
        Fixed x, y, z;
        if (!where(i, x, y, z)) return;
        const Fixed hx = s.hx, hz = s.hz;
        // Shots leave at the kart's own height, level: a kart on the same
        // ground is met at its middle.
        const Fixed fx = x + hx * F(15, 10), fz = z + hz * F(15, 10), fy = y;
        // WHAT FLIES LEAVES WITH THE KART'S OWN MOTION, and its own speed and
        // arc on top: a bomb lobbed at speed goes further, a rocket fired
        // backing away is slower. Its life is the crossing at the speed it has.
        Fixed kvx = Fixed::Zero(), kvz = Fixed::Zero();
        if (KartBody* k = body(s.body))
        {
            Fixed unused;
            k->Velocity(kvx, unused, kvz);
        }
        const Fixed kvy = s.vy;
        auto fly = [&](uint8_t kind, Fixed px, Fixed py, Fixed pz, Fixed vx, Fixed vy, Fixed vz, int life) {
            vx += kvx; vy += kvy; vz += kvz;
            if (life < 0) life = crossLife(Fixed::Max(F(5), Fixed::Length(vx, Fixed::Zero(), vz)));
            shootLocked(kind, i, px, py, pz, vx, vy, vz, life);
        };
        using namespace KartArms;
        switch (s.weapon)
        {
            case Rocket:  fly(RocketShot, fx, fy, fz, hx * F(30), Fixed::Zero(), hz * F(30), -1); break;
            case Mine:
            {
                const Fixed mx = x - hx * F(2), mz = z - hz * F(2);
                Shot& m = shootLocked(MineShot, i, mx, groundAt(mx, mz, y - vehicleOf(s).ride + climb()) + F(1, 10), mz, Fixed::Zero(), Fixed::Zero(), Fixed::Zero(), kMineTicks);
                m.armed = 25;
                break;
            }
            case Shotgun:
                for (int p = -2; p <= 2; ++p)
                {
                    Fixed sn, cs;
                    (F(12, 100) * F(p)).SinCos(sn, cs);
                    const Fixed dx = hx * cs + hz * sn, dz = hz * cs - hx * sn;
                    fly(Pellet, fx, fy, fz, dx * F(40), Fixed::Zero(), dz * F(40), 15);
                }
                break;
            case Boost:   s.boost = 2 * kHz; break;
            case Bomb:    fly(BombShot, x + hx * F(12, 10), y + F(55, 100), z + hz * F(12, 10), hx * F(14), F(9), hz * F(14), 3 * kHz); break;
            case Minigun: fly(Bullet, fx, fy, fz, hx * F(45), Fixed::Zero(), hz * F(45), -1); s.cooldown = 5; break;
            case Fuse:    shootLocked(FuseShot, i, x, y + F(12, 10), z, Fixed::Zero(), Fixed::Zero(), Fixed::Zero(), 125); break;
            case Sniper:  sniperLocked(i, x, fy, z, hx, hz); break;
            case Homing:  fly(HomingShot, fx, fy, fz, hx * homingSpeed(), Fixed::Zero(), hz * homingSpeed(), -1); break;
            case Oil:
                // The big slick behind it now; the drops follow as it goes on (dripLocked).
                slickLocked(i, x - hx * F(4), y, z - hz * F(4), oilReach());
                s.drips = kDrips; s.drip_in = kDripTicks;
                break;
            case Smoke:
            {
                Shot& c = shootLocked(SmokeShot, i, x, groundAt(x, z, y - vehicleOf(s).ride + climb()), z, Fixed::Zero(), Fixed::Zero(), Fixed::Zero(), kSmokeTicks);
                s.dagger = kDaggerTicks;
                for (int k = 0; k < kSmokePuffs; ++k) c.cloud[k] = takeFx();
                smokeRingLocked(c);
                break;
            }
            case Shockwave:
            {
                Shot& w = shootLocked(WaveShot, i, x, y, z, Fixed::Zero(), Fixed::Zero(), Fixed::Zero(), kWaveTicks);
                w.ring = takeRing();
                if (w.ring >= 0) placeNode(m_ring_nodes[w.ring], x, y, z);
                break;
            }
            default: break;
        }
        // Spent: the spare comes to hand.
        if (s.ammo > 0 && --s.ammo == 0) { s.weapon = s.spare; s.ammo = s.spare_ammo; s.spare = None; s.spare_ammo = 0; }
    }

    Shot& shootLocked(uint8_t kind, size_t owner, Fixed x, Fixed y, Fixed z, Fixed vx, Fixed vy, Fixed vz, int life)
    {
        Shot s; s.kind = kind; s.owner = static_cast<int>(owner);
        s.x = x; s.y = y; s.z = z; s.vx = vx; s.vy = vy; s.vz = vz; s.life = life;
        // A slick and a shockwave are drawn by their own effects (fx, ring).
        s.node = (kind == KartArms::OilShot || kind == KartArms::WaveShot || kind == KartArms::SmokeShot) ? -1 : takeNode();
        if (s.node >= 0)
        {
            using namespace KartArms;
            const ETCS::RID n = m_shot_nodes[s.node];
            const char* size = kind == HomingShot ? "0.3, 0.3, 0.8" : kind == RocketShot ? "0.35, 0.35, 0.9" : kind == Pellet ? "0.22, 0.22, 0.22"
                             : kind == Bullet ? "0.16, 0.16, 0.4" : kind == BombShot ? "0.55, 0.55, 0.55"
                             : kind == MineShot ? "0.9, 0.18, 0.9" : kind == FuseShot ? "0.5, 0.5, 0.5" : "0.1, 0.1, 1.0";
            const char* colour = kind == HomingShot ? "0.75, 0.3, 0.95, 1.0" : kind == RocketShot ? "0.95, 0.35, 0.10, 1.0" : kind == Pellet ? "1.0, 0.85, 0.3, 1.0"
                               : kind == Bullet ? "1.0, 0.95, 0.6, 1.0" : kind == BombShot ? "0.12, 0.12, 0.14, 1.0"
                               : kind == MineShot ? "0.55, 0.08, 0.08, 1.0" : kind == FuseShot ? "1.0, 0.15, 0.1, 1.0" : "0.4, 0.95, 1.0, 1.0";
            verb(n, "Create", size);
            verb(n, "SetColor", colour);
            nodeAtLocked(s);
            verb(n, "SetVisible", "1");
        }
        m_shots.push_back(s);
        return m_shots.back();
    }

    // The sniper: an instant line, level from the kart's middle, to the first
    // kart it meets, stopped by a wall, a block or ground higher than the
    // shooter's own. 100 dead on, 50 at the very edge of the kart.
    void sniperLocked(size_t i, Fixed x, Fixed y, Fixed z, Fixed hx, Fixed hz)
    {
        int hit = -1; Fixed best = sniperReach() + F(1), miss;
        for (size_t j = 0; j < m_slots.size(); ++j)
        {
            if (j == i || !alive(m_slots[j])) continue;
            const KartBody* k = body(m_slots[j].body);
            Fixed jx, jy, jz;
            if (!k || !where(j, jx, jy, jz)) continue;
            const Fixed along = (jx - x) * hx + (jz - z) * hz;
            if (along.raw <= 0 || along > sniperReach() || !(along < best)) continue;
            // The line past it, as far each side of its middle as the hull could reach.
            const KartHull h = hullOf(vehicleOf(m_slots[j]));
            const Fixed by = h.Width() + h.Length() + h.Height();
            Fixed a[3], b[3], when;
            fromHull(m_slots[j], *k, jx, jy, jz, x + hx * (along - by), y, z + hz * (along - by), a);
            fromHull(m_slots[j], *k, jx, jy, jz, x + hx * (along + by), y, z + hz * (along + by), b);
            if (!h.Meets(a, b, Fixed::Zero(), when)) continue;
            // How far out from its middle toward its edge the line goes by, 0 to 1.
            const Fixed mid[3] = { (a[0] + b[0]) * Fixed::Half(), (a[1] + b[1]) * Fixed::Half(), (a[2] + b[2]) * Fixed::Half() };
            best = along; hit = static_cast<int>(j);
            const Fixed up = mid[1] + h.middle - vehicleOf(m_slots[j]).ride;   // of the kart's own middle, where a shot leaves one
            miss = Fixed::Min(Fixed::One(), Fixed::Max(mid[0].Abs() / h.Width(), Fixed::Max(up.Abs() / (h.up + h.round), mid[2].Abs() / h.Length())));
        }
        Fixed reach = hit >= 0 ? best : sniperReach();
        for (Fixed t = F(1); t < reach; t += F(1, 2))
        {
            const Fixed sx = x + hx * t, sz = z + hz * t;
            if (solidAt(sx, y, sz, F(1, 10)) || groundAt(sx, sz, y) > y - F(15, 100)) { reach = t; hit = -1; break; }
        }
        Shot& tr = shootLocked(KartArms::Tracer, i, x + hx * reach * Fixed::Half(), y, z + hz * reach * Fixed::Half(),
                               hx, Fixed::Zero(), hz, 8);
        if (tr.node >= 0) verb(m_shot_nodes[tr.node], "Create", "0.1, 0.1, " + fmt1(reach.ToFloat()));
        if (hit >= 0) damageLocked(static_cast<size_t>(hit), static_cast<int>(i), 100 - static_cast<int>((F(50) * miss).raw >> 32));
    }

    // Every shot one tick on: flown, met, burst or spent.
    void shotsLocked()
    {
        using namespace KartArms;
        std::vector<Shot> keep;
        keep.reserve(m_shots.size());
        for (Shot s : m_shots)
        {
            bool gone = false;
            --s.life;
            switch (s.kind)
            {
                case RocketShot: case Pellet: case Bullet: case BombShot: case HomingShot:
                {
                    if (s.kind == BombShot) s.vy -= gravity() * dt();
                    if (s.kind == HomingShot) { homeLocked(s); if (s.life % 4 == 0) wispLocked(s.x, s.y, s.z); }
                    const Fixed was_x = s.x, was_y = s.y, was_z = s.z;
                    s.x += s.vx * dt(); s.y += s.vy * dt(); s.z += s.vz * dt();
                    // A rocket's flame, low over a slick, lights it.
                    if (s.kind == RocketShot || s.kind == HomingShot) igniteNearLocked(s.x, s.y, s.z, F(1, 2));
                    const Fixed was[3] = { was_x, was_y, was_z }, now[3] = { s.x, s.y, s.z };
                    Fixed when;
                    int hit = kartOn(was, now, s.owner, F(25, 100), when);
                    if (hit >= 0)
                    {
                        // It is where it met the kart, if no wall is before that.
                        const Fixed dx = s.x - was_x, dy = s.y - was_y, dz = s.z - was_z, far = Fixed::Length(dx, dy, dz) * when;
                        for (Fixed on = Fixed::Half(); on < far && hit >= 0; on += Fixed::Half())
                        {
                            const Fixed t = when * on / far;
                            if (solidAt(was_x + dx * t, was_y + dy * t, was_z + dz * t, F(2, 10))) { hit = -1; when = t; }
                        }
                        s.x = was_x + dx * when; s.y = was_y + dy * when; s.z = was_z + dz * when;
                    }
                    const bool wall = solidAt(s.x, s.y, s.z, F(2, 10));
                    const bool ground = s.y < groundAt(s.x, s.z, s.y) + (s.kind == BombShot ? F(3, 10) : F(5, 100));
                    if (hit >= 0 || wall || ground || s.life <= 0)
                    {
                        gone = true;
                        // Met a wall or the ground: it bursts on the side it came from, not inside.
                        if (hit < 0 && (wall || ground)) { s.x = was_x; s.y = was_y; s.z = was_z; }
                        if (s.kind == RocketShot)    burstLocked(s.x, s.y, s.z, F(4), 40, s.owner);
                        else if (s.kind == BombShot) burstLocked(s.x, s.y, s.z, F(45, 10), 40, s.owner, 1);
                        else if (s.kind == HomingShot) burstLocked(s.x, s.y, s.z, F(3), 30, s.owner, 2);
                        else if (hit >= 0)           damageLocked(static_cast<size_t>(hit), s.owner, s.kind == Pellet ? 10 : 4);
                    }
                    break;
                }
                case MineShot:
                    if (s.armed > 0) --s.armed;
                    else if (kartAt(s.x, s.y, s.z, s.owner, F(6, 10)) >= 0) { gone = true; burstLocked(s.x, s.y, s.z, mineReach(), 30, s.owner, 1); }
                    // Left alone it does not lie there for good: its last two
                    // seconds it blinks, and then it bursts by itself.
                    if (!gone && s.life <= 0) { gone = true; burstLocked(s.x, s.y, s.z, mineReach(), 30, s.owner, 1); }
                    else if (!gone && s.life < 2 * kHz && s.life % 10 == 0 && s.node >= 0)
                        verb(m_shot_nodes[s.node], "SetColor", (s.life / 10) % 2 ? "1.0, 0.9, 0.2, 1.0" : "0.55, 0.08, 0.08, 1.0");
                    break;
                case OilShot:
                {
                    // On each tyre that touches it, whoever's -- the kart that
                    // dropped it too, once it has left it (`armed` while it has
                    // not): a kart is oiled on as many tyres as are on oil, hurt
                    // on any that are on fire, and a burnt point is clean ground.
                    Fixed took = Fixed::Zero(), most = Fixed::Zero(), hx = s.x, hz = s.z;
                    for (size_t j = 0; j < m_slots.size(); ++j)
                    {
                        Slot& o = m_slots[j];
                        if (!alive(o) || o.air) continue;
                        bool on = false;
                        int hit[4] = { 0, 0, 0, 0 };
                        Fixed px[4], pz[4];
                        for (int t = 0; t < 4; ++t)
                        {
                            Fixed tx, ty, tz;
                            if (!tyreAt(o, t, tx, ty, tz)) continue;
                            // On the oil where it lies (slickOver), not on a deck over it.
                            Fixed at;
                            hit[t] = Fixed::Length(tx - s.x, Fixed::Zero(), tz - s.z) <= s.reach && slickOver(s, tx, tz, at)
                                  && (ty - (at + s.y - s.bed)).Abs() < F(1);
                            px[t] = tx; pz[t] = tz;
                            on = on || hit[t];
                        }
                        if (static_cast<int>(j) == s.owner && s.armed) { if (!on) s.armed = 0; continue; }
                        KartBody* k = body(o.body);
                        const Fixed quarter = k ? k->mass / F(4) : Fixed::One();
                        bool burnt = false;
                        for (int t = 0; t < 4; ++t)
                        {
                            if (!hit[t]) continue;
                            const int st = oilStateLocked(s, px[t], pz[t]);
                            if (st == 2) continue;
                            o.oil[t] = kSlipTicks;
                            KartBody* w = body(o.wheels[t]);
                            if (st == 1)
                            {
                                burnt = true;
                                if (w) w->TakeHeat(burnHeats() * quarter);
                                continue;
                            }
                            // What this tyre shed this tick (its heat before the
                            // interaction, less its heat now), a share into the oil,
                            // out of the body it went to.
                            if (!w || !k) continue;
                            const Fixed shed = o.tyre_heat[t] - w->Heat();
                            if (!shed.IsPositive()) continue;
                            Fixed q = shed * oilTakes();
                            {
                                KartBody& r = *k;
                                q = Fixed::Min(q, r.Heat());
                                r.energy -= q;
                                k->said = false;
                            }
                            took += q;
                            if (q > most) { most = q; hx = px[t]; hz = pz[t]; }
                        }
                        if (burnt && m_tick % kBurnHurtEvery == 0) damageLocked(j, s.owner, kBurnHurt, "a burning slick");
                    }
                    s.heat += took;
                    s.heat -= s.heat * oilCools();
                    if (s.lit < 0 && s.heat >= oilMassOf(s) * oilFlash()) igniteLocked(s, hx, hz);
                    if (s.lit >= 0)
                    {
                        if (static_cast<int64_t>(m_tick) >= burntOutLocked(s)) gone = true;
                        else
                        {
                            flamesLocked(s);
                            // THE FIRE CROSSES TO SLICKS IT TOUCHES [his ask 2026-12-08]: where an unlit slick's disc meets
                            // this one's, the point on this one's edge toward it; when this fire's front reaches that
                            // point, the other lights there -- and its own front runs on from it, at the same pace.
                            for (Shot& o : m_shots)
                            {
                                if (&o == &s || o.kind != OilShot || o.lit >= 0) continue;
                                const Fixed dx = o.x - s.x, dz = o.z - s.z;
                                const Fixed d = Fixed::Length(dx, Fixed::Zero(), dz);
                                if (!d.IsPositive() || !(d < s.reach + o.reach)) continue;
                                const Fixed k = (d < s.reach ? d : s.reach) / d;
                                const Fixed px = s.x + dx * k, pz = s.z + dz * k;
                                if (oilStateLocked(s, px, pz) == 1) igniteLocked(o, px, pz);
                            }
                        }
                    }
                    else if (s.life <= 0) gone = true;
                    else if ((s.life == 20 || s.life == 10) && s.fx >= 0)   // drying up
                        dressLocked(m_fx_nodes[s.fx], slickSize(s.reach.ToFloat() * s.life / 30.0f), kOilColour, 0.0f, 0.0f);
                    else if ((s.life == 20 || s.life == 10) && s.slick >= 0)
                    {
                        const std::string f = fmt3(s.life / 30.0f);
                        verb(m_slick_nodes[s.slick].node, "Create", f + ", 1, " + f);
                    }
                    break;
                }
                case SmokeShot:
                    if (s.life <= 0) gone = true;
                    else smokeRingLocked(s);
                    break;
                case WaveShot:
                {
                    // The ring's front, out from where it was set off: every
                    // kart it passes, once (`armed` keeps who), hurt and thrown.
                    const Fixed front = waveReach() * F(kWaveTicks - s.life, kWaveTicks);
                    for (size_t j = 0; j < m_slots.size(); ++j)
                    {
                        Fixed jx, jy, jz;
                        if (static_cast<int>(j) == s.owner || (s.armed >> j & 1) || !alive(m_slots[j]) || !where(j, jx, jy, jz)) continue;
                        const Fixed dx = jx - s.x, dz = jz - s.z, d = Fixed::Length(dx, Fixed::Zero(), dz);
                        if (d > front + vehicleOf(m_slots[j]).reach || (jy - s.y).Abs() > F(5, 2)) continue;
                        s.armed |= 1 << j;
                        if (d.IsPositive()) { m_slots[j].kx += dx / d * waveThrow(); m_slots[j].kz += dz / d * waveThrow(); }
                        damageLocked(j, s.owner, 15);
                    }
                    if (s.ring >= 0)
                    {
                        const float across = 2.0f * (front.ToFloat() + 0.6f), t = static_cast<float>(kWaveTicks - s.life) / kWaveTicks;
                        dressLocked(m_ring_nodes[s.ring], fmt1(across) + ", 0.6, " + fmt1(across), "0.45, 0.85, 1.0, 1.0", t < 0.5f ? 1.4f : t < 0.75f ? 0.9f : 0.45f, 0.0f);
                    }
                    if (s.life <= 0) gone = true;
                    break;
                }
                case FuseShot:
                {
                    Fixed ox, oy, oz;
                    if (s.owner < 0 || !alive(m_slots[s.owner]) || !where(static_cast<size_t>(s.owner), ox, oy, oz)) { gone = true; break; }
                    s.x = ox; s.y = oy + F(12, 10); s.z = oz;
                    if (s.life <= 0) { gone = true; burstLocked(ox, oy, oz, F(6), 50, s.owner); }
                    break;
                }
                default: if (s.life <= 0) gone = true; break;   // a tracer fades
            }
            if (gone) dropShotLocked(s);
            else { nodeAtLocked(s); keep.push_back(s); }
        }
        m_shots.swap(keep);
        wispsLocked();
    }
    void dropShotLocked(Shot& s)
    {
        freeNode(s.node); freeFx(s.fx); freeRing(s.ring); freeSlick(s.slick); s.node = s.fx = s.ring = s.slick = -1;
        for (int& c : s.cloud) { freeFx(c); c = -1; }
    }
    // Is (x, z) in a cloud of smoke?
    bool smokedAt(Fixed x, Fixed z) const
    {
        for (const Shot& s : m_shots)
            if (s.kind == KartArms::SmokeShot && s.life > kSmokeTicks - kSmokeThick - (kSmokeTicks - kSmokeThick) * 2 / 3   // while it is thick enough to hide in
                && Fixed::Length(x - s.x, Fixed::Zero(), z - s.z) < smokeRingR(kSmokeTicks - s.life) + F(3)) return true;
        return false;
    }
    /*
     * THE DAGGER: every fifth of a second while it lasts, 8 to each kart
     * whose middle is within a kart's length of this one's -- up against
     * it, side by side, nose to tail. Its blade is drawn out of the nose: a
     * spear, longer than it cuts, so it reads as one.
     */
    void daggerLocked(size_t i)
    {
        Slot& s = m_slots[i];
        if (s.dagger <= 0) return;
        --s.dagger;
        Fixed x, y, z;
        if (!where(i, x, y, z)) return;
        if (s.dagger % 10 == 0)
            for (size_t j = 0; j < m_slots.size(); ++j)
            {
                Fixed jx, jy, jz;
                if (j == i || !alive(m_slots[j]) || !where(j, jx, jy, jz)) continue;
                if (Fixed::Length(jx - x, jy - y, jz - z) < daggerReach()) damageLocked(j, static_cast<int>(i), 8, "a dagger");
            }
        if (s.dagger_fx < 0 && s.dagger > 0) s.dagger_fx = takeFx();
        if (s.dagger_fx >= 0)
        {
            if (s.dagger <= 0) { freeFx(s.dagger_fx); s.dagger_fx = -1; return; }
            const ETCS::RID n = m_fx_nodes[static_cast<size_t>(s.dagger_fx)];
            dressLocked(n, "0.1, 0.1, 4.2", "0.95, 0.95, 1.0, 1.0", 0.9f, 0.0f);   // a spear: out of the nose, three times the old blade
            if (KartBody* c = body(n))
            {
                KartBody& r = *c;
                r.PlaceAt(x + s.hx * F(27, 10), y, z + s.hz * F(27, 10));
                Fixed w, yy;
                halfTurn(s.hx, s.hz, w, yy);
                r.qw = w; r.qx = r.qz = Fixed::Zero(); r.qy = yy;
                c->said = false;
            }
        }
    }

    // A homing rocket's turn: toward the nearest kart ahead of it, an eighth
    // of the way round a tick, and toward its height -- at its own speed.
    void homeLocked(Shot& s)
    {
        const Fixed speed = Fixed::Length(s.vx, Fixed::Zero(), s.vz);
        if (!speed.IsPositive()) return;
        const Fixed ux = s.vx / speed, uz = s.vz / speed;
        int at = -1; Fixed best = homingSight(), bx, by, bz;
        for (size_t j = 0; j < m_slots.size(); ++j)
        {
            Fixed jx, jy, jz;
            if (static_cast<int>(j) == s.owner || !alive(m_slots[j]) || !where(j, jx, jy, jz) || smokedAt(jx, jz)) continue;   // smoke hides it
            const Fixed dx = jx - s.x, dz = jz - s.z, d = Fixed::Length(dx, Fixed::Zero(), dz);
            if (!(d < best) || !(dx * ux + dz * uz).IsPositive()) continue;
            best = d; at = static_cast<int>(j); bx = dx; by = jy - s.y; bz = dz;
        }
        if (at < 0 || !best.IsPositive()) { s.vy = Fixed::Zero(); return; }
        Fixed nx = ux + (bx / best - ux) / F(8), nz = uz + (bz / best - uz) / F(8);
        const Fixed l = Fixed::Length(nx, Fixed::Zero(), nz);
        if (!l.IsPositive()) return;
        // It turns, and keeps the speed it left with (the kart's motion on its own).
        s.vx = nx / l * speed; s.vz = nz / l * speed;
        s.vy = Fixed::Max(F(-6), Fixed::Min(F(6), by * F(2)));
    }

    /*
     * THE WEAPONS' EFFECTS, drawn only and no part of the state: a homing
     * rocket's WISPS of smoke behind it, an oil SLICK flat on the ground, a
     * shockwave's RING. Each a pooled node (kart_fx.etcs: a ball; kart_ring
     * .etcs: the ring this battle baked), DRESSED when it changes and not
     * otherwise -- a verb on a node is a line of the scene's record, so an
     * effect says a handful in its life, not one a tick: a wisp swells in
     * three steps, a slick dries in three, a ring is sized a tick (it is one
     * node, where beads round it would be a dozen).
     */
    struct Dress { std::string size, colour; float glow = 0.0f, smoke = 0.0f; bool up = false; ETCS::RID mesh = 0; };
    void dressLocked(ETCS::RID n, const std::string& size, const std::string& colour, float glow, float smoke)
    {
        Dress& d = m_dress[n];
        if (d.size != size)     { verb(n, "Create", size); d.size = size; }
        if (d.colour != colour) { verb(n, "SetColor", colour); d.colour = colour; }
        if (d.glow != glow)     { verb(n, "SetGlow", fmt3(glow)); d.glow = glow; }
        if (d.smoke != smoke)   { verb(n, "SetSmoke", fmt3(smoke)); d.smoke = smoke; }
        if (!d.up)              { verb(n, "SetVisible", "1"); d.up = true; }
    }
    void undressLocked(ETCS::RID n)
    {
        Dress& d = m_dress[n];
        if (!d.up) return;
        parkNode(n);
        d.up = false; d.size.clear();
    }
    static int takeOf(std::vector<bool>& busy)
    {
        for (size_t n = 0; n < busy.size(); ++n) if (!busy[n]) { busy[n] = true; return static_cast<int>(n); }
        return -1;
    }
    int  takeFx()        { return takeOf(m_fx_busy); }
    int  takeRing()      { return takeOf(m_ring_busy); }
    // Freed, an effect is set square again: a slick tilted to a ramp, or a
    // spear turned to a heading, would otherwise lend its turn to whatever takes it next.
    void freeFx(int n)
    {
        if (n < 0 || n >= static_cast<int>(m_fx_busy.size())) return;
        m_fx_busy[n] = false;
        undressLocked(m_fx_nodes[n]);
        if (KartBody* c = body(m_fx_nodes[n]))
        {
            KartBody& r = *c;
            r.qw = Fixed::One(); r.qx = r.qy = r.qz = Fixed::Zero();
            c->said = false;
        }
    }
    void freeSlick(int n)
    {
        if (n < 0 || n >= static_cast<int>(m_slick_busy.size())) return;
        m_slick_busy[n] = false;
        parkNode(m_slick_nodes[n].node);
        if (n < static_cast<int>(m_flames.size()) && m_flames[n].blue.node)
        {
            parkNode(m_flames[n].blue.node); parkNode(m_flames[n].orange.node);
        }
    }
    /*
     * A SLICK'S FLAMES (drawn only): where it is burning now, as its schedule says
     * (litAtLocked) -- the band between the circle the front has reached and the one
     * burnt out behind it, about the point it lit, kept to the slick's own disc -- a
     * thin blue sheet over the oil, and orange at its edges: the front running out,
     * and the slick's own rim where the band meets it. Each mesh a ring of
     * kFlameAround quads, its points at the ground under them; made again every
     * kFlameEvery ticks while it burns. A drop, too small to drape, glows orange.
     */
    static constexpr int kFlameAround = 32, kFlameEvery = 3;
    void flamesLocked(Shot& s)
    {
        if (s.lit < 0) return;
        if (s.flamed >= 0 && static_cast<int64_t>(m_tick) - s.flamed < kFlameEvery) return;
        s.flamed = static_cast<int64_t>(m_tick);
        if (s.slick < 0 || s.slick >= static_cast<int>(m_flames.size()) || !m_flames[s.slick].blue.node)
        {
            if (s.fx >= 0) dressLocked(m_fx_nodes[s.fx], slickSize(s.reach.ToFloat()), "1.0, 0.55, 0.15, 0.85", 1.0f, 0.0f);
            return;
        }
        const Flames& f = m_flames[s.slick];
        const float age = static_cast<float>(static_cast<int64_t>(m_tick) - s.lit) / kHz;
        const float front = flameFront().ToFloat();
        const float outer = age * front, inner = std::max(0.0f, (age - static_cast<float>(kBurnTicks) / kHz) * front);
        const float edge = 0.7f;   // the orange band's width, at the front
        const float cx = s.lx.ToFloat(), cz = s.lz.ToFloat(), reach = s.reach.ToFloat();
        // A point of the band about the lit point, kept to the slick's disc, at the ground under it.
        auto at = [&](float rad, float ang, float lift, float& x, float& y, float& z) {
            x = cx + rad * std::sin(ang); z = cz + rad * std::cos(ang);
            const float d = std::sqrt(x * x + z * z);
            if (d > reach && d > 1e-4f) { x *= reach / d; z *= reach / d; }
            Fixed g;
            const bool on = slickOver(s, s.x + Fixed::From(x), s.z + Fixed::From(z), g);
            y = (on ? (g - s.bed).ToFloat() : 0.0f) + slickLift() + lift;
        };
        auto ring = [&](ETCS::RID mesh, float a, float b, float lift) {
            verb(mesh, "Clear", "");
            if (!(b > a + 0.01f)) return;
            for (int k = 0; k <= kFlameAround; ++k)
            {
                const float ang = 6.2831853f * static_cast<float>(k) / kFlameAround;
                float x, y, z;
                at(a, ang, lift, x, y, z);
                verb(mesh, "AddVertex", fmt3(x) + ", " + fmt3(y) + ", " + fmt3(z) + ", 0, 1, 0");
                at(b, ang, lift, x, y, z);
                verb(mesh, "AddVertex", fmt3(x) + ", " + fmt3(y) + ", " + fmt3(z) + ", 0, 1, 0");
            }
            for (int k = 0; k < kFlameAround; ++k)
            {
                const int i0 = 2 * k, o0 = 2 * k + 1, i1 = 2 * k + 2, o1 = 2 * k + 3;
                verb(mesh, "AddTriangle", std::to_string(i0) + ", " + std::to_string(i1) + ", " + std::to_string(o0));
                verb(mesh, "AddTriangle", std::to_string(o0) + ", " + std::to_string(i1) + ", " + std::to_string(o1));
            }
        };
        const float split = std::max(inner, outer - edge);
        ring(f.blue.mesh, inner, split, 0.04f);
        // Orange at the front, and at the slick's rim within the burning band: the
        // rim is where the band's points are kept to the disc, so a band out past
        // the rim lies along it.
        ring(f.orange.mesh, split, outer, 0.07f);
        for (const MeshNode* n : { &f.blue, &f.orange })
        {
            poseNode(n->node, s.x, s.y, s.z, 0, Fixed::Zero(), Fixed::One());
            verb(n->node, "Create", "1, 1, 1");
            verb(n->node, "SetVisible", "1");
        }
    }
    void freeRing(int n) { if (n >= 0 && n < static_cast<int>(m_ring_busy.size())) { m_ring_busy[n] = false; undressLocked(m_ring_nodes[n]); } }
    static std::string slickSize(float reach) { const std::string d = fmt1(2.0f * reach); return d + ", 0.08, " + d; }
    static constexpr const char* kOilColour = "0.05, 0.05, 0.08, 1.0";
    // A slick of `reach` on the ground under (x, z), dropped by kart i, laid
    // on its slope (a ramp's, a hill's); `lift` over the ground, so a drop on
    // the big slick is seen on it.
    void slickLocked(size_t i, Fixed x, Fixed y, Fixed z, Fixed reach, Fixed lift = Fixed::Zero())
    {
        Fixed gx = Fixed::Zero(), gz = Fixed::Zero();
        const Fixed h = KartArena::Height(m_live, x, z, y - vehicleOf(m_slots[i]).ride + climb(), Fixed::Zero(), &gx, &gz);
        Shot& o = shootLocked(KartArms::OilShot, i, x, h + F(4, 100) + lift, z, Fixed::Zero(), Fixed::Zero(), Fixed::Zero(), kOilTicks);
        o.reach = reach;
        o.bed = h;
        o.armed = 1;   // its kart is on it: not oiled by it until it has left it
        // The big slick is laid over the ground (a ramp's curve, a hill, a
        // lip); the drops are small enough to lie flat on their slope.
        if (reach > F(3) && (o.slick = takeOf(m_slick_busy)) >= 0)
        {
            const MeshNode& sn = m_slick_nodes[o.slick];
            drapeLocked(sn.mesh, o);
            poseNode(sn.node, o.x, o.y, o.z, 0, Fixed::Zero(), Fixed::One());
            verb(sn.node, "Create", "1, 1, 1");
            verb(sn.node, "SetVisible", "1");
            return;
        }
        o.fx = takeFx();
        if (o.fx >= 0)
        {
            poseNode(m_fx_nodes[o.fx], o.x, o.y, o.z, 0, Fixed::Zero(), Fixed::One(), gx, gz);
            dressLocked(m_fx_nodes[o.fx], slickSize(reach.ToFloat()), kOilColour, 0.0f, 0.0f);
        }
    }
    // A slick's oil at (x, z): the ground there, if it is within a step
    // (slickStep) of the ground the slick lies on -- so where it is drawn
    // (drapeLocked) is where it oils.
    static Fixed slickStep() { return F(1); }
    /*
     * THE OIL'S FIRE. A slick holds heat over its mass -- its area at oilPerArea(),
     * in a quarter-kart's units, as a tyre's heat is reckoned (markOf) -- and lights
     * when that is oilFlash() a unit of it: hot is a temperature, the unordered
     * energy over what holds it. A tyre on it gives it oilTakes() of what the tyre
     * shed that tick, out of the kart's body that shed would have warmed, so nothing
     * is made: a long spin on the slick heats it until it lights. It cools by
     * oilCools() of its heat a tick. Fire lights it outright: a burst whose tree
     * reaches it (reachedBy, the burst's own measure of its energy at a place), a
     * rocket low over it.
     *
     * LIT, ITS BURNING IS DECIDED: from the point it lit, the fire runs out over it at
     * flameFront() and each point burns kBurnTicks -- so a point's lighting and its
     * going out are ticks known the moment it lights (litAtLocked), the same on every
     * runtime, and the slick is gone when its farthest point is burnt (burntOutLocked),
     * a dozen seconds and more, as long as it lies unlit. A tyre on a burning point is hurt and
     * heated; on a burnt one it is on clean ground.
     */
    static Fixed oilPerArea()  { return F(1, 20); }
    static Fixed oilFlash()    { return F(1, 2); }
    static Fixed oilTakes()    { return F(1, 2); }
    static Fixed oilCools()    { return F(1, 100); }
    static Fixed flameFront()  { return F(4); }       // slow enough to watch it spread [his ask 2026-12-08: burn much longer]
    static constexpr int kBurnTicks = 12 * kHz;       // each point burns as long as an unlit slick lies [was 3 s]
    static constexpr int kBurnHurtEvery = 5, kBurnHurt = 1;   // 10 a second on fire
    static Fixed burnHeats()   { return F(1, 10); }   // into a tyre on a burning point, a tick, of a quarter-kart
    static Fixed oilMassOf(const Shot& s) { return Fixed::Pi() * s.reach * s.reach * oilPerArea(); }
    int64_t litAtLocked(const Shot& s, Fixed x, Fixed z) const
    {
        if (s.lit < 0) return -1;
        const Fixed d = Fixed::Length(x - (s.x + s.lx), Fixed::Zero(), z - (s.z + s.lz));
        return s.lit + static_cast<int64_t>((d * F(kHz) / flameFront()).ToInt());
    }
    // A point of a slick: 0 oil, 1 burning, 2 burnt clean.
    int oilStateLocked(const Shot& s, Fixed x, Fixed z) const
    {
        const int64_t at = litAtLocked(s, x, z);
        if (at < 0 || static_cast<int64_t>(m_tick) < at) return 0;
        return static_cast<int64_t>(m_tick) < at + kBurnTicks ? 1 : 2;
    }
    int64_t burntOutLocked(const Shot& s) const
    {
        const Fixed far = Fixed::Length(s.lx, Fixed::Zero(), s.lz) + s.reach;
        return s.lit + static_cast<int64_t>((far * F(kHz) / flameFront()).ToInt()) + kBurnTicks;
    }
    void igniteLocked(Shot& s, Fixed x, Fixed z)
    {
        if (s.lit >= 0) return;
        Fixed dx = x - s.x, dz = z - s.z;
        const Fixed d = Fixed::Length(dx, Fixed::Zero(), dz);
        if (d > s.reach && d.IsPositive()) { dx = dx * s.reach / d; dz = dz * s.reach / d; }
        s.lit = static_cast<int64_t>(m_tick); s.lx = dx; s.lz = dz;
    }
    // Every unlit slick a fire at (x, y, z) is within `r` of, and low enough over: lit there.
    void igniteNearLocked(Fixed x, Fixed y, Fixed z, Fixed r)
    {
        for (Shot& s : m_shots)
            if (s.kind == KartArms::OilShot && s.lit < 0 && (y - s.y).Abs() < F(3, 2)
                && Fixed::Length(x - s.x, Fixed::Zero(), z - s.z) <= s.reach + r)
                igniteLocked(s, x, z);
    }
    bool slickOver(const Shot& o, Fixed x, Fixed z, Fixed& at)
    {
        at = KartArena::Height(m_live, x, z, o.bed + slickStep(), climb());
        return (at - o.bed).Abs() < slickStep();
    }
    /*
     * THE OIL OVER THE GROUND: a disc of kSlickRings rings by kSlickSpokes
     * spokes about its middle, each point at the ground under it, so a slick
     * curves along an arc, over a hill and round a lip. A spoke ends where
     * the ground steps by more than slickStep() -- found by halving between
     * the last point on the slick's own ground and the first off it, so the
     * oil runs right up to the lip -- and the rest of it stays there: none of
     * it hangs down a wall. Lifted a hair off the ground it lies on (drawn
     * only), so the two never fight for the same depth.
     */
    static constexpr int kSlickRings = 8, kSlickSpokes = 32;
    static float slickLift() { return 0.02f; }
    void drapeLocked(ETCS::RID mesh, const Shot& o)
    {
        verb(mesh, "Clear", "");
        auto add = [&](float dx, float y, float dz, Fixed gx, Fixed gz) {
            const float nx = -gx.ToFloat(), nz = -gz.ToFloat(), l = std::sqrt(nx * nx + 1.0f + nz * nz);
            verb(mesh, "AddVertex", fmt3(dx) + ", " + fmt3(y) + ", " + fmt3(dz) + ", " + fmt3(nx / l) + ", " + fmt3(1.0f / l) + ", " + fmt3(nz / l));
        };
        auto tri = [&](int a, int b, int c) {
            verb(mesh, "AddTriangle", std::to_string(a) + ", " + std::to_string(b) + ", " + std::to_string(c));
        };
        Fixed gx = Fixed::Zero(), gz = Fixed::Zero();
        KartArena::Height(m_live, o.x, o.z, o.bed + slickStep(), climb(), &gx, &gz);
        add(0.0f, slickLift(), 0.0f, gx, gz);
        for (int k = 0; k < kSlickSpokes; ++k)
        {
            Fixed sn, cs;
            (Fixed::TwoPi() * F(k, kSlickSpokes)).SinCos(sn, cs);
            Fixed lx = Fixed::Zero(), lz = Fixed::Zero(), ly = Fixed::Zero(), lgx = gx, lgz = gz;
            bool held = true;
            for (int r = 1; r <= kSlickRings; ++r)
            {
                const Fixed out = o.reach * F(r, kSlickRings);
                Fixed at, px = gx, pz = gz;
                if (held && slickOver(o, o.x + out * sn, o.z + out * cs, at))
                {
                    KartArena::Height(m_live, o.x + out * sn, o.z + out * cs, o.bed + slickStep(), climb(), &px, &pz);
                    lx = out * sn; lz = out * cs; ly = at - o.bed; lgx = px; lgz = pz;
                }
                else if (held)
                {
                    // The lip, between the last point on and this one off: halved six times.
                    Fixed on = o.reach * F(r - 1, kSlickRings), off = out;
                    for (int h = 0; h < 6; ++h)
                    {
                        const Fixed mid = (on + off) * Fixed::Half();
                        Fixed am;
                        if (slickOver(o, o.x + mid * sn, o.z + mid * cs, am)) { on = mid; lx = mid * sn; lz = mid * cs; ly = am - o.bed; }
                        else off = mid;
                    }
                    held = false;
                }
                add(lx.ToFloat(), ly.ToFloat() + slickLift(), lz.ToFloat(), lgx, lgz);
            }
        }
        // Vertex 0 the middle; spoke k's ring r at 1 + k * kSlickRings + (r - 1).
        auto at = [](int k, int r) { return 1 + (k % kSlickSpokes) * kSlickRings + (r - 1); };
        for (int k = 0; k < kSlickSpokes; ++k)
        {
            tri(0, at(k, 1), at(k + 1, 1));
            for (int r = 1; r < kSlickRings; ++r)
            {
                tri(at(k, r), at(k, r + 1), at(k + 1, r + 1));
                tri(at(k, r), at(k + 1, r + 1), at(k + 1, r));
            }
        }
    }
    // The oil after the big slick: a drop behind the kart every kDripTicks
    // as it goes on, each smaller than the last.
    void dripLocked(size_t i)
    {
        Slot& s = m_slots[i];
        if (s.drips <= 0 || --s.drip_in > 0) return;
        Fixed x, y, z;
        if (!where(i, x, y, z)) { s.drips = 0; return; }
        const int k = kDrips - s.drips;
        slickLocked(i, x - s.hx * F(2), y, z - s.hz * F(2), dripReach(k), F(k + 1, 200));
        --s.drips; s.drip_in = kDripTicks;
    }
    /*
     * A SMOKE BOMB IS A RING: kSmokePuffs puffs round where it went off,
     * spreading from 3 out to 16 over its thick five seconds -- fast, then
     * slowing -- and on to 20 as it thins over fifteen, so it walls a kart
     * in and anyone outside out. Each puff is 9 to 17 across as it swells,
     * 5 to 8 high. Placed every tick (rows, not lines), turning
     * slowly; dressed kSmokeSteps times over its life (a verb a puff each):
     * swelling all along, dense while thick, thinning to nothing after.
     */
    static Fixed smokeRingR(int age)
    {
        if (age < kSmokeThick) { const Fixed v = Fixed::One() - F(age, kSmokeThick); return F(3) + F(13) * (Fixed::One() - v * v); }
        return F(16) + F(4) * F(std::min(age, kSmokeTicks) - kSmokeThick, kSmokeTicks - kSmokeThick);
    }
    void smokeRingLocked(const Shot& c)
    {
        const int age = kSmokeTicks - c.life;
        const Fixed r = smokeRingR(age);
        for (int k = 0; k < kSmokePuffs; ++k)
        {
            if (c.cloud[k] < 0) continue;
            Fixed sn, cs;
            (Fixed::TwoPi() * F(k, kSmokePuffs) + F(age, 6 * kHz * 10)).SinCos(sn, cs);
            placeNode(m_fx_nodes[static_cast<size_t>(c.cloud[k])], c.x + sn * r, c.y + F(6, 5) + F(k % 2, 2), c.z + cs * r);
        }
        const int step = age * kSmokeSteps / kSmokeTicks;
        if (age > 0 && step == (age - 1) * kSmokeSteps / kSmokeTicks) return;
        const int at = step * kSmokeTicks / kSmokeSteps;   // the age this step stands for
        const float g = static_cast<float>(step) / kSmokeSteps;
        const float thin = at < kSmokeThick ? 0.0f : static_cast<float>(at - kSmokeThick) / (kSmokeTicks - kSmokeThick);
        const std::string w = fmt1(9.0f + 8.0f * g), h = fmt1(4.8f + 3.45f * g);
        for (int k = 0; k < kSmokePuffs; ++k)
            if (c.cloud[k] >= 0)
                dressLocked(m_fx_nodes[static_cast<size_t>(c.cloud[k])], w + ", " + h + ", " + w, "0.5, 0.5, 0.53, 1.0", 0.0f, 0.95f * (1.0f - thin) + 0.03f);
    }
    struct Wisp { int node; int64_t born; };
    void wispLocked(Fixed x, Fixed y, Fixed z)
    {
        // A quarter of the pool is kept back for the slicks.
        size_t idle = 0;
        for (bool b : m_fx_busy) if (!b) ++idle;
        if (idle * 4 <= m_fx_busy.size()) return;
        const int n = takeFx();
        if (n < 0) return;
        placeNode(m_fx_nodes[n], x, y, z);
        dressLocked(m_fx_nodes[n], "0.5, 0.5, 0.5", "0.62, 0.6, 0.58, 1.0", 0.0f, 0.6f);
        m_wisps.push_back({ n, static_cast<int64_t>(m_tick) });
    }
    void wispsLocked()
    {
        std::vector<Wisp> keep;
        for (const Wisp& w : m_wisps)
        {
            const int64_t age = static_cast<int64_t>(m_tick) - w.born;
            if (age >= kWispTicks) { freeFx(w.node); continue; }
            if (age == kWispTicks / 3)          dressLocked(m_fx_nodes[w.node], "0.9, 0.9, 0.9", "0.62, 0.6, 0.58, 1.0", 0.0f, 0.4f);
            else if (age == 2 * kWispTicks / 3) dressLocked(m_fx_nodes[w.node], "1.3, 1.3, 1.3", "0.62, 0.6, 0.58, 1.0", 0.0f, 0.2f);
            keep.push_back(w);
        }
        m_wisps.swap(keep);
    }
    void clearWispsLocked() { for (const Wisp& w : m_wisps) freeFx(w.node); m_wisps.clear(); }
    // The ring a shockwave is drawn as, baked into the mesh the script made
    // for it: round the unit box's middle, level, its tube the box's height.
    void bakeRingLocked(ETCS::RID mesh)
    {
        if (!mesh || !m_baked.insert(mesh).second) return;
        const int around = 24, tube = 6;
        const float R = 0.4f, r = 0.1f;
        verb(mesh, "Clear", "");
        for (int i = 0; i < around; ++i)
            for (int j = 0; j < tube; ++j)
            {
                const float a = 2.0f * kPi * i / around, b = 2.0f * kPi * j / tube;
                const float ca = std::cos(a), sa = std::sin(a), cb = std::cos(b), sb = std::sin(b);
                verb(mesh, "AddVertex", fmt3((R + r * cb) * ca) + ", " + fmt3(0.5f * sb) + ", " + fmt3((R + r * cb) * sa) + ", "
                                      + fmt3(cb * ca) + ", " + fmt3(sb) + ", " + fmt3(cb * sa));
            }
        auto at = [&](int i, int j) { return std::to_string(((i % around) * tube) + (j % tube)); };
        for (int i = 0; i < around; ++i)
            for (int j = 0; j < tube; ++j)
            {
                verb(mesh, "AddTriangle", at(i, j) + ", " + at(i, j + 1) + ", " + at(i + 1, j + 1));
                verb(mesh, "AddTriangle", at(i, j) + ", " + at(i + 1, j + 1) + ", " + at(i + 1, j));
            }
    }

    /*
     * A BURST IS A TREE OF FIRE, and the tree is what hurts -- and the trees
     * are BAKED. kFires of them are grown at a reach of one -- a dozen
     * branches out round a point, a little up to well up, in steps of a
     * fifth of the reach, turning a little at every step and forking now and
     * then (less the further out) -- when a session opens, the
     * lobby's own, and again as each round starts, from its seed. A burst is
     * one of them, turned about +y and sized to its reach: which one, and how far turned, are the burst's own dice (the
     * tick, the point, the bursts so far). So the fire looks different from
     * one round to the next, and costs nothing to grow.
     *
     * IT IS WARPED, THE GROUND BENDS IT, THEN WHAT IS DENSE CUTS IT. The
     * tree, set down, is curved all through by a field of noise of its own
     * (the warp), pushed toward the open by what is round the burst
     * (bendsLocked: round an edge, over a wall), and a step that is still in
     * a wall, a block, the ground or a
     * deck's slab is not taken, nor anything that grew from it: the fire
     * stops there. Of kTurns turns the dice offer, a burst takes the one
     * that loses least -- so fire set off against a block pours round it and
     * away, and what is behind the block is reached only the long way.
     *
     * A kart is hurt by the most energy any branch has where it passes
     * within its reach (or the whole of it, at the burst's own point):
     * `max` times that over the reach. In the open that is the straight
     * falloff; behind a block, less, or nothing. Every number is the rows'
     * (Fixed), so the same tree does the same damage on every runtime.
     *
     * DRAWN AS IT WAS BAKED. Each tree is baked into kShells meshes, its steps
     * by what they carry -- white-hot near the point, orange, red at the ends
     * -- each step a glowing PUFF about its part of the way: nearly round, a
     * little longer than it is wide and overlapping the next, so a branch
     * reads as a string of small bursts rather than a line (fire is too
     * dissipative to draw thin lines). A burst is kShells nodes given those
     * meshes, turned as its tree is, swelling from a third of their size to
     * the whole in kGrowTicks and fading over kFadeTicks, round a core that
     * swells and fades with them. The meshes are made when the trees are, not
     * a burst; a burst's shells are COPIES of them bent as its tree was (the
     * renderer bends them: Mesh.CopyBent), so a burst says a few dozen things
     * to the scene and is drawn where its fire went. What a cut step was is
     * still drawn: fire licks the face of a block it did not get past.
     */
    static constexpr int kFires = 8, kShells = 3, kTurns = 6, kFireBranches = 12, kFireSteps = 64;
    struct Spark { Fixed x0, y0, z0, x1, y1, z1, e0, e1, d0; };
    // A tree as baked: its steps at a reach of one about (0, 0, 0), heading +z, each with the step it grew from.
    using FireStep = KartFire::Step;
    using Fire = KartFire::Tree;
    static constexpr uint64_t kLobbyFire = 0xF17E5EEDull;   // what the lobby's trees are grown from
    // A bend of a burst's tree by the ground round it (bendsLocked).
    struct Bend { Fixed cx, cy, cz, dx, dy, dz, r; };
    /*
     * AND THEN THE SMOKE, from the fire: small dark puffs where branches
     * burned, and big pale clouds in the gaps between the first branches,
     * each swelling as it rises and thinning to nothing (Scene3D::SetSmoke)
     * -- long after the fire is out. Drawn only, from the tree; no part of
     * the state, as the sparks are not.
     */
    struct Puff
    {
        float x = 0, y = 0, z = 0, r0 = 0, r1 = 0, rise = 0, dense = 0, grey = 0;
        int   delay = 0, life = 0;
        int   shown = 0;                          // 0 not yet, 1 up, 2 gone
        int   said = -1;                          // the density's step last said
    };
    struct Burst
    {
        bool               live = false;
        Fixed              x, y, z, reach;
        int64_t            born = 0;
        int                fade = -1;             // the glow's step last said
        std::vector<Spark> sparks;                // its tree's steps as set down, less what was cut
        std::vector<float> az;                    // the first branches' bearings, for the gaps between
        std::vector<Puff>  puffs;
        int64_t            done = 0;              // the age the last puff is gone at
        int                fire = -1;             // which tree, and its turn (sine, cosine)
        Fixed              ts, tc;
        std::vector<Bend>  bends;                 // the ground's bends round its point
        uint32_t           noise = 0;             // its warp's seed
        int                cut = 0;               // its tree's steps the dense cut
        int                tint = 0;              // the weapon's fire: 0 a rocket's, 1 a bomb's or a mine's (redder), 2 a homing rocket's (purple)
        bool               shown = false;         // its shells up: drawn, not state
    };
    static constexpr int kBursts = 3, kGrowTicks = 8, kFadeTicks = 30, kFadeSteps = 5;
    static constexpr float kPuffKeeps = 0.9f;   // the most of the light a puff keeps from the eye: with more it is a ball with an edge
    static constexpr int kBranchPuffs = 8, kCloudPuffs = 6, kPuffs = kBranchPuffs + kCloudPuffs;

    // How hard the medium at a point is to go through, a unit of way: air 1.
    Fixed densityAt(Fixed x, Fixed y, Fixed z)
    {
        if (solidAt(x, y, z, F(1, 10))) return F(12);                 // a wall, a block
        if (groundAt(x, z, y) > y) return F(8);                        // the ground (a shape's room under it is air)
        for (const KartArena::Deck& d : m_live.decks)                 // a deck's slab
            if (!(y > d.h) && !(y < d.h - KartArena::ThickOf(d)) && KartArena::DeckOver(d, x, z)) return F(8);
        return F(1);
    }
    static void unitize(Fixed& x, Fixed& y, Fixed& z)
    {
        const Fixed l = Fixed::Length(x, y, z);
        if (!l.IsPositive()) { x = Fixed::Zero(); y = Fixed::One(); z = Fixed::Zero(); return; }
        x = x / l; y = y / l; z = z / l;
    }
    /*
     * THE TREES, grown from `seed` at a reach of one (KartFire.h), each of the
     * kFires from its own, drawn from this one's dice.
     */
    void bakeFiresLocked(uint64_t seed)
    {
        m_fires.assign(kFires, Fire());
        uint64_t r = seed | 1;
        for (Fire& fire : m_fires) fire = KartFire::Grow(kFireBranches, kFireSteps, KartArms::Next(r));
        for (size_t m = 0; m < m_fire_meshes.size(); ++m) meshFireLocked(m);
    }
    /*
     * THE WARP: the tree curved all through. Perlin's noise in each of the
     * three axes (KartFire.h), a field warpFreq cells to the reach whatever the reach, seeded
     * by the burst's dice -- its push at a point warpAmp times the point's
     * distance from the burst's: nothing at the middle, most at the ends. So the warp is stretched over the whole of
     * the tree, and each branch bends along all its length, smoothly, rather
     * than kinking somewhere. The bends below ride on it.
     *
     * THE BENDS: what the ground round a burst does to its tree. A burst
     * looks out from its point -- kLooks bearings, a little up and well up,
     * a quarter of its reach at a time -- and where a look meets something
     * dense it tries the ways beside it: turned to either side, up, then
     * further round. A BEND is made there, at the point met: a smooth push
     * toward the first of those ways that is open, at the same distance, so
     * a branch heading into a block is carried round its edge, or over it --
     * or, where nothing beside is open, a push back the way it came. A bend
     * fades to nothing over its reach ((1 - d^2/r^2)^2 at d), and is held off
     * the burst's own point. The nearest kBends are kept. All of it in units
     * of the reach, about the point, the arena's own axes, in the rows'
     * integers: the same bends on every runtime.
     *
     * So the baked tree, made once with no idea where it would go off, is
     * bent to where it did: the same tree pours round a corner here and
     * over a wall there. The steps are cut by what is dense only after the
     * bending, and the damage reads the bent tree; the picture is a copy of
     * the tree's meshes put through the same bends by the renderer
     * (Mesh.Bend, Mesh.CopyBent) -- so what is seen is what hurts.
     */
    static constexpr int kLooks = 12, kBends = 8;
    static Fixed holdR() { return F(1, 4); }   // within this of its point, a bend is scaled down to nothing there
    std::vector<Bend> bendsLocked(const Burst& b)
    {
        struct Met { Bend bend; Fixed t; };
        std::vector<Met> met;
        const Fixed lifts[2] = { F(1, 10), F(1, 2) };
        auto way = [](Fixed a, Fixed lift, Fixed& x, Fixed& y, Fixed& z) {
            Fixed sn, cs; a.SinCos(sn, cs);
            x = sn; y = lift; z = cs; unitize(x, y, z);
        };
        auto open = [&](Fixed x, Fixed y, Fixed z, Fixed t) {
            return densityAt(b.x + x * t * b.reach, b.y + y * t * b.reach, b.z + z * t * b.reach) == Fixed::One()
                && densityAt(b.x + x * t * Fixed::Half() * b.reach, b.y + y * t * Fixed::Half() * b.reach, b.z + z * t * Fixed::Half() * b.reach) == Fixed::One();
        };
        for (const Fixed& lift : lifts)
            for (int k = 0; k < kLooks; ++k)
            {
                const Fixed a = Fixed::TwoPi() * F(k, kLooks);
                Fixed x, y, z;
                way(a, lift, x, y, z);
                Fixed t = Fixed::Zero();
                for (int q = 1; q <= 4 && t.IsZero(); ++q)
                    if (!open(x, y, z, F(q, 4))) t = F(q, 4);
                if (t.IsZero()) continue;
                // Beside it: either side, up, further round.
                const Fixed turns[5][2] = { { F(6, 10), lift }, { F(-6, 10), lift }, { Fixed::Zero(), lift + F(7, 10) },
                                            { F(12, 10), lift }, { F(-12, 10), lift } };
                Bend bd;
                bd.cx = x * t; bd.cy = y * t; bd.cz = z * t;
                bd.dx = -x * t * Fixed::Half(); bd.dy = -y * t * Fixed::Half(); bd.dz = -z * t * Fixed::Half();
                for (const auto& tn : turns)
                {
                    Fixed ox, oy, oz;
                    way(a + tn[0], tn[1], ox, oy, oz);
                    if (!open(ox, oy, oz, t)) continue;
                    bd.dx = (ox - x) * t * F(9, 10); bd.dy = (oy - y) * t * F(9, 10); bd.dz = (oz - z) * t * F(9, 10);
                    break;
                }
                bd.r = F(45, 100) + t * F(25, 100);
                met.push_back({ bd, t });
            }
        std::stable_sort(met.begin(), met.end(), [](const Met& p, const Met& q) { return p.t < q.t; });
        std::vector<Bend> out;
        for (size_t k = 0; k < met.size() && out.size() < static_cast<size_t>(kBends); ++k) out.push_back(met[k].bend);
        return out;
    }
    // The warp's noise is Perlin's; the renderer redraws it with the same one (bentCopyLocked: Mesh.Warp).
    using FireWarp = KartFire::Warp;
    static Fixed warpAmp()  { return F(9, 10); }
    static Fixed warpFreq() { return F(3, 2); }
    // How far apart a step is looked along for what is dense: under the
    // thinnest thing fire must not pass (a pit's wall, 0.3), so a stretched step does not hop it.
    static Fixed kSampleGap() { return F(1, 4); }
    // A point about the burst's point (units of its reach, the arena's axes), put through the warp and the bends.
    static void bendPoint(const Burst& b, Fixed& x, Fixed& y, Fixed& z)
    {
        const Fixed out = Fixed::Length(x, y, z);
        const Fixed hold = Fixed::Min(Fixed::One(), out / holdR());
        Fixed px = Fixed::Zero(), py = Fixed::Zero(), pz = Fixed::Zero();
        FireWarp{ b.noise, warpFreq(), warpAmp() }.Push(x, y, z, px, py, pz);
        for (const Bend& bd : b.bends)
        {
            const Fixed ex = x - bd.cx, ey = y - bd.cy, ez = z - bd.cz;
            const Fixed q = (ex * ex + ey * ey + ez * ez) / (bd.r * bd.r);
            if (!(q < Fixed::One())) continue;
            const Fixed w = (Fixed::One() - q) * (Fixed::One() - q) * hold;
            px += bd.dx * w; py += bd.dy * w; pz += bd.dz * w;
        }
        x += px; y += py; z += pz;
    }
    // A burst's tree: one of the baked, turned, bent to the ground round it,
    // and cut by what is dense still -- at the turn of kTurns that loses least.
    void growLocked(Burst& b, uint64_t seed)
    {
        b.sparks.clear(); b.az.clear();
        if (m_fires.empty()) bakeFiresLocked(1);
        uint64_t r = seed | 1;
        b.fire = static_cast<int>(KartArms::Next(r) % kFires);
        b.bends = bendsLocked(b);
        b.noise = static_cast<uint32_t>(KartArms::Next(r) >> 32);
        const Fire& fire = m_fires[static_cast<size_t>(b.fire)];
        const size_t n = fire.steps.size();
        /*
         * A STEP IS A CURVE: its two ends and its middle, each turned and put
         * through the warp and the bends (bendPoint), and the quadratic
         * through the three -- the way the renderer bends the step's puff
         * (Mesh.Parts: a bent copy bends each part along the curve through
         * the same three points), so what is drawn is what was cut and what hurts.
         */
        using P3 = std::array<Fixed, 3>;
        auto set = [&](Fixed ts, Fixed tc, Fixed x, Fixed y, Fixed z) {
            P3 o{ x * tc + z * ts, y, z * tc - x * ts };
            bendPoint(b, o[0], o[1], o[2]);
            return o;
        };
        auto curve = [&](Fixed ts, Fixed tc, const FireStep& st, P3& c0, P3& cm, P3& c1) {
            c0 = set(ts, tc, st.x0, st.y0, st.z0);
            cm = set(ts, tc, (st.x0 + st.x1) * Fixed::Half(), (st.y0 + st.y1) * Fixed::Half(), (st.z0 + st.z1) * Fixed::Half());
            c1 = set(ts, tc, st.x1, st.y1, st.z1);
        };
        // The curve at t (0 at c0, a half at cm, 1 at c1), about the point.
        auto along = [](const P3& c0, const P3& cm, const P3& c1, Fixed t) {
            const Fixed a = (t * t * F(2)) - t * F(3) + Fixed::One(), m = t * F(4) - t * t * F(4), e = t * t * F(2) - t;
            return P3{ c0[0] * a + cm[0] * m + c1[0] * e, c0[1] * a + cm[1] * m + c1[1] * e, c0[2] * a + cm[2] * m + c1[2] * e };
        };
        auto at = [&](const P3& p) { return P3{ b.x + p[0] * b.reach, b.y + p[1] * b.reach, b.z + p[2] * b.reach }; };
        // Whether a step's curve passes through anything dense: looked at
        // every kSampleGap of its way, not only at its middle and end -- a
        // warped, bent step can be long, and a block is one thick.
        auto blocked = [&](const P3& c0, const P3& cm, const P3& c1) {
            const Fixed len = (Fixed::Length(cm[0] - c0[0], cm[1] - c0[1], cm[2] - c0[2]) + Fixed::Length(c1[0] - cm[0], c1[1] - cm[1], c1[2] - cm[2])) * b.reach;
            const int64_t looks = std::min<int64_t>(16, std::max<int64_t>(2, (len / kSampleGap()).ToInt() + 1));
            for (int64_t k = 1; k <= looks; ++k)
            {
                const P3 p = at(along(c0, cm, c1, F(k) / F(looks)));
                if (densityAt(p[0], p[1], p[2]) > Fixed::One()) return true;
            }
            return false;
        };
        std::vector<char> cut(n), best_cut;
        Fixed best_lost = F(1000000), best_s = Fixed::Zero(), best_c = Fixed::One();
        for (int k = 0; k < kTurns; ++k)
        {
            Fixed ts, tc;
            (Fixed::TwoPi() * F(static_cast<int64_t>(KartArms::Next(r) % 360), 360)).SinCos(ts, tc);
            Fixed lost = Fixed::Zero();
            for (size_t i = 0; i < n; ++i)
            {
                const FireStep& st = fire.steps[i];
                cut[i] = st.from >= 0 && cut[static_cast<size_t>(st.from)];
                if (!cut[i])
                {
                    P3 c0, cm, c1;
                    curve(ts, tc, st, c0, cm, c1);
                    cut[i] = blocked(c0, cm, c1);
                }
                if (cut[i]) lost += st.e0;
            }
            if (lost < best_lost) { best_lost = lost; best_cut = cut; best_s = ts; best_c = tc; }
        }
        b.ts = best_s; b.tc = best_c;
        b.cut = 0;
        for (size_t i = 0; i < n; ++i)
        {
            if (best_cut[i]) { ++b.cut; continue; }
            const FireStep& st = fire.steps[i];
            P3 c0, cm, c1;
            curve(b.ts, b.tc, st, c0, cm, c1);
            // Two sparks a step, end to middle to end: the curve's chords, for the damage to read.
            const P3 q[3] = { at(c0), at(cm), at(c1) };
            const Fixed e[3] = { st.e0, (st.e0 + st.e1) * Fixed::Half(), st.e1 };
            for (int h = 0; h < 2; ++h)
            {
                Spark sp;
                sp.x0 = q[h][0]; sp.y0 = q[h][1]; sp.z0 = q[h][2]; sp.x1 = q[h + 1][0]; sp.y1 = q[h + 1][1]; sp.z1 = q[h + 1][2];
                sp.e0 = e[h] * b.reach; sp.e1 = e[h + 1] * b.reach; sp.d0 = st.d0 * b.reach;
                b.sparks.push_back(sp);
            }
        }
        const float turn = std::atan2(b.ts.ToFloat(), b.tc.ToFloat());
        for (const Fixed& a : fire.az) b.az.push_back(a.ToFloat() + turn);
        // What the same turn would have lost unbent: for a test to weigh the bending by.
        int straight = 0;
        for (size_t i = 0; i < n; ++i)
        {
            const FireStep& st = fire.steps[i];
            cut[i] = st.from >= 0 && cut[static_cast<size_t>(st.from)];
            if (!cut[i])
            {
                const P3 c0{ st.x0 * b.tc + st.z0 * b.ts, st.y0, st.z0 * b.tc - st.x0 * b.ts }, c1{ st.x1 * b.tc + st.z1 * b.ts, st.y1, st.z1 * b.tc - st.x1 * b.ts };
                cut[i] = blocked(c0, P3{ (c0[0] + c1[0]) * Fixed::Half(), (c0[1] + c1[1]) * Fixed::Half(), (c0[2] + c1[2]) * Fixed::Half() }, c1);
            }
            straight += cut[i] ? 1 : 0;
        }
        m_last_burst = std::to_string(b.fire) + " " + std::to_string(static_cast<int>(std::lround(turn * 180.0f / kPi))) + " "
                     + std::to_string(b.bends.size()) + " " + std::to_string(n) + " " + std::to_string(b.cut) + " " + std::to_string(straight);
    }
    // The most energy a branch has within a kart's reach of (x, y, z).
    static Fixed reachedBy(const Burst& b, Fixed x, Fixed y, Fixed z, Fixed reach)
    {
        if (Fixed::Length(x - b.x, y - b.y, z - b.z) <= reach) return b.reach;
        Fixed best = Fixed::Zero();
        for (const Spark& sp : b.sparks)
        {
            const Fixed sx = sp.x1 - sp.x0, sy = sp.y1 - sp.y0, sz = sp.z1 - sp.z0;
            const Fixed ll = sx * sx + sy * sy + sz * sz;
            Fixed t = Fixed::Zero();
            if (ll.IsPositive()) t = Fixed::Min(Fixed::One(), Fixed::Max(Fixed::Zero(), ((x - sp.x0) * sx + (y - sp.y0) * sy + (z - sp.z0) * sz) / ll));
            if (Fixed::Length(x - (sp.x0 + sx * t), y - (sp.y0 + sy * t), z - (sp.z0 + sz * t)) > reach) continue;
            best = Fixed::Max(best, sp.e0 + (sp.e1 - sp.e0) * t);
        }
        return best;
    }
    // A burst: its tree, everyone it reaches but the one who set it off, and the fire.
    void burstLocked(Fixed x, Fixed y, Fixed z, Fixed radius, int max, int owner, int tint = 0)
    {
        Burst& b = blastLocked(x, y, z, radius);
        b.tint = tint;
        // Its fire lights every slick it reaches (the same measure as its harm), at the
        // slick's point nearest the burst.
        for (Shot& s : m_shots)
            if (s.kind == KartArms::OilShot && s.lit < 0 && reachedBy(b, s.x, s.y, s.z, s.reach) > b.reach / F(20))
                igniteLocked(s, x, z);
        for (size_t j = 0; j < m_slots.size(); ++j)
        {
            if (static_cast<int>(j) == owner || !alive(m_slots[j])) continue;
            Fixed jx, jy, jz;
            if (!where(j, jx, jy, jz)) continue;
            const Fixed e = reachedBy(b, jx, jy, jz, vehicleOf(m_slots[j]).reach);
            const int dmg = static_cast<int>((F(max) * e / b.reach).raw >> 32);
            if (dmg > 0) damageLocked(j, owner, dmg);
        }
    }
    // The tree and its fire, in the oldest burst's place if all are burning.
    Burst& blastLocked(Fixed x, Fixed y, Fixed z, Fixed radius)
    {
        int at = 0;
        for (int k = 0; k < kBursts; ++k)
        {
            if (!m_bursts[k].live) { at = k; break; }
            if (m_bursts[k].born < m_bursts[at].born) at = k;
        }
        Burst& b = m_bursts[at];
        endBurstLocked(b);
        b.live = true; b.x = x; b.y = y; b.z = z; b.reach = radius; b.born = static_cast<int64_t>(m_tick); b.fade = -1; b.tint = 0;
        uint64_t seed = 0x9e3779b97f4a7c15ull ^ (m_tick * 0x100000001b3ull) ^ ++m_burst_seq;
        seed ^= static_cast<uint64_t>(x.raw) * 31 + static_cast<uint64_t>(y.raw) * 131 + static_cast<uint64_t>(z.raw) * 1031;
        growLocked(b, seed);
        smokeFromLocked(b);
        return b;
    }
    // The smoke a burst's tree leaves: puffs along its branches, spread over
    // its sparks, and clouds in every second gap between its first branches,
    // a little up -- where the medium there is air.
    void smokeFromLocked(Burst& b)
    {
        b.puffs.clear();
        const float reach = b.reach.ToFloat(), step = reach / 5.0f;
        const size_t n = b.sparks.size();
        for (int i = 0; i < kBranchPuffs && n; ++i)
        {
            const Spark& sp = b.sparks[(static_cast<size_t>(i) * 2 + 1) * n / (kBranchPuffs * 2)];
            Puff p;
            p.x = sp.x1.ToFloat(); p.y = sp.y1.ToFloat(); p.z = sp.z1.ToFloat();
            p.r0 = step * 1.0f; p.r1 = step * 2.7f; p.rise = 1.2f; p.dense = 0.85f; p.grey = 0.07f;
            p.delay = kGrowTicks / 2 + i; p.life = 160 + 8 * i;
            b.puffs.push_back(p);
        }
        for (size_t j = 0; j + 1 < b.az.size() && static_cast<int>(b.puffs.size()) < kPuffs; j += 2)
        {
            const float a = (b.az[j] + b.az[j + 1]) * 0.5f;
            for (const float out : { 0.55f, 0.3f })
            {
                const float x = b.x.ToFloat() + std::sin(a) * reach * out, z = b.z.ToFloat() + std::cos(a) * reach * out;
                const float y = b.y.ToFloat() + reach * 0.25f;
                if (densityAt(Fixed::From(x), Fixed::From(y), Fixed::From(z)) != Fixed::One()) continue;
                Puff p;
                p.x = x; p.y = y; p.z = z;
                p.r0 = reach * 0.3f; p.r1 = reach * 0.8f; p.rise = 0.8f; p.dense = 0.7f; p.grey = 0.14f;
                p.delay = kGrowTicks; p.life = 230;
                b.puffs.push_back(p);
                break;
            }
        }
        b.done = kGrowTicks + kFadeTicks;
        for (const Puff& p : b.puffs) b.done = std::max<int64_t>(b.done, p.delay + p.life);
    }
    // How dense a puff that covers `share` of its place has to be to keep as much
    // light from the eye as a whole one of density `d`. A ball's surface keeps d
    // times its slant to the power 1.5, front and back (Scene3D's softMesh), so
    // over the ball's disc a density keeps d * 8/7 - d * d * 2/5 of the light up to
    // 1, and past that 1 - 9/35 of d to the power -4/3.
    static float denserFor(float d, float share)
    {
        const float keeps = std::min((d * 8.0f / 7.0f - d * d * 0.4f) / share, kPuffKeeps);
        if (keeps <= 26.0f / 35.0f) return (8.0f / 7.0f - std::sqrt(64.0f / 49.0f - 1.6f * keeps)) / 0.8f;
        return std::pow((1.0f - keeps) * 35.0f / 9.0f, -0.75f);
    }
    // The smoke a tick on: each puff up once its time comes, swelling as it
    // rises (fast, then slower), thickening for its first part and thinning
    // after; put away when it has thinned to nothing.
    //
    // THINNED (the setting `smoke`): a puff covers m_smoke_share of what it would,
    // and is drawn that much darker and as dense as makes up for it, so less smoke
    // is a smaller cloud and not a clearer view.
    void puffsLocked(int k, Burst& b, int64_t age)
    {
        const float share = m_smoke_share, across = std::sqrt(share);
        for (size_t i = 0; i < b.puffs.size(); ++i)
        {
            Puff& p = b.puffs[i];
            const size_t at = static_cast<size_t>(k) * kPuffs + i;
            if (p.shown == 2 || at >= m_smoke_nodes.size()) continue;
            const ETCS::RID node = m_smoke_nodes[at];
            const int64_t pa = age - p.delay;
            if (pa < 0) continue;
            const float t = static_cast<float>(pa) / static_cast<float>(p.life);
            const float thick = t < 0.15f ? t / 0.15f : 1.0f - (t - 0.15f) / 0.85f;
            // Eight densities, each a verb: at least the first while it thickens,
            // and put away only once it has thinned to nothing.
            const int step = std::max(t < 0.15f ? 1 : 0, static_cast<int>(p.dense * thick * 8.0f + 0.5f));
            if (pa > p.life || step <= 0) { parkNode(node); p.shown = 2; continue; }
            const float grow = 1.0f - (1.0f - t) * (1.0f - t);
            const float r = (p.r0 + (p.r1 - p.r0) * grow) * across;
            placeNode(node, Fixed::From(p.x), Fixed::From(p.y + p.rise * static_cast<float>(pa) / kHz), Fixed::From(p.z));
            if (pa % 6 == 0 || p.said < 0) verb(node, "Create", fmt3(r * 2.0f) + ", " + fmt3(r * 1.8f) + ", " + fmt3(r * 2.0f));
            if (p.said < 0) { const float g = p.grey * share; verb(node, "SetColor", f4(g, g * 0.96f, g * 0.92f, 1.0f)); }
            if (step != p.said && step > 0) { verb(node, "SetSmoke", fmt3(denserFor(static_cast<float>(step) / 8.0f, share))); p.said = step; }
            if (!p.shown) { verb(node, "SetVisible", "1"); p.shown = 1; }
        }
    }
    // The fire out: its core and sparks put away (the smoke goes on).
    void fireOutLocked(Burst& b)
    {
        const size_t k = static_cast<size_t>(&b - m_bursts);
        if (k < m_blast_nodes.size()) parkNode(m_blast_nodes[k]);
        if (b.shown)
            for (size_t n = 0; n < static_cast<size_t>(kShells); ++n)
                if (k * kShells + n < m_spark_nodes.size()) undressLocked(m_spark_nodes[k * kShells + n]);
        b.shown = false;
        b.sparks.clear();
    }
    void endBurstLocked(Burst& b)
    {
        const size_t k = static_cast<size_t>(&b - m_bursts);
        fireOutLocked(b);
        for (size_t n = 0; n < b.puffs.size(); ++n)
            if (b.puffs[n].shown == 1 && k * kPuffs + n < m_smoke_nodes.size()) parkNode(m_smoke_nodes[k * kPuffs + n]);
        b.puffs.clear();
        b.live = false;
    }
    // The fire, a tick on: the sparks the front has reached shown, the core
    // swelling with it, and all of it fading once grown. Drawn only.
    void burstsLocked()
    {
        for (int k = 0; k < kBursts; ++k)
        {
            Burst& b = m_bursts[k];
            if (!b.live) continue;
            const int64_t age = static_cast<int64_t>(m_tick) - b.born;
            puffsLocked(k, b, age);
            if (age > b.done) { endBurstLocked(b); continue; }
            if (age > kGrowTicks + kFadeTicks) { if (b.shown || !b.sparks.empty()) fireOutLocked(b); continue; }
            const Fixed front = b.reach * F(std::min<int64_t>(age + 1, kGrowTicks), kGrowTicks);
            const ETCS::RID core = static_cast<size_t>(k) < m_blast_nodes.size() ? m_blast_nodes[k] : 0;
            if (age <= kGrowTicks && core)
            {
                const std::string d = fmt3((b.reach * (F(3, 10) + F(4, 10) * front / b.reach)).ToFloat());
                verb(core, "Create", d + ", " + d + ", " + d);
                if (age == 0) { placeNode(core, b.x, b.y, b.z); verb(core, "SetVisible", "1"); }
            }
            // The glow, in kFadeSteps down once it is grown.
            const int fade = age <= kGrowTicks ? 0 : std::min(kFadeSteps - 1, static_cast<int>((age - kGrowTicks) * kFadeSteps / kFadeTicks));
            const float glow = 1.6f * (1.0f - static_cast<float>(fade) / kFadeSteps);
            // Its shells: given their tree's meshes and turned as it is when it
            // goes up, sized as it swells, dimmed as it fades -- each said when it changes.
            // A rocket's fire white-hot to orange; a bomb's and a mine's redder
            // through and through; a homing rocket's purple, as it is magic.
            static const char* const hues[3][kShells] = { { "1.0, 0.86, 0.55, 1.0", "1.0, 0.55, 0.14, 1.0", "0.92, 0.25, 0.07, 1.0" },
                                                          { "1.0, 0.38, 0.16, 1.0", "0.88, 0.1, 0.03, 1.0", "0.5, 0.02, 0.02, 1.0" },
                                                          { "0.95, 0.75, 1.0, 1.0", "0.68, 0.28, 1.0, 1.0", "0.4, 0.08, 0.7, 1.0" } };
            const char* const* hue = hues[b.tint >= 0 && b.tint < 3 ? b.tint : 0];
            const float swell = 0.35f + 0.65f * static_cast<float>(std::min<int64_t>(age + 1, kGrowTicks)) / kGrowTicks;
            const std::string size = fmt3(kFireBox * b.reach.ToFloat() * swell);
            for (int n = 0; n < kShells && b.fire >= 0; ++n)
            {
                const size_t at = static_cast<size_t>(k) * kShells + static_cast<size_t>(n);
                const size_t mesh = static_cast<size_t>(b.fire) * kShells + static_cast<size_t>(n);
                if (at >= m_spark_nodes.size() || mesh >= m_fire_meshes.size()) continue;
                const ETCS::RID node = m_spark_nodes[at];
                if (!b.shown)
                {
                    // The tree's mesh bent to this burst's ground: a copy of it, into this shell's own.
                    const ETCS::RID shape = at < m_burst_meshes.size() ? bentCopyLocked(m_burst_meshes[at], m_fire_meshes[mesh], b) : m_fire_meshes[mesh];
                    Dress& d = m_dress[node];
                    if (d.mesh != shape) { verb(node, "SetMesh", std::to_string(shape)); d.mesh = shape; }
                    poseFireLocked(node, b);
                }
                dressLocked(node, size + ", " + size + ", " + size, hue[n], glow * (n == 0 ? 1.0f : n == 1 ? 0.85f : 0.7f), 0.0f);
            }
            b.shown = true;
            if (fade != b.fade)
            {
                b.fade = fade;
                if (core) verb(core, "SetGlow", fmt3(0.8f * (1.0f - static_cast<float>(fade) / kFadeSteps)));
            }
        }
    }
    // `into` made a copy of `from` put through the burst's warp and bends: the
    // warp as its seed and the turn into its frame, the bends said in the
    // mesh's own frame -- the tree's, turned back, over kFireBox.
    ETCS::RID bentCopyLocked(ETCS::RID into, ETCS::RID from, const Burst& b)
    {
        verb(into, "Warp", std::to_string(b.noise) + ", " + fmt3(warpFreq().ToFloat()) + ", " + fmt3(warpAmp().ToFloat()) + ", "
                         + fmt3(kFireBox) + ", " + std::to_string(b.ts.ToFloat()) + ", " + std::to_string(b.tc.ToFloat()));
        for (const Bend& bd : b.bends)
        {
            // The arena's axes back to the tree's (the inverse of the turn).
            auto back = [&](Fixed x, Fixed z, float& ox, float& oz) {
                ox = (x * b.tc - z * b.ts).ToFloat() / kFireBox; oz = (z * b.tc + x * b.ts).ToFloat() / kFireBox;
            };
            float cx, cz, dx, dz;
            back(bd.cx, bd.cz, cx, cz);
            back(bd.dx, bd.dz, dx, dz);
            verb(into, "Bend", fmt3(cx) + ", " + fmt3(bd.cy.ToFloat() / kFireBox) + ", " + fmt3(cz) + ", " + fmt3(dx) + ", "
                             + fmt3(bd.dy.ToFloat() / kFireBox) + ", " + fmt3(dz) + ", " + fmt3(bd.r.ToFloat() / kFireBox) + ", "
                             + fmt3(holdR().ToFloat() / kFireBox));
        }
        verb(into, "CopyBent", std::to_string(from));
        return into;
    }
    // A burst's shell where the burst is, turned as its tree was.
    void poseFireLocked(ETCS::RID node, const Burst& b)
    {
        KartBody* c = body(node);
        if (!c) return;
        KartBody& r = *c;
        r.PlaceAt(b.x, b.y, b.z);
        Fixed w, y;
        halfTurn(b.ts, b.tc, w, y);
        r.qw = w; r.qx = r.qz = Fixed::Zero(); r.qy = y;
        c->said = false;
    }
    /*
     * THE TREES' MESHES, baked into the empty ones the script made, kShells
     * to a tree in order: a tree's steps that carry more than three fifths
     * of its reach, more than three tenths, the rest. A step is a puff about
     * its part of the way -- an ellipsoid 1.15 of the step long and 0.6 to
     * 0.9 of it across by what it carries, so each overlaps the next -- in a
     * box kFireBox reaches across with the tree's point at its middle, which
     * is what a burst's node is sized to. Remade when the trees are.
     */
    static constexpr float kFireBox = 2.4f;
    void meshFireLocked(size_t at)
    {
        const ETCS::RID mesh = at < m_fire_meshes.size() ? m_fire_meshes[at] : 0;
        if (!mesh || m_fires.empty() || at >= static_cast<size_t>(kFires * kShells)) return;
        const Fire& fire = m_fires[at / kShells];
        const int shell = static_cast<int>(at % kShells);
        const int around = 6, rings = 3;   // a puff of 14 corners: round enough when it glows
        verb(mesh, "Clear", "");
        // Each puff a part, its poles first: a bent copy bends it along the
        // curve through its step's two ends and middle -- the poles stand
        // 1.15 times as far out as the ends, so the puffs overlap (growLocked: a step is a curve).
        verb(mesh, "Parts", std::to_string(2 + (rings - 1) * around) + ", " + fmt3(1.0f / 1.15f));
        int base = 0;
        for (const FireStep& st : fire.steps)
        {
            const float hot = st.e0.ToFloat();
            if ((hot > 0.6f ? 0 : hot > 0.3f ? 1 : 2) != shell) continue;
            const float p0[3] = { st.x0.ToFloat(), st.y0.ToFloat(), st.z0.ToFloat() };
            const float p1[3] = { st.x1.ToFloat(), st.y1.ToFloat(), st.z1.ToFloat() };
            float a[3] = { p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2] };
            const float al = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
            if (!(al > 1e-4f)) continue;
            for (float& v : a) v /= al;
            float u[3] = { a[2], 0.0f, -a[0] };                         // across, level: a x up
            const float ul = std::sqrt(u[0] * u[0] + u[2] * u[2]);
            if (ul > 0.001f) { u[0] /= ul; u[2] /= ul; } else { u[0] = 1.0f; u[2] = 0.0f; }
            const float w[3] = { a[1] * u[2] - a[2] * u[1], a[2] * u[0] - a[0] * u[2], a[0] * u[1] - a[1] * u[0] };
            const float along = 0.5f * 1.15f * al, across = 0.5f * al * (0.6f + 0.3f * hot);
            auto vertex = [&](float su, float sw, float sa) {
                float pos[3], nrm[3];
                for (int i = 0; i < 3; ++i)
                {
                    pos[i] = ((p0[i] + p1[i]) * 0.5f + u[i] * su * across + w[i] * sw * across + a[i] * sa * along) / kFireBox;
                    nrm[i] = u[i] * su / across + w[i] * sw / across + a[i] * sa / along;
                }
                const float nl = std::sqrt(nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2]);
                verb(mesh, "AddVertex", fmt3(pos[0]) + ", " + fmt3(pos[1]) + ", " + fmt3(pos[2]) + ", "
                                      + fmt3(nrm[0] / nl) + ", " + fmt3(nrm[1] / nl) + ", " + fmt3(nrm[2] / nl));
            };
            vertex(0.0f, 0.0f, -1.0f);
            vertex(0.0f, 0.0f, 1.0f);
            for (int g = 1; g < rings; ++g)
                for (int i = 0; i < around; ++i)
                {
                    const float lat = kPi * g / rings, lon = 2.0f * kPi * i / around;
                    vertex(std::sin(lat) * std::cos(lon), std::sin(lat) * std::sin(lon), -std::cos(lat));
                }
            auto ring = [&](int g, int i) { return std::to_string(base + 2 + (g - 1) * around + (i % around)); };
            auto tri = [&](const std::string& p, const std::string& q, const std::string& t) { verb(mesh, "AddTriangle", p + ", " + q + ", " + t); };
            for (int i = 0; i < around; ++i)
            {
                tri(std::to_string(base), ring(1, i + 1), ring(1, i));
                tri(std::to_string(base + 1), ring(rings - 1, i), ring(rings - 1, i + 1));
                for (int g = 1; g + 1 < rings; ++g)
                {
                    tri(ring(g, i), ring(g, i + 1), ring(g + 1, i + 1));
                    tri(ring(g, i), ring(g + 1, i + 1), ring(g + 1, i));
                }
            }
            base += 2 + (rings - 1) * around;
        }
    }

    // Damage, and what it comes to: at nothing, one to whoever did it, one
    // against the kart, an assist to each other kart that hurt it in the last
    // kAssistTicks, and three seconds out. Only in a round.
    void damageLocked(size_t victim, int attacker, int amount, const char* what = "the arena")
    {
        Slot& v = m_slots[victim];
        if (!alive(v) || amount <= 0 || m_phase != Playing) return;
        if (attacker >= 0 && attacker != static_cast<int>(victim) && attacker < 8) v.hurt[attacker] = static_cast<int64_t>(m_tick);
        v.hp -= amount;
        if (v.hp > 0) return;
        v.hp = 0;
        v.killer = attacker;
        ++v.deaths;
        if (attacker >= 0 && attacker != static_cast<int>(victim)) ++m_slots[attacker].elims;
        for (size_t j = 0; j < m_slots.size() && j < 8; ++j)
            if (j != victim && static_cast<int>(j) != attacker && v.hurt[j] >= 0 && !m_slots[j].driver.empty()
                && static_cast<int64_t>(m_tick) - v.hurt[j] <= kAssistTicks)
                ++m_slots[j].assists;
        Fixed x, y, z;
        if (where(victim, x, y, z)) blastLocked(x, y, z, F(2));
        const std::string by = attacker >= 0 && attacker != static_cast<int>(victim) ? m_slots[attacker].driver : std::string(what);
        noteLocked(by + " took out " + v.driver);
        const int64_t back = static_cast<int64_t>(m_tick) + kRespawn;
        parkLocked(victim);
        v.hp = 0;   // out: nothing, until the spawn makes it whole
        v.dead_until = back;
    }

    // A weapon to a kart, of the two it carries (KartArms.h): more of one it
    // has, else in hand, else the spare -- in place of what the spare was.
    // What it came to, for the card's note.
    const char* armLocked(Slot& s, uint8_t w)
    {
        const int more = KartArms::Ammo(w), most = 3 * more;
        if (s.weapon == w) { s.ammo = static_cast<uint8_t>(std::min(most, s.ammo + more)); return "more "; }
        if (s.weapon == KartArms::None) { s.weapon = w; s.ammo = static_cast<uint8_t>(more); s.cooldown = 0; return "you have a "; }
        if (s.spare == w) { s.spare_ammo = static_cast<uint8_t>(std::min(most, s.spare_ammo + more)); return "more spare "; }
        s.spare = w; s.spare_ammo = static_cast<uint8_t>(more);
        return "your spare is a ";
    }
    // The power-ups: a kart that drives over one gets a weapon off the dice
    // (armLocked); the box is back eight seconds later.
    void pickupsLocked()
    {
        for (Pickup& p : m_pickups)
        {
            if (p.back > static_cast<int64_t>(m_tick))
            {
                if (p.back == static_cast<int64_t>(m_tick) + 1) { placeNode(p.node, p.x, p.y, p.z); verb(p.node, "SetVisible", "1"); }
                continue;
            }
            const int j = kartAt(p.x, p.y, p.z, -1, F(8, 10));
            if (j >= 0)
            {
                Slot& s = m_slots[j];
                const uint8_t got = static_cast<uint8_t>(1 + KartArms::Next(m_rng) % (KartArms::Count - 1));
                const char* said = armLocked(s, got);
                if (s.driver == m_me) noteLocked(std::string(said) + KartArms::Name(got));
                p.back = static_cast<int64_t>(m_tick) + kPickupBack;
                verb(p.node, "SetVisible", "0");
                continue;
            }
            // Turning in place, as power-ups do.
            if (KartBody* c = body(p.node))
            {
                c->RotateBy(Fixed::Zero(), Fixed::One(), Fixed::Zero(), F(6, 100));
                c->said = false;
            }
        }
    }

    // ── where things are ────────────────────────────────────────────────

    bool where(size_t i, Fixed& x, Fixed& y, Fixed& z)
    {
        KartBody* k = body(m_slots[i].body);
        if (!k) return false;
        x = k->x; y = k->y; z = k->z;
        return true;
    }
    Fixed speedFixed(size_t i)
    {
        KartBody* k = body(m_slots[i].body);
        if (!k) return Fixed::Zero();
        Fixed vx, vy, vz;
        k->Velocity(vx, vy, vz);
        return Fixed::Length(vx, vy, vz);
    }
    // A place seen from the middle of a kart's outline, the kart's own at (kx, ky, kz).
    void fromHull(const Slot& s, const KartBody& k, Fixed kx, Fixed ky, Fixed kz, Fixed x, Fixed y, Fixed z, Fixed (&out)[3]) const
    {
        out[0] = x - kx; out[1] = y - ky; out[2] = z - kz;
        k.Into(out[0], out[1], out[2]);
        out[1] -= hullOf(vehicleOf(s)).middle - vehicleOf(s).ride;
    }
    // The first kart in play (not `except`) that a ball of `r` going from a to
    // b in this step meets, each kart going its own way in it meanwhile; `when`
    // is the share of the step gone. One that is where it was is still met by a
    // kart that drives over it.
    int kartOn(const Fixed (&a)[3], const Fixed (&b)[3], int except, Fixed r, Fixed& when) const
    {
        int first = -1;
        for (size_t j = 0; j < m_slots.size(); ++j)
        {
            const Slot& s = m_slots[j];
            if (static_cast<int>(j) == except || !alive(s)) continue;
            const KartBody* k = m_bodies.Find(s.body);
            if (!k) continue;
            Fixed from[3], to[3], at;
            fromHull(s, *k, k->px, k->py, k->pz, a[0], a[1], a[2], from);
            fromHull(s, *k, k->x, k->y, k->z, b[0], b[1], b[2], to);
            if (!hullOf(vehicleOf(s)).Meets(from, to, r, at) || (first >= 0 && !(at < when))) continue;
            first = static_cast<int>(j); when = at;
        }
        return first;
    }
    int kartAt(Fixed x, Fixed y, Fixed z, int except, Fixed r) const
    {
        const Fixed at[3] = { x, y, z };
        Fixed when;
        return kartOn(at, at, except, r, when);
    }
    // Is a point (a sphere of r) inside a wall or a block of the map in play?
    // Asked of each in its own frame.
    bool solidAt(Fixed x, Fixed y, Fixed z, Fixed r)
    {
        auto inside = [&](ETCS::RID rid) {
            KartBody* c = body(rid);
            if (!c) return false;
            if (c->shape != KartBody::Box) return false;
            Fixed lx = x - c->x, ly = y - c->y, lz = z - c->z;
            c->Into(lx, ly, lz);
            return !(c->Gap(lx, ly, lz) > r);
        };
        for (ETCS::RID w : m_walls) if (inside(w)) return true;
        for (ETCS::RID b : m_live_blocks) if (inside(b)) return true;
        return false;
    }
    bool alive(const Slot& s) const { return !s.driver.empty() && s.dead_until < 0; }

    // The tyres at the body's corners, the front two turned by the wheel, in the
    // body's own frame: they are its members, and a scene draws a member turned
    // with what it is in. Its parts stay as they were put, in its body's frame.
    void wheelsLocked(const Slot& s)
    {
        const Vehicle& c = vehicleOf(s);
        for (int i = 0; i < 4; ++i)
        {
            KartBody* w = body(s.wheels[i]);
            if (!w) continue;
            // +z ahead, the front right wheel at +x (the heading's across, (hz, -hx), on the level).
            w->PlaceAt((i % 2) ? -c.side : c.side, -c.drop, (i < 2) ? c.ahead : -c.ahead);
            w->Orient(Fixed::Zero(), Fixed::Zero(), Fixed::One(), Fixed::TwoPi() / F(4));
            if (i < 2 && !s.wheel.IsZero()) w->RotateBy(Fixed::Zero(), Fixed::One(), Fixed::Zero(), s.wheel);
            w->said = false;
        }
    }

    // ── the pads' arrows ────────────────────────────────────────────────

    // Three arrows a pad, running its length one behind the other, like a
    // belt; four a spring, closing on its middle; flat on the plate, above
    // any tyre's mark. `beat` is how far through its run (0..1) each is. The
    // rows are put at the run's start once a map (drawMapLocked); the run is
    // the picture's, shown at the frame's moment (showLocked, ShowAt) and
    // never written, so the arrows are still and wake nothing.
    void arrowsLocked(Fixed beat, bool shown)
    {
        const size_t pads = std::min(m_pad_nodes.size(), m_live.pads.size());
        const size_t springs = std::min(m_spring_nodes.size(), m_live.springs.size());
        auto put = [&](ETCS::RID node, Fixed x, Fixed y, Fixed z, int yaw, Fixed gx, Fixed gz) {
            if (!shown) { poseNode(node, x, y, z, yaw, Fixed::One(), Fixed::Zero(), gx, gz); return; }
            OrderVector r;
            Fixed ys, yc;
            (Fixed::TwoPi() * F(yaw, 720)).SinCos(ys, yc);
            const Fixed half = Fixed::Half().Sqrt();   // pitched a quarter turn: sin and cos of its half are both this
            poseRows(r, x, y, z, yc, ys, half, half, gx, gz);
            float p[7];
            poseOf(r, p);
            showPose(node, p);
        };
        const Fixed run = KartArena::PadLength() - padArrow();   // an arrow's middle goes this far
        for (size_t n = 0; n < pads; ++n)
        {
            const KartArena::Pad& p = m_live.pads[n];
            for (int k = 0; k < 3; ++k)
            {
                Fixed at = (F(k) + beat) / F(3);
                at = (at - Fixed::Half()) * run;
                put(m_pad_nodes[n].arrow[k], p.x + p.sx * at, p.y + (p.gx * p.sx + p.gz * p.cz) * at + F(6, 100), p.z + p.cz * at,
                    p.yaw, p.gx, p.gz);
            }
        }
        // From the rim in: each on its own side (+x, +z, -x, -z), pointing at the middle.
        static const int side[4][3] = { { 1, 0, 270 }, { 0, 1, 180 }, { -1, 0, 90 }, { 0, -1, 0 } };
        const Fixed out = F(115, 100) - F(65, 100) * beat;
        for (size_t n = 0; n < springs; ++n)
        {
            const KartArena::Spring& p = m_live.springs[n];
            for (int k = 0; k < 4; ++k)
                put(m_spring_nodes[n].arrow[k], p.x + out * F(side[k][0]), p.y + F(6, 100), p.z + out * F(side[k][1]),
                    side[k][2], Fixed::Zero(), Fixed::Zero());
        }
    }

    // ── the tyres' marks ────────────────────────────────────────────────

    // Each tyre's heat before the tick's interaction, which sheds from it.
    void heatsLocked(Slot& s)
    {
        for (int t = 0; t < 4; ++t)
            if (KartBody* c = body(s.wheels[t])) s.tyre_heat[t] = c->Heat();
    }
    // A tyre's place in the world: the body's, and the tyre's own in its frame.
    bool tyreAt(const Slot& s, int t, Fixed& x, Fixed& y, Fixed& z)
    {
        KartBody* k = body(s.body);
        KartBody* c = body(s.wheels[t]);
        if (!k || !c) return false;
        x = c->x; y = c->y; z = c->z;
        k->RotateVector(x, y, z);
        x = x + k->x; y = y + k->y; z = z + k->z;
        return true;
    }

    /*
     * THE MARKS, after the tick: each tyre's step since the last, and what
     * it shed over it (its heat before the tick, less its heat now), added to
     * the open run -- or, when the step turns from the run's way, is of
     * another darkness, or the tyre left or met the ground, the run is laid
     * as a segment first and a new one starts. A run long enough is laid as
     * it stands; a kart come to a stop lays a dark run's end at its tyres.
     */
    void marksLocked(size_t i)
    {
        Slot& s = m_slots[i];
        KartBody* k = body(s.body);
        if (!k) return;
        const Fixed quarter = k->mass / F(4);
        for (int t = 0; t < 4; ++t)
        {
            Trail& tr = s.trail[t];
            Fixed x, y, z;
            if (!tyreAt(s, t, x, y, z)) continue;
            Fixed shed = Fixed::Zero();
            if (KartBody* c = body(s.wheels[t])) shed = s.tyre_heat[t] - c->Heat();
            if (shed.raw < 0 || s.air) shed = Fixed::Zero();
            const Fixed gy = groundFor(s, *k, x, z);
            if (!tr.touched)
            {
                tr.touched = true; tr.air = s.air;
                tr.sx = tr.hx = x; tr.sy = tr.hy = gy; tr.sz = tr.hz = z;
                continue;
            }
            const Fixed stx = x - tr.hx, stz = z - tr.hz;
            const Fixed step = Fixed::Length(stx, Fixed::Zero(), stz);
            if (step < F(1, 100))
            {
                if (tr.run_level > 0 && tr.run_d >= F(1, 10)) layLocked(i, t, tr.hx, tr.hy, tr.hz);
                continue;
            }
            // A DROP OR A STEP IS A BREAK [his find: the mark jumped across gaps]: the ground under the tyre moved by
            // more than a climb in one step -- off a ledge, onto a deck -- so the run ends where it was and the next
            // starts where it is; nothing is drawn between.
            if ((gy - tr.hy).Abs() > climb())
            {
                if (tr.run_d.IsPositive()) layLocked(i, t, tr.hx, tr.hy, tr.hz);
                tr.sx = tr.hx = x; tr.sy = tr.hy = gy; tr.sz = tr.hz = z;
                tr.run_e = tr.run_d = Fixed::Zero(); tr.run_level = 0; tr.air = s.air;
                liveLocked(i, t, Fixed::Zero(), Fixed::Zero());
                continue;
            }
            const int level = s.air ? 0 : levelOf(markOf(shed, step, quarter));
            // A run shorter than markMin() is not ended by a turn or a shade:
            // a kart held at a wall, shoved back and forth, lays nothing new.
            if (tr.run_d.IsPositive() && Fixed::Length(tr.hx - tr.sx, Fixed::Zero(), tr.hz - tr.sz) >= markMin())
            {
                const bool turned = stx * tr.dx + stz * tr.dz < markTurn() * step;
                const bool shade = (level > 0) != (tr.run_level > 0) || std::abs(level - tr.run_level) >= 3;
                if (turned || shade || s.air != tr.air) layLocked(i, t, tr.hx, tr.hy, tr.hz);
            }
            if (!tr.run_d.IsPositive()) { tr.dx = stx / step; tr.dz = stz / step; tr.air = s.air; }
            tr.run_e += shed;
            tr.run_d += step;
            tr.run_level = tr.air ? 0 : levelOf(markOf(tr.run_e, tr.run_d, quarter));
            tr.hx = x; tr.hy = gy; tr.hz = z;
            const Fixed chord = Fixed::Length(x - tr.sx, Fixed::Zero(), z - tr.sz);
            if (chord >= (tr.run_level > 0 ? markSegMax() : markRunMax())) layLocked(i, t, x, gy, z);
            liveLocked(i, t, stx * Fixed::Half(), stz * Fixed::Half());
            trimLocked(i, t);
        }
    }
    // Darkness from what was shed over a run of road, 0..1, and as a level of 8.
    static Fixed markOf(Fixed shed, Fixed run, Fixed quarter)
    {
        if (!run.IsPositive() || !quarter.IsPositive()) return Fixed::Zero();
        const Fixed a = (shed / run / quarter - markFrom()) / (markFull() - markFrom());
        return a.raw < 0 ? Fixed::Zero() : Fixed::Min(a, Fixed::One());
    }
    static int levelOf(Fixed a) { return static_cast<int>((a * F(8) + Fixed::Half()).ToFloat()); }
    /*
     * The open run laid, from its start to (x, y, z): a segment, drawn when
     * dark -- sized to its length, laid along it, tinted between the ground's
     * colour and the tyre's -- and left where it is. Lifted a hair by tyre
     * and by how many came before, so two that overlap (a rear tyre in a
     * front one's track, a run back over its own) are never at one height.
     */
    void layLocked(size_t i, int t, Fixed x, Fixed y, Fixed z)
    {
        Trail& tr = m_slots[i].trail[t];
        MarkSeg g;
        g.x0 = tr.sx; g.y0 = tr.sy; g.z0 = tr.sz; g.x1 = x; g.y1 = y; g.z1 = z;
        g.len = Fixed::Length(x - tr.sx, y - tr.sy, z - tr.sz);
        g.level = tr.run_level;
        const size_t base = (i * 4 + static_cast<size_t>(t)) * kMarkNodes;
        if (g.level > 0 && g.len.IsPositive() && base + kMarkNodes <= m_mark_nodes.size())
        {
            // A node of the tyre's own: a free one, or the oldest drawn one's.
            while ((tr.used & kMarkLaid) == kMarkLaid)
            {
                for (auto it = tr.segs.rbegin(); it != tr.segs.rend(); ++it)
                    if (it->node >= 0) { unmarkLocked(base, tr, *it); break; }
            }
            int n = 0;
            while (tr.used & (uint64_t(1) << n)) ++n;
            tr.used |= uint64_t(1) << n;
            g.node = n;
            const ETCS::RID node = m_mark_nodes[base + static_cast<size_t>(n)];
            const Fixed lift = F(8, 1000) + F(1, 1000) * F(static_cast<int64_t>(t * 8 + static_cast<int>(tr.seq % 8)));
            KartArena::Surface on = KartArena::Floor;
            const Fixed mx = (g.x0 + g.x1) * Fixed::Half(), mz = (g.z0 + g.z1) * Fixed::Half();
            KartArena::Height(m_live, mx, mz, (g.y0 + g.y1) * Fixed::Half(), climb(), nullptr, nullptr, &on);
            verb(node, "Create", "0.18, 0.01, " + fmt3(g.len.ToFloat() + 0.02f));
            poseAlong(node, mx, (g.y0 + g.y1) * Fixed::Half() + lift, mz, g.x1 - g.x0, g.y1 - g.y0, g.z1 - g.z0);
            const float a = static_cast<float>(g.level) / 8.0f;
            const float* c = kGround[on];
            verb(node, "SetColor", f4(c[0] + (kTyre[0] - c[0]) * a, c[1] + (kTyre[1] - c[1]) * a, c[2] + (kTyre[2] - c[2]) * a, 1.0f));
            verb(node, "SetVisible", "1");
        }
        if (g.len.IsPositive()) { tr.segs.push_front(g); ++tr.seq; }
        tr.sx = x; tr.sy = y; tr.sz = z;
        tr.run_e = tr.run_d = Fixed::Zero();
        tr.run_level = 0;
    }
    // The open run drawn as it is [kMarkLive]: from where it started to half a step past the tyre, so the mark
    // reaches under the tyre the eye sees between ticks [his ask: place the next piece BEFORE the tyre]. Not drawn
    // in the air or while the run is too light to show; laid runs are layLocked's.
    void liveLocked(size_t i, int t, Fixed ax, Fixed az)
    {
        Trail& tr = m_slots[i].trail[t];
        const size_t base = (i * 4 + static_cast<size_t>(t)) * kMarkNodes;
        if (base + kMarkLive >= m_mark_nodes.size()) return;
        const ETCS::RID node = m_mark_nodes[base + kMarkLive];
        const Fixed ex = tr.hx + ax, ez = tr.hz + az, ey = tr.hy;
        const Fixed len = Fixed::Length(ex - tr.sx, ey - tr.sy, ez - tr.sz);
        if (tr.air || tr.run_level <= 0 || len < F(1, 20)) { parkNode(node); return; }
        const Fixed lift = F(8, 1000) + F(1, 1000) * F(static_cast<int64_t>(t * 8 + static_cast<int>(tr.seq % 8)));
        KartArena::Surface on = KartArena::Floor;
        const Fixed mx = (tr.sx + ex) * Fixed::Half(), mz = (tr.sz + ez) * Fixed::Half();
        KartArena::Height(m_live, mx, mz, (tr.sy + ey) * Fixed::Half(), climb(), nullptr, nullptr, &on);
        verb(node, "Create", "0.18, 0.01, " + fmt3(len.ToFloat() + 0.02f));
        poseAlong(node, mx, (tr.sy + ey) * Fixed::Half() + lift, mz, ex - tr.sx, ey - tr.sy, ez - tr.sz);
        const float a = static_cast<float>(tr.run_level) / 8.0f;
        const float* c = kGround[on];
        verb(node, "SetColor", f4(c[0] + (kTyre[0] - c[0]) * a, c[1] + (kTyre[1] - c[1]) * a, c[2] + (kTyre[2] - c[2]) * a, 1.0f));
        verb(node, "SetVisible", "1");
    }
    // The rope's far end: the oldest segments go while what is left, the
    // open run with it, is still markLength() of road.
    void trimLocked(size_t i, int t)
    {
        Trail& tr = m_slots[i].trail[t];
        const size_t base = (i * 4 + static_cast<size_t>(t)) * kMarkNodes;
        Fixed rope = tr.run_d;
        for (const MarkSeg& m : tr.segs) rope += m.len;
        while (!tr.segs.empty() && rope - tr.segs.back().len >= m_mark_len)
        {
            rope -= tr.segs.back().len;
            unmarkLocked(base, tr, tr.segs.back());
            tr.segs.pop_back();
        }
    }
    // A segment no longer drawn: its node parked and free.
    void unmarkLocked(size_t base, Trail& tr, MarkSeg& g)
    {
        if (g.node < 0) return;
        if (base + static_cast<size_t>(g.node) < m_mark_nodes.size()) parkNode(m_mark_nodes[base + static_cast<size_t>(g.node)]);
        tr.used &= ~(uint64_t(1) << g.node);
        g.node = -1;
    }
    // A tyre's mark gone: the trail forgotten, its segments parked.
    void clearMarksLocked(size_t i)
    {
        Slot& s = m_slots[i];
        for (int t = 0; t < 4; ++t)
        {
            Trail& tr = s.trail[t];
            const size_t base = (i * 4 + static_cast<size_t>(t)) * kMarkNodes;
            for (MarkSeg& g : tr.segs) unmarkLocked(base, tr, g);
            if (base + kMarkLive < m_mark_nodes.size()) parkNode(m_mark_nodes[base + kMarkLive]);
            tr = Trail();
        }
    }
    // The tyres' rows as made: cold, and nothing shed to come.
    void tyresAfreshLocked(Slot& s)
    {
        for (int t = 0; t < 4; ++t)
            if (KartBody* c = body(s.wheels[t]))
            {
                KartBody& q = *c;
                q.Rest(); q.energy = Fixed::Zero();
                s.tyre_heat[t] = Fixed::Zero();
            }
    }

    // ── the drawn things the battle places ──────────────────────────────

    void placeNode(ETCS::RID node, Fixed x, Fixed y, Fixed z)
    {
        KartBody* c = body(node);
        if (!c) return;
        { c->PlaceAt(x, y, z); }
        c->said = false;
    }
    // A pooled node placed and turned: `yaw` degrees about +y, then pitched
    // about its own across by the angle whose sine and cosine are given --
    // and the whole then tilted onto ground that slopes (gx, gz).
    void poseNode(ETCS::RID node, Fixed x, Fixed y, Fixed z, int yaw, Fixed psin, Fixed pcos,
                  Fixed gx = Fixed::Zero(), Fixed gz = Fixed::Zero())
    {
        KartBody* c = body(node);
        if (!c) return;
        Fixed ys, yc;
        (Fixed::TwoPi() * F(yaw, 720)).SinCos(ys, yc);   // half the yaw
        // Half the pitch from its sine and cosine: cos/2 = sqrt((1+c)/2), sin/2 by the sign.
        const Fixed pc = ((Fixed::One() + pcos) * Fixed::Half()).Sqrt();
        Fixed ps = ((Fixed::One() - pcos) * Fixed::Half()).Sqrt();
        if (psin.raw < 0) ps = -ps;
        { poseRows(*c, x, y, z, yc, ys, pc, ps, gx, gz); }
        c->said = false;
    }
    // The same pose into any rows: yaw (half-angle cosine, sine) times
    // pitch (likewise), tilted onto (gx, gz) when it slopes.
    static void poseRows(OrderVector& r, Fixed x, Fixed y, Fixed z, Fixed yc, Fixed ys, Fixed pc, Fixed ps, Fixed gx, Fixed gz)
    {
        r.PlaceAt(x, y, z);
        // yaw x pitch: (yc, 0, ys, 0) x (pc, ps, 0, 0)
        const Fixed w = yc * pc, qx = yc * ps, qy = ys * pc, qz = -(ys * ps);
        r.qw = w; r.qx = qx; r.qy = qy; r.qz = qz;
        if (gx.IsZero() && gz.IsZero()) return;
        Fixed tw, tx, tz;
        tiltTo(gx, gz, tw, tx, tz);
        // tilt x that: (tw, tx, 0, tz) x (w, qx, qy, qz)
        r.qw = tw * w - tx * qx - tz * qz;
        r.qx = tw * qx + tx * w - tz * qy;
        r.qy = tw * qy - tx * qz + tz * qx;
        r.qz = tw * qz + tx * qy + tz * w;
    }
    // A pooled node laid along (dx, dy, dz) from its middle: its long side
    // (+z) turned onto the way and pitched to its rise.
    void poseAlong(ETCS::RID node, Fixed x, Fixed y, Fixed z, Fixed dx, Fixed dy, Fixed dz)
    {
        KartBody* c = body(node);
        if (!c) return;
        Fixed yw, yy;
        halfTurn(dx, dz, yw, yy);
        const Fixed level = Fixed::Length(dx, Fixed::Zero(), dz), len = Fixed::Length(dx, dy, dz);
        Fixed pc = Fixed::One(), ps = Fixed::Zero();
        if (len.IsPositive())
        {
            const Fixed cs = level / len;   // pitched up by the rise: about its own across, -dy/len
            pc = ((Fixed::One() + cs) * Fixed::Half()).Sqrt();
            ps = ((Fixed::One() - cs) * Fixed::Half()).Sqrt();
            if (dy.IsPositive()) ps = -ps;
        }
        { KartBody& r = *c;
          r.PlaceAt(x, y, z);
          r.qw = yw * pc; r.qx = yw * ps; r.qy = yy * pc; r.qz = -(yy * ps); }
        c->said = false;
    }
    // A pooled node not in use: hidden, and nothing meets it.
    void parkNode(ETCS::RID node)
    {
        if (KartBody* b = body(node)) if (b->shape == KartBody::Box) b->shape = KartBody::None;
        hide(node);
    }
    void nodeAtLocked(const Shot& s)
    {
        if (s.node < 0) return;
        KartBody* c = body(m_shot_nodes[s.node]);
        if (!c) return;
        KartBody& r = *c;
        r.PlaceAt(s.x, s.y, s.z);
        if (!s.vx.IsZero() || !s.vz.IsZero())
        {
            Fixed w, y;
            halfTurn(s.vx, s.vz, w, y);
            r.qw = w; r.qx = r.qz = Fixed::Zero(); r.qy = y;
        }
        c->said = false;
    }
    int takeNode()
    {
        for (size_t n = 0; n < m_shot_busy.size(); ++n) if (!m_shot_busy[n]) { m_shot_busy[n] = true; return static_cast<int>(n); }
        return -1;   // more in the air than there are to draw: flown, not drawn
    }
    void freeNode(int n)
    {
        if (n < 0 || n >= static_cast<int>(m_shot_busy.size())) return;
        m_shot_busy[n] = false;
        parkNode(m_shot_nodes[n]);
    }
    static void hide(ETCS::RID r) { verb(r, "SetVisible", "0"); }
    /*
     * AN ARC'S MESH, about its centre and on what it stands: its top in
     * segments a few degrees long, the circles of its two sides, and an end
     * face wherever it meets the ground at a height (a lip, or a step up).
     * Normals per vertex -- a side's points straight out from the centre --
     * so the sides shade as the circles they are. Drawn only: the ground is
     * KartArena::ArcAt's.
     */
    void arcMeshLocked(ETCS::RID mesh, const KartArena::Arc& c)
    {
        const float R = c.radius.ToFloat(), hw = c.width.ToFloat() * 0.5f, len = c.length().ToFloat();
        const float ri = R - hw, ro = R + hw, a0 = c.a0.ToFloat(), turn = static_cast<float>(c.turn);
        const float sweep = len / R;
        const int segs = std::max(6, std::min(120, static_cast<int>(std::ceil(sweep * 180.0f / 3.14159265f / 3.0f))));
        auto height = [&](float s) {
            Fixed rise;
            return KartArena::Profile(Fixed::From(s), c.up, c.flat, c.down, c.height, rise).ToFloat();
        };
        auto riseAt = [&](float s) {
            Fixed rise;
            KartArena::Profile(Fixed::From(s), c.up, c.flat, c.down, c.height, rise);
            return rise.ToFloat();
        };
        verb(mesh, "Clear", "");
        int n = 0;
        auto vert = [&](float r, float th, float y, float nx, float ny, float nz) {
            verb(mesh, "AddVertex", fmt3(r * std::sin(th)) + ", " + fmt3(y) + ", " + fmt3(r * std::cos(th)) + ", "
                                  + fmt3(nx) + ", " + fmt3(ny) + ", " + fmt3(nz));
            return n++;
        };
        auto quad = [&](int a, int b, int cc, int d) {
            verb(mesh, "AddTriangle", std::to_string(a) + ", " + std::to_string(b) + ", " + std::to_string(cc));
            verb(mesh, "AddTriangle", std::to_string(a) + ", " + std::to_string(cc) + ", " + std::to_string(d));
        };
        // The top's normal at radius r, angle th: up, leant back against the
        // way it rises there.
        auto top = [&](float r, float th, float s, float y) {
            const float slope = riseAt(s) * R / r;
            const float tx = turn * std::cos(th), tz = -turn * std::sin(th);
            float nx = -slope * tx, ny = 1.0f, nz = -slope * tz;
            const float l = std::sqrt(nx * nx + ny * ny + nz * nz);
            return vert(r, th, y, nx / l, ny / l, nz / l);
        };
        for (int i = 0; i < segs; ++i)
        {
            const float s0 = len * i / segs, s1 = len * (i + 1) / segs;
            const float t0 = a0 + turn * s0 / R, t1 = a0 + turn * s1 / R;
            // The last a hair inside, so a lip's top is its top and not the drop past it.
            const float h0 = height(s0), h1 = height(s1 - (i + 1 == segs ? 0.001f : 0.0f));
            const float m = (s0 + s1) * 0.5f;
            quad(top(ri, t0, m, h0), top(ro, t0, m, h0), top(ro, t1, m, h1), top(ri, t1, m, h1));
            quad(vert(ro, t0, 0.0f, std::sin(t0), 0.0f, std::cos(t0)), vert(ro, t0, h0, std::sin(t0), 0.0f, std::cos(t0)),
                 vert(ro, t1, h1, std::sin(t1), 0.0f, std::cos(t1)), vert(ro, t1, 0.0f, std::sin(t1), 0.0f, std::cos(t1)));
            quad(vert(ri, t0, 0.0f, -std::sin(t0), 0.0f, -std::cos(t0)), vert(ri, t0, h0, -std::sin(t0), 0.0f, -std::cos(t0)),
                 vert(ri, t1, h1, -std::sin(t1), 0.0f, -std::cos(t1)), vert(ri, t1, 0.0f, -std::sin(t1), 0.0f, -std::cos(t1)));
        }
        // The ends: the way back at its start, the way on at its end.
        for (int e = 0; e < 2; ++e)
        {
            const float s = e ? len - 0.001f : 0.0f, h = height(s);
            if (h <= 0.001f) continue;
            const float th = a0 + turn * (e ? len : 0.0f) / R, w = e ? 1.0f : -1.0f;
            const float nx = w * turn * std::cos(th), nz = -w * turn * std::sin(th);
            quad(vert(ri, th, 0.0f, nx, 0.0f, nz), vert(ri, th, h, nx, 0.0f, nz), vert(ro, th, h, nx, 0.0f, nz), vert(ro, th, 0.0f, nx, 0.0f, nz));
        }
    }
    // A shape's mesh: its facets as read, in its own frame (the node turns
    // and places it), flat, each facet's normal its own.
    void shapeMeshLocked(ETCS::RID mesh, const KartArena::Shape& s)
    {
        verb(mesh, "Clear", "");
        uint32_t n = 0;
        for (const KartArena::Tri& t : s.local)
        {
            const float ax = t.ax.ToFloat(), ay = t.ay.ToFloat(), az = t.az.ToFloat();
            const float bx = t.bx.ToFloat(), by = t.by.ToFloat(), bz = t.bz.ToFloat();
            const float cx = t.cx.ToFloat(), cy = t.cy.ToFloat(), cz = t.cz.ToFloat();
            float nx = (by - ay) * (cz - az) - (bz - az) * (cy - ay);
            float ny = (bz - az) * (cx - ax) - (bx - ax) * (cz - az);
            float nz = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
            const float l = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (!(l > 0.0f)) continue;
            nx /= l; ny /= l; nz /= l;
            const std::string nrm = ", " + fmt3(nx) + ", " + fmt3(ny) + ", " + fmt3(nz);
            verb(mesh, "AddVertex", fmt3(ax) + ", " + fmt3(ay) + ", " + fmt3(az) + nrm);
            verb(mesh, "AddVertex", fmt3(bx) + ", " + fmt3(by) + ", " + fmt3(bz) + nrm);
            verb(mesh, "AddVertex", fmt3(cx) + ", " + fmt3(cy) + ", " + fmt3(cz) + nrm);
            verb(mesh, "AddTriangle", std::to_string(n) + ", " + std::to_string(n + 1) + ", " + std::to_string(n + 2));
            n += 3;
        }
    }
    static void groundColour(ETCS::RID r, KartArena::Surface on)
    {
        verb(r, "SetColor", f4(kGround[on][0], kGround[on][1], kGround[on][2], 1.0f));
    }

    // ── the battle as one number ────────────────────────────────────────

    std::string hashLocked()
    {
        std::string st = std::to_string(m_tick) + " " + std::to_string(m_phase) + " " + std::to_string(m_end) + " "
                       + std::to_string(m_map) + " " + std::to_string(m_layout) + " " + std::to_string(m_round_secs)
                       + " " + std::to_string(m_rng);
        for (const Slot& s : m_slots)
        {
            st += "|" + s.driver + " " + std::to_string(s.thr) + " " + std::to_string(s.steer) + " " + std::to_string(s.fire)
                + std::to_string(s.press) + " " + std::to_string(s.wheel.raw) + " " + std::to_string(s.wheel_ease.raw) + " "
                + std::to_string(s.steer_held) + " " + std::to_string(s.hx.raw) + " "
                + std::to_string(s.hz.raw) + " " + std::to_string(s.vy.raw) + " " + (s.air ? "a" : "g") + " "
                + std::to_string(s.hp) + " " + std::to_string(s.weapon) + " " + std::to_string(s.ammo) + " "
                + std::to_string(s.cooldown) + " " + std::to_string(s.boost) + " " + std::to_string(s.spare) + " "
                + std::to_string(s.spare_ammo) + " " + std::to_string(s.slip) + " " + std::to_string(s.oil[0]) + " " + std::to_string(s.oil[1]) + " " + std::to_string(s.oil[2]) + " " + std::to_string(s.oil[3]) + " " + std::to_string(s.out_ticks) + " " + std::to_string(s.dagger) + " " + std::to_string(s.drips) + " " + std::to_string(s.drip_in) + " " + std::to_string(s.kx.raw) + " "
                + std::to_string(s.kz.raw) + " " + std::to_string(s.elims) + " "
                + std::to_string(s.deaths) + " " + std::to_string(s.last_elims) + " " + std::to_string(s.last_deaths) + " "
                + std::to_string(s.assists) + " " + std::to_string(s.last_assists) + " "
                + std::to_string(s.dead_until) + " " + std::to_string(s.ram_safe) + " " + std::to_string(s.colour) + " " + s.name
                + " " + std::to_string(s.ride) + " " + std::to_string(s.lean.raw) + " " + std::to_string(s.lean_hold.raw);
            if (KartBody* k = body(s.body))
            {
                const KartBody& r = *k;
                const Fixed v[] = { r.x, r.y, r.z, r.ox, r.oy, r.oz, r.energy, r.qx, r.qy, r.qz, r.qw };
                for (const Fixed& f : v) st += " " + std::to_string(f.raw);
            }
            for (ETCS::RID t : s.wheels)
                if (KartBody* c = body(t)) st += " t" + std::to_string(c->energy.raw);
            for (int64_t h : s.hurt) st += " h" + std::to_string(h);
        }
        for (const auto& c : m_careers) st += "|c" + c.first + " " + careerRow(c.second);
        for (const std::string& r : m_round_seats) st += "|r" + r;
        for (const auto& g : m_round_gone) st += "|g" + g.first + " " + careerRow(g.second);
        for (const Shot& s : m_shots)
            st += "|s" + std::to_string(s.kind) + " " + std::to_string(s.owner) + " " + std::to_string(s.x.raw) + " "
                + std::to_string(s.y.raw) + " " + std::to_string(s.z.raw) + " " + std::to_string(s.life) + " " + std::to_string(s.armed) + " " + std::to_string(s.reach.raw)
                + " " + std::to_string(s.heat.raw) + " " + std::to_string(s.lit) + " " + std::to_string(s.lx.raw) + " " + std::to_string(s.lz.raw);
        for (const Pickup& p : m_pickups) st += "|p" + std::to_string(p.back);
        char buf[17];
        std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(XXH3_64bits(st.data(), st.size())));
        return buf;
    }

    // ── what this runtime alone draws ───────────────────────────────────

    // Behind this runtime's own kart, eased; over the arena in the lobby and
    // for one with no kart in play.
    void turnLookLocked(float yaw, float pitch)
    {
        const float to = std::remainder(m_look_yaw + yaw, 2.0f * kPi);
        m_look_yaw = std::isfinite(to) ? to : 0.0f;
        m_look_pitch = std::max(kLookDown, std::min(kLookUp, m_look_pitch + pitch));
        m_look_idle_ms = 0.0;
    }
    // Q and E turn the look while held; left alone for kLookHoldMs -- no key,
    // no drag moving it, a button held still or not -- it goes back to behind
    // the kart, to about a third of what is left every kLookBackMs.
    void lookLocked(double dt_ms)
    {
        const int keys = ((m_look_keys & 2u) ? 1 : 0) - ((m_look_keys & 1u) ? 1 : 0);
        if (keys != 0) turnLookLocked(static_cast<float>(keys * kLookKeyRate * m_look_speed * dt_ms / 1000.0), 0.0f);
        if (keys != 0) return;   // a drag held still is let alone: turnLookLocked starts the count again
        m_look_idle_ms += dt_ms;
        if (m_look_idle_ms < kLookHoldMs || (m_look_yaw == 0.0f && m_look_pitch == 0.0f)) return;
        const float keep = static_cast<float>(std::exp(-dt_ms / kLookBackMs));
        m_look_yaw *= keep; m_look_pitch *= keep;
        if (std::fabs(m_look_yaw) < 1e-3f && std::fabs(m_look_pitch) < 1e-3f) m_look_yaw = m_look_pitch = 0.0f;
    }
    /*
     * WHERE THE EYE SHOULD BE: over the arena in the lobby; in a round on a
     * boom behind this runtime's kart and over it, swung by the look, looking
     * past the kart the way the boom points. The boom is shortened to what
     * it can see along: where the ground comes up through it (a pit's wall,
     * a ramp, a hill), a block stands in it (any block, a map's walls among
     * them, turned or not), a shell or a deck lies between the kart and the
     * eye, it would pass out through the arena's wall below the wall's top,
     * or into a crag of the rim (AddRim) -- the eye comes in to this side of
     * it. Where that leaves too little (kBoomFew: backed to a wall, a kerb
     * beside the kart) the boom swings up over the kart instead (liftLocked)
     * and looks down nearer it, or, under a deck or a shell, down behind it.
     * The frame edge eases all of it out, and in as far as the eye stays out
     * of everything on the way (cameraLocked).
     */
    // The top of the highest block standing at (x, z), `gap` round it (the
    // eye's own room), or far below the ground where there is none.
    float blockOverLocked(float x, float z, float gap) const
    {
        float top = -1000.0f;
        for (const KartArena::Block& b : m_live.blocks)
        {
            const float dx = x - b.x.ToFloat(), dz = z - b.z.ToFloat();
            float sn = 0.0f, cs = 1.0f;
            if (b.yaw % 360 != 0) { const float a = static_cast<float>(b.yaw) * kPi / 180.0f; sn = std::sin(a); cs = std::cos(a); }
            // Into the block's own frame (Faults turns the same way).
            const float u = dx * cs - dz * sn, v = dx * sn + dz * cs;
            if (std::fabs(u) < b.w.ToFloat() * 0.5f + gap && std::fabs(v) < b.d.ToFloat() * 0.5f + gap)
                top = std::max(top, b.base.ToFloat() + b.h.ToFloat());
        }
        return top;
    }
    // The boom's aim: where it starts (over the kart), its free end before
    // any lift, and what the eye looks at (nearer the kart, `lift` lifted);
    // false in the lobby, where the eye is `end`, fixed.
    bool aimLocked(float top[3], float end[3], float at[3], float lift = 0.0f)
    {
        // The lobby's: over the whole arena, from the south.
        const float half = KartArena::Half().ToFloat();
        end[0] = 0.0f; end[1] = half * 1.94f; end[2] = -half * 1.44f;
        at[0] = at[1] = at[2] = 0.0f;
        top[0] = end[0]; top[1] = end[1]; top[2] = end[2];
        const int i = slotOf(m_me);
        if (m_phase == Lobby || i < 0 || !alive(m_slots[i])) return false;
        KartBody* k = body(m_slots[i].body);
        if (!k) return false;
        float px, py, pz, fx, fz;
        if (drawnFresh(m_slots[i]))   // where it is drawn (showLocked), so the eye does not judder against it
        {
            px = m_slots[i].drawn[0]; py = m_slots[i].drawn[1]; pz = m_slots[i].drawn[2];
            fx = m_slots[i].drawn_hx; fz = m_slots[i].drawn_hz;
        }
        else
        {
            const KartBody& r = *k;
            px = r.x.ToFloat(); py = r.y.ToFloat(); pz = r.z.ToFloat();
            fx = m_slots[i].hx.ToFloat(); fz = m_slots[i].hz.ToFloat();
        }
        const float cy = std::cos(m_look_yaw), sy = std::sin(m_look_yaw);
        const float dx = fx * cy + fz * sy, dz = fz * cy - fx * sy;   // the heading, turned to the picture's right
        const float rise = kBoomRise + m_look_pitch;
        const float back = kBoom * std::cos(rise), up = kBoom * std::sin(rise);
        const float ahead = 4.0f * std::max(0.25f, 1.0f - std::max(0.0f, lift) / kLiftMost);   // lifted, it looks down nearer the kart
        at[0] = px + dx * ahead; at[1] = py + 0.6f; at[2] = pz + dz * ahead;
        const float here[3] = { px, py, pz };
        tubesLocked(here, std::max(kBoom, std::hypot(std::hypot(m_boom[0] - px, m_boom[2] - pz), m_boom[1] - py)) + 1.0f);
        top[0] = px; top[1] = footLocked(px, py, pz); top[2] = pz;
        end[0] = px - dx * back; end[1] = py + up; end[2] = pz - dz * back;
        return true;
    }
    // A line of a shell's balls near the boom, in floats: from its first ball on to the next.
    struct Tube { float x, y, z, dx, dy, dz, l, r, dr; };
    // Those within `reach` of a place.
    void tubesLocked(const float at[3], float reach)
    {
        m_tubes.clear();
        for (const KartArena::Shape& s : m_live.shapes)
        {
            if (s.scenery || s.stood.empty() || std::hypot(s.x.ToFloat() - at[0], s.z.ToFloat() - at[2]) > s.reach.ToFloat() + reach) continue;
            for (size_t n = 0; n < s.stood.size(); ++n)
            {
                const KartArena::Ball& a = s.stood[n];
                if (n && s.stood[n - 1].on && !a.on) continue;   // the end of a line
                const KartArena::Ball& b = a.on ? s.stood[n + 1] : a;
                Tube t{ a.x.ToFloat(), a.y.ToFloat(), a.z.ToFloat(), (b.x - a.x).ToFloat(), (b.y - a.y).ToFloat(), (b.z - a.z).ToFloat(), 0.0f, a.r.ToFloat(), (b.r - a.r).ToFloat() };
                t.l = t.dx * t.dx + t.dy * t.dy + t.dz * t.dz;
                if (std::fabs(t.x - at[0]) > reach + t.r + std::sqrt(t.l) || std::fabs(t.z - at[2]) > reach + t.r + std::sqrt(t.l)) continue;
                m_tubes.push_back(t);
            }
        }
    }
    /*
     * IS THE EYE IN ANYTHING at `q`, with `gap` round it: the ground and what
     * stands up out of it beside it (a ramp's side, a pit's), a block, the
     * arena's wall to its top and the rim's slope past it, a shell (tubesLocked),
     * a crag, a deck from the side of it that `foot` is on.
     */
    bool solidLocked(const float q[3], float gap, float foot) const
    {
        for (int k = 0; k < 5; ++k)   // the ground as at that height: under an overhang, the room under it
        {
            const float x = q[0] + (k == 1 ? gap : k == 2 ? -gap : 0.0f), z = q[2] + (k == 3 ? gap : k == 4 ? -gap : 0.0f);
            if (KartArena::Height(m_live, Fixed::From(x), Fixed::From(z), Fixed::From(q[1] - gap), Fixed::Zero()).ToFloat() > q[1] - gap) return true;
        }
        const float out = std::max(std::fabs(q[0]), std::fabs(q[2])) - KartArena::Half().ToFloat();
        if (out > -gap && q[1] < KartArena::WallTop().ToFloat() + (rimRise() / rimDeep()).ToFloat() * std::max(0.0f, out) + gap) return true;
        if (blockOverLocked(q[0], q[2], gap) > q[1] - gap) return true;
        for (const Tube& t : m_tubes)
        {
            const float x = q[0] - t.x, y = q[1] - t.y, z = q[2] - t.z;
            const float u = t.l > 0.0f ? std::max(0.0f, std::min(1.0f, (x * t.dx + y * t.dy + z * t.dz) / t.l)) : 0.0f;
            const float a = x - t.dx * u, b = y - t.dy * u, c = z - t.dz * u, r = t.r + t.dr * u + gap;
            if (a * a + b * b + c * c < r * r) return true;
        }
        for (const Crag& k : m_crags)
        {
            const float ux = (q[0] - k.x) / (k.ax + gap), uy = (q[1] - k.y) / (k.ay + gap), uz = (q[2] - k.z) / (k.az + gap);
            if (ux * ux + uy * uy + uz * uz < 1.0f) return true;
        }
        for (const KartArena::Deck& d : m_live.decks)
        {
            if (!KartArena::DeckOver(d, Fixed::From(q[0]), Fixed::From(q[2]), Fixed::From(gap))) continue;
            const float plate = d.h.ToFloat(), under = plate - KartArena::ThickOf(d).ToFloat();
            if (foot < under ? q[1] > under - gap : foot > plate && q[1] < plate + gap) return true;
        }
        return false;
    }
    /*
     * How much of the boom from `top` to `end` is clear, 0..1: tried a step
     * (kBoomSteps to its length) at a time out from the kart, and where the
     * first is blocked, narrowed between it and the last clear one -- so as the
     * boom swings past an edge the share moves smoothly rather than a step at a
     * time. The eye's room is the least of it at the foot and all of it a unit
     * out: a kart beside a wall is not in it, and nor is the boom's foot.
     */
    float clearLocked(const float top[3], const float end[3]) const
    {
        auto blocked = [&](float t) {
            const float q[3] = { top[0] + (end[0] - top[0]) * t, top[1] + (end[1] - top[1]) * t, top[2] + (end[2] - top[2]) * t };
            return solidLocked(q, kEyeRoom + (kBoomGap - kEyeRoom) * std::min(1.0f, std::hypot(q[0] - top[0], q[2] - top[2])), top[1]);
        };
        for (int n = 1; n <= kBoomSteps; ++n)
        {
            float hi = static_cast<float>(n) / kBoomSteps;
            if (!blocked(hi)) continue;
            float lo = static_cast<float>(n - 1) / kBoomSteps;
            for (int k = 0; k < 6; ++k) { const float mid = (lo + hi) * 0.5f; (blocked(mid) ? hi : lo) = mid; }
            return lo;
        }
        return 1.0f;
    }
    // The furthest share of the boom, no more than `share`, where the eye is in nothing.
    float outsideLocked(const float top[3], const float end[3], float share) const
    {
        auto in = [&](float t) {
            const float q[3] = { top[0] + (end[0] - top[0]) * t, top[1] + (end[1] - top[1]) * t, top[2] + (end[2] - top[2]) * t };
            return solidLocked(q, kEyeRoom, top[1]);
        };
        if (!in(share)) return share;
        const float step = 0.1f / std::max(0.1f, std::hypot(std::hypot(end[0] - top[0], end[2] - top[2]), end[1] - top[1]));
        float hi = share, lo = share - step;
        while (lo > 0.0f && in(lo)) { hi = lo; lo -= step; }
        if (lo <= 0.0f) return 0.0f;
        for (int k = 0; k < 6; ++k) { const float mid = (lo + hi) * 0.5f; (in(mid) ? hi : lo) = mid; }
        return lo;
    }
    // The boom's foot: over the kart, or as high as there is room for the eye over it.
    float footLocked(float x, float y, float z) const
    {
        float q[3] = { x, y + 0.05f, z };
        while (q[1] < y + kBoomFoot) { q[1] += 0.05f; if (solidLocked(q, kEyeRoom, y)) return q[1] - 0.05f; }
        return y + kBoomFoot;
    }
    // The boom from `top` to `end` swung up about its foot by `lift`, never past straight up.
    static void liftedEnd(const float top[3], const float end[3], float lift, float out[3])
    {
        const float vx = end[0] - top[0], vy = end[1] - top[1], vz = end[2] - top[2];
        const float h = std::hypot(vx, vz), l = std::hypot(h, vy);
        if (lift == 0.0f || h < 1e-4f) { for (int n = 0; n < 3; ++n) out[n] = end[n]; return; }
        const float a = std::min(std::max(std::atan2(vy, h) + lift, 0.0f), 1.55f), across = l * std::cos(a) / h;
        out[0] = top[0] + vx * across; out[1] = top[1] + l * std::sin(a); out[2] = top[2] + vz * across;
    }
    // Where the eye should be now (the Eye verb's answer): the boom, lifted as it needs, as far as it is clear.
    void viewLocked(float eye[3], float at[3])
    {
        float top[3], end[3];
        if (!aimLocked(top, end, at)) { for (int n = 0; n < 3; ++n) eye[n] = end[n]; return; }
        const float lift = liftLocked(top, end);
        aimLocked(top, end, at, lift);
        float up[3];
        liftedEnd(top, end, lift, up);
        const float c = clearLocked(top, up);
        for (int n = 0; n < 3; ++n) eye[n] = top[n] + (up[n] - top[n]) * c;
    }
    /*
     * HOW MUCH THE BOOM LIFTS. Backed up to the wall, or to a block, the boom
     * is clear for less than a kart's length: shortened that far, the eye
     * would be on the kart. So where less than kBoomFew of it is clear, it
     * swings up over the kart instead, by the least that makes kBoomFew clear
     * (tried a tenth of a radian at a time, then narrowed), or failing that by
     * what leaves the most clear: up, or under something down, as far as level
     * (a lift less than none). Down, it stays down for as long as it sees more
     * there: up at the edge of a deck, it would swing through the deck.
     */
    float liftLocked(const float top[3], const float end[3])
    {
        auto clear = [&](float lift) { float up[3]; liftedEnd(top, end, lift, up); return clearLocked(top, up); };
        float best = 0.0f, most = clear(0.0f), lo = 0.0f;
        const bool low = m_lift < -0.01f && clear(m_lift) > most + 0.01f;
        if (most >= kBoomFew && !low) return 0.0f;
        for (int n = 1; n <= 10 && !low; ++n)
        {
            float hi = kLiftMost * n / 10.0f;
            const float c = clear(hi);
            if (c >= kBoomFew)
            {
                for (int k = 0; k < 5; ++k) { const float mid = (lo + hi) * 0.5f; (clear(mid) >= kBoomFew ? hi : lo) = mid; }
                return std::min(hi + kLiftSpare, kLiftMost);
            }
            if (c > most + 0.01f) { most = c; best = hi; }
            lo = hi;
        }
        for (int n = 1; n <= 4 && (low || most < kBoomFew); ++n)
        {
            const float lift = -0.25f * kBoomRise * n, c = clear(lift);
            if (c > most + 0.01f) { most = c; best = lift; }
        }
        return best;
    }
    /*
     * DRAWN BETWEEN TICKS. The battle steps at kHz and the picture is made
     * at whatever the frame edge runs at; drawn straight from the rows, a
     * frame shows the last tick's pose, so some poses show twice and the
     * next jumps -- fast motion judders, and a guest, whose ticks come
     * kBatch at a time, saw them in pairs. So each kart is drawn a little
     * behind, between the two ticks either side of the moment the frame is
     * for (the node's Pose): its rows -- the record, the hash -- are
     * left exactly as the step made them.
     *
     *   the host   draws at its own clock less a tick: the tick before the
     *              last, plus the share of the next tick already owed (the
     *              wall time not yet a tick), so it moves at the clock's rate
     *              exactly, one tick behind
     *   a guest    has no clock of its own, and its ticks come as the wire
     *              brings them: kBatch at a time, or a dozen after a stall.
     *              Its drawn tick runs at kHz on the frame edge, a little
     *              faster or slower (at most a tenth) so that the LEAST lead
     *              the newest tick has had on it lately is kSlackWant -- not
     *              the mean: aimed at the mean, every late batch found the
     *              drawn tick at the newest and held it there, then let it
     *              go, and a guest juddered worse than with no blend at all.
     *              Never past the newest; kSeen behind, it starts again
     *
     * A blend over a jump (a respawn, the pit) is no motion: the newer pose
     * is drawn. The eye and the HP bars follow the drawn kart. Shots, sparks,
     * effects and smoke are drawn between ticks the same way (traceNode), and
     * the pads' arrows at the frame's moment.
     */
    // Is the drawn pose this frame's? Frames stopped (a script stepping by
    // ticks, Run) leave it behind the rows; then the rows are followed.
    // A guest's ticks can come a dozen at once between two frames: kSeen.
    bool drawnFresh(const Slot& s) const { return s.shown && m_tick <= s.drawn_at + (m_authority ? 2 * kBatch + 1 : kSeen); }
    static void poseOf(const OrderVector& r, float p[7])
    {
        p[0] = r.x.ToFloat(); p[1] = r.y.ToFloat(); p[2] = r.z.ToFloat();
        p[3] = r.qw.ToFloat(); p[4] = r.qx.ToFloat(); p[5] = r.qy.ToFloat(); p[6] = r.qz.ToFloat();
    }
    // a to b by f: the position along the line, the facing the short way round.
    static void blendPose(const float a[7], const float b[7], float f, float out[7])
    {
        for (int i = 0; i < 3; ++i) out[i] = a[i] + (b[i] - a[i]) * f;
        const float dot = a[3] * b[3] + a[4] * b[4] + a[5] * b[5] + a[6] * b[6];
        const float sign = dot < 0.0f ? -1.0f : 1.0f;
        float n = 0.0f;
        for (int i = 3; i < 7; ++i) { out[i] = a[i] + (b[i] * sign - a[i]) * f; n += out[i] * out[i]; }
        n = std::sqrt(n);
        if (n > 1e-6f) for (int i = 3; i < 7; ++i) out[i] /= n;
        else for (int i = 3; i < 7; ++i) out[i] = b[i];
    }
    void showPose(ETCS::RID rid, const float p[7])
    {
        KartBody* b = body(rid);
        if (!b) return;
        b->shown = true;
        sayPose(rid, p[0], p[1], p[2], p[4], p[5], p[6], p[3]);
    }
    // Drawn from its rows again.
    void showRows(ETCS::RID rid) { if (KartBody* b = body(rid)) b->shown = b->said = false; }
    static void sayPose(ETCS::RID node, float x, float y, float z, float qx, float qy, float qz, float qw)
    {
        verb(node, "Pose", fmt5(x) + ", " + fmt5(y) + ", " + fmt5(z) + ", " + fmt5(qx) + ", " + fmt5(qy) + ", " + fmt5(qz) + ", " + fmt5(qw));
    }
    // Every node whose body has moved since it was last told, but those drawn between ticks.
    void sayPosesLocked()
    {
        for (KartBody& b : m_bodies.All())
        {
            if (b.said || b.shown) continue;
            b.said = true;
            sayPose(b.rid, b.x.ToFloat(), b.y.ToFloat(), b.z.ToFloat(), b.qx.ToFloat(), b.qy.ToFloat(), b.qz.ToFloat(), b.qw.ToFloat());
        }
    }
    // At the end of a tick, under the world's lock: each kart's pose, and each
    // traced node's, kept.
    void seenLocked()
    {
        for (Slot& s : m_slots)
        {
            if (!alive(s)) continue;
            KartBody* k = body(s.body);
            if (!k) continue;
            Seen& e = s.seen[m_tick % kSeen];
            e.tick = m_tick;
            poseOf(*k, e.body);
            for (int t = 0; t < 4; ++t)
                if (KartBody* w = body(s.wheels[t])) poseOf(*w, e.wheel[t]);
            e.hx = s.hx.ToFloat(); e.hz = s.hz.ToFloat();
        }
        for (Traced& t : m_traced)
            if (KartBody* c = body(t.node))
            {
                const size_t k = m_tick % kSeen;
                t.tick[k] = m_tick;
                poseOf(*c, t.pose[k]);
            }
    }
    void traceNode(ETCS::RID r) { Traced t; t.node = r; m_traced.push_back(t); }
    void showLocked(double dt_ms)
    {
        const double tick_ms = 1000.0 / kHz;
        double at;
        if (m_authority) at = static_cast<double>(m_tick) - 1.0 + owedLocked() / tick_ms;
        else
        {
            const double last = static_cast<double>(m_tick);
            if (m_show < 0.0 || m_show > last + 0.5 || last - m_show > kSeen - 3)   // a start, a restart, a stall
            {
                m_show = last - kBatch - 1.0;
                m_slack = kBatch + 1.0;
            }
            // The least lead lately: any lead less is taken at once, and it
            // creeps back up (kSlackRise) so a calmer wire is drawn nearer.
            m_slack = std::min(m_slack + dt_ms * kSlackRise, last - m_show);
            const double rate = 1.0 + std::max(-0.1, std::min(0.1, (m_slack - kSlackWant) * 0.05));
            m_show = std::min(last, m_show + dt_ms / tick_ms * rate);
            at = m_show;
        }
        if (at < 0.0) at = 0.0;
        const uint64_t a = static_cast<uint64_t>(at);
        const float f = static_cast<float>(at - static_cast<double>(a));
        for (Slot& s : m_slots)
        {
            const Seen* ea = a > 0 && s.seen[a % kSeen].tick == a ? &s.seen[a % kSeen] : nullptr;
            const Seen* eb = s.seen[(a + 1) % kSeen].tick == a + 1 ? &s.seen[(a + 1) % kSeen] : nullptr;
            if (!alive(s) || (!ea && !eb))
            {
                if (s.shown) { showRows(s.body); for (ETCS::RID w : s.wheels) showRows(w); s.shown = false; }
                continue;
            }
            if (ea && eb)
            {
                const float dx = eb->body[0] - ea->body[0], dy = eb->body[1] - ea->body[1], dz = eb->body[2] - ea->body[2];
                if (dx * dx + dy * dy + dz * dz > 16.0f) ea = nullptr;   // a jump, not motion
            }
            const Seen& b = eb ? *eb : *ea;
            const Seen& o = ea ? *ea : b;
            const float g = ea && eb ? f : 1.0f;
            float body[7];
            blendPose(o.body, b.body, g, body);
            showPose(s.body, body);
            for (int t = 0; t < 4; ++t)
            {
                float wheel[7];
                blendPose(o.wheel[t], b.wheel[t], g, wheel);
                showPose(s.wheels[t], wheel);
            }
            s.shown = true;
            s.drawn_at = m_tick;
            s.drawn[0] = body[0]; s.drawn[1] = body[1]; s.drawn[2] = body[2];
            float hx = o.hx + (b.hx - o.hx) * g, hz = o.hz + (b.hz - o.hz) * g;
            const float hl = std::sqrt(hx * hx + hz * hz);
            if (hl > 1e-5f) { hx /= hl; hz /= hl; } else { hx = b.hx; hz = b.hz; }
            s.drawn_hx = hx; s.drawn_hz = hz;
        }
        for (Slot& s : m_slots) shadowLocked(s);
        for (Traced& t : m_traced)
        {
            const float* pa = a > 0 && t.tick[a % kSeen] == a ? t.pose[a % kSeen] : nullptr;
            const float* pb = t.tick[(a + 1) % kSeen] == a + 1 ? t.pose[(a + 1) % kSeen] : nullptr;
            if (!pa && !pb)
            {
                if (t.shown) { showRows(t.node); t.shown = false; }
                continue;
            }
            if (pa && pb)
            {
                const float dx = pb[0] - pa[0], dy = pb[1] - pa[1], dz = pb[2] - pa[2];
                if (dx * dx + dy * dy + dz * dz > 16.0f) pa = nullptr;   // put somewhere new, not moved there
            }
            const float* b = pb ? pb : pa;
            float p[7];
            blendPose(pa ? pa : b, b, pa && pb ? f : 1.0f, p);
            showPose(t.node, p);
            t.shown = true;
        }
        arrowsLocked(Fixed::From(std::fmod(at, static_cast<double>(padBeat())) / padBeat()), true);
    }
    /*
     * A KART'S SHADOW: its body and each of its wheels as it meets the world
     * with them (KartHull), and nothing between, dark on the ground straight
     * below where the kart is drawn and laid to its slope, so a kart in the air
     * is seen to be in the air. Drawn, not state.
     */
    static constexpr const char* kShadowColour = "0.12, 0.12, 0.14, 1.0";
    static float shadowLift() { return 0.03f; }   // over the oil and the marks, under a pad's arrows
    static Fixed shadowTurn() { return F(1, 8); } // it is filled again when the front wheels have turned this far
    // The outline of a part in plan, `inset` in from it, each point with its
    // way out: a quarter circle of `turn` steps at each corner, 4 (turn + 1) in all.
    template <typename Put>
    static void outlineOf(const KartHull::Part& p, float inset, int turn, Put put)
    {
        const float round = std::max(0.0f, p.round.ToFloat() - inset), a = p.across.ToFloat() + p.round.ToFloat() - inset - round, l = p.along.ToFloat() + p.round.ToFloat() - inset - round;
        const float s = p.s.ToFloat(), c = p.c.ToFloat();
        for (int k = 0; k < 4; ++k)
            for (int n = 0; n <= turn; ++n)
            {
                const float t = 0.5f * kPi * (static_cast<float>(k) + static_cast<float>(n) / static_cast<float>(turn)), u = std::sin(t), v = std::cos(t);
                const float x = (k < 2 ? a : -a) + u * round, z = (k == 0 || k == 3 ? l : -l) + v * round;
                put(p.x.ToFloat() + x * c + z * s, p.z.ToFloat() - x * s + z * c, u * c + v * s, v * c - u * s);
            }
    }
    void shadeLocked(size_t i)
    {
        Slot& s = m_slots[i];
        if (!s.shadow_mesh) return;
        const KartHull h = turnedHull(vehicleOf(s), s.wheel);
        s.shadow_wheel = s.wheel;
        verb(s.shadow_mesh, "Clear", "");
        int at = 0;
        for (int k = 0; k < h.count; ++k)
        {
            const KartHull::Part& p = h.parts[k];
            if (p.inner) continue;
            const int turn = p.round > F(1, 5) ? 6 : 2, n = 4 * (turn + 1);
            outlineOf(p, 0.0f, turn, [&](float x, float z, float, float) { verb(s.shadow_mesh, "AddVertex", fmt3(x) + ", 0, " + fmt3(z) + ", 0, 1, 0"); });
            for (int t = 1; t + 1 < n; ++t) verb(s.shadow_mesh, "AddTriangle", std::to_string(at) + ", " + std::to_string(at + t) + ", " + std::to_string(at + t + 1));
            at += n;
        }
        verb(s.shadow, "SetColor", kShadowColour);
    }
    /*
     * A ROUND BOX AS IT IS HIT ON: its corners round from above as its hull's
     * are, and its edges round over and under as the ball that fills it. In the
     * unit box, as every shape is.
     */
    void roundMeshLocked(ETCS::RID mesh, const Made& as)
    {
        const Fixed two = F(2), &half = as[1];
        const KartHull::Part p = KartHull::Box(Fixed::Zero(), Fixed::Zero(), as[0] * two, as[2] * two, -half, half, as[3]);
        const float w = 2.0f * as[0].ToFloat(), h = 2.0f * half.ToFloat(), d = 2.0f * as[2].ToFloat(), ball = std::min(p.round.ToFloat(), 0.5f * h);
        const int turn = p.round > F(1, 5) ? 8 : 2, n = 4 * (turn + 1), arc = p.round > F(1, 5) ? 5 : 1, rings = 2 * (arc + 1);
        verb(mesh, "Clear", "");
        auto tri = [&](int a, int b, int e) { verb(mesh, "AddTriangle", std::to_string(a) + ", " + std::to_string(b) + ", " + std::to_string(e)); };
        for (int k = 0; k < rings; ++k)   // from its underside up: a quarter circle, its upright side, another
        {
            const bool top = k > arc;
            const float t = 0.5f * kPi * static_cast<float>(top ? k - arc - 1 : k - arc) / static_cast<float>(arc), up = std::sin(t), out = std::cos(t);
            const float y = (top ? 0.5f * h - ball : ball - 0.5f * h) + ball * up;
            outlineOf(p, ball * (1.0f - out), turn, [&](float x, float z, float nx, float nz) {
                verb(mesh, "AddVertex", fmt5(x / w) + ", " + fmt5(y / h) + ", " + fmt5(z / d) + ", " + fmt5(nx * out) + ", " + fmt5(up) + ", " + fmt5(nz * out));
            });
        }
        for (int k = 0; k + 1 < rings; ++k)
            for (int i = 0; i < n; ++i)
            {
                const int a = k * n + i, b = k * n + (i + 1) % n;
                tri(a, b, b + n); tri(a, b + n, a + n);
            }
        const int over = (rings - 1) * n;
        for (int i = 1; i + 1 < n; ++i) { tri(over, over + i, over + i + 1); tri(0, i + 1, i); }
    }
    void shadowLocked(Slot& s)
    {
        if (!s.shadow) return;
        if (s.shown && (s.wheel - s.shadow_wheel).Abs() > shadowTurn()) shadeLocked(static_cast<size_t>(&s - m_slots.data()));
        // None out past the walls: the rim is no ground of the map's.
        const Fixed x = Fixed::From(s.drawn[0]), z = Fixed::From(s.drawn[2]);
        const bool on = s.shown && x.Abs() < KartArena::Half() && z.Abs() < KartArena::Half();
        if (on)
        {
            Fixed gx, gz;
            const Fixed feet = Fixed::From(s.drawn[1]) - vehicleOf(s).ride, y = KartArena::Height(m_live, x, z, feet, climb(), &gx, &gz);
            OrderVector r;
            r.PlaceAt(x, y + Fixed::From(shadowLift()), z);
            turnTo(r, Fixed::From(s.drawn_hx), Fixed::From(s.drawn_hz), gx, gz);
            float p[7];
            poseOf(r, p);
            showPose(s.shadow, p);
        }
        if (on != s.shadow_shown) { verb(s.shadow, "SetVisible", on ? "1" : "0"); s.shadow_shown = on; }
    }
    // `v` eased for `dt_ms` after a goal that went from `from` to `to` in that
    // time, at one speed. Eased toward `to` alone, a long frame leaves less of a
    // lag than two short ones, and the kart rocks in the picture as frames vary.
    static float easedTo(float v, float from, float to, double dt_ms)
    {
        if (dt_ms <= 0.0) return v;
        const double keep = std::exp(-dt_ms / kSwingMs), lag = (to - from) * kSwingMs / dt_ms;
        return static_cast<float>(to - lag + (v - from + lag) * keep);
    }
    void cameraLocked(double dt_ms)
    {
        lookLocked(dt_ms);
        if (!m_camera) return;
        /*
         * EASED APART. The boom's swing -- its free end and what the eye
         * looks at -- follows the kart over kSwingMs (easedTo). The
         * lift and how much of the boom is clear are asked of the boom as
         * SHOWN (the swung one) and eased each on its own: the clear share
         * in over kEyeInMs but never faster than kClearInPerMs, back out
         * over kEyeOutMs; the lift up over kLiftUpMs, down over kLiftDownMs.
         * Eased as one, as the boom swung past an edge sliding to a stop
         * the ease flipped between fast and slow, and a kerb beside the kart
         * snapped the eye in on to it: the eye jerked. Coming in past
         * something in the eye's own way is not eased (outsideLocked).
         */
        float top[3], end[3], at[3];
        const bool round = aimLocked(top, end, at, m_lift);
        for (int c = 0; c < 3; ++c)
        {
            m_boom[c]     = m_eye_set ? easedTo(m_boom[c], m_boom_to[c], end[c], dt_ms) : end[c];
            m_at_eased[c] = m_eye_set ? easedTo(m_at_eased[c], m_at_to[c], at[c], dt_ms) : at[c];
            m_boom_to[c]  = end[c];
            m_at_to[c]    = at[c];
        }
        // The lift swings the boom as SHOWN, so it takes at once, not after the swing's ease.
        const float lift = round ? liftLocked(top, m_boom) : 0.0f;
        m_lift = m_eye_set ? m_lift + (lift - m_lift) * static_cast<float>(1.0 - std::exp(-dt_ms / (lift > m_lift || lift < 0.0f ? kLiftUpMs : kLiftDownMs))) : lift;
        // How much is clear is asked of the boom as it is going to be: lifting,
        // the share is not cut short for the few frames the lift takes.
        float up[3], going[3];
        liftedEnd(top, m_boom, round ? m_lift : 0.0f, up);
        liftedEnd(top, m_boom, round ? (lift < 0.0f ? lift : std::max(lift, m_lift)) : 0.0f, going);
        const float want = round ? clearLocked(top, going) : 1.0f;
        const double ease = want < m_clear ? kEyeInMs : kEyeOutMs;
        if (!m_eye_set) m_clear = want;
        else
        {
            const float step = (want - m_clear) * static_cast<float>(1.0 - std::exp(-dt_ms / ease));
            m_clear += std::max(step, -kClearInPerMs * static_cast<float>(dt_ms));
        }
        // Eased or not, the eye is never in anything: it comes in to this side of it at once.
        if (round) m_clear = outsideLocked(top, up, m_clear);
        float moved = 0.0f;
        for (int c = 0; c < 3; ++c)
        {
            const float eye = round ? top[c] + (up[c] - top[c]) * m_clear : m_boom[c];
            moved += std::fabs(eye - m_eye[c]) + std::fabs(m_at_eased[c] - m_at[c]);
            m_eye[c] = eye; m_at[c] = m_at_eased[c];
        }
        if (m_eye_set && moved < 1e-4f) return;
        m_eye_set = true;
        verb(m_camera, "LookAt", fmt5(m_eye[0]) + ", " + fmt5(m_eye[1]) + ", " + fmt5(m_eye[2]) + ", " + fmt5(m_at[0]) + ", " + fmt5(m_at[1]) + ", " + fmt5(m_at[2]));
    }
    /*
     * THE HP BARS, over every kart in play, turned to face this runtime's eye:
     * a dark back and a fill as long as the health, green to yellow to red.
     * This runtime's alone (its eye is), so placed here on the frame edge and
     * never hashed; nothing meets them (anchored, not solid).
     */
    void barsLocked()
    {
        for (Slot& s : m_slots)
        {
            const bool show = alive(s);
            if (show != s.bar_shown)
            {
                verb(s.bar_back, "SetVisible", show ? "1" : "0");
                verb(s.bar_fill, "SetVisible", show && s.hp > 0 ? "1" : "0");
                s.bar_shown = show;
                s.shown_hp = -1;
            }
            if (!show) continue;
            KartBody* k = body(s.body);
            KartBody* back = body(s.bar_back);
            KartBody* fill = body(s.bar_fill);
            if (!k || !back || !fill) continue;
            if (s.hp != s.shown_hp)
            {
                const float frac = static_cast<float>(s.hp) / kFullHp;
                verb(s.bar_fill, "Create", fmt3(1.7f * frac + 0.001f) + ", 0.2, 0.1");
                const int band = s.hp > 60 ? 2 : s.hp > 30 ? 1 : 0;
                if (band != s.shown_band)
                {
                    verb(s.bar_fill, "SetColor", band == 2 ? "0.25, 0.85, 0.3, 1.0" : band == 1 ? "0.95, 0.8, 0.2, 1.0" : "0.95, 0.2, 0.15, 1.0");
                    s.shown_band = band;
                }
                s.shown_hp = s.hp;
            }
            float px, py, pz;
            if (drawnFresh(s)) { px = s.drawn[0]; py = s.drawn[1]; pz = s.drawn[2]; }   // over where it is drawn
            else
            {
                px = k->x.ToFloat(); py = k->y.ToFloat(); pz = k->z.ToFloat();
            }
            // Square to the line from the eye: about +y, +x goes to (cos, -sin),
            // so the bar's length lies along (fz, -fx), across the line. The
            // fill keeps to the end at -x, the left as the picture shows it.
            float fx = px - m_eye[0], fz = pz - m_eye[2];
            const float fl = std::sqrt(fx * fx + fz * fz);
            if (fl > 1e-4f) { fx /= fl; fz /= fl; } else { fx = 0.0f; fz = 1.0f; }
            const float yaw = std::atan2(fx, fz);
            const float frac = static_cast<float>(s.hp) / kFullHp;
            const float shift = -0.85f * (1.0f - frac);
            const float rx = fz, rz = -fx;
            // A unit over the body's middle: clear of a kart at kartScale(), and the bar kept its size, to be read.
            {
                KartBody& b = *back;
                b.PlaceAt(Fixed::From(px), Fixed::From(py + 1.0f), Fixed::From(pz));
                b.Orient(Fixed::Zero(), Fixed::One(), Fixed::Zero(), Fixed::From(yaw));
                KartBody& f = *fill;
                f.PlaceAt(Fixed::From(px + rx * shift), Fixed::From(py + 1.0f), Fixed::From(pz + rz * shift));
                f.Orient(Fixed::Zero(), Fixed::One(), Fixed::Zero(), Fixed::From(yaw));
            }
            back->said = false; fill->said = false;
        }
    }
    // The card: this runtime's health, weapon, eliminations and the clock --
    // or, in the lobby, what the next round is and who starts it.
    void cardLocked(double dt_ms)
    {
        if (!m_card) return;
        m_card_ms += dt_ms;
        if (m_card_ms < 150.0) return;
        m_card_ms = 0.0;
        std::string t;
        const int i = slotOf(m_me);
        if (m_phase == Lobby)
            t = "LOBBY   next: " + mapName(m_map) + ", " + clock(static_cast<int64_t>(m_round_secs) * kHz)
              + (m_me.empty() ? std::string() : m_authority ? std::string("   yours to start") : "   " + m_owner + " starts it");
        else if (i < 0) t = m_me.empty() ? "kart" : "watching -- the arena is full";
        else
        {
            const Slot& s = m_slots[i];
            if (s.dead_until >= 0)
                t = "out -- back in " + std::to_string((s.dead_until - static_cast<int64_t>(m_tick) + kHz - 1) / kHz);
            else
            {
                char hp[16]; std::snprintf(hp, sizeof hp, "%.1f", s.hp / 10.0);
                t = std::string("HP ") + hp + "   " + (s.weapon ? std::string(KartArms::Name(s.weapon)) + " x" + std::to_string(s.ammo) : std::string("no weapon"))
                  + (s.spare ? std::string(" (then ") + KartArms::Name(s.spare) + " x" + std::to_string(s.spare_ammo) + ")" : std::string());
            }
            t += "   " + std::to_string(s.elims) + (s.elims == 1 ? " elim" : " elims");
            t += m_phase == Playing ? "   " + clock(m_end - static_cast<int64_t>(m_tick)) + " left" : std::string("   round over");
        }
        // The note, unless the lobby's own line already says it.
        if (!m_note.empty() && !(m_phase == Lobby && m_note.compare(0, 11, "next round:") == 0)) t += "   " + m_note;
        if (t == m_card_text) return;
        m_card_text = t;
        verb(m_card, "SetText", t);
    }

    /*
     * THE LOBBY, DRAWN (RenderProvider::Menu). What is on it is said as lines
     * each frame and only the lines that changed are sent: the next round's
     * map and length (the host's to move), your kart's colour and your name
     * (yours), start, a new layout for a map made from a seed, the map from
     * above, and the drivers with their last round. The keys and the pointer
     * both move it; every change it makes is a line.
     */
    std::vector<std::string> menuItemsLocked() const
    {
        std::vector<std::string> items;
        if (m_settings) return { "invert", "marks", "look", "smoke", "close" };
        if (browsingLocked()) return browseItemsLocked();
        if (m_in_garage) return garageItemsLocked();
        if (m_in_drivers) return driversItemsLocked();
        const bool seated = slotOf(m_me) >= 0;
        if (m_authority) { items.push_back("map"); items.push_back("length"); }
        if (seated) { items.push_back("vehicle"); items.push_back("garage"); items.push_back("colour"); items.push_back("name"); items.push_back("lockin"); }
        if (m_authority)
        {
            items.push_back("start");
            if (!m_defs.empty() && m_defs[m_map].generated) items.push_back("reroll");
            items.push_back("drivers");
        }
        items.push_back("settings");
        if (m_authority) items.push_back("listed");
        if (!m_session) items.push_back("find");
        return items;
    }
    bool menuShownLocked() const { return m_menu_rid && (m_settings || (m_phase == Lobby && !m_me.empty() && m_ready)); }

    // The settings' choices, in their order: the marks' road, the look's pace and the smoke's share.
    static constexpr int kMarkChoices[5] = { 0, 20, 40, 80, 160 };
    static constexpr float kLookChoices[3] = { 0.5f, 1.0f, 2.0f };
    static constexpr float kSmokeChoices[5] = { 0.6f, 0.7f, 0.8f, 0.9f, 1.0f };   // with less, no density makes up for it (denserFor)
    bool settingLocked(const std::string& name, const std::string& value)
    {
        if (name == "invert")
        {
            if (value != "0" && value != "1") return false;
            const bool on = value == "1";
            if (on != m_invert) { m_invert = on; sendKeysLocked(); }
            return true;
        }
        if (name == "marks")
        {
            const int v = std::atoi(value.c_str());
            if (v < 0 || v > 400 || (v == 0 && value != "0")) return false;
            m_mark_len = F(v);
            for (size_t i = 0; i < m_slots.size(); ++i) for (int t = 0; t < 4; ++t) trimLocked(i, t);
            return true;
        }
        if (name == "look")
        {
            const float v = static_cast<float>(std::atof(value.c_str()));
            if (!(v >= 0.1f && v <= 5.0f)) return false;
            m_look_speed = v;
            return true;
        }
        if (name == "smoke")
        {
            const float v = static_cast<float>(std::atof(value.c_str()));
            if (!(v >= kSmokeChoices[0] - 1e-3f && v <= 1.0f)) return false;
            m_smoke_share = v;
            // What is up is dressed again on its next tick (puffsLocked).
            for (Burst& b : m_bursts) for (Puff& p : b.puffs) if (p.shown == 1) p.said = -1;
            return true;
        }
        return false;
    }
    // A step of a setting through its choices, -1 or +1.
    void settingStepLocked(const std::string& id, int dir)
    {
        if (id == "invert") { settingLocked("invert", m_invert ? "0" : "1"); return; }
        if (id == "marks")
        {
            int at = 0;
            for (int k = 0; k < 5; ++k) if (F(kMarkChoices[k]) <= m_mark_len) at = k;
            settingLocked("marks", std::to_string(kMarkChoices[(at + dir + 5) % 5]));
            return;
        }
        if (id == "look")
        {
            int at = 0;
            for (int k = 0; k < 3; ++k) if (kLookChoices[k] <= m_look_speed + 1e-3f) at = k;
            m_look_speed = kLookChoices[(at + dir + 3) % 3];
            return;
        }
        if (id == "smoke")
        {
            int at = 0;
            for (int k = 0; k < 5; ++k) if (kSmokeChoices[k] <= m_smoke_share + 1e-3f) at = k;
            settingLocked("smoke", fmt3(kSmokeChoices[(at + dir + 5) % 5]));
        }
    }
    // A key with the settings open: true when it was theirs (all but O, which shuts them, above).
    bool settingsKeyLocked(uint16_t key)
    {
        const std::vector<std::string> items = menuItemsLocked();
        const int n = static_cast<int>(items.size());
        const bool up = key == 265 || key == 'W', down = key == 264 || key == 'S';
        const bool left = key == 263 || key == 'A', right = key == 262 || key == 'D';
        const bool enter = key == 257 || key == 335 || key == ' ';
        m_set_focus = ((m_set_focus % n) + n) % n;
        if (key == 256) { m_settings = false; return true; }
        if (up)   { m_set_focus = (m_set_focus + n - 1) % n; return true; }
        if (down) { m_set_focus = (m_set_focus + 1) % n; return true; }
        if (!left && !right && !enter) return false;
        const std::string& at = items[static_cast<size_t>(m_set_focus)];
        if (at == "close") { if (enter) m_settings = false; return true; }
        settingStepLocked(at, left ? -1 : 1);
        return true;
    }

    // ── the public lobbies' page ────────────────────────────────────────

    bool browsingLocked() const { return m_browsing && !m_session && m_phase == Lobby; }
    void browseLocked(bool on)
    {
        if (on && (m_session || m_phase != Lobby)) return;
        m_browsing = on; m_menu = 0; m_editing = false;
        if (!on) return;
        m_search.clear(); m_found_page = 0;
        m_fetch = true; m_asked = false;
        ETCS::Cross();
    }
    // The list after the search: the names that hold what was typed, in any case.
    std::vector<Hosted> foundLocked() const
    {
        std::vector<Hosted> found;
        for (const Hosted& o : m_open)
        {
            std::string low = o.name;
            for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (low.find(m_search) != std::string::npos) found.push_back(o);
        }
        return found;
    }
    // The rows on the page now.
    std::vector<Hosted> pageLocked(size_t* all = nullptr) const
    {
        const std::vector<Hosted> found = foundLocked();
        if (all) *all = found.size();
        const size_t pages = found.empty() ? 1 : (found.size() + kRows - 1) / kRows;
        const size_t from = (m_found_page % pages) * kRows;
        return std::vector<Hosted>(found.begin() + static_cast<long>(std::min(from, found.size())),
                                 found.begin() + static_cast<long>(std::min(from + kRows, found.size())));
    }
    std::vector<std::string> browseItemsLocked() const
    {
        std::vector<std::string> items;
        size_t all = 0;
        const size_t rows = pageLocked(&all).size();
        for (size_t i = 0; i < rows; ++i) items.push_back("open" + std::to_string(i));
        if (all > kRows) items.push_back("more");
        items.push_back("again");
        items.push_back("back");
        return items;
    }
    void browseLinesLocked(std::vector<std::string>& L)
    {
        size_t all = 0;
        const std::vector<Hosted> rows = pageLocked(&all);
        L.push_back("title|PUBLIC LOBBIES");
        L.push_back("sub|" + (!m_browse_said.empty() ? m_browse_said
                              : !m_asked ? std::string("asking the hall...")
                              : m_open.empty() ? std::string("none open -- go back and host one")
                              : all == 0 ? std::string("no name like that")
                              : std::to_string(all) + (m_search.empty() ? " open" : " found")));
        L.push_back("field|search|search|" + m_search + "|1|1");
        for (size_t i = 0; i < rows.size(); ++i)
        {
            const Hosted& o = rows[i];
            const bool full = o.places > 0 && o.players >= o.places;
            std::string name;
            for (char c : o.name) name += c == '|' ? '?' : c;
            L.push_back("button|open" + std::to_string(i) + "|" + name
                        + (o.places > 0 ? "   " + std::to_string(o.players) + " of " + std::to_string(o.places) : std::string())
                        + (full ? "   full" : "   join") + "|" + (full ? "0" : "1") + "|0");
        }
        if (all > kRows) L.push_back("button|more|more (" + std::to_string(all - rows.size()) + " not shown)|1|0");
        L.push_back("button|again|refresh|1|0");
        L.push_back("button|back|back|1|0");
        L.push_back("hint|type to search  Enter joins  Esc back");
    }
    void browseActLocked(const std::string& id)
    {
        if (id == "back") { browseLocked(false); return; }
        if (id == "more") { ++m_found_page; m_menu = 0; return; }
        if (id == "again") { m_fetch = true; m_asked = false; m_browse_said.clear(); ETCS::Cross(); return; }
        if (id.compare(0, 4, "open") != 0) return;
        const std::vector<Hosted> rows = pageLocked();
        const size_t i = static_cast<size_t>(std::atoi(id.c_str() + 4));
        if (i >= rows.size() || (rows[i].places > 0 && rows[i].players >= rows[i].places)) return;
        m_pick = rows[i].name;
        browseLocked(false);
        noteLocked("joining " + m_pick + "...");
        ETCS::Cross();
    }
    // Every key on the page is the page's: letters search, arrows choose.
    void browseKeyLocked(uint16_t key)
    {
        if (key == 256) { browseLocked(false); return; }
        char c = 0;
        if (key >= 'A' && key <= 'Z') c = static_cast<char>(key - 'A' + 'a');
        else if ((key >= '0' && key <= '9') || key == '-') c = static_cast<char>(key);
        if (c || key == 259)
        {
            if (c && m_search.size() < kNameMax) m_search += c;
            else if (!c && !m_search.empty()) m_search.pop_back();
            m_menu = 0; m_found_page = 0;
            return;
        }
        const std::vector<std::string> items = browseItemsLocked();
        const int n = static_cast<int>(items.size());
        m_menu = ((m_menu % n) + n) % n;
        if (key == 265) m_menu = (m_menu + n - 1) % n;
        else if (key == 264) m_menu = (m_menu + 1) % n;
        else if (key == 257 || key == 335) browseActLocked(items[static_cast<size_t>(m_menu)]);
    }

    // A key in the lobby: true when it was the menu's.
    bool menuKeyLocked(uint16_t key)
    {
        if (browsingLocked()) { browseKeyLocked(key); return true; }
        if (m_editing)
        {
            if (key == 257 || key == 335) { m_editing = false; if (validName(m_edit)) restyleLocked(-2, m_edit); return true; }
            if (key == 256) { m_editing = false; return true; }
            if (key == 259) { if (!m_edit.empty()) m_edit.pop_back(); return true; }
            char c = 0;
            if (key >= 'A' && key <= 'Z') c = static_cast<char>(key - 'A' + 'a');
            else if ((key >= '0' && key <= '9') || key == '-') c = static_cast<char>(key);
            if (c && m_edit.size() < kNameMax) m_edit += c;
            return true;   // typing drives nothing
        }
        if ((m_in_garage || m_in_drivers) && key == 256) { m_in_garage = m_in_drivers = false; m_menu = 0; return true; }
        const std::vector<std::string> items = menuItemsLocked();
        if (items.empty()) return false;
        const bool up = key == 265 || key == 'W', down = key == 264 || key == 'S';
        const bool left = key == 263 || key == 'A', right = key == 262 || key == 'D';
        const bool enter = key == 257 || key == 335;
        const int n = static_cast<int>(items.size());
        m_menu = ((m_menu % n) + n) % n;
        if (up)   { m_menu = (m_menu + n - 1) % n; return true; }
        if (down) { m_menu = (m_menu + 1) % n; return true; }
        if (!left && !right && !enter) return false;
        const std::string& at = items[static_cast<size_t>(m_menu)];
        if (at == "start" || at == "reroll" || at == "name" || at == "settings" || at == "garage" || at == "g_new" || at == "g_shape" || at == "g_use" || at == "g_back"
            || at == "drivers" || at == "d_accept" || at == "d_reject" || at == "d_back" || at == "lockin")
        { if (enter) menuActLocked(at, "press", 0); return true; }
        if (at == "find") { if (enter) menuActLocked(at, "press", 0); return true; }
        if (at == "colour") { menuActLocked(at, left ? "prev" : "next", 0); return true; }
        // Enter on a map made from a seed: the same map, a new seed.
        if (at == "map" && enter && m_defs[m_map].generated) { menuActLocked("reroll", "press", 0); return true; }
        menuActLocked(at, left ? "prev" : "next", 0);
        return true;
    }
    // A press at (x, y) of the window: what the menu says it is on.
    void menuPressLocked(int x, int y)
    {
        ETCS::Buffer a("Menu.Point"), d((std::to_string(x) + " " + std::to_string(y)).c_str());
        try { if (ETCS::Entity* e = ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), m_menu_rid)) e->call(a, d); }
        catch (...) { return; }
        std::istringstream in(d.toString());
        std::string id, part;
        int n = 0;
        in >> id >> part >> n;
        if (m_editing && id != "name") { m_editing = false; if (validName(m_edit)) restyleLocked(-2, m_edit); }
        if (id.empty() || id == "-" || id == "+") return;   // off the panel, or on nothing of it
        const std::vector<std::string> items = menuItemsLocked();
        for (size_t k = 0; k < items.size(); ++k) if (items[k] == id) (m_settings ? m_set_focus : m_menu) = static_cast<int>(k);
        if (m_settings) { if (id == "close") m_settings = false; else settingStepLocked(id, part == "prev" ? -1 : 1); return; }
        menuActLocked(id, part, n);
    }
    void menuActLocked(const std::string& id, const std::string& part, int n)
    {
        const int dir = part == "prev" ? -1 : 1;
        if (browsingLocked()) { browseActLocked(id); return; }
        if (id == "find") { browseLocked(true); return; }
        if (id == "listed") { if (m_authority) { m_listed = !m_listed; ETCS::Cross(); } return; }
        if (id == "garage")
        {
            const int i = slotOf(m_me);
            if (i < 0) return;
            m_in_garage = true; m_menu = 0;
            if (m_draft < 0 && !m_drafts.empty()) m_draft = 0;
            return;
        }
        if (m_in_garage) { garageActLocked(id, dir); return; }
        if (id == "drivers") { if (m_authority) { m_in_drivers = true; m_menu = 0; } return; }
        if (id == "lockin")
        {
            const int i = slotOf(m_me);
            if (i >= 0) proposeLocked(std::string("in ") + (m_in[static_cast<size_t>(i)] ? "0" : "1"));
            return;
        }
        if (m_in_drivers) { driversActLocked(id, dir); return; }
        if (id == "colour")
        {
            const int i = slotOf(m_me);
            if (i < 0) return;
            int c = m_slots[static_cast<size_t>(i)].colour;
            if (c < 0) c = i % kMaxKarts;
            c = part == "swatch" ? n : ((c + dir) % kPaletteN + kPaletteN) % kPaletteN;
            restyleLocked(c, std::string());
            return;
        }
        if (id == "name") { const int i = slotOf(m_me); if (i >= 0) { m_editing = true; m_edit = nameOfLocked(static_cast<size_t>(i)); } return; }
        if (id == "vehicle")
        {
            const int i = slotOf(m_me);
            if (i < 0) return;
            // The kart, the arena's, then the seat's build if it has one.
            const Vehicle& own = m_builds[static_cast<size_t>(i)];
            const int count = static_cast<int>(m_vehicles.size()) + 1 + (own.name.empty() ? 0 : 1);
            const int ride = m_slots[static_cast<size_t>(i)].ride;
            const int now = ride == kOwnRide ? count - 1 : ride;
            const int v = ((now + dir) % count + count) % count;
            proposeLocked("ride " + (v == 0 ? kart().name : v <= static_cast<int>(m_vehicles.size()) ? m_vehicles[static_cast<size_t>(v - 1)].name : own.name));
            return;
        }
        if (id == "settings") { m_settings = true; m_set_focus = 0; m_editing = false; return; }
        if (!m_authority) return;
        if (id == "start") { roundLocked(); return; }
        if (id == "reroll") { if (m_defs[m_map].generated) configLocked(m_map, m_round_secs, true); return; }
        if (id == "map")
        {
            const int count = static_cast<int>(m_defs.size());
            configLocked(((m_map + dir) % count + count) % count, m_round_secs, true);
            return;
        }
        if (id == "length")
        {
            static const uint32_t lengths[] = { 60, 120, 180, 300 };
            int at = 0;
            for (int l = 0; l < 4; ++l) if (lengths[l] <= m_round_secs) at = l;
            at = (at + dir + 4) % 4;
            configLocked(m_map, lengths[at], false);
        }
    }
    // This runtime's `look`: -2 keeps the colour it has, an empty name the name.
    void restyleLocked(int colour, const std::string& name)
    {
        if (slotOf(m_me) < 0) return;
        proposeLocked("look " + (colour == -2 ? std::string("=") : std::to_string(colour)) + " " + (name.empty() ? std::string("=") : name));
    }

    /*
     * THE GARAGE, the lobby's second page, and this runtime's alone: its
     * drafts -- a new one from the vehicle ridden, its numbers a row each
     * (GarageRow) -- kept here and in no input. "Use it" sends the draft
     * whole, as a `build`; the host takes
     * it, or sends the seat back to the kart (`reject`), or keeps it to the
     * arena's vehicles (`lock`).
     */
    Vehicle* draftLocked() { return m_draft >= 0 && m_draft < static_cast<int>(m_drafts.size()) ? &m_drafts[static_cast<size_t>(m_draft)] : nullptr; }
    const Vehicle* draftLocked() const { return m_draft >= 0 && m_draft < static_cast<int>(m_drafts.size()) ? &m_drafts[static_cast<size_t>(m_draft)] : nullptr; }
    bool lockedLocked() const { const int i = slotOf(m_me); return i >= 0 && m_locked[static_cast<size_t>(i)]; }
    std::vector<std::string> garageItemsLocked() const
    {
        std::vector<std::string> items;
        if (!m_drafts.empty()) items.push_back("g_pick");
        items.push_back("g_new");
        if (draftLocked())
        {
            for (size_t k = 0; k < m_tune_rows.size(); ++k) items.push_back("g_r" + std::to_string(k));
            items.push_back("g_use");
        }
        items.push_back("g_back");
        return items;
    }
    void garageLinesLocked(std::vector<std::string>& L)
    {
        const int me = slotOf(m_me);
        const Vehicle* v = draftLocked();
        L.push_back("title|GARAGE");
        if (lockedLocked()) L.push_back("sub|the host keeps you to the arena's vehicles");
        else if (m_rejected) L.push_back("sub|the host sent you back to the kart");
        else if (v)
        {
            const Fixed mass = v->mass.IsPositive() ? v->mass : v->volume.IsPositive() && m_kart_volume.IsPositive() ? v->volume / m_kart_volume : Fixed::One();
            L.push_back("sub|" + v->name + ": weighs " + fmt3(mass.ToFloat()) + " karts, " + std::to_string(v->parts.size()) + " parts");
        }
        else L.push_back("sub|yours alone until you use it");
        if (!m_drafts.empty()) L.push_back("choice|g_pick|draft|" + (v ? v->name : std::string("-")) + "|1");
        if (me >= 0) L.push_back("button|g_new|new, from the " + vehicleOf(m_slots[static_cast<size_t>(me)]).name + "|1|" + (m_drafts.empty() ? "1" : "0"));
        if (v)
        {
            for (size_t k = 0; k < m_tune_rows.size(); ++k)
            {
                const TuneRow& r = m_tune_rows[k];
                const std::vector<Fixed> n = tuneValuesOf(*v, r.what);
                L.push_back("choice|g_r" + std::to_string(k) + "|" + r.label + "|" + decimalText(n[r.index]) + "|1");
            }
            L.push_back(std::string("button|g_use|use it|") + (lockedLocked() ? "0" : "1") + "|1");
        }
        L.push_back("button|g_back|back to the lobby|1|0");
        L.push_back("hint|arrows change it  Esc back to the lobby");
    }
    void garageActLocked(const std::string& id, int dir)
    {
        const int me = slotOf(m_me);
        if (me < 0) return;
        if (id == "g_back") { m_in_garage = false; m_menu = 0; return; }
        if (id == "g_pick")
        {
            const int n = static_cast<int>(m_drafts.size());
            if (n) m_draft = m_draft < 0 ? 0 : ((m_draft + dir) % n + n) % n;
            return;
        }
        if (id == "g_new")
        {
            // The vehicle ridden as it is, under a name of its own: its root's
            // (the arena vehicle it was made from) and a number no draft has.
            Vehicle v = vehicleOf(m_slots[static_cast<size_t>(me)]);
            const std::string root = v.from.empty() ? v.name : v.from;
            v.from = root;
            v.name.clear();
            for (int k = 1; k < 1000 && v.name.empty(); ++k)
            {
                const std::string name = root + "-" + std::to_string(k);
                if (!namedLocked(name, nullptr)) v.name = name;
            }
            if (v.name.empty()) return;
            m_drafts.push_back(v);
            m_draft = static_cast<int>(m_drafts.size()) - 1;
            return;
        }
        Vehicle* v = draftLocked();
        if (!v) return;
        if (id == "g_use") { if (!lockedLocked()) sayBuildLocked(buildText(*v)); return; }
        if (id.compare(0, 3, "g_r") != 0) return;
        const size_t k = static_cast<size_t>(std::atoi(id.c_str() + 3));
        if (k >= m_tune_rows.size()) return;
        const TuneRow& r = m_tune_rows[k];
        std::vector<Fixed> n = tuneValuesOf(*v, r.what);
        n[r.index] = Fixed::Min(r.most, Fixed::Max(r.least, dir < 0 ? n[r.index] - r.step : n[r.index] + r.step));
        std::string line = r.what;
        for (Fixed f : n) line += " " + decimalText(f);
        if (tuneLocked(*v, line)) measureLocked(*v);
    }
    // A vehicle by name: the kart or an arena vehicle, a seat's build (its
    // driver said), or one of this runtime's drafts.
    const Vehicle* namedLocked(const std::string& name, std::string* driver) const
    {
        const int at = vehicleNamedLocked(name);
        if (at == 0) return &kart();
        if (at > 0) return &m_vehicles[static_cast<size_t>(at - 1)];
        for (size_t i = 0; i < m_builds.size(); ++i)
            if (!m_builds[i].name.empty() && m_builds[i].name == name) { if (driver) *driver = m_slots[i].driver; return &m_builds[i]; }
        for (const Vehicle& d : m_drafts) if (d.name == name) return &d;
        return nullptr;
    }

    /*
     * A BUILD AS TEXT, as a `build` input says it:
     * "<name>;<base>;<what values>;...;parts <n> <parts>" -- the arena
     * vehicle it is made from, then every `tune` (`tyre` only once tuned),
     * then its parts (Fixed raws), if it has any.
     */
    // An input holds one Buffer, so a build longer than that is said a piece at a
    // time: `more` keeps what comes before the `build` that takes it all.
    void sayBuildLocked(const std::string& text)
    {
        size_t at = 0;
        for (; text.size() - at > kPiece; at += kPiece) proposeLocked("more " + text.substr(at, kPiece));
        proposeLocked("build " + text.substr(at));
    }
    std::string buildText(const Vehicle& v) const
    {
        std::string out = v.name + ";" + (v.from.empty() ? kart().name : v.from);
        for (const std::string& what : tuneWhats())
        {
            if (what == "tyre" && v.tyre.empty()) continue;   // the pool's tyre, as made
            out += ";" + what;
            for (Fixed f : tuneValuesOf(v, what)) out += " " + decimalText(f);
        }
        if (!v.parts.empty()) out += ";parts " + partsText(v);
        return out;
    }
    // ...and back: a vehicle from its text, every piece checked -- a name no
    // arena vehicle has, a base that is one, each tune, each part.
    bool buildFromTextLocked(const std::string& text, Vehicle& out)
    {
        std::vector<std::string> seg;
        std::string cur;
        for (char c : text) { if (c == ';') { seg.push_back(cur); cur.clear(); } else cur += c; }
        seg.push_back(cur);
        for (std::string& t : seg) { while (!t.empty() && t.front() == ' ') t.erase(0, 1); while (!t.empty() && t.back() == ' ') t.pop_back(); }
        if (seg.size() < 2 || !validName(seg[0]) || vehicleNamedLocked(seg[0]) >= 0) return false;
        const int base = vehicleNamedLocked(seg[1]);
        if (base < 0) return false;
        Vehicle v = base == 0 ? kart() : m_vehicles[static_cast<size_t>(base - 1)];
        v.name = seg[0]; v.from = seg[1];
        for (size_t k = 2; k < seg.size(); ++k)
        {
            if (seg[k].compare(0, 6, "parts ") == 0)
            {
                std::istringstream in(seg[k].substr(6));
                if (!partsFromLocked(in, v.parts)) return false;
            }
            else if (!tuneLocked(v, seg[k])) return false;
        }
        if (v.parts.empty()) v.mass = Fixed::Zero();
        out = std::move(v);
        return true;
    }
    // "<n> <shape> <material> <14 raws>..." -- at most kMaxParts, each checked.
    bool partsFromLocked(std::istream& in, std::vector<VPart>& out) const
    {
        size_t n = 0;
        if (!(in >> n) || n > kMaxParts) return false;
        std::vector<VPart> parts(n);
        for (VPart& pt : parts)
        {
            Fixed f[14];
            in >> pt.shape >> pt.material;
            for (Fixed& x : f) { int64_t raw; if (!(in >> raw)) return false; x = Fixed::FromRaw(raw); }
            if (!partFromLocked(pt, f)) return false;
        }
        out = std::move(parts);
        return true;
    }
    // A `tune` <what>'s numbers as a vehicle has them, in the line's order.
    static std::vector<Fixed> tuneValuesOf(const Vehicle& v, const std::string& what)
    {
        if (what == "top") return { v.top };
        if (what == "boost") return { v.boost_top, v.boost_push };
        if (what == "push") return { v.start, v.launch, v.pull };
        if (what == "brake") return { v.brake };
        if (what == "reverse") return { v.rev_acc, v.rev_top };
        if (what == "coast") return { v.coast };
        if (what == "steer") return { v.lock, v.jump, v.ease, v.back };
        if (what == "wheelbase") return { fullSized(v.base) };
        if (what == "grip") return { v.grip, v.brake_grip };
        if (what == "slide") return { v.slide_free, v.slide_least };
        if (what == "tyres") return { F(v.tyres), fullSized(v.side), fullSized(v.ahead) };
        if (what == "tyre") return { fullSized(v.tyre_d), fullSized(v.tyre_w), fullSized(v.drop) };
        if (what == "reach") return { fullSized(v.reach) };
        if (what == "lean") return { v.lean };
        if (what == "ram") return { F(v.ram) };
        return {};
    }
    // Every `what` a vehicle is all of, but its body (its parts' or its base's).
    static const std::vector<std::string>& tuneWhats()
    {
        static const std::vector<std::string> w = { "top", "boost", "push", "brake", "reverse", "coast", "steer", "wheelbase",
                                                    "grip", "slide", "tyres", "tyre", "reach", "lean", "ram" };
        return w;
    }
    // A number as a line says it: four places at most, no trailing zeros.
    static std::string decimalText(Fixed f)
    {
        char b[32];
        std::snprintf(b, sizeof b, "%.4f", static_cast<double>(f.ToFloat()));
        std::string t = b;
        while (t.back() == '0') t.pop_back();
        if (t.back() == '.') t.pop_back();
        return t == "-0" ? std::string("0") : t;
    }
    static std::string partsText(const Vehicle& v)
    {
        std::string out = std::to_string(v.parts.size());
        for (const VPart& p : v.parts)
        {
            out += " " + p.shape + " " + p.material;
            for (Fixed f : { p.x, p.y, p.z, p.hx, p.hy, p.hz, p.r, p.g, p.b, p.a, p.qw, p.qx, p.qy, p.qz }) out += " " + std::to_string(f.raw);
        }
        return out;
    }
    // "w, h, d" as three numbers.
    static bool extentWords(const std::string& text, Fixed& w, Fixed& h, Fixed& d)
    {
        std::string t = text;
        std::replace(t.begin(), t.end(), ',', ' ');
        std::istringstream in(t);
        std::string a, b, c;
        return (in >> a >> b >> c) && decimal(a, w) && decimal(b, h) && decimal(c, d);
    }

    /*
     * THE DRIVERS, the host's page of the lobby: each seated driver in turn,
     * their build sent back (`reject`), and whether they may send one at all
     * (`lock`) -- a lock holds until the host lifts it or the seat empties.
     */
    // How many seated drivers are not locked in: a `round` waits for none.
    int notInLocked() const
    {
        int n = 0;
        for (size_t i = 0; i < m_slots.size(); ++i) n += !m_slots[i].driver.empty() && !m_in[i];
        return n;
    }
    std::vector<size_t> seatedLocked() const
    {
        std::vector<size_t> out;
        for (size_t i = 0; i < m_slots.size(); ++i) if (!m_slots[i].driver.empty()) out.push_back(i);
        return out;
    }
    std::vector<std::string> driversItemsLocked() const
    {
        if (seatedLocked().empty()) return { "d_back" };
        return { "d_pick", "d_accept", "d_reject", "d_lock", "d_back" };
    }
    void driversLinesLocked(std::vector<std::string>& L)
    {
        const std::vector<size_t> seated = seatedLocked();
        L.push_back("title|DRIVERS");
        if (!seated.empty())
        {
            const size_t i = seated[static_cast<size_t>(std::min<int>(std::max(m_drivers_pick, 0), static_cast<int>(seated.size()) - 1))];
            const bool built = !m_builds[i].name.empty();
            L.push_back("sub|" + nameOfLocked(i) + (built ? " built " + m_builds[i].name + (m_accepted[i] ? ", accepted" : ", waiting for you")
                                                           : " rides " + vehicleOf(m_slots[i]).name) + (m_in[i] ? ", locked in" : ""));
            L.push_back("choice|d_pick|driver|" + nameOfLocked(i) + "|1");
            L.push_back(std::string("button|d_accept|accept their build|") + (built && !m_accepted[i] ? "1" : "0") + "|1");
            L.push_back(std::string("button|d_reject|send them back to the kart|") + (built ? "1" : "0") + "|0");
            L.push_back(std::string("choice|d_lock|builds|") + (m_locked[i] ? "arena only" : "may send") + "|1");
        }
        else L.push_back("sub|nobody is seated");
        L.push_back("button|d_back|back to the lobby|1|0");
        L.push_back("hint|a lock holds until you lift it or they leave");
        tableLinesLocked(L);
    }
    void driversActLocked(const std::string& id, int dir)
    {
        if (id == "d_back") { m_in_drivers = false; m_menu = 0; return; }
        const std::vector<size_t> seated = seatedLocked();
        if (seated.empty() || !m_authority) return;
        const int n = static_cast<int>(seated.size());
        m_drivers_pick = std::min(std::max(m_drivers_pick, 0), n - 1);
        if (id == "d_pick") { m_drivers_pick = ((m_drivers_pick + dir) % n + n) % n; return; }
        const size_t i = seated[static_cast<size_t>(m_drivers_pick)];
        const std::string who = m_slots[i].driver;
        if (id == "d_accept" && !m_builds[i].name.empty() && !m_accepted[i]) proposeLocked("accept " + who);
        if (id == "d_reject" && !m_builds[i].name.empty()) proposeLocked("reject " + who);
        if (id == "d_lock") proposeLocked("lock " + who + " " + (m_locked[i] ? "0" : "1"));
    }

    // Out of the garage when this runtime has no seat or the lobby is over; the
    // host's page shut when it is not the host's to show.
    void garageLocked()
    {
        if (m_phase != Lobby || m_me.empty() || slotOf(m_me) < 0) m_in_garage = false;
        if (!m_authority || m_phase != Lobby) m_in_drivers = false;
    }
    void menuLocked()
    {
        if (!m_menu_rid) return;
        const int show = menuShownLocked() ? 1 : 0;
        if (show != m_menu_shown) { verb(m_menu_rid, "SetHidden", show ? "0" : "1"); m_menu_shown = show; if (!show) m_editing = false; }
        if (!show) return;
        std::vector<std::string> L;
        if (m_settings) settingsLinesLocked(L);
        else if (browsingLocked()) browseLinesLocked(L);
        else if (m_in_garage) garageLinesLocked(L);
        else if (m_in_drivers) driversLinesLocked(L);
        else lobbyLinesLocked(L);
        // Only what changed goes over.
        if (m_menu_sent.size() > L.size()) m_menu_sent.resize(L.size());
        for (size_t k = 0; k < L.size(); ++k)
        {
            if (k < m_menu_sent.size() && m_menu_sent[k] == L[k]) continue;
            verb(m_menu_rid, "SetLine", std::to_string(k) + " " + L[k]);
            if (k < m_menu_sent.size()) m_menu_sent[k] = L[k]; else m_menu_sent.push_back(L[k]);
        }
        if (m_menu_lines != L.size()) { verb(m_menu_rid, "SetLines", std::to_string(L.size())); m_menu_lines = L.size(); }
        const std::vector<std::string> items = menuItemsLocked();
        const int at = m_settings ? m_set_focus : m_menu;
        const std::string focus = items.empty() ? "-" : items[static_cast<size_t>(((at % static_cast<int>(items.size())) + static_cast<int>(items.size())) % static_cast<int>(items.size()))];
        if (focus != m_menu_focus) { verb(m_menu_rid, "Focus", focus); m_menu_focus = focus; }
    }
    void settingsLinesLocked(std::vector<std::string>& L)
    {
        L.push_back("title|SETTINGS");
        L.push_back("sub|this tab's own -- none of it is the battle's");
        L.push_back(std::string("choice|invert|wheel|") + (m_invert ? "swapped: A right, D left" : "A left, D right") + "|1");
        L.push_back("choice|marks|marks|" + (m_mark_len.IsZero() ? std::string("off") : std::to_string(m_mark_len.ToInt()) + " units of road") + "|1");
        L.push_back("choice|look|look|" + std::string(m_look_speed < 0.75f ? "slow" : m_look_speed > 1.5f ? "fast" : "normal") + "|1");
        L.push_back("choice|smoke|smoke|" + std::to_string(static_cast<int>(m_smoke_share * 100.0f + 0.5f)) + "%|1");
        L.push_back("button|close|done|1|1");
        L.push_back("hint|arrows or click change them  O shuts");
    }
    void lobbyLinesLocked(std::vector<std::string>& L)
    {
        const bool host = m_authority;
        const int me = slotOf(m_me);
        L.push_back("title|LOBBY");
        L.push_back("sub|" + (m_session ? labelLocked(m_owner) + "'s battle" : std::string("practice")) + " -- next round");
        L.push_back("choice|map|map|" + mapName(m_map) + (m_layout ? "  #" + std::to_string(m_layout % 10000) : std::string()) + "|" + (host ? "1" : "0"));
        L.push_back("choice|length|length|" + clock(static_cast<int64_t>(m_round_secs) * kHz) + "|" + (host ? "1" : "0"));
        if (me >= 0)
        {
            const Slot& s = m_slots[static_cast<size_t>(me)];
            std::string sw;
            for (int c = 0; c < kPaletteN; ++c) sw += (c ? "," : "") + hexOf(kPalette[c]);
            L.push_back("choice|vehicle|vehicle|" + vehicleOf(s).name + "|1");
            L.push_back(std::string("button|garage|garage: build your own|1|0"));
            L.push_back("swatches|colour|colour|" + std::to_string(s.colour >= 0 ? s.colour : me % kMaxKarts) + "|" + sw + "|1");
            L.push_back("field|name|name|" + (m_editing ? m_edit : nameOfLocked(static_cast<size_t>(me))) + "|1|" + (m_editing ? "1" : "0"));
            const bool waiting = s.ride == kOwnRide && !m_accepted[static_cast<size_t>(me)];
            L.push_back(m_in[static_cast<size_t>(me)] ? std::string("button|lockin|locked in: press to change|1|0")
                        : waiting ? std::string("button|lockin|your build waits for the host|0|0")
                                  : std::string("button|lockin|lock in|1|1"));
        }
        const int out = notInLocked();
        L.push_back(!host ? "button|start|" + labelLocked(m_owner) + " starts the round|0|0"
                    : out ? "button|start|" + std::to_string(out) + " still to lock in|0|1" : std::string("button|start|start the round|1|1"));
        if (host && !m_defs.empty() && m_defs[m_map].generated) L.push_back("button|reroll|new layout|1|0");
        if (host) L.push_back("button|drivers|drivers: builds and locks|1|0");
        L.push_back("button|settings|settings (O)|1|0");
        if (host) L.push_back(std::string("choice|listed|lobby|") + (m_listed ? "public" : "unlisted") + "|1");
        if (!m_session) L.push_back("button|find|find a public lobby|1|0");
        tableLinesLocked(L);
        L.push_back(std::string("hint|") + (m_editing ? "type a name  Enter keeps it  Esc drops it"
                                            : host ? "arrows move it  Enter starts  or click"
                                                   : "arrows: your vehicle, colour and name  or click"));
        previewLocked(L);
    }
    // The table beside the map, each driver after a picture of what they
    // ride: fourteen letters, K for eliminations, D for deaths.
    void tableLinesLocked(std::vector<std::string>& L) const
    {
        L.push_back("head|driver   K   D");
        for (size_t i : rankLocked())
        {
            const Slot& s = m_slots[i];
            char line[96];
            // Before the name: * locked in, ? a build waiting for the host.
            const char mark = m_in[i] ? '*' : s.ride == kOwnRide && !m_accepted[i] ? '?' : ' ';
            std::snprintf(line, sizeof line, "%c%-5s %3d %3d", mark, nameOfLocked(i).substr(0, 5).c_str(), s.last_elims, s.last_deaths);
            std::vector<std::string> pic;
            const std::string extent = pictureLocked(i, pic);
            L.push_back("row|" + hexOf(colourOfLocked(i)) + "|" + line + extent);
            L.insert(L.end(), pic.begin(), pic.end());
        }
    }
    /*
     * A SEAT'S VEHICLE FROM ITS RIGHT, for the lobby's table: ahead to the
     * right and y up, its parts with the team's colour its
     * driver's, the far tyres behind them and the near ones in front, at most
     * kPicParts parts (the largest). "|<z0>|<y0>|<z1>|<y1>" for its row, and
     * its shapes as lines after it.
     */
    std::string pictureLocked(size_t i, std::vector<std::string>& out) const
    {
        static constexpr size_t kPicParts = 24;
        const Slot& s = m_slots[i];
        const Vehicle& v = vehicleOf(s);
        const std::string team = hexOf(colourOfLocked(i));
        struct Box { float x, z, y, w, h; std::string hex; };
        std::vector<Box> boxes;
        for (const VPart& p : partsOf(v))
        {
            Fixed m[9];
            turnOf(p, m);
            const float ey = (m[3].Abs() * p.hx + m[4].Abs() * p.hy + m[5].Abs() * p.hz).ToFloat();
            const float ez = (m[6].Abs() * p.hx + m[7].Abs() * p.hy + m[8].Abs() * p.hz).ToFloat();
            const float c[3] = { p.r.ToFloat(), p.g.ToFloat(), p.b.ToFloat() };
            boxes.push_back({ p.x.ToFloat(), p.z.ToFloat(), p.y.ToFloat(), 2 * ez, 2 * ey, teamColourLocked(p) ? team : hexOf(c) });
        }
        if (boxes.size() > kPicParts)
        {
            std::stable_sort(boxes.begin(), boxes.end(), [](const Box& a, const Box& b) { return a.w * a.h > b.w * b.h; });
            boxes.resize(kPicParts);
        }
        std::stable_sort(boxes.begin(), boxes.end(), [](const Box& a, const Box& b) { return a.x < b.x; });
        float z0 = 1e9f, z1 = -1e9f, y1 = 0.0f;
        for (const Box& b : boxes) { z0 = std::min(z0, b.z - b.w / 2); z1 = std::max(z1, b.z + b.w / 2); y1 = std::max(y1, b.y + b.h / 2); }
        const float r = v.tyre_d.ToFloat() / 2, ty = (v.ride - v.drop).ToFloat();
        std::vector<std::string> far, near;
        for (int t = 0; t < 4; ++t)
        {
            if (!tyreShown(v, t)) continue;
            const float tz = (t < 2 ? v.ahead : -v.ahead).ToFloat();
            z0 = std::min(z0, tz - r); z1 = std::max(z1, tz + r); y1 = std::max(y1, ty + r);
            const bool behind = v.tyres == 4 && t % 2 == 1;   // the left pair, the far side
            (behind ? far : near).push_back("pdisc|" + f2(tz) + "|" + f2(ty) + "|" + f2(r) + "|5a5e66");
        }
        out.insert(out.end(), far.begin(), far.end());
        for (const Box& b : boxes) out.push_back("prect|" + f2(b.z) + "|" + f2(b.y) + "|" + f2(b.w) + "|" + f2(b.h) + "|" + b.hex);
        out.insert(out.end(), near.begin(), near.end());
        const float pad = std::max(z1 - z0, y1) * 0.06f;
        return "|" + f2(z0 - pad) + "|" + f2(-pad) + "|" + f2(z1 + pad) + "|" + f2(y1 + pad);
    }
    static std::string f2(float v) { char b[24]; std::snprintf(b, sizeof b, "%.2f", v); return b; }
    // The map in play from above: its ground, what stands on it, its pads,
    // springs and boxes, and where karts start.
    void previewLocked(std::vector<std::string>& L) const
    {
        const KartArena::Map& m = m_live;
        const float h = KartArena::Half().ToFloat();
        auto f1 = [](float v) { char b[16]; std::snprintf(b, sizeof b, "%.1f", v); return std::string(b); };
        auto rect = [&](float x, float z, float w, float d, const char* c) { L.push_back("rect|" + f1(x) + "|" + f1(z) + "|" + f1(w) + "|" + f1(d) + "|" + c); };
        auto disc = [&](float x, float z, float r, const char* c) { L.push_back("disc|" + f1(x) + "|" + f1(z) + "|" + f1(r) + "|" + c); };
        L.push_back("preview|" + f1(-h) + "|" + f1(-h) + "|" + f1(h) + "|" + f1(h));
        rect(0, 0, 2 * h, 2 * h, "3a4a35");
        for (const auto& p : m.pits) rect(p.x.ToFloat(), p.z.ToFloat(), p.w.ToFloat(), p.d.ToFloat(), p.lava ? "f25c14" : "22281f");
        for (const auto& k : m.hills) disc(k.x.ToFloat(), k.z.ToFloat(), k.radius.ToFloat(), "56684a");
        for (const auto& s : m.shapes) if (!s.scenery) disc(s.x.ToFloat(), s.z.ToFloat(), s.reach.ToFloat(), "b8844d");
        for (const auto& r : m.ramps)
        {
            const bool across = (((r.yaw % 180) + 180) % 180) == 90;
            const float len = r.length().ToFloat(), wid = r.width.ToFloat();
            rect(r.x.ToFloat(), r.z.ToFloat(), across ? len : wid, across ? wid : len, "8a8f6a");
        }
        for (const auto& c : m.arcs)
            for (Fixed t = Fixed::Zero(); !(t > c.length()); t += F(2))
            {
                Fixed x, z;
                KartArena::ArcPoint(c, t, x, z);
                disc(x.ToFloat(), z.ToFloat(), c.width.ToFloat() * 0.5f, "8a8f6a");
            }
        for (const auto& d : m.decks)
        {
            const int q = ((d.yaw % 180) + 180) % 180;
            if (q == 0 || q == 90) { rect(d.x.ToFloat(), d.z.ToFloat(), (q ? d.d : d.w).ToFloat(), (q ? d.w : d.d).ToFloat(), "6e7f99"); continue; }
            // Turned: discs along its length.
            const bool along = d.d >= d.w;
            const Fixed r = Fixed::Min(d.w, d.d) * Fixed::Half(), run = Fixed::Max(d.w, d.d) * Fixed::Half() - r;
            for (Fixed t = -run; !(t > run); t += F(2))
            {
                Fixed x, z;
                KartArena::DeckPoint(d, along ? Fixed::Zero() : t, along ? t : Fixed::Zero(), x, z);
                disc(x.ToFloat(), z.ToFloat(), r.ToFloat(), "6e7f99");
            }
        }
        for (const auto& b : m.blocks)
        {
            const bool across = (((b.yaw % 180) + 180) % 180) == 90;
            rect(b.x.ToFloat(), b.z.ToFloat(), (across ? b.d : b.w).ToFloat(), (across ? b.w : b.d).ToFloat(), "b4ad97");
        }
        for (const auto& p : m.pads) disc(p.x.ToFloat(), p.z.ToFloat(), 2.0f, "2f8fd0");
        for (const auto& p : m.springs) disc(p.x.ToFloat(), p.z.ToFloat(), 2.0f, "c04fa0");
        for (const auto& p : m.pickups) disc(p.x.ToFloat(), p.z.ToFloat(), 1.6f, "f2cc26");
        for (const auto& p : m.spawns) disc(p.x.ToFloat(), p.z.ToFloat(), 1.8f, "f0e3c7");
    }

    /*
     * THE MENU AND THE BOARD on the camera's rows. In the lobby, the menu --
     * every runtime's, only the host's moved -- with the drivers and the last
     * round completed; in a round, the scores while Tab is held; after one,
     * the results until the lobby.
     */
    void boardLocked()
    {
        if (m_board.empty()) return;
        // The panel's lines, top down; a blank one is " " (a line of the
        // panel), and the rows past the last line are hidden.
        std::vector<std::string> rows;
        auto ranked = [&](bool last_round) {
            int place = 1;
            for (size_t i : rankLocked())
            {
                if (rows.size() + 2 >= m_board.size()) break;
                const Slot& s = m_slots[i];
                // Its record in this session's rounds, wins-losses(-draws): as of
                // the round's end once it is over.
                auto c = m_careers.find(s.driver);
                char rec[48];
                if (c == m_careers.end()) std::snprintf(rec, sizeof rec, "-");
                else if (c->second.draws) std::snprintf(rec, sizeof rec, "%d-%d-%d", c->second.wins, c->second.losses, c->second.draws);
                else std::snprintf(rec, sizeof rec, "%d-%d", c->second.wins, c->second.losses);
                char line[160];
                if (last_round)
                    std::snprintf(line, sizeof line, "%d. %-18s %6d %7d %7d %7s%s", place++, nameOfLocked(i).substr(0, 18).c_str(),
                                  s.last_elims, s.last_deaths, s.last_assists, rec, s.driver == m_me ? "  <" : "");
                else
                    std::snprintf(line, sizeof line, "%d. %-18s %6d %7d %7d %5.1f %7s%s", place++, nameOfLocked(i).substr(0, 18).c_str(),
                                  s.elims, s.deaths, s.assists, s.hp / 10.0, rec, s.driver == m_me ? "  <" : "");
                rows.push_back(line);
            }
        };
        if (m_phase == Lobby) {}   // the lobby is the menu's (menuLocked)
        else if (m_phase != Lobby && (m_board_held || m_phase == Results))
        {
            rows.push_back(m_phase == Playing ? "ROUND  " + clock(m_end - static_cast<int64_t>(m_tick)) + " left  --  " + mapName(m_map)
                                              : "ROUND OVER  --  " + mapName(m_map));
            char head[128];
            std::snprintf(head, sizeof head, "   %-18s %6s %7s %7s %5s %7s", "driver", "elims", "deaths", "assists", "hp", "W-L");
            rows.push_back(head);
            ranked(false);
            if (m_authority && m_phase == Playing) { rows.push_back(" "); rows.push_back("[Esc] abandon the round"); }
        }
        // One width for every line (the font is a fixed cell), so the rows'
        // backgrounds make one panel.
        size_t wide = 0;
        for (const std::string& t : rows) wide = std::max(wide, t.size());
        for (std::string& t : rows) t.resize(wide, ' ');
        rows.resize(m_board.size());
        for (size_t r = 0; r < m_board.size(); ++r)
        {
            BoardRow& b = m_board[r];
            const bool show = !rows[r].empty();
            if (show && rows[r] != b.text) { verb(b.rid, "SetText", rows[r]); b.text = rows[r]; }
            if (show != b.shown) { verb(b.rid, "SetHidden", show ? "0" : "1"); b.shown = show; }
        }
    }

    // ── small things ────────────────────────────────────────────────────

    int elimsOf(const Slot& s) const  { return m_phase == Lobby ? s.last_elims : s.elims; }
    int deathsOf(const Slot& s) const { return m_phase == Lobby ? s.last_deaths : s.deaths; }
    int assistsOf(const Slot& s) const { return m_phase == Lobby ? s.last_assists : s.assists; }
    // Lines as one answer holds them (a Buffer, less its end): whole lines,
    // a newline after each. With `from` >= 0, "<total> <next>\n" first and the
    // lines from that one on -- <next> where the next answer starts, <total>
    // once there are no more; one line too long alone is cut, so a reader
    // always moves on.
    static std::string pageOf(const std::vector<std::string>& rows, int from)
    {
        static constexpr size_t kCap = ETCS::Buffer::bufsize - 1;
        const size_t total = rows.size();
        size_t at = from < 0 ? 0 : std::min(static_cast<size_t>(from), total);
        const size_t head = from < 0 ? 0 : 2 * std::to_string(total).size() + 2;
        std::string body;
        while (at < total)
        {
            if (head + body.size() + rows[at].size() + 1 <= kCap) { body += rows[at++] + "\n"; continue; }
            if (body.empty() && from >= 0) { body = rows[at++].substr(0, kCap - head - 1) + "\n"; }
            break;
        }
        return from < 0 ? body : std::to_string(total) + " " + std::to_string(at) + "\n" + body;
    }
    std::vector<size_t> rankLocked() const
    {
        std::vector<size_t> out;
        for (size_t i = 0; i < m_slots.size(); ++i) if (!m_slots[i].driver.empty()) out.push_back(i);
        std::stable_sort(out.begin(), out.end(), [this](size_t a, size_t b) {
            const Slot& x = m_slots[a]; const Slot& y = m_slots[b];
            if (elimsOf(x) != elimsOf(y)) return elimsOf(x) > elimsOf(y);
            return deathsOf(x) < deathsOf(y);
        });
        return out;
    }
    int slotOf(const std::string& who) const
    {
        if (who.empty()) return -1;
        for (size_t i = 0; i < m_slots.size(); ++i) if (m_slots[i].driver == who) return static_cast<int>(i);
        return -1;
    }
    // What a driver is called: its `look`'s name, or its seat's label.
    std::string nameOfLocked(size_t i) const
    {
        const Slot& s = m_slots[i];
        return s.name.empty() ? labelLocked(s.driver) : s.name;
    }
    const float* colourOfLocked(size_t i) const
    {
        const Slot& s = m_slots[i];
        return s.colour >= 0 && s.colour < kPaletteN ? kPalette[s.colour] : kColors[i % kMaxKarts];
    }
    // The kart, and the vehicles added after it: 0 is the kart.
    static const Vehicle& kart()
    {
        static const Vehicle k = [] { Vehicle v; v.rounded = F(1, 4); hullLocked(v); return v; }();
        return k;
    }
    static constexpr int kOwnRide = -1;   // a slot's ride: its seat's build
    const Vehicle& vehicleOf(const Slot& s) const
    {
        if (s.ride == kOwnRide)
        {
            const size_t i = static_cast<size_t>(&s - m_slots.data());
            return i < m_builds.size() && !m_builds[i].name.empty() ? m_builds[i] : kart();
        }
        return s.ride > 0 && s.ride <= static_cast<int>(m_vehicles.size()) ? m_vehicles[static_cast<size_t>(s.ride - 1)] : kart();
    }
    int vehicleNamedLocked(const std::string& name) const
    {
        if (name == kart().name) return 0;
        for (size_t k = 0; k < m_vehicles.size(); ++k) if (m_vehicles[k].name == name) return static_cast<int>(k + 1);
        return -1;
    }
    // A decimal read exactly: [-]digits[.digits], as a ratio of integers.
    static bool decimal(const std::string& w, Fixed& out)
    {
        size_t i = 0;
        const bool neg = !w.empty() && w[0] == '-';
        if (neg) ++i;
        int64_t num = 0, den = 1;
        bool digits = false, point = false;
        for (; i < w.size(); ++i)
        {
            if (w[i] == '.' && !point) { point = true; continue; }
            if (w[i] < '0' || w[i] > '9' || num > 100000000) return false;
            num = num * 10 + (w[i] - '0');
            if (point) den *= 10;
            digits = true;
        }
        if (!digits) return false;
        out = F(neg ? -num : num, den);
        return true;
    }
    // A slot's vehicle as drawn: its parts, and the tyres it rides on.
    void rideLookLocked(size_t i)
    {
        Slot& s = m_slots[i];
        const Vehicle& c = vehicleOf(s);
        makeNode(s.body, c.body.empty() ? s.made_body : c.body);
        // At the kart's density: what it weighs is its volume's share of the kart's.
        const Fixed mass = c.mass.IsPositive() ? c.mass
                         : c.volume.IsPositive() && s.made_volume.IsPositive() ? c.volume / s.made_volume : Fixed::One();
        if (KartBody* k = body(s.body)) k->mass = mass;
        for (ETCS::RID w : s.wheels) makeNode(w, c.tyre.empty() ? s.made_tyre : c.tyre);
        dressLocked(s);
        shadeLocked(i);
        const bool shown = alive(s);
        seenAsLocked(s, shown);
        s.lean = s.lean_hold = Fixed::Zero();
        Fixed x, y, z;
        if (shown && where(i, x, y, z)) placeLocked(i, x, z, s.hx, s.hz);   // at its own ride height
        wheelsLocked(s);
    }
    /*
     * ITS PARTS PUT ON: a node each, in the body's frame, whose middle rides
     * `ride` over the ground; in its shape and its material. Two parts alike
     * share both, on one kart or on eight, so they are drawn together
     * (Scene3D's operator<).
     */
    void dressLocked(Slot& s)
    {
        const Vehicle& c = vehicleOf(s);
        const std::vector<VPart> parts = partsOf(c);
        s.dressed = std::min(parts.size(), s.parts.size());
        for (size_t k = 0; k < s.dressed; ++k)
        {
            const VPart& p = parts[k];
            const PartShape* sh = partShapeLocked(p.shape);
            const ETCS::RID node = s.parts[k], mesh = p.round.IsPositive() ? pooledLocked(m_rounds, p, roundOf) : sh ? sh->mesh : 0;
            const std::string colour = f4(p.r.ToFloat(), p.g.ToFloat(), p.b.ToFloat(), p.a.ToFloat());
            verb(node, "Create", exact((p.hx * F(2)).ToFloat()) + ", " + exact((p.hy * F(2)).ToFloat()) + ", " + exact((p.hz * F(2)).ToFloat()));
            verb(node, "Pose", exact(p.x.ToFloat()) + ", " + exact((p.y - c.ride).ToFloat()) + ", " + exact(p.z.ToFloat()) + ", " + exact(p.qx.ToFloat()) + ", "
                 + exact(p.qy.ToFloat()) + ", " + exact(p.qz.ToFloat()) + ", " + exact(p.qw.ToFloat()));
            verb(node, "SetMesh", std::to_string(mesh));
            verb(node, "SetColor", colour);   // what it is in with no material left for it
            verb(node, "SetMaterial", std::to_string(teamColourLocked(p) ? s.team : pooledLocked(m_paints, p, colourOf)));
        }
    }
    static Made roundOf(const VPart& p)  { return { p.hx, p.hy, p.hz, p.round }; }
    static Made colourOf(const VPart& p) { return { p.r, p.g, p.b, p.a }; }
    // The one of a pool made as `p` is: one that is it already, or one no kart
    // has on now, made it; 0 when none is left.
    ETCS::RID pooledLocked(std::vector<Pooled>& pool, const VPart& p, Made (*of)(const VPart&))
    {
        const Made as = of(p);
        for (const Pooled& o : pool) if (o.as == as) return o.rid;
        std::vector<Made> on;
        for (const Slot& s : m_slots) for (const VPart& q : partsOf(vehicleOf(s))) on.push_back(of(q));
        for (Pooled& o : pool)
        {
            if (std::find(on.begin(), on.end(), o.as) != on.end()) continue;
            o.as = as;
            if (&pool == &m_rounds) roundMeshLocked(o.rid, as);
            else verb(o.rid, "SetColor", f4(as[0].ToFloat(), as[1].ToFloat(), as[2].ToFloat(), as[3].ToFloat()));
            return o.rid;
        }
        return 0;
    }
    // A kart seen or not: its tyres, and as many of its part nodes as it has parts.
    void seenAsLocked(Slot& s, bool on)
    {
        for (int t = 0; t < 4; ++t) verb(s.wheels[t], "SetVisible", on && tyreShown(vehicleOf(s), t) ? "1" : "0");
        for (size_t k = 0; k < s.parts.size(); ++k) verb(s.parts[k], "SetVisible", on && k < s.dressed ? "1" : "0");
    }
    // Two in line: the right of each pair is drawn, the pair being one place.
    static bool tyreShown(const Vehicle& c, int t) { return c.tyres == 4 || t % 2 == 0; }
    // A vehicle's numbers, one at a time (Tune, a `tune` line).
    bool tuneLocked(Vehicle& v, const std::string& line)
    {
        if (!numberLocked(v, line)) return false;
        hullLocked(v);
        return true;
    }
    static constexpr size_t kMaxBoxes = 32;
    bool numberLocked(Vehicle& v, const std::string& line)
    {
        std::istringstream in(line);
        std::string what;
        in >> what;
        std::vector<Fixed> n;
        std::vector<std::string> said;
        for (std::string w; in >> w; ) { Fixed f; if (!decimal(w, f)) return false; n.push_back(f); said.push_back(w); }
        auto need = [&](size_t k) { return n.size() == k; };
        auto positive = [&](size_t k) { for (size_t i = 0; i < k; ++i) if (!n[i].IsPositive()) return false; return true; };
        if (what == "top" && need(1) && positive(1)) { v.top = n[0]; return true; }
        if (what == "boost" && need(2) && positive(2)) { v.boost_top = n[0]; v.boost_push = n[1]; return true; }
        if (what == "push" && need(3) && positive(3)) { v.start = n[0]; v.launch = n[1]; v.pull = n[2]; return true; }
        if (what == "brake" && need(1) && positive(1)) { v.brake = n[0]; return true; }
        if (what == "reverse" && need(2) && positive(2)) { v.rev_acc = n[0]; v.rev_top = n[1]; return true; }
        if (what == "coast" && need(1) && n[0].raw >= 0) { v.coast = n[0]; return true; }
        if (what == "steer" && need(4) && positive(4)) { v.lock = n[0]; v.jump = n[1]; v.ease = n[2]; v.back = n[3]; return true; }
        // Geometry is said in a full-sized kart's metres, taken at kartScale().
        if (what == "wheelbase" || what == "tyres" || what == "body" || what == "tyre" || what == "reach")
            for (size_t i = (what == "tyres" ? 1 : 0); i < n.size(); ++i) n[i] = n[i] * kartScale();   // tyres: its count is not a length
        if (what == "wheelbase" && need(1) && positive(1)) { v.base = n[0]; return true; }
        if (what == "grip" && need(2) && positive(2)) { v.grip = n[0]; v.brake_grip = n[1]; return true; }
        if (what == "slide" && need(2) && positive(2) && n[0] < Fixed::One() && n[1] <= Fixed::One()) { v.slide_free = n[0]; v.slide_least = n[1]; return true; }
        if (what == "tyres" && need(3) && (n[0] == F(2) || n[0] == F(4)) && n[1].raw >= 0 && n[2].IsPositive())
        {
            v.tyres = n[0] == F(2) ? 2 : 4; v.side = n[1]; v.ahead = n[2];
            return true;
        }
        if (what == "body" && need(3) && positive(3))
        {
            v.body = exact(n[0].ToFloat()) + ", " + exact(n[1].ToFloat()) + ", " + exact(n[2].ToFloat()); v.volume = n[0] * n[1] * n[2];
            v.wide = n[0]; v.high = n[1]; v.deep = n[2];
            return true;
        }
        if (what == "box" && need(6) && n[3].IsPositive() && n[4].IsPositive() && n[5].IsPositive() && v.boxes.size() < kMaxBoxes)
        {
            v.boxes.push_back(VBox{ n[0], n[1], n[2], n[3], n[4], n[5] });
            return true;
        }
        // A tyre stands on the ground: the body rides its radius and the drop over it.
        if (what == "tyre" && need(3) && positive(2) && (n[0] / F(2) + n[2]).IsPositive())
        {
            v.tyre = exact(n[0].ToFloat()) + ", " + exact(n[1].ToFloat()) + ", " + exact(n[0].ToFloat()); v.drop = n[2]; v.ride = n[0] / F(2) + n[2];
            v.tyre_d = n[0]; v.tyre_w = n[1];
            return true;
        }
        if (what == "reach" && need(1) && positive(1)) { v.reach = n[0]; return true; }
        if (what == "lean" && need(1) && n[0].raw >= 0) { v.lean = n[0]; return true; }
        if (what == "ram" && need(1) && n[0].raw >= 0) { v.ram = static_cast<int>(n[0].ToInt()); return true; }
        return false;
    }
    static constexpr size_t kMaxVehicles = 40;   // the arena's and the seats' together
    static constexpr size_t kMaxParts = 48;      // a look's, as the modeller's pool
    // A part as stated, checked: a shape and a material this battle knows (or
    // the box, and none), a size, a colour in 0..1 and a turn.
    bool partFromLocked(VPart& pt, const Fixed* n) const
    {
        if (pt.shape != "box" && !partShapeLocked(pt.shape)) return false;
        if (pt.material != "-" && densityOfLocked(pt.material).IsZero()) return false;
        // Kept as said, in a full-sized kart's metres -- so a build's text says back
        // exactly what was read (partsText) and every runtime holds the same part;
        // taken at kartScale() where a part is used (atScale).
        pt.x = n[0]; pt.y = n[1]; pt.z = n[2]; pt.hx = n[3]; pt.hy = n[4]; pt.hz = n[5];
        pt.r = n[6]; pt.g = n[7]; pt.b = n[8]; pt.a = n[9]; pt.qw = n[10]; pt.qx = n[11]; pt.qy = n[12]; pt.qz = n[13];
        if (!pt.hx.IsPositive() || !pt.hy.IsPositive() || !pt.hz.IsPositive()) return false;
        for (Fixed c : { pt.r, pt.g, pt.b, pt.a }) if (c.raw < 0 || c > Fixed::One()) return false;
        return !(pt.qw.IsZero() && pt.qx.IsZero() && pt.qy.IsZero() && pt.qz.IsZero());
    }
    const PartShape* partShapeLocked(const std::string& name) const
    {
        for (const PartShape& sh : m_part_shapes) if (sh.name == name) return &sh;
        return nullptr;
    }
    Fixed densityOfLocked(const std::string& name) const
    {
        if (name == "-") return Fixed::One();
        for (const Material& m : m_materials) if (m.name == name) return m.density;
        return Fixed::Zero();
    }
    bool teamColourLocked(const VPart& p) const
    {
        const Fixed near = F(1, 64);
        return p.team || ((p.r - m_key[0]).Abs() < near && (p.g - m_key[1]).Abs() < near && (p.b - m_key[2]).Abs() < near);
    }
    // A part's turn as a matrix, row by row (its quaternion made whole).
    static void turnOf(const VPart& p, Fixed* m)
    {
        const Fixed l = (p.qw * p.qw + p.qx * p.qx + p.qy * p.qy + p.qz * p.qz).Sqrt();
        const Fixed w = p.qw / l, x = p.qx / l, y = p.qy / l, z = p.qz / l, two = F(2);
        m[0] = Fixed::One() - two * (y * y + z * z); m[1] = two * (x * y - z * w); m[2] = two * (x * z + y * w);
        m[3] = two * (x * y + z * w); m[4] = Fixed::One() - two * (x * x + z * z); m[5] = two * (y * z - x * w);
        m[6] = two * (x * z - y * w); m[7] = two * (y * z + x * w); m[8] = Fixed::One() - two * (x * x + y * y);
    }
    // Half the box round a part, turned as it is.
    static void boundsOf(const VPart& p, Fixed* e)
    {
        Fixed m[9];
        turnOf(p, m);
        for (int k = 0; k < 3; ++k) e[k] = m[3 * k].Abs() * p.hx + m[3 * k + 1].Abs() * p.hy + m[3 * k + 2].Abs() * p.hz;
    }
    /*
     * A LOOK FROM ITS PARTS. Its body is the parts' bounds about the body's
     * centre (which rides `ride` over the ground, the modeller's y 0), so its
     * solid and its target are what is drawn; it weighs what its parts do,
     * each its shape's fill of its box at its material's density, as a share
     * of the kart's.
     */
    void measureLocked(Vehicle& v) const
    {
        if (v.parts.empty()) return;
        Fixed bx = F(1, 20), by = F(1, 20), bz = F(1, 20), weight;
        for (const VPart& p : partsOf(v))
        {
            Fixed e[3];
            boundsOf(p, e);
            bx = Fixed::Max(bx, p.x.Abs() + e[0]);
            by = Fixed::Max(by, (p.y - v.ride).Abs() + e[1]);
            bz = Fixed::Max(bz, p.z.Abs() + e[2]);
            const PartShape* sh = partShapeLocked(p.shape);
            weight += F(8) * p.hx * p.hy * p.hz * (sh ? sh->fill : Fixed::One()) * densityOfLocked(p.material);
        }
        const Fixed w = bx * F(2), h = by * F(2), d = bz * F(2);
        v.body = exact(w.ToFloat()) + ", " + exact(h.ToFloat()) + ", " + exact(d.ToFloat());
        v.volume = w * h * d;
        v.wide = w; v.high = h; v.deep = d;
        v.mass = m_kart_volume.IsPositive() ? weight / m_kart_volume : Fixed::One();
        hullLocked(v);
    }
    // How many colours a vehicle is drawn in, the team's one of them.
    size_t coloursLocked(const Vehicle& v) const
    {
        std::vector<std::array<Fixed, 4>> seen;
        bool team = false;
        for (const VPart& p : partsOf(v))
        {
            const std::array<Fixed, 4> c{ p.r, p.g, p.b, p.a };
            if (teamColourLocked(p)) team = true;
            else if (std::find(seen.begin(), seen.end(), c) == seen.end()) seen.push_back(c);
        }
        return seen.size() + team;
    }
    // A seat's build gone: the seat in the kart if it rode it.
    void dropBuildLocked(size_t i)
    {
        if (m_builds[i].name.empty()) return;
        m_builds[i] = Vehicle();
        m_builds[i].name.clear();
        m_accepted[i] = 0;
        if (m_slots[i].ride == kOwnRide) { m_slots[i].ride = 0; m_in[i] = 0; rideLookLocked(i); }
    }

    // A float as text that reads back as the same float.
    static std::string exact(float f) { char b[32]; std::snprintf(b, sizeof b, "%.9g", f); return b; }
    // A drawn box made to a size, "w, h, d"; a body's reach goes by it.
    void makeNode(ETCS::RID r, const std::string& size)
    {
        verb(r, "Create", size);
        Fixed w, h, d;
        if (KartBody* b = body(r); b && extentWords(size, w, h, d)) b->Extent(w, h, d);
    }
    void sizeNode(ETCS::RID r, Fixed w, Fixed h, Fixed d)
    {
        verb(r, "Create", fmt3(w.ToFloat()) + ", " + fmt3(h.ToFloat()) + ", " + fmt3(d.ToFloat()));
        if (KartBody* b = body(r)) b->Extent(w, h, d);
    }
    static Fixed kBlockBounce() { return F(4, 10); }   // a wall's, a block's

    void paintKartLocked(size_t i)
    {
        const float* c = colourOfLocked(i);
        if (m_slots[i].team) verb(m_slots[i].team, "SetColor", f4(c[0], c[1], c[2], 1.0f));
    }
    static std::string hexOf(const float* c)
    {
        char b[8];
        auto by = [](float v) { return static_cast<int>(std::lround(std::min(1.0f, std::max(0.0f, v)) * 255.0f)); };
        std::snprintf(b, sizeof b, "%02x%02x%02x", by(c[0]), by(c[1]), by(c[2]));
        return b;
    }
    static constexpr size_t kNameMax = 16;
    // A name a `look` may give: letters, digits, - and _, at most kNameMax.
    static bool validName(const std::string& n)
    {
        if (n.empty() || n.size() > kNameMax) return false;
        for (char c : n)
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
        return true;
    }
    bool nameTakenLocked(int mine, const std::string& n) const
    {
        for (size_t k = 0; k < m_slots.size(); ++k)
            if (static_cast<int>(k) != mine && !m_slots[k].driver.empty() && (m_slots[k].name == n || labelLocked(m_slots[k].driver) == n)) return true;
        return false;
    }
    // A driver as a person names one: its seat, or else its label.
    int slotNamedLocked(const std::string& who) const
    {
        const int i = slotOf(who);
        if (i >= 0 || who.empty()) return i;
        for (size_t k = 0; k < m_slots.size(); ++k)
            if (!m_slots[k].driver.empty() && (labelLocked(m_slots[k].driver) == who || m_slots[k].name == who)) return static_cast<int>(k);
        return -1;
    }
    int mapIndex(const std::string& name) const
    {
        for (size_t m = 0; m < m_defs.size(); ++m) if (m_defs[m].name == name) return static_cast<int>(m);
        return -1;
    }
    std::string mapName(int m) const { return m >= 0 && m < static_cast<int>(m_defs.size()) ? m_defs[m].name : std::string("-"); }
    const char* phaseName() const { return m_phase == Playing ? "playing" : m_phase == Results ? "results" : "lobby"; }
    int64_t secsLeft() const { return m_phase == Playing ? (m_end - static_cast<int64_t>(m_tick) + kHz - 1) / kHz : 0; }
    size_t driversLocked() const
    {
        size_t n = 0;
        for (const Slot& s : m_slots) if (!s.driver.empty()) ++n;
        return n;
    }
    float speedOf(size_t i) { return speedFixed(i).ToFloat(); }
    void noteLocked(const std::string& n) { m_note = n; ETCS_LOG("KartBattle", n); }
    static std::string driveLine(int t, int s, int f) { return "drive " + std::to_string(t) + " " + std::to_string(s) + " " + std::to_string(f); }
    static std::string clock(int64_t ticks)
    {
        if (ticks < 0) ticks = 0;
        const int64_t secs = (ticks + kHz - 1) / kHz;
        char b[48];
        std::snprintf(b, sizeof b, "%lld:%02lld", static_cast<long long>(secs / 60), static_cast<long long>(secs % 60));
        return b;
    }
    static std::string fmt1(float v) { char b[32]; std::snprintf(b, sizeof b, "%.1f", v); return b; }
    static std::string fmt5(float v) { char b[32]; std::snprintf(b, sizeof b, "%.5f", v); return b; }
    static std::string fmt3(float v) { char b[32]; std::snprintf(b, sizeof b, "%.3f", v); return b; }
    static std::string f4(float a, float b, float c, float d)
    {
        return std::to_string(a) + ", " + std::to_string(b) + ", " + std::to_string(c) + ", " + std::to_string(d);
    }
    KartBody* body(ETCS::RID r) { return m_bodies.Of(r); }
    // A verb's answer, "" when there is none.
    static std::string answer(ETCS::RID node, const char* name)
    {
        if (!node) return std::string();
        ETCS::Entity* e = ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), node);
        if (!e) return std::string();
        ETCS::Buffer action((e->getSourceTag().toString() + "." + name).c_str());
        ETCS::Buffer payload("");
        try { e->call(action, payload); } catch (...) { return std::string(); }
        return payload.c_str();
    }
    static bool said(const std::string& answer) { return answer == "1" || answer == "true"; }
    // What that verb answers, or nothing.
    static std::string ask(ETCS::RID node, const char* name, const std::string& args, const ETCS::SignalContext& ctx)
    {
        ETCS::Entity* e = node ? ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), node) : nullptr;
        if (!e) return std::string();
        ETCS::Buffer action((e->getSourceTag().toString() + "." + name).c_str());
        ETCS::Buffer io(args.c_str());
        try { e->call(action, io, ctx); } catch (...) { return std::string(); }
        std::string s = io.toString();   // words come back quoted, as a Buffer holds them
        s.erase(std::remove(s.begin(), s.end(), '"'), s.end());
        while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back();
        return s;
    }
    static bool verb(ETCS::RID node, const char* name, const std::string& args)
    {
        if (!node) return false;
        ETCS::Entity* e = ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), node);
        if (!e) return false;
        const std::string tag = e->getSourceTag().toString();
        ETCS::Buffer action((tag + "." + name).c_str());
        ETCS::Buffer payload(args.c_str());
        try { e->call(action, payload); } catch (...) { return false; }
        return true;
    }
    ETCS::RID  m_camera = 0, m_card = 0;
    KartWorld  m_bodies;                 // where everything of the arena stands
    std::vector<Slot> m_slots;

    // The arena: its walls, its maps, the map in play, and the pools.
    std::vector<ETCS::RID> m_walls;
    struct Crag { float x, y, z, ax, ay, az; };
    std::vector<Crag> m_crags;         // the rim's, each a ball: a centre and three half extents
    std::vector<KartArena::Map> m_defs;
    KartArena::Map m_live;
    std::vector<Vehicle> m_vehicles;   // after the kart: what vehicle scripts added, in their order
    std::vector<Vehicle> m_builds;     // a seat's build, by slot: its `build` input's (no name: none)
    std::vector<uint8_t> m_locked;     // by slot: kept to the arena's vehicles (`lock`)
    std::vector<uint8_t> m_accepted;   // by slot: its build accepted by the host (`accept`)
    std::vector<uint8_t> m_in;         // by slot: locked in for the round (`in`)
    bool m_tuning = false;             // the latest AddVehicle took: Tune is its
    std::vector<PartShape> m_part_shapes;   // what a part may be drawn as, beside "box"
    std::vector<Material>  m_materials;     // what a part may be made of
    Fixed m_key[3] = { Fixed::From(0.85), Fixed::From(0.18), Fixed::From(0.22) };   // LiveryKey
    std::vector<Pooled> m_rounds, m_paints;   // the Meshes round boxes are, the Materials parts' own colours are
    Fixed m_kart_volume;                    // the pool's body's, what a material's density is a share of
    std::vector<ETCS::RID> m_live_blocks;
    KartWalls              m_live_walls;   // m_live's, for the karts (drawMapLocked)
    std::vector<ETCS::RID> m_block_nodes, m_slab_nodes, m_wedge_nodes, m_dome_nodes;
    struct MeshNode { ETCS::RID node = 0, mesh = 0; };
    std::vector<MeshNode> m_arc_nodes, m_slick_nodes;
    std::vector<MeshNode> m_shape_nodes;    // AddShapeNode
    std::vector<uint64_t> m_shape_baked;    // ...each one's mesh holds the shape of this digest (0: none yet)
    std::vector<ETCS::RID> m_shape_named;   // ...and the mesh each node draws with now (its own, or another's of the same shape)
    std::vector<bool> m_slick_busy;
    struct Flames { MeshNode blue, orange; };
    std::vector<Flames> m_flames;   // a slick node's flames, by its index (AddSlickFlames): drawn only
    std::vector<ETCS::RID> m_pickup_nodes, m_shot_nodes, m_blast_nodes, m_mark_nodes;
    std::vector<Traced>    m_traced;   // drawn between ticks (traceNode)
    std::vector<PadNodes> m_pad_nodes;
    std::vector<SpringNodes> m_spring_nodes;
    ETCS::RID m_floor = 0;
    std::vector<bool> m_shot_busy;
    std::vector<ETCS::RID> m_fx_nodes, m_ring_nodes;   // the weapons' effects: drawn, not state
    std::vector<bool> m_fx_busy, m_ring_busy;
    std::vector<Wisp> m_wisps;
    std::map<ETCS::RID, Dress> m_dress;
    std::set<ETCS::RID> m_baked;                        // the meshes this battle has baked
    std::vector<ETCS::RID> m_spark_nodes;   // the bursts' shells: kBursts x kShells, glowing
    std::vector<ETCS::RID> m_fire_meshes;   // the trees' meshes: kFires x kShells, baked here
    std::vector<Fire>      m_fires;         // the trees: the lobby's, then each round's from its seed
    std::vector<ETCS::RID> m_burst_meshes;  // each shell's own bent copy: kBursts x kShells
    std::string            m_last_burst;    // "<tree> <turn> <bends> <steps> <cut> <cut unbent>", for a test
    std::vector<ETCS::RID> m_smoke_nodes;   // ...and their smoke: kBursts x kPuffs
    Burst      m_bursts[kBursts];
    uint64_t   m_burst_seq = 0;             // bursts so far: each one's tree is its own
    std::vector<BoardRow> m_board;

    // The session (who, whose copy, the clock, the hashes) is KartSession's;
    // the battle's word to its page is its own.
    std::string m_note;

    // The battle: its round, its arena, its dice.
    Phase    m_phase = Lobby;
    int64_t  m_end = 0;
    uint32_t m_round_secs = 180;
    int      m_map = 0;
    uint64_t m_layout = 0;
    uint64_t m_rng = 0x9E3779B97F4A7C15ull;
    std::vector<Shot> m_shots;
    std::vector<Pickup> m_pickups;
    // THE CAREERS, by seat (Career): from the inputs like everything above, so the
    // same on every runtime and hashed -- what a seat has done in this
    // session's rounds, across them, however often it came and went.
    std::map<std::string, Tally> m_careers;
    std::map<std::string, std::string> m_saying;     // a build being said, by seat (sayBuildLocked)
    static constexpr size_t kPiece = 120, kLongest = 16384;
    std::set<std::string> m_round_seats;             // the seats that drove in the round under way
    std::map<std::string, Tally> m_round_gone;      // ...what those that left it had done: a loss, once it is over

    // This runtime's own: its keys, its eye, its card, its menu, its board.
    unsigned m_keys = 0;
    bool     m_invert = false;   // this runtime's wheel keys swapped (SetInvert)
    // The settings (Setting): this runtime's, none of them the battle's.
    bool     m_settings = false;                // open over the arena
    int      m_set_focus = 0;
    Fixed    m_mark_len = Fixed::FromInt(kMarkLength);
    float    m_look_speed = 1.0f;
    float    m_smoke_share = 0.7f;          // of what a burst's smoke covers, as baked
    int      m_sent_t = 0, m_sent_s = 0, m_sent_f = 0;
    int      m_pedal = 0;                   // the page's pedal by level (Pedal), under the keys
    int      m_wheel = 0;                   // ...and its wheel (Wheel)
    int      m_menu = 0;                        // the menu's focus: a place in menuItemsLocked()
    bool     m_editing = false;                 // the name field has the keys
    std::string m_edit;                         // what is typed into it, before Enter
    ETCS::RID m_menu_rid = 0;
    // The garage: this runtime's own vehicles.
    bool m_in_garage = false;   // the lobby's menu is the garage's page
    std::vector<Vehicle> m_drafts;      // the garage's, this runtime's alone: what it may send as a build
    int  m_draft = -1;                  // the one the page is on
    bool m_rejected = false;            // the host sent this runtime's build back
    bool m_in_drivers = false;          // the lobby's menu is the host's drivers page
    int  m_drivers_pick = 0;            // ...on that seated driver, in seat order
    struct TuneRow { std::string label, what; size_t index = 0; Fixed step, least, most; };
    std::vector<TuneRow> m_tune_rows;   // the page's rows (GarageRow)
    // The public lobbies (Browse): this runtime's alone, none of it the battle's.
    static constexpr size_t kRows = 7, kListed = 64;   // on a page; asked for
    bool   m_browsing = false, m_fetch = false, m_asked = false;
    size_t m_found_page = 0;
    std::string m_search, m_pick, m_browse_said;
    std::vector<Hosted> m_open;
    std::vector<std::string> m_menu_sent;       // the lines the menu has, as last sent
    size_t   m_menu_lines = 0;
    std::string m_menu_focus;
    int      m_menu_shown = -1;
    bool     m_board_held = false;
    float    m_eye[3] = { 0.0f, 0.0f, 0.0f }, m_at[3] = { 0.0f, 0.0f, 0.0f };
    bool     m_eye_set = false;
    float    m_boom[3] = { 0.0f, 0.0f, 0.0f }, m_at_eased[3] = { 0.0f, 0.0f, 0.0f };   // the boom's eased end and aim
    float    m_boom_to[3] = { 0.0f, 0.0f, 0.0f }, m_at_to[3] = { 0.0f, 0.0f, 0.0f };      // ...and where the last frame had them going
    float    m_clear = 1.0f;                // ...and the eased share of it that is clear
    std::vector<Tube> m_tubes;              // the shells near it (tubesLocked)
    float    m_lift = 0.0f;                 // ...and how far it is swung up over the kart (liftLocked)
    bool     m_ready = false;      // the arena is made (Ready): the lobby is open
    // The look round the kart (lookLocked): how far the boom is swung from
    // behind the kart and raised, by what, and how long it has been let alone.
    float    m_look_yaw = 0.0f, m_look_pitch = 0.0f, m_look_x = 0.0f, m_look_y = 0.0f;
    double   m_look_idle_ms = 0.0;
    unsigned m_look_keys = 0;      // Q is bit 0, E bit 1
    bool     m_look_drag = false;
    double   m_show = -1.0;                  // a guest's drawn tick (showLocked); -1 not yet
    double   m_slack = 0.0;                  // ...and the least lead the newest tick has had on it lately
    uint16_t m_look_button = kLookButton;   // the button the drag is on
    double   m_card_ms = 0.0;
    std::string m_card_text;
};

#endif // KARTPROVIDER_KARTBATTLE_H__
