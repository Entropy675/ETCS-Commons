#ifndef NETWORKPROVIDER_REMOTE_H__
#define NETWORKPROVIDER_REMOTE_H__
#include "../../../ontology.h"
#include "Peer.h"
#include "Room.h"

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

/*
 * Remote -- the child that makes its parent a SURFACE of a node in another
 * runtime (ontology/Remote.h says what that means and why the parent is the
 * real type rather than a stand-in).
 *
 *   spawn NetworkProvider::Peer peer
 *   peer.Connect(wss://example.org/link/studio)
 *   spawn PaintProvider::PaintNode canvas          <- the same type as the host's
 *   canvas.spawn(NetworkProvider::Remote remote)
 *   remote.Bind(canvas @peer)                       <- the host's export name
 *
 * From Bind until Unbind (or this child going), every verb addressed to
 * `canvas` runs on the host's node, and either half of a stream pair naming
 * `canvas` runs there too -- all of it on the Peer's one edge (Edge.h).
 *
 * Bind is refused unless `canvas` carries the host node's authority layer:
 * the same Wrapper children on the network scope, which the script attaches
 * like any child (`canvas.spawn(NetworkProvider::Seal seal)`, `seal.Key(...)`).
 * A wrapper whose type this runtime cannot construct cannot be attached, and
 * then the node cannot be bound at all. What stays here is only what is about the link --
 * these verbs, on this child -- so nothing the far node answers to is
 * shadowed by something only this side has.
 *
 * The peer may be omitted when the surface's own parent is the Peer
 * (`peer.spawn(PaintProvider::PaintNode canvas)`).
 *
 * FROM THE HOST'S SIDE, the same, through the Room and naming the guest:
 * `remote.Bind(mail @room alice)` makes the parent a surface of what the
 * guest 'alice' published on her Peer. The link is symmetric (Edge.h); only
 * which end is being asked differs.
 */
class Remote : public RemoteBase<Remote>, public DeletableBase<Remote>
{
public:
    WIRE_TYPE_IDENTITY(Remote);

    Remote()  = default;
    ~Remote() { Unbind(); }

    // `asker`: the context the Bind verb runs in -- interrupting it stops
    // the wait for the far side's answer, which otherwise lasts as long as
    // the link does (Edge.h, Pending).
    bool Bind(const std::string& name, ETCS::RID peer_rid, const std::string& guest = "",
              const ETCS::SignalContext* asker = nullptr)
    {
        ETCS::Entity* surface = getParent();
        if (!surface) { ETCS_LOG("Remote", "Bind: no parent -- spawn this under the surface."); return false; }
        if (!peer_rid && surface->getParent() && isPeer(surface->getParent()))
            peer_rid = surface->getParent()->getRID();
        auto edge = edgeOf(peer_rid, guest);
        if (!edge || !edge->isOpen())
        {
            ETCS_LOG("Remote", "Bind: no link " << (guest.empty() ? "on Peer" : "to guest '" + guest + "' of Room")
                     << " RID:" << peer_rid << ".");
            return false;
        }

        if (ETCS::MirrorBuffer::localFrame(surface))
        { ETCS_LOG("Remote", "Bind: a " << surface->getSourceTag().toString() << " is of the local frame and does not cross."); return false; }
        Unbind();
        ETCS::RID far = 0;
        std::string state;
        const uint64_t links = linksOf(peer_rid);
        if (!bindOn(edge, surface, name, far, state, asker)) return false;
        {
            std::lock_guard<std::mutex> lock(rmu_);
            name_     = name;
            peer_rid_ = peer_rid;
            guest_    = guest;
            far_rid_  = far;
            surface_  = surface;
            bound_links_ = links;
        }
        surface->setRemoteWire(static_cast<ETCS::IWireRemote*>(this));
        reflect(surface, state);
        ETCS_LOG("Remote", surface->getSourceModule().toString() << "::" << surface->getSourceTag().toString()
                 << " RID:" << surface->getRID() << " is now the surface of '" << name << "' (far RID:" << far << ").");
        return true;
    }

    void Unbind()
    {
        ETCS::Entity* surface = nullptr;
        { std::lock_guard<std::mutex> lock(rmu_); surface = surface_; surface_ = nullptr; opened_on_.clear(); }
        if (surface) surface->setRemoteWire(nullptr);
    }

