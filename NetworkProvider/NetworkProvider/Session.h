#ifndef NETWORKPROVIDER_SESSION_H__
#define NETWORKPROVIDER_SESSION_H__
#include "../../../ontology.h"
#include "HallQuery.h"
#include "Lobby.h"
#include "Peer.h"
#include "Remote.h"
#include "Room.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <cstdio>
#include <mutex>
#include <cstdlib>
#include <random>
#include <sstream>
#include <string>
#include <vector>

/*
 * Session -- the words a page fills its session scripts in with, kept by the
 * runtime instead: for a runtime with no page (a window, a terminal).
 *
 * A page hosts and joins by filling in NetworkProvider/scripts/session_host.
 * etcs and session_join.etcs -- {{name}}, {{id}}, {{hub}}, {{owner}} -- and
 * running them; a script cannot make a word up, so a native runtime had no
 * way in but typing them. A Session holds them: this runtime's NAME in the
 * hall (made up, as a page makes one, until it is given one), the HUB its
 * hall is on, the session's ID (minted at Host, as the page mints one) and
 * the session PICKED from the hall to join (Pick, a query on the hall's
 * mirror).
 *
 * THE HUB IS WHICHEVER SCOPE ANSWERS. A page's hub is its own site's; a
 * runtime with no page has SCOPES, nearest first, and Hall links the first
 * whose hall answers -- and Host and Join then go through that one, where
 * the hall lists them:
 *
 *   ETCS_HUBS          what this machine's environment names first (a hub on
 *                      the local network: "wss://192.168.1.20:8445/link
 *                      insecure", several comma-separated)
 *   this machine       a local site (scripts/run_website.etcs, ws://:8080;
 *                      run_tls_website.etcs, wss://:8443) or a game's own
 *                      server (serve_kart.etcs, wss://:8445) -- their own
 *                      certificate, so `insecure`, on 127.0.0.1 only
 *   the site           wss://anticurrententropy.com/link -- whose hall links
 *                      only a loader signed under ACE's root (a local site's
 *                      takes this machine's own signatures)
 *
 * AddHub puts another scope last, SetHub makes one the only one; Hubs says
 * them, the one in use marked. The
 * verbs are the templates' lines that need those words, done here on the
 * entities the script made and handed in; the rest of each template --
 * spawning, publishing, the streams -- stays a script
 * (KartProvider/scripts/kart_online_*.etcs).
 *
 *   SetHub <ws[s]://site/link> [insecure]   AddHub <...> [insecure]   Hubs
 *   SetName <name|auto>   Name
 *   Hall <peer>                     that peer linked to the first scope's hall that answers: "ok <hub>"
 *   Host <game> <room> <hall>       the room named, the game hosting there and listed in the hall, the room hosted via the hub
 *   Pick <lobby> <query...>         the first entry the query picks (HallQuery.h) that is not this runtime's own
 *   Join <game> <peer> <rfar>       the peer linked to the picked session, rfar bound to its game, the game joining it
 *   Invite <page>                   the address a browser joins the hosted session at: <site>/<page>/?s=<id>&owner=<name>
 *   Info                            "<name> <hub> <id|-> <owner|->"
 *
 * Each answers "ok ..." or "refused: <why>". THE GAME IS REACHED BY ITS OWN
 * VERBS (Host, Join -- ontology/Trace.h's), so any game the session scripts
 * serve is served the same; the network's own types are this module's.
 */
class Session : public DeletableBase<Session>
{
public:
    WIRE_TYPE_IDENTITY(Session);
    static constexpr const char* kSiteHub = "wss://anticurrententropy.com/link";

    Session()
    {
        // The scopes as made: the environment's, this machine's, the site.
        if (const char* env = std::getenv("ETCS_HUBS"))
        {
            std::string all = env;
            size_t at = 0;
            while (at <= all.size())
            {
                const size_t c = all.find(',', at);
                std::istringstream one(all.substr(at, c == std::string::npos ? std::string::npos : c - at));
                std::string url, flag;
                if (one >> url) { one >> flag; addLocked(url, flag == "insecure"); }
                if (c == std::string::npos) break;
                at = c + 1;
            }
        }
        addLocked("ws://127.0.0.1:8080/link", false);
        addLocked("wss://127.0.0.1:8443/link", true);
        addLocked("wss://127.0.0.1:8445/link", true);
        addLocked(kSiteHub, false);
        hub_ = hubs_.front().url; insecure_ = hubs_.front().insecure;
    }

