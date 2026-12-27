#ifndef NETWORKPROVIDER_PEER_H__
#define NETWORKPROVIDER_PEER_H__
#include "../../../ontology.h"
#include "Link.h"
#include "Room.h"

#include <memory>
#include <mutex>
#include <set>
#include <string>

/*
 * Peer -- this runtime's link to a Room in another one: the side that dials.
 *
 * [Gate]: Open("<address> [insecure]") links it, Close unlinks it, IsOpen
 * says whether it is linked now. The address is a room on a server
 * (wss://site/link/<room>, LinkHub.h) or a socket file on this machine
 * (unix:<path>, Room::ListenLocal). `insecure` takes the server's
 * certificate unchecked, for one that signed its own.
 *
 * While the Peer is open its Link stays: a link that is lost is dialled
 * again. What ran on it has ended, and what is asked next runs on the new
 * one (Remote.h).
 *
 * A Peer publishes as a Room does, and the Room's side binds it by this
 * Peer's name.
 */
class Peer : public GateBase<Peer>, public LifecycleBase<Peer>, public Publishes<Peer>
{
public:
    WIRE_TYPE_IDENTITY(Peer);
    Peer() : Publishes<Peer>("guest") {}
    using GateBase<Peer>::Open;

    bool OpenConcrete(const ETCS::Buffer& config) { return Open(config, ETCS::SignalContext{}); }
    // The same, with the wait for the link ended by a raise of `ctx`.
    bool Open(const ETCS::Buffer& config, const ETCS::SignalContext& ctx)
    {
        ETCS::Buffer in = config;
        std::string  url, how;
        in >> url >> how;
        if (url.empty()) { ETCS_LOG("Peer", "Open: expected '<address> [insecure]'"); return false; }
        if (edge())      { ETCS_LOG("Peer", "Open: already linked to " << Where() << " -- Close first."); return false; }
        Link* l = addTag<Link>();
        if (!l) return false;
        l->Dial(getRID(), Name(), url, how == "insecure");
        auto e = l->edge();
        {
            std::lock_guard<std::mutex> lock(mu_);
            edge_ = e; url_ = url;
        }
        std::string why;
        if (e->opens(ctx, why)) return true;
        ETCS_LOG("Peer", "Open " << url << ": " << why);
        CloseConcrete();
        return false;
    }
    bool CloseConcrete()
    {
        { std::lock_guard<std::mutex> lock(mu_); edge_.reset(); }
        etcs_link::close_children<Link>(getRID(), "Link");
        return true;
    }
    bool IsOpenConcrete() const { auto e = edge(); return e && e->isOpen(); }

    std::shared_ptr<etcs_link::Edge> edge() const { std::lock_guard<std::mutex> lock(mu_); return edge_; }
    std::string Where() const { std::lock_guard<std::mutex> lock(mu_); return url_; }

    // linked | lost | closed
    const char* Info()
    {
        auto e = edge();
        const char* s = !e ? "closed" : e->isOpen() ? "linked" : "lost";
        ETCS_LOG("Peer", "'" << Name() << "' RID:" << getRID() << " " << s
                 << (e ? " " + Where() + (e->isOpen() ? " ('" + e->farName() + "', streams:" + std::to_string(e->channels()) + ")"
                                                      : ": " + e->why()) : std::string()));
        logExports("Peer");
        return s;
    }

    bool DeleteConcrete() override
    {
        CloseConcrete();
        return ETCS::DestroyEvent{ "NetworkProvider:Peer", this }();
    }

private:
    mutable std::mutex               mu_;
    std::shared_ptr<etcs_link::Edge> edge_;
    std::string                      url_;
};

#endif // NETWORKPROVIDER_PEER_H__
