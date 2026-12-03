#ifndef NETWORKPROVIDER_ROOM_H__
#define NETWORKPROVIDER_ROOM_H__
#include "../../../ontology.h"
#include "Edge.h"

#include <memory>
#include <mutex>
#include <set>
#include <algorithm>
#include <string>
#include <vector>

/*
 * Room -- the HOST end of links, and so the session's authority.
 *
 * One edge per guest runtime (Edge.h), whichever way it arrived: straight
 * from a LinkHub on the same runtime (a native host serving its own site),
 * or dialled out through one (a host that cannot accept connections -- a
 * browser tab, a machine behind NAT -- keeps a control link open to the hub,
 * and dials back once per guest when told to; the hub only splices bytes,
 * LinkHub.h). Either way the nodes are here, their verbs run here, and the
 * order they run in is this runtime's.
 *
 * WHAT A GUEST CAN REACH is what was published, by name -- and by verb, when
 * the publication lists them (`room.Publish(record @record Head Since
 * Follow)`) -- behind the authority layer each published node carries (its
 * Wrapper children on the network scope): a guest binds a surface only if
 * the surface carries the same layer. So a role is not a table here -- a
 * reader is a guest that can bind what readers are given, a writer one that
 * can also fulfil what guards the rest. Everything else in this runtime is
 * out of reach, except through what reaches it here.
 *
 * ONE GUEST PER NAME. A name is what the record authors a guest's lines as
 * and what a directory lists them under, so two links under one name would
 * be one member in every table and two at the socket. The second is refused
 * at the hello; it can come back as somebody else.
 *
 * AND THE LINK IS SYMMETRIC: what a guest publishes on its Peer, this side
 * binds through this Room by the guest's name (`remote.Bind(mail @room
 * <guest>)`) -- the one channel that is that guest's alone.
 */
class Room : public DeletableBase<Room>
{
public:
    WIRE_TYPE_IDENTITY(Room);

    Room()  = default;
    ~Room() { shutdown(); }

    bool Publish(const std::string& name, ETCS::RID rid, std::set<std::string> verbs = {})
    {
        const bool ok = exports_.Publish(name, rid, verbs);
        if (ok) ETCS_LOG("Room", "published '" << name << "' -> RID:" << rid << " on RID:" << getRID()
                         << (verbs.empty() ? "" : " (" + std::to_string(verbs.size()) + " verb(s))"));
        return ok;
    }
    bool Unpublish(const std::string& name) { return exports_.Unpublish(name); }
    void SetName(const std::string& n) { if (!n.empty()) name_ = n; }
    /*
     * Who may link at all, judged at the hello on what the guest proved:
     * `anyone` (the default: a local identity is a key, and that is enough to
     * be told apart), `registered` (a chain to a root), or `guild` (registered
     * under this loader's own active key). A refused guest is told why.
     */
    bool Admit(const std::string& bar)
    {
        const int v = bar == "anyone" ? 0 : bar == "registered" ? 1 : bar == "guild" ? 2 : -1;
        if (v < 0) { ETCS_LOG("Room", "Admit: anyone, registered or guild -- not '" << bar << "'"); return false; }
        admit_.store(v);
        ETCS_LOG("Room", "'" << name_ << "' admits " << bar);
        return true;
    }

    /*
     * A ROOM FOR NAMED IDENTITIES: once any ACE identity is allowed, a guest
     * links only if it is a registered key certified by one of them -- a
     * member's loader, or a browser tab that member lent its standing to
     * (core/Trust.h: the ACE identity is the
     * identity that certified the key). Every agreeing runtime of one
     * identity is one guest's worth of admission; a stranger is not let in to
     * be refused later.
     */
    bool Allow(const std::string& ace)
    {
        uint8_t a[32];
        if (ace.size() != 64 || !etcs_link::unhex(ace, a, 32))
        { ETCS_LOG("Room", "Allow: an ACE identity is 64 hex digits (Who's last word)"); return false; }
        std::lock_guard<std::mutex> lock(mu_);
        allowed_.insert(etcs_link::hex(a, 32));
        ETCS_LOG("Room", "'" << name_ << "' allows ACE identity " << ace.substr(0, 16));
        return true;
    }

