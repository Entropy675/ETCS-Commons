#ifndef NETWORKPROVIDER_ROOM_H__
#define NETWORKPROVIDER_ROOM_H__
#include "../../../ontology.h"
#include "Export.h"
#include "Link.h"
#include "Proposal.h"

#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>

/*
 * Publishes -- what a Room and a Peer share: a name for the hello, and their
 * Exports as children.
 */
template <typename Derived>
class Publishes
{
public:
    void SetName(const std::string& n)
    {
        if (n.empty() || n.size() > 64) return;
        std::lock_guard<std::mutex> lock(name_mu_);
        name_ = n;
    }
    std::string Name() const { std::lock_guard<std::mutex> lock(name_mu_); return name_; }

    // A name is published once: again is the same name for something else.
    bool Publish(const std::string& name, ETCS::RID target, std::set<std::string> actions)
    {
        if (name.empty() || !ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), target)) return false;
        Unpublish(name);
        return self().template addTag<Export>(name, target, std::move(actions)) != nullptr;
    }
    bool Unpublish(const std::string& name)
    {
        ETCS::RID gone = 0;
        etcs_link::each_child<Export>(self().getRID(), "Export", [&](Export& x)
        { if (x.Name() != name) return true; gone = x.getRID(); return false; });
        return gone && etcs_link::destroy("NetworkProvider:Export", gone);
    }

protected:
    explicit Publishes(const char* name) : name_(name) {}
    void logExports(const char* who)
    {
        etcs_link::each_child<Export>(self().getRID(), "Export", [&](Export& x)
        {
            std::string verbs;
            for (const std::string& a : x.Actions()) verbs += " " + a;
            ETCS_LOG(who, "  publishes '" << x.Name() << "' RID:" << x.Target() << (verbs.empty() ? " (no action)" : verbs));
            return true;
        });
    }

private:
    Derived& self() { return static_cast<Derived&>(*this); }
    mutable std::mutex name_mu_;
    std::string        name_;
};

/*
 * Door -- one way into a Room that this runtime keeps open itself: a socket
 * file it listens on, or its standing line to a hub that sends it guests. A
 * child of the Room; deleting it closes that way in, and the guests who came
 * by it stay.
 */
class Door : public LifecycleBase<Door>
{
public:
    WIRE_TYPE_IDENTITY(Door);

    // Guests at `path`: each connection is handed to the Room.
    bool Listen(ETCS::RID room, const std::string& path, std::string& err);
    // Guests a hub at `url` has for us (LinkHub.h). Dialled again whenever it
    // is lost, the first time included: a hub may start after its hosts.
    void Hosted(ETCS::RID room, const std::string& url, bool insecure);

    const std::string& where() const { return where_; }
    const std::shared_ptr<etcs_link::Body>& body() const { return body_; }
    void ReleaseConcrete()
    {
        if (body_) body_->forget();
        bell_->stop();
    }
    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "NetworkProvider:Door", this }(); }

private:
    std::string                      where_;
    std::shared_ptr<etcs_link::Bell> bell_ = std::make_shared<etcs_link::Bell>();
    std::shared_ptr<etcs_link::Body> body_;
};

/*
 * Room -- the host end of links: where other runtimes come to reach what is
 * published here. Its children are the whole of it:
 *
 *   Export   what a guest may reach, by name
 *   Link     one per guest, for as long as the guest is linked
 *   Door     a way in that this runtime keeps open
 *   Proposal a script a guest would like run here, waiting or accepted
 *
 * A guest arrives by a LinkHub on a server in this runtime (Host), by a hub
 * on another one when this runtime cannot be dialled (HostVia), or by a
 * socket file on this machine (ListenLocal). However it came, what it asks
 * for runs here, and the order it runs in is this runtime's.
 *
 * WHAT A GUEST REACHES is what is published, behind the wrappers each
 * published entity carries (ontology/Remote.h). So a role is not a table
 * here: a reader is a guest given what readers are given.
 *
 * WHAT A GUEST WANTS BEYOND THAT it proposes, as a script, and the host
 * accepts it or not (Proposal.h). A guest can propose where the Room itself is
 * published for it:
 *
 *     room.Publish(room @room Propose Standing)
 *
 * ONE GUEST PER NAME. The second link saying a name that is linked here is
 * refused at the hello. The name is only what the guest said it is.
 *
 * SYMMETRIC: what a guest publishes on its Peer, this side binds through this
 * Room by the guest's name (Remote.h).
 */