    // The only scope: this hub.
    std::string SetHub(const std::string& url, bool insecure)
    {
        const std::string u = clean(url);
        if (u.empty()) return "refused: a hub is ws[s]://<site>/<path>";
        std::lock_guard<std::mutex> lock(mu_);
        hubs_.clear();
        addLocked(u, insecure);
        hub_ = u; insecure_ = insecure;
        return "ok";
    }
    // Another scope, tried after those there are.
    std::string AddHub(const std::string& url, bool insecure)
    {
        const std::string u = clean(url);
        if (u.empty()) return "refused: a hub is ws[s]://<site>/<path>";
        std::lock_guard<std::mutex> lock(mu_);
        if (hubs_.size() >= 16) return "refused: sixteen scopes is enough";
        addLocked(u, insecure);
        return "ok";
    }
    // "<* in use|-> <url> [insecure]" a scope, in the order they are tried.
    std::string Hubs()
    {
        std::lock_guard<std::mutex> lock(mu_);
        std::string out;
        for (const Scope& h : hubs_) out += std::string(h.url == hub_ ? "* " : "- ") + h.url + (h.insecure ? " insecure" : "") + "\n";
        return out;
    }
    std::string SetName(const std::string& n)
    {
        const std::string name = n == "auto" ? madeUp() : n;
        if (!validName(name)) return "refused: a name is 1 to 24 of letters, digits, - and _";
        std::lock_guard<std::mutex> lock(mu_);
        name_ = name;
        return "ok";
    }
    std::string Name() { return name(); }

