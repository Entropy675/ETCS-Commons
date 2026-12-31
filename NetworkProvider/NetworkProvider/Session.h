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
 *   Listed(0|1)            whether that listing carries `open`: whether anyone
 *                          may find what is hosted here
 *   Join(<name> @lobby @peer)  links that peer to the session of that name, or
 *                          with no name to the one Seek named
 *   Reach(@peer <path>)    links that peer to <path> on the first site's server,
 *                          for a room that is not met through a hall
 *
 * The entities are the script's own: what a room publishes and what a guest
 * binds of it is no business of this.
 *
 * WHERE THE HALL IS: a Lobby published as `hall` in a room called `hall` on a
 * site's LinkHub. The sites are its children, tried in this order: this
 * machine's own, in case there is a server here to connect to, then those the
 * environment names (ETCS_HUBS, "<address> [insecure], ..."), then AddSite's.
 * In a page the first is the server the page came from, and there is no
 * environment.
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
    // Whom to join, for a script that is to join whoever it is told to.
    bool Seek(const std::string& n)
    {
        if (!word(n)) return false;
        std::lock_guard<std::mutex> lock(mu_);
        sought_ = n;
        return true;
    }
    std::string Sought() const { std::lock_guard<std::mutex> lock(mu_); return sought_; }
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
    // A room on a site's server by its path (a LinkHub's prefix and its name),
    // tried on the sites in their turn: in a page, the server it came from.
    bool Reach(ETCS::RID peer, const std::string& path, const ETCS::SignalContext& ctx, std::string& said)
    {
        Peer* p = etcs_link::as<Peer>(peer, "Peer");
        if (!p || path.empty()) { said = "a Peer and a path are needed"; return false; }
        p->SetName(Name());
        for (const auto& [hub, insecure] : sites())
        {
            if (ctx.isInterrupted() || ctx.isTerminated()) { said = "interrupted"; return false; }
            // A site is named by its hub, `<server>/link`.
            const size_t cut = hub.rfind('/');
            ETCS::Buffer at;
            at << hub.substr(0, cut) + "/" + path;
            if (insecure) at << std::string("insecure");
            if (p->Open(at, ctx)) { said = path; return true; }
        }
        said = "no server answered at " + path;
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
        {
            std::lock_guard<std::mutex> lock(mu_);
            lobby_ = lobby; hosted_ = me + " " + address; tags_ = tags;
        }
        if (!list(lobby, listing, ctx))
        {
            std::lock_guard<std::mutex> lock(mu_);
            hosted_.clear();   // nothing is hosted: Listed has nothing to say of it
            said = "the hall does not take '" + me + "'";
            return false;
        }
        r->SetName(me);
        r->HostVia(address, insecure);
        said = address;
        // Listed again on every later opening of the hall's link.
        if (auto e = hallEdge(lobby))
            e->onOpened([self = getRID()]
            {
                const ETCS::LifetimeHold live = ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), self);
                if (!live) return;
                if (Session* s = etcs_link::as<Session>(self, "Session")) s->relist(ETCS::SignalContext{});
            });
        return true;
    }
    // What is hosted here is on the public list (the tag `open`) or off it. The
    // hall forgets how full a name is when it is listed again, so whoever counts
    // the seats says them after. False while nothing is hosted.
    bool Listed(bool listed, const ETCS::SignalContext& ctx)
    {
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (hosted_.empty()) return false;
            std::string tags;
            std::istringstream in(tags_);
            for (std::string t; in >> t; ) if (t != "open") tags += t + " ";
            if (listed) tags += "open";
            tags_ = tags;
        }
        return relist(ctx);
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
    // The hosted name listed again, with the tags it has now: those changed, or a
    // hall that forgot it. Tags that change while they are being said are said again.
    bool relist(const ETCS::SignalContext& ctx)
    {
        for (;;)
        {
            ETCS::RID   lobby = 0;
            std::string listing, tags;
            {
                std::lock_guard<std::mutex> lock(mu_);
                if (hosted_.empty()) return false;
                lobby = lobby_;
                tags = tags_;
                listing = hosted_ + " " + tags;
            }
            if (!list(lobby, listing, ctx)) return false;
            std::lock_guard<std::mutex> lock(mu_);
            if (tags == tags_) return true;
        }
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
#if defined(__EMSCRIPTEN__)
            add(etcs_ws::page_origin() + "/link", false);
#else
            add("ws://127.0.0.1:8080/link", false);
            add("wss://127.0.0.1:8443/link", true);
#endif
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
    std::string        name_, hub_, sought_;
    std::string        hosted_, tags_;     // what Host listed: "<name> <address>", and its tags
    ETCS::RID          lobby_ = 0;
    bool               insecure_ = false;
    std::mutex         made_mu_;
    bool               made_ = false;      // the sites it starts with
    std::atomic<uint64_t> turns_{ 0 };     // Sites made so far
};

#endif // NETWORKPROVIDER_SESSION_H__