class Room : public LifecycleBase<Room>, public Publishes<Room>
{
public:
    WIRE_TYPE_IDENTITY(Room);
    Room() : Publishes<Room>("room") {}

    // A guest's connection, from wherever it came, and the account the hub
    // that took it was told it is, if it asked (LinkHub.h).
    void Take(std::unique_ptr<etcs_ws::Wire> wire, const std::string& account = std::string())
    {
        Link* l = addTag<Link>();
        if (!l) return;
        l->SetAccount(account);
        l->Serve(getRID(), Name(), std::move(wire),
                 [room = getRID(), link = l->getRID()](const std::string& guest) { return admit(room, link, guest); });
    }
    static void TakeAt(ETCS::RID room, std::unique_ptr<etcs_ws::Wire> wire, const std::string& account = std::string())
    { if (Room* r = etcs_link::as<Room>(room, "Room")) r->Take(std::move(wire), account); }

    // The account of the guest of that name, or nothing.
    std::string Whose(const std::string& guest)
    {
        std::string account;
        etcs_link::each_child<Link>(getRID(), "Link", [&](Link& l)
        {
            if (!l.edge() || !l.edge()->isOpen() || l.edge()->farName() != guest) return true;
            account = l.Account();
            return false;
        });
        return account;
    }

    bool ListenLocal(const std::string& path, std::string& err)
    {
        Door* d = addTag<Door>();
        if (d && d->Listen(getRID(), path, err)) return true;
        if (d) d->Delete();
        return false;
    }
    void HostVia(const std::string& url, bool insecure)
    { if (Door* d = addTag<Door>()) d->Hosted(getRID(), url, insecure); }

    // The live link to the guest of that name, if there is one.
    std::shared_ptr<etcs_link::Edge> edgeOf(const std::string& guest)
    {
        std::shared_ptr<etcs_link::Edge> e;
        etcs_link::each_child<Link>(getRID(), "Link", [&](Link& l)
        {
            if (!l.edge() || !l.edge()->isOpen() || l.edge()->farName() != guest) return true;
            e = l.edge();
            return false;
        });
        return e;
    }
    static constexpr size_t kProposals = 8;   // standing at once, for each guest