    // The hall, on that peer: what chess_hall.etcs's first lines are -- at
    // the first scope whose hall answers, which is then the hub. "ok <hub>".
    std::string Hall(ETCS::RID peer)
    {
        Peer* p = as<Peer>(peer);
        if (!p) return "refused: not a Peer";
        std::vector<Scope> scopes;
        { std::lock_guard<std::mutex> lock(mu_); scopes = hubs_; }
        p->SetName(name());
        for (const Scope& h : scopes)
        {
            if (!p->Connect(h.url + "/hall", h.insecure)) continue;
            { std::lock_guard<std::mutex> lock(mu_); hub_ = h.url; insecure_ = h.insecure; }
            watchHall(peer, p);
            ETCS_LOG("Session", "the hall at " << h.url);
            return "ok " + h.url;
        }
        return "refused: no hall answered at any of " + std::to_string(scopes.size()) + " hub(s) (Hubs says which)";
    }
    // session_host.etcs's lines with words in them: the room named, the game
    // hosting under a fresh id (and so listed in `hall` under it), the room
    // hosted through the hub at <hub>/<id>. The room is spawned and its game
    // published by the script, before.
    std::string Host(ETCS::RID game, ETCS::RID room, ETCS::RID hall, const ETCS::SignalContext& ctx)
    {
        Room* r = as<Room>(room);
        if (!r) return "refused: not a Room";
        if (!entity(game)) return "refused: no game";
        const std::string me = name(), id = mintId();
        r->SetName(me);
        tell(game, "Host", me + " " + std::to_string(hall) + " " + id, ctx);
        { std::lock_guard<std::mutex> lock(mu_); hosting_ = game; }
        const std::string url = hub() + "/" + id;
        if (!r->HostVia(url, insecure())) return "refused: could not host through " + url;
        { std::lock_guard<std::mutex> lock(mu_); id_ = id; owner_ = me; }
        ETCS_LOG("Session", "'" << me << "' hosting at " << url);
        return "ok " + id;
    }
    // The session to join: the first the query picks on `lobby` (the hall's
    // mirror) that has an id and is not this runtime's own.
    std::string Pick(ETCS::RID lobby, const std::string& query)
    {
        Lobby* l = as<Lobby>(lobby);
        if (!l) return "refused: not a Lobby";
        std::vector<hall_query::Entry> picked;
        const hall_query::Query q = hall_query::parse(query);
        if (!hall_query::select(l->Listing(""), q, picked)) return "refused: " + q.bad;
        const std::string me = name();
        for (const hall_query::Entry& e : picked)
        {
            if (e.words.size() < 3 || e.words[0] == me || e.words[2] == "-") continue;
            std::lock_guard<std::mutex> lock(mu_);
            owner_ = e.words[0]; id_ = e.words[2];
            return "ok " + owner_ + " " + id_;
        }
        return "refused: nothing in the hall matches";
    }
    // session_join.etcs's lines with words in them: the peer named and linked
    // to the picked session, `rfar` (a Remote under the game's surface) bound
    // to its game, and the game joining it. The streams are the script's,
    // after.
    std::string Join(ETCS::RID game, ETCS::RID peer, ETCS::RID rfar, const ETCS::SignalContext& ctx)
    {
        Peer* p = as<Peer>(peer);
        Remote* r = as<Remote>(rfar);
        if (!p || !r) return "refused: not a Peer and a Remote";
        if (!entity(game)) return "refused: no game";
        std::string id, owner;
        { std::lock_guard<std::mutex> lock(mu_); id = id_; owner = owner_; }
        const std::string me = name();
        if (id.empty() || owner.empty() || owner == me) return "refused: nothing picked to join (Pick first)";
        const std::string url = hub() + "/" + id;
        p->SetName(me);
        if (!p->Connect(url, insecure())) return "refused: no link to " + owner + "'s session at " + url;
        if (!r->Bind("game", peer, "", &ctx)) return "refused: " + owner + "'s session has no game to bind";
        tell(game, "Join", me + " " + owner, ctx);
        ETCS_LOG("Session", "'" << me << "' in " << owner << "'s session at " << url);
        return "ok " + owner + " " + id;
    }
    // Where a browser joins the session this runtime hosts: the site the hub
    // is on, the game's page there (kart, golf), the page's own ?s=&owner=.
    std::string Invite(const std::string& page)
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (id_.empty() || owner_ != name_) return "refused: hosting nothing";
        if (page.empty() || page.find_first_of(" /?&#") != std::string::npos) return "refused: a page is a word (kart, golf)";
        const bool tls = hub_.compare(0, 6, "wss://") == 0;
        const size_t host_at = tls ? 6 : 5;
        const std::string site = hub_.substr(host_at, hub_.find('/', host_at) - host_at);
        return std::string(tls ? "https://" : "http://") + site + "/" + page + "/?s=" + id_ + "&owner=" + name_;
    }
    std::string Info()
    {
        std::lock_guard<std::mutex> lock(mu_);
        return name_ + " " + hub_ + " " + (id_.empty() ? "-" : id_) + " " + (owner_.empty() ? "-" : owner_);
    }

    ~Session() { alive_->store(false); }   // a callback left on a Peer finds it gone

    bool DeleteConcrete() override
    {
        unwatchHall();
        std::string key = getSourceModule().toString() + ":" + getSourceTag().toString();
        return ETCS::DestroyEvent{ key.c_str(), this }();
    }

    static bool validName(const std::string& n)
    {
        if (n.empty() || n.size() > 24) return false;
        for (char c : n) if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_')) return false;
        return true;
    }

