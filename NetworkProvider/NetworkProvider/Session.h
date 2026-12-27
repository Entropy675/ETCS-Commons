#ifndef NETWORKPROVIDER_SESSION_H__
#define NETWORKPROVIDER_SESSION_H__
#include "../../../ontology.h"
#include "Lobby.h"
#include "Peer.h"
#include "Remote.h"
#include "Room.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

/*
 * Site -- one server a Session may find its hall on: the address of its hub,
 * and whether its certificate is taken unchecked. A child of the Session,
 * tried in turn: a list of children is in the order of their RIDs unless their
 * type has one of its own, so the turn is kept here.
 */
class Site : public LifecycleBase<Site>
{
public:
    WIRE_TYPE_IDENTITY(Site);
    Site() = default;
    Site(std::string hub, bool insecure, uint64_t turn) : hub_(std::move(hub)), insecure_(insecure), turn_(turn) {}
    bool operator<(const Site& o) const { return turn_ < o.turn_; }
    const std::string& Hub() const { return hub_; }
    bool Insecure() const { return insecure_; }
    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "NetworkProvider:Site", this }(); }
private:
    std::string hub_;
    bool        insecure_ = false;
    uint64_t    turn_     = 0;
};

/*
 * Session -- what a runtime needs to say to be found by others and to find
 * them: its name, the server whose hall it meets them in, and the address of
 * the session it hosts. A script cannot make a name or an address up, so they
 * are kept here.
 *
 *   Hall(@peer @lobby)     links that peer to the first site whose hall
 *                          answers, and makes `lobby` its surface
 *   Host(@room @lobby ...) hosts that room under a fresh address there, and
 *                          lists it in the hall with the tags given
 *   Join(<name> @lobby @peer)  links that peer to the session of that name
 *
 * The entities are the script's own: what a room publishes and what a guest
 * binds of it is no business of this.
 *
 * WHERE THE HALL IS: a Lobby published as `hall` in a room called `hall` on a
 * site's LinkHub. The sites are its children, tried in this order: this
 * machine's own, in case there is a server here to connect to, then those the
 * environment names (ETCS_HUBS, "<address> [insecure], ..."), then AddSite's.
 *
 * A hall forgets a name with the link it came over, so when the link to the
 * hall is lost and back, what is hosted is listed again.
 */
class Session : public LifecycleBase<Session>
{
public:
    WIRE_TYPE_IDENTITY(Session);

    bool SetName(const std::string& n)
    {
        if (!word(n)) return false;
        std::lock_guard<std::mutex> lock(mu_);
        name_ = n;
        return true;
    }
    // Made up the first time it is asked for, if none was given.
    std::string Name()
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (name_.empty()) name_ = "guest-" + token().substr(0, 6);
        return name_;
    }
    bool AddSite(std::string hub, bool insecure)
    {
        sites();
        return add(std::move(hub), insecure);
    }

    bool Hall(ETCS::RID peer, ETCS::RID lobby, const ETCS::SignalContext& ctx, std::string& said)
    {
        Peer*  p = etcs_link::as<Peer>(peer, "Peer");
        Lobby* l = etcs_link::as<Lobby>(lobby, "Lobby");
        if (!p || !l) { said = "a Peer and a Lobby are needed"; return false; }
        p->SetName(Name());
        for (const auto& [hub, insecure] : sites())
        {
            if (ctx.isInterrupted() || ctx.isTerminated()) { said = "interrupted"; return false; }
            ETCS::Buffer at;
            at << hub + "/hall";
            if (insecure) at << std::string("insecure");
            if (!p->Open(at, ctx)) continue;
            Remote* r = nullptr;
            etcs_link::each_child<Remote>(lobby, "Remote", [&](Remote& x) { r = &x; return false; });
            if (!r) r = l->addTag<Remote>();
            if (!r || !r->Bind("hall", peer, "", ctx)) { p->Close(); continue; }
            std::lock_guard<std::mutex> lock(mu_);
            hub_ = hub; insecure_ = insecure;
            said = hub;
            return true;
        }
        said = "no hall answered";
        return false;
    }
    // `said`: the address it is hosted at.
    bool Host(ETCS::RID room, ETCS::RID lobby, const std::string& tags, const ETCS::SignalContext& ctx, std::string& said)
    {
        Room* r = etcs_link::as<Room>(room, "Room");
        if (!r) { said = "a Room is needed"; return false; }
        std::string address, listing;
        bool        insecure = false;
        const std::string me = Name(), id = token();
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (hub_.empty()) { said = "no hall yet -- Hall first"; return false; }
            address = hub_ + "/" + id;
            insecure = insecure_;
            listing = me + " " + address + " " + tags;
        }
        if (!list(lobby, listing, ctx)) { said = "the hall does not take '" + me + "'"; return false; }
        r->SetName(me);
        r->HostVia(address, insecure);
        said = address;
        // Listed again on every later opening of the hall's link.
        if (auto e = hallEdge(lobby))
            e->onOpened([lobby, listing] { list(lobby, listing, ETCS::SignalContext{}); });
        return true;
    }
    bool Join(const std::string& name, ETCS::RID lobby, ETCS::RID peer, const ETCS::SignalContext& ctx, std::string& said)
    {
        Peer* p = etcs_link::as<Peer>(peer, "Peer");
        ETCS::Entity* l = ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), lobby);
        if (!p || !l) { said = "a Lobby and a Peer are needed"; return false; }
        ETCS::Buffer io;
        io << name;
        l->call(ETCS::Buffer("Lobby.Resolve"), io, ctx);
        std::string address;
        io >> address;
        if (address.empty()) { said = "nobody is '" + name + "' there"; return false; }
        bool insecure = false;
        {
            std::lock_guard<std::mutex> lock(mu_);
            // Unchecked is this session's own word on its hall's server, and
            // holds for no other address the hall may give.
            insecure = insecure_ && !hub_.empty() && address.compare(0, hub_.size() + 1, hub_ + "/") == 0;
        }
        p->SetName(Name());
        ETCS::Buffer at;
        at << address;
        if (insecure) at << std::string("insecure");
        said = p->Open(at, ctx) ? address : "'" + name + "' did not answer at " + address;
        return p->IsOpen();
    }
    std::string Hub() const { std::lock_guard<std::mutex> lock(mu_); return hub_; }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "NetworkProvider:Session", this }(); }