    // A guest's socket, from any source: said hello to, then an edge.
    void AcceptChannel(int fd)
    {
        if (fd < 0) return;
        if (stopping_.load()) { ::close(fd); return; }
        threads_.start([this, fd]()
        {
            // A name already linked here is refused -- unless the same key is
            // coming back for it (a page reloaded, a link dropped): then the old
            // link goes, and the new one is that guest.
            etcs_link::Link link;
            std::shared_ptr<etcs_link::Edge> stale;
            const auto refuse = [this, &link, &stale](const ETCS::Peer& who) -> std::string {
                const int bar = admit_.load();
                if (bar >= 1 && !who.registered) return "'" + name_ + "' admits registered identities only";
                if (bar >= 2 && !who.guild) return "'" + name_ + "' admits its own guild only";
                {
                    std::lock_guard<std::mutex> lock(mu_);
                    if (!allowed_.empty() && (!who.registered || !allowed_.count(etcs_link::hex(who.ace, 32))))
                        return "'" + name_ + "' admits the identities it allows only";
                }
                auto old = edgeOf(link.far_name);
                if (!old) return std::string();
                if (std::memcmp(old->far().key, who.key, 32) == 0) { stale = old; return std::string(); }
                return "'" + link.far_name + "' is already linked here, by another key";
            };
            if (!etcs_link::hello_accept(fd, name_, link, refuse)) { ::close(fd); return; }
            if (stale) { stale->stop(); ETCS_LOG("Room", "'" << link.far_name << "' came back: its old link is closed."); }
            auto e = std::make_shared<etcs_link::Edge>(fd, getArena(), false, link, &exports_);
            {
                std::lock_guard<std::mutex> lock(mu_);
                if (ending()) return;                  // e's destructor closes fd
                reapLocked();
                edges_.insert(e);
            }
            ETCS_LOG("Room", "'" << link.far_name << "' linked to RID:" << getRID() << ", " << etcs_link::describe(link.far));
            e->start();
        });
    }

    /*
     * Host THROUGH a hub at `url` (wss://site/link/<room>), for a runtime that
     * cannot listen. The control link is `<url>/host`; each "open <id>" on it
     * is a guest waiting, and dialling `<url>/accept/<id>` becomes that guest's
     * socket.
     *
     * THE CONTROL LINK HEALS. A hub holds nothing of a room but who hosts it,
     * so when the link to it is lost -- the site restarted, a network
     * dropped -- this room dials `<url>/host` again, the wait between tries
     * doubling from a second to half a minute, until it hosts there again or
     * the room goes. Its guests' links went with the hub's; they dial again
     * too (Peer), and are asked for here as before. A hub that has not yet
     * seen the old link go refuses the new one, which is one more try.
     */
    bool HostVia(const std::string& url, bool insecure)
    {
        std::string err;
        const int fd = etcs_ws::link_dial(url + "/host", insecure, err);
        if (fd < 0) { ETCS_LOG("Room", "HostVia " << url << ": " << err); return false; }
        via_url_ = url;
        ETCS_LOG("Room", "hosting through " << url << " (RID:" << getRID() << ")");
        threads_.start([this, fd, url, insecure]()
        {
            int ctl = fd;
            while (true)
            {
                control(ctl, url, insecure);
                if (ending()) return;
                ETCS_LOG("Room", "lost its control link to " << url << " -- hosting there again.");
                ctl = -1;
                int wait_ms = 1000;
                for (int tries = 1; ctl < 0; ++tries)
                {
                    for (int waited = 0; waited < wait_ms; waited += 250)
                    {
                        if (ending()) return;
                        std::this_thread::sleep_for(std::chrono::milliseconds(250));
                    }
                    std::string why;
                    ctl = etcs_ws::link_dial(url + "/host", insecure, why);
                    if (ctl >= 0) { ETCS_LOG("Room", "hosting through " << url << " again (try " << tries << ")."); break; }
                    wait_ms = std::min(wait_ms * 2, 30000);
                    ETCS_LOG("Room", "hosting through " << url << " (try " << tries << "): " << why
                             << " -- again in " << wait_ms / 1000 << " s.");
                }
            }
        });
        return true;
    }