private:
    struct Scope { std::string url; bool insecure = false; };
    static std::string clean(std::string u)
    {
        while (!u.empty() && u.back() == '/') u.pop_back();
        if ((u.compare(0, 5, "ws://") != 0 && u.compare(0, 6, "wss://") != 0) || u.find_first_of(" \t\n,") != std::string::npos
            || u.size() < 8 || u.size() > 160)
            return std::string();
        return u;
    }
    void addLocked(const std::string& url, bool insecure)
    {
        const std::string u = clean(url);
        if (u.empty()) return;
        for (const Scope& h : hubs_) if (h.url == u) return;
        hubs_.push_back(Scope{ u, insecure });
    }
    std::string name()   { std::lock_guard<std::mutex> lock(mu_); if (name_.empty()) name_ = madeUp(); return name_; }
    std::string hub()    { std::lock_guard<std::mutex> lock(mu_); return hub_; }
    bool        insecure() { std::lock_guard<std::mutex> lock(mu_); return insecure_; }

    static ETCS::Entity* entity(ETCS::RID rid)
    {
        return rid ? ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), rid) : nullptr;
    }
    template <class T> static T* as(ETCS::RID rid) { return dynamic_cast<T*>(entity(rid)); }
    // A verb of another module's entity, by its own tag, as a script says it.
    static std::string tell(ETCS::RID rid, const char* verb, const std::string& arg, const ETCS::SignalContext& ctx)
    {
        ETCS::Entity* e = entity(rid);
        if (!e) return std::string();
        ETCS::Buffer a;
        a.writeString(arg.c_str());
        try { e->call(ETCS::Buffer((e->getSourceTag().toString() + "." + verb).c_str()), a, ctx); }
        catch (...) { return std::string(); }
        return a.toString();
    }
    // As a page makes one up (session_page.js): two words and a number.
    static std::string madeUp()
    {
        static const char* const a[] = { "amber", "brisk", "calm", "deep", "eager", "fern", "gold", "hazy", "ivory", "jade", "keen", "lunar",
                                         "mossy", "north", "opal", "plum", "quiet", "rusty", "sly", "tidal", "umber", "vivid", "wild", "zesty" };
        static const char* const b[] = { "otter", "heron", "lynx", "wren", "moth", "finch", "badger", "newt", "crane", "fox", "marten", "owl",
                                         "raven", "seal", "stoat", "swift", "toad", "vole", "yak", "gecko", "ibis", "koi", "lark", "mole" };
        std::random_device rd;
        return std::string(a[rd() % 24]) + "-" + b[rd() % 24] + "-" + std::to_string(10 + rd() % 90);
    }
    static std::string mintId()
    {
        std::random_device rd;
        char out[17];
        std::snprintf(out, sizeof out, "%08x%08x", static_cast<unsigned>(rd()), static_cast<unsigned>(rd()));
        return out;
    }

    /*
     * THE HALL FORGETS A LOST LINK'S LINES (Lobby, EdgeWatch), so when the
     * hall's Peer links again the game this runtime hosts says its line
     * again (Present::Reannounce) -- its own words, on the healed link.
     */
    void watchHall(ETCS::RID peer, Peer* p)
    {
        unwatchHall();
        const int k = p->onRelinked([this, alive = alive_]()
        {
            if (!alive->load()) return;
            ETCS::RID game;
            { std::lock_guard<std::mutex> lock(mu_); game = hosting_; }
            ETCS::Entity* e = entity(game);
            void* pr = e ? e->getInterfacePointer(ETCS::Buffer("Present")) : nullptr;
            if (!pr) return;
            static_cast<Present_*>(pr)->Reannounce();
            ETCS_LOG("Session", "the hall linked again: '" << name() << "' listed there again.");
        });
        std::lock_guard<std::mutex> lock(mu_);
        hall_peer_ = peer; hall_watch_ = k;
    }
    void unwatchHall()
    {
        ETCS::RID peer; int k;
        { std::lock_guard<std::mutex> lock(mu_); peer = hall_peer_; k = hall_watch_; hall_peer_ = 0; hall_watch_ = 0; }
        if (Peer* p = peer ? as<Peer>(peer) : nullptr) p->forgetRelinked(k);
    }

    std::mutex  mu_;
    ETCS::RID   hall_peer_ = 0, hosting_ = 0;    // the hall's Peer (watched), the game hosted
    int         hall_watch_ = 0;
    std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
    std::vector<Scope> hubs_;          // the scopes, nearest first (Hall tries them in order)
    std::string hub_ = kSiteHub;       // ...the one in use
    bool        insecure_ = false;
    std::string name_;                 // made up when first needed, unless given
    std::string id_, owner_;           // the session hosted (owner_ == name_) or picked
};

#endif // NETWORKPROVIDER_SESSION_H__