private:
    static bool word(const std::string& s)
    {
        return !s.empty() && s.size() <= 64
            && s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") == std::string::npos;
    }
    static std::string token()
    {
        uint64_t t = 0;
        etcs_ws::random_bytes(&t, sizeof t);
        char s[17];
        std::snprintf(s, sizeof s, "%016llx", static_cast<unsigned long long>(t));
        return s;
    }
    // The verb as anyone says it: here, or on the far hall when `lobby` is a
    // surface of one.
    static bool list(ETCS::RID lobby, const std::string& listing, const ETCS::SignalContext& ctx)
    {
        ETCS::Entity* l = ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), lobby);
        if (!l) return false;
        ETCS::Buffer io;
        io.writeString(listing.c_str());
        l->call(ETCS::Buffer("Lobby.Advertise"), io, ctx);
        bool ok = false;
        io >> ok;
        return ok;
    }
    static std::shared_ptr<etcs_link::Edge> hallEdge(ETCS::RID lobby)
    {
        std::shared_ptr<etcs_link::Edge> e;
        etcs_link::each_child<Remote>(lobby, "Remote", [&](Remote& r) { e = r.edge(); return false; });
        return e;
    }
    bool add(std::string hub, bool insecure)
    {
        while (!hub.empty() && hub.back() == '/') hub.pop_back();
        etcs_ws::Url u;
        return etcs_ws::Url::parse(hub, u) && addTag<Site>(hub, insecure, turns_.fetch_add(1));
    }
    std::vector<std::pair<std::string, bool>> sites()
    {
        std::vector<std::pair<std::string, bool>> all;
        std::lock_guard<std::mutex> lock(made_mu_);
        if (!made_)
        {
            made_ = true;
            add("ws://127.0.0.1:8080/link", false);
            add("wss://127.0.0.1:8443/link", true);
            const char* env = std::getenv("ETCS_HUBS");
            std::istringstream list(env ? env : "");
            for (std::string one; std::getline(list, one, ','); )
            {
                std::istringstream w(one);
                std::string hub, how;
                w >> hub >> how;
                if (!hub.empty()) add(hub, how == "insecure");
            }
        }
        etcs_link::each_child<Site>(getRID(), "Site", [&](Site& s) { all.emplace_back(s.Hub(), s.Insecure()); return true; });
        return all;
    }

    mutable std::mutex mu_;
    std::string        name_, hub_;
    bool               insecure_ = false;
    std::mutex         made_mu_;
    bool               made_ = false;      // the sites it starts with
    std::atomic<uint64_t> turns_{ 0 };     // Sites made so far
};

#endif // NETWORKPROVIDER_SESSION_H__