    void Info() const
    {
        std::lock_guard<std::mutex> lock(rmu_);
        ETCS_LOG("Remote", "RID:" << getRID() << (surface_ ? " bound to '" + name_ + "' far RID:"
                 + std::to_string(far_rid_) + " via Peer RID:" + std::to_string(peer_rid_) : " unbound"));
    }

    // --- IWireRemote --------------------------------------------------------
    bool RemoteWorkConcrete(const ETCS::Buffer& action, ETCS::Buffer& data, const ETCS::SignalContext& ctx) override
    {
        auto edge = link(&ctx);
        if (!edge || !surface_) { data.reset(); return false; }
        const std::string conj = surface_->getSourceTag().toString() + "." + action.toString();
        std::string why;
        ETCS::RID far; { std::lock_guard<std::mutex> lock(rmu_); far = far_rid_; }
        if (edge->work(far, surface_->actionHash(ETCS::Buffer(conj.c_str())), action.toString(),
                       data, surface_, why, &ctx)) return true;
        ETCS_LOG("Remote", name_ << "." << action.toString() << " refused: " << why);
        return false;
    }
    int RemoteStreamConcrete(const ETCS::Buffer& action, const ETCS::Buffer& config, bool produces,
                             const ETCS::SignalContext& ctx) override
    {
        auto edge = link(&ctx);
        if (!edge || !surface_) return -1;
        const std::string conj = surface_->getSourceTag().toString() + "." + action.toString();
        std::string why;
        const int fd = edge->openStream(name_, action.toString(), config.toString(), produces,
                                        surface_->actionHash(ETCS::Buffer(conj.c_str())),
                                        ETCS::MirrorBuffer::manifestOf(surface_, ETCS::WireScope::Socket), why, &ctx);
        if (fd < 0) ETCS_LOG("Remote", name_ << "." << action.toString() << " stream refused: " << why);
        else { std::lock_guard<std::mutex> lock(rmu_); opened_on_[std::this_thread::get_id()] = edge; }
        return fd;
    }
    /*
     * The stream this caller opened has ended: was its link LOST, and is it
     * back? Only a Peer's link heals here -- a Room's guest dials again
     * itself, and this side hears it as that guest's new link. The wait is
     * the Peer's (awaitHealed); once back, this surface binds again on the
     * new link -- the far node may be another one now, the far runtime
     * having started again -- and the caller opens its pair again.
     */
    bool RemoteResumeConcrete(const ETCS::SignalContext& ctx) override
    {
        std::shared_ptr<etcs_link::Edge> was;
        ETCS::RID peer_rid = 0;
        {
            std::lock_guard<std::mutex> lock(rmu_);
            auto it = opened_on_.find(std::this_thread::get_id());
            if (it != opened_on_.end()) { was = it->second.lock(); opened_on_.erase(it); }
            if (!surface_ || !guest_.empty()) return false;
            peer_rid = peer_rid_;
        }
        Peer* p = peerOf(peer_rid);
        if (!p) return false;
        auto e = p->awaitHealed(was, ctx);
        if (!e) return false;
        return rebind(e, p->links(), &ctx);
    }

    bool DeleteConcrete() override
    {
        Unbind();
        std::string key = getSourceModule().toString() + ":" + getSourceTag().toString();
        return ETCS::DestroyEvent{ key.c_str(), this }();
    }

private:
    // The far frame's half of Environmental: the surface starts from what
    // the far node says a reflection of it should show.
    static void reflect(ETCS::Entity* surface, const std::string& packed)
    {
        void* env = surface->getInterfacePointer(ETCS::Buffer("Environmental"));
        ETCS::EnvironmentState st;
        if (!env || packed.empty() || !st.unpack(packed)) return;
        auto* e = static_cast<Environmental_*>(env);
        st.migrate(e->MigrateTo());
        // Onto the surface first (the values behind its tags), then what the
        // type does with them.
        const size_t landed = etcs_restore_values(surface, st);
        if (!e->ReflectRemote(st)) ETCS_LOG("Remote", "the surface refused the far node's state.");
        else ETCS_LOG("Remote", "the surface reflects the far node's state (" << landed << " of " << st.kv.size() << " value(s) landed).");
    }