    // Takes that script as a Proposal, and waits until the host has decided on
    // it: opened or deleted it, or until `ctx` is raised, as it is when the
    // link it came over is lost. The Proposal goes with that link. This
    // runtime's own needs no one's word, and is not waited for.
    bool Propose(const std::string& name, std::vector<std::string> lines, const ETCS::SignalContext& ctx, std::string& why)
    {
        if (name.empty() || name.size() > 64 || !Proposal::plain(name)) { why = "it needs a plain name of up to 64"; return false; }
        etcs_link::Edge* by = etcs_link::Edge::caller();
        const std::shared_ptr<etcs_link::Bell> decided = by ? std::make_shared<etcs_link::Bell>() : nullptr;
        ETCS::RID rid = 0;
        {
            std::lock_guard<std::mutex> lock(proposing_);
            size_t standing = 0;
            bool   taken = false;
            each_proposal([&](Proposal& p)
            {
                if (!p.Of(by)) return true;
                ++standing;
                taken = taken || p.Name() == name;
                return true;
            });
            // Not replaced: what the host has read is what it accepts.
            if (taken) { why = "'" + name + "' stands here already"; return false; }
            if (by && standing >= kProposals) { why = std::to_string(standing) + " stand here already"; return false; }
            const size_t n = lines.size();
            // The host may see it and delete it before this returns, so what
            // comes back is not read. It is looked up like any other: one that
            // is no longer there has been decided on.
            if (!addTag<Proposal>(name, std::move(lines), by ? by->shared_from_this() : nullptr, decided))
            { why = "it could not be made"; return false; }
            if (!by) return true;
            each_proposal([&](Proposal& p)
            { if (!p.Of(by) || p.Name() != name) return true; rid = p.getRID(); return false; });
            if (!rid) return true;
            ETCS_LOG("Room", "'" << by->farName() << "' proposes '" << name << "', " << n << " lines, RID:" << rid << ".");
        }
        if (!by->keep("NetworkProvider:Proposal", rid))
        {
            etcs_link::destroy("NetworkProvider:Proposal", rid);
            why = "the link was lost";
            return false;
        }
        etcs_link::Watch raised(ctx, decided);
        decided->wait(-1, 0);
        return true;
    }
    bool Accept(const std::string& guest, const std::string& name)
    {
        const ETCS::RID rid = proposal(guest, name);
        ETCS::Entity*   e   = rid ? ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), rid) : nullptr;
        if (!e) return false;
        ETCS::Buffer yes;
        e->call("Proposal.Open", yes);
        bool ok = false;
        yes >> ok;
        return ok;
    }
    bool Reject(const std::string& guest, const std::string& name)
    {
        const ETCS::RID rid = proposal(guest, name);
        return rid && !etcs_link::Edge::caller() && etcs_link::destroy("NetworkProvider:Proposal", rid);
    }
    // Where the asker's own proposal of that name stands.
    const char* Standing(const std::string& name) const
    {
        const char* at = "none";
        each_proposal([&](Proposal& p)
        {
            if (!p.Of(etcs_link::Edge::caller()) || p.Name() != name) return true;
            at = p.IsOpen() ? "accepted" : "waiting";
            return false;
        });
        return at;
    }
    // Its lines once it is accepted. `guest` is empty for this runtime's own.
    bool Script(const std::string& guest, const std::string& name, std::vector<std::string>& lines) const
    {
        bool open = false;
        each_proposal([&](Proposal& p)
        {
            if (p.By() != guest || p.Name() != name) return true;
            if ((open = p.IsOpen())) lines = p.Lines();
            return false;
        });
        return open;
    }

    // Ends the link to that guest, who may come back.
    bool Drop(const std::string& guest)
    {
        auto e = edgeOf(guest);
        if (e) e->end();
        return e != nullptr;
    }
    // How many are linked. The rest is said in the log.
    size_t Info()
    {
        size_t n = 0;
        ETCS_LOG("Room", "'" << Name() << "' RID:" << getRID());
        logExports("Room");
        etcs_link::each_child<Link>(getRID(), "Link", [&](Link& l)
        {
            if (l.edge() && l.edge()->isOpen())
                ETCS_LOG("Room", "  guest '" << l.edge()->farName() << "'" << (l.Account().empty() ? "" : " account " + l.Account()));
            return true;
        });
        etcs_link::each_child<Door>(getRID(), "Door", [&](Door& d)
        { ETCS_LOG("Room", "  takes guests at " << d.where()); return true; });
        each_proposal([&](Proposal& p)
        {
            ETCS_LOG("Room", "  proposal '" << p.Name() << "' of " << (p.By().empty() ? "ours" : "'" + p.By() + "'")
                     << (p.IsOpen() ? ", accepted" : ", waiting") << " RID:" << p.getRID());
            for (const std::string& line : p.Lines()) ETCS_LOG("Room", "    | " << line);
            return true;
        });
        etcs_link::each_child<Link>(getRID(), "Link", [&](Link& l)
        {
            if (!l.edge() || !l.edge()->isOpen()) return true;
            const etcs_link::Credentials c = l.edge()->who();
            ETCS_LOG("Room", "  guest '" << l.edge()->farName() << "' streams:" << l.edge()->channels()
                     << (c.known ? " uid " + std::to_string(c.uid) + " pid " + std::to_string(c.pid) : std::string()));
            ++n;
            return true;
        });
        return n;
    }

    // The links go first, each waited for, so that nothing of a guest's runs
    // past this.
    bool DeleteConcrete() override
    {
        etcs_link::close_children<Door>(getRID(), "Door");
        etcs_link::close_children<Link>(getRID(), "Link");
        return ETCS::DestroyEvent{ "NetworkProvider:Room", this }();
    }