    // The live link to the guest of that name, if any (Remote.h).
    std::shared_ptr<etcs_link::Edge> edgeOf(const std::string& guest)
    {
        std::lock_guard<std::mutex> lock(mu_);
        reapLocked();
        for (auto& e : edges_) if (e->farName() == guest) return e;
        return nullptr;
    }
    // Ends the link to that guest; they can come back.
    bool Drop(const std::string& guest)
    {
        auto e = edgeOf(guest);
        if (!e) return false;
        e->stop();
        ETCS_LOG("Room", "'" << guest << "' dropped from '" << name_ << "'.");
        return true;
    }
    // Every guest's name, for whoever keeps a roster.
    std::vector<std::string> guests()
    {
        std::lock_guard<std::mutex> lock(mu_);
        reapLocked();
        std::vector<std::string> out;
        for (auto& e : edges_) out.push_back(e->farName());
        return out;
    }

    void Info()
    {
        std::lock_guard<std::mutex> lock(mu_);
        reapLocked();
        ETCS_LOG("Room", "RID:" << getRID() << " '" << name_ << "' guests:" << edges_.size()
                 << (via_url_.empty() ? "" : " via:" + via_url_));
        for (auto& [n, x] : exports_.snapshot()) ETCS_LOG("Room", "  " << n << " -> RID:" << x.rid);
        for (auto& e : edges_)
            ETCS_LOG("Room", "  guest '" << e->farName() << "' channels:" << e->channels() << ", " << etcs_link::describe(e->far()));
    }

    bool DeleteConcrete() override
    {
        shutdown();
        std::string key = getSourceModule().toString() + ":" + getSourceTag().toString();
        return ETCS::DestroyEvent{ key.c_str(), this }();
    }

private:
    // WHAT ENDS THIS ROOM'S OWN LOOPS: its own stop, or the end every link hears [Pumps::links(): this
    // module's exit, then the root's terminate -- SIGTERM]. A link is not a call, so no caller's context
    // reaches these threads; they heard only stopping_, which ~Room and Delete raise and an exit does not
    // reach first. So after SIGTERM the process stayed up and HostVia went on re-hosting [2026-12-02: a
    // dying keeper took its room name back from its own replacement, 3 s ahead of it].
    bool ending() const { return stopping_.load() || etcs_ws::Pumps::links().isTerminated(); }

    // One control link, for as long as it lasts: each guest it says is
    // waiting is dialled for and taken (AcceptChannel).
    void control(int fd, const std::string& url, bool insecure)
    {
        std::string msg;
        while (!ending())
        {
            if (!etcs_ws::wait_fd(fd, POLLIN, 250)) { if (!ending()) continue; break; }
            if (!etcs_ws::recv_frame(fd, msg, 5000)) break;
            if (msg.compare(0, 5, "open ") != 0) continue;
            std::string e;
            const int ch = etcs_ws::link_dial(url + "/accept/" + msg.substr(5), insecure, e);
            if (ch < 0) { ETCS_LOG("Room", "accept: " << e); continue; }
            AcceptChannel(ch);
        }
        ::close(fd);
        ETCS_LOG("Room", "control link to " << url << " closed.");
    }

    void reapLocked()
    {
        for (auto it = edges_.begin(); it != edges_.end(); )
            it = (*it)->isOpen() ? std::next(it) : edges_.erase(it);
    }
    void shutdown()
    {
        stopping_.store(true);
        std::set<std::shared_ptr<etcs_link::Edge>> edges;
        { std::lock_guard<std::mutex> lock(mu_); edges.swap(edges_); }
        for (auto& e : edges) e->stop();
        threads_.wait();
    }

    std::mutex                                    mu_;
    etcs_link::Exports                            exports_;
    std::set<std::shared_ptr<etcs_link::Edge>>    edges_;
    std::string                                   name_ = "room";
    std::string                                   via_url_;
    std::atomic<bool>                             stopping_{ false };
    std::atomic<int>                              admit_{ 0 };      // 0 anyone, 1 registered, 2 guild
    std::set<std::string>                         allowed_;         // ACE identities, hex; empty: Admit alone decides
    etcs_link::Threads                            threads_;
};

#endif // NETWORKPROVIDER_ROOM_H__