    static bool isPeer(ETCS::Entity* e)
    {
        return e && e->getSourceModule().toString() == "NetworkProvider"
                 && e->getSourceTag().toString() == "Peer";
    }
    // The link to use now: a Peer that linked again since this surface bound
    // means the surface binds again first (the far node may be another).
    std::shared_ptr<etcs_link::Edge> link(const ETCS::SignalContext* ctx = nullptr)
    {
        ETCS::RID peer_rid; std::string guest; uint64_t bound;
        { std::lock_guard<std::mutex> lock(rmu_); peer_rid = peer_rid_; guest = guest_; bound = bound_links_; }
        auto edge = edgeOf(peer_rid, guest);
        if (!edge || !guest.empty()) return edge;
        const uint64_t now = linksOf(peer_rid);
        if (now != bound && !rebind(edge, now, ctx)) return nullptr;
        return edge;
    }
    // The bind itself, on `edge`: the surface's type, its code and its
    // authority layer, which must be the far node's own.
    static bool bindOn(const std::shared_ptr<etcs_link::Edge>& edge, ETCS::Entity* surface, const std::string& name,
                       ETCS::RID& far, std::string& state, const ETCS::SignalContext* asker)
    {
        const std::string module = surface->getSourceModule().toString();
        const std::string tag    = surface->getSourceTag().toString();
        const uint64_t    hash   = surface->tagHash(ETCS::Buffer(tag.c_str()));
        const std::string guard  = ETCS::MirrorBuffer::manifestOf(surface, ETCS::WireScope::Socket);
        std::string why;
        if (!edge->bind(name, module, tag, hash, guard, far, state, why, asker))
        {
            ETCS_LOG("Remote", "Bind '" << name << "' refused: " << why);
            return false;
        }
        return true;
    }
    // Bound again on a healed link, the far node's state reflected again.
    bool rebind(const std::shared_ptr<etcs_link::Edge>& edge, uint64_t links, const ETCS::SignalContext* ctx)
    {
        ETCS::Entity* surface; std::string name;
        {
            std::lock_guard<std::mutex> lock(rmu_);
            if (bound_links_ == links) return true;
            surface = surface_; name = name_;
        }
        if (!surface) return false;
        ETCS::RID far = 0;
        std::string state;
        if (!bindOn(edge, surface, name, far, state, ctx)) return false;
        {
            std::lock_guard<std::mutex> lock(rmu_);
            far_rid_ = far;
            bound_links_ = links;
        }
        reflect(surface, state);
        ETCS_LOG("Remote", "RID:" << surface->getRID() << " is the surface of '" << name << "' again, on the healed link (far RID:" << far << ").");
        return true;
    }
    static Peer* peerOf(ETCS::RID rid)
    {
        ETCS::Entity* e = rid ? ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), rid) : nullptr;
        if (!e || e->getSourceModule().toString() != "NetworkProvider" || e->getSourceTag().toString() != "Peer") return nullptr;
        return static_cast<Peer*>(e->getTrueType());
    }
    static uint64_t linksOf(ETCS::RID rid) { Peer* p = peerOf(rid); return p ? p->links() : 0; }
    // A Peer's one edge, or a Room's edge to the guest of that name.
    static std::shared_ptr<etcs_link::Edge> edgeOf(ETCS::RID rid, const std::string& guest)
    {
        ETCS::Entity* e = rid ? ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), rid) : nullptr;
        if (!e || e->getSourceModule().toString() != "NetworkProvider") return nullptr;
        const std::string tag = e->getSourceTag().toString();
        if (tag == "Peer") return static_cast<Peer*>(e->getTrueType())->edge();
        if (tag == "Room" && !guest.empty()) return static_cast<Room*>(e->getTrueType())->edgeOf(guest);
        return nullptr;
    }

    mutable std::mutex rmu_;
    std::string    name_;
    ETCS::RID      peer_rid_ = 0;
    std::string    guest_;
    ETCS::RID      far_rid_  = 0;
    ETCS::Entity*  surface_  = nullptr;
    uint64_t       bound_links_ = 0;   // the Peer's link count when this surface last bound
    std::map<std::thread::id, std::weak_ptr<etcs_link::Edge>> opened_on_;   // the link each caller's stream opened on
};

#endif // NETWORKPROVIDER_REMOTE_H__