private:
    template <typename F>
    void each_proposal(F&& each) const { etcs_link::each_child<Proposal>(getRID(), "Proposal", std::forward<F>(each)); }
    ETCS::RID proposal(const std::string& guest, const std::string& name) const
    {
        ETCS::RID rid = 0;
        each_proposal([&](Proposal& p)
        { if (p.By() != guest || p.Name() != name) return true; rid = p.getRID(); return false; });
        return rid;
    }
    std::mutex proposing_;

    // Asked by a link's own body, once its guest has said a name: why it may
    // not have it, or nothing, and then it is that link's.
    static std::string admit(ETCS::RID room, ETCS::RID link, const std::string& guest)
    {
        if (guest.empty() || !Proposal::plain(guest) || guest.find_first_of(" \t") != std::string::npos)
            return "a guest's name is one plain word";
        static std::mutex one;     // two links saying one name at one moment
        std::lock_guard<std::mutex> lock(one);
        bool taken = false;
        std::shared_ptr<etcs_link::Edge> mine;
        etcs_link::each_child<Link>(room, "Link", [&](Link& l)
        {
            if (l.getRID() == link) mine = l.edge();
            else taken = taken || (l.edge() && l.edge()->claims(guest));
            return true;
        });
        if (taken) return "'" + guest + "' is already linked here";
        if (!mine)  return "this room is closing";
        mine->claim(guest);
        return {};
    }
};

inline bool Door::Listen(ETCS::RID room, const std::string& path, std::string& err)
{
#if defined(__EMSCRIPTEN__)
    (void)room; (void)path;
    err = "a page takes no connections: HostVia";
    return false;
#else
    const int fd = etcs_ws::listen_file(path, err);
    if (fd < 0) return false;
    where_ = "unix:" + path;
    Establish();
    etcs_link::Body::start(body_, this, "Door", bell_, [room, path, fd, bell = bell_]
    {
        while (bell->wait(fd, POLLIN) != etcs_link::Bell::Woke::Stopped)
        {
            const int c = ::accept4(fd, nullptr, nullptr, SOCK_CLOEXEC);
            if (c >= 0) Room::TakeAt(room, std::make_unique<etcs_ws::Wire>(std::make_unique<etcs_ws::PlainSocket>(c),
                                                                          etcs_ws::Wire::Speaks::Bytes));
        }
        ::unlink(path.c_str());
        ::close(fd);
    });
    return true;
#endif
}

inline void Door::Hosted(ETCS::RID room, const std::string& url, bool insecure)
{
    where_ = url;
    Establish();
    etcs_link::Body::start(body_, this, "Door", bell_, [room, url, insecure, bell = bell_]
    {
        using etcs_link::Bell;
        for (int wait_ms = 1000; !bell->stopped(); )
        {
            std::string why, in;
            if (auto line = etcs_ws::dial(url + "/host", insecure, *bell, why))
            {
                ETCS_LOG("Room", "hosting through " << url << ".");
                wait_ms = 1000;
                bool open = true;
                for (int quiet = 0; open && !bell->stopped(); )
                {
                    // One guest to a line: "<id>\n", and dialling it back is
                    // that guest's connection.
                    for (size_t nl; (nl = in.find('\n')) != std::string::npos; in.erase(0, nl + 1))
                    {
                        std::string e;
                        const std::string said = in.substr(0, nl);      // <id> [<account>]
                        const size_t gap = said.find(' ');
                        if (auto guest = etcs_ws::dial(url + "/accept/" + said.substr(0, gap), insecure, *bell, e))
                            Room::TakeAt(room, std::move(guest), gap == std::string::npos ? std::string() : said.substr(gap + 1));
                        else ETCS_LOG("Room", "a guest at " << url << " was not reached: " << e);
                    }
                    if (!line->flush()) break;
                    const auto woke = line->more() ? Bell::Woke::Socket
                        : bell->wait(line->fd(), static_cast<short>(POLLIN | (line->owes() ? POLLOUT : 0)), line->probes() ? 20000 : -1);
                    if (woke == Bell::Woke::Quiet) { if (++quiet == 2) break; line->probe(); continue; }
                    if (woke == Bell::Woke::Socket) { quiet = 0; open = line->take(in) && in.size() < 4096; }
                }
                line->bye();
                why = "the line to it was lost";
            }
            if (bell->stopped()) break;
            ETCS_LOG("Room", "not hosting through " << url << ": " << why << " -- again in " << wait_ms / 1000 << " s.");
            bell->wait(-1, 0, wait_ms);
            wait_ms = std::min(wait_ms * 2, 30000);
        }
    });
}

#endif // NETWORKPROVIDER_ROOM_H__
