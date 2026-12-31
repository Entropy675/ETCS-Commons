#ifndef NETWORKPROVIDER_REMOTE_H__
#define NETWORKPROVIDER_REMOTE_H__
#include "../../../ontology.h"
#include "Peer.h"
#include "Room.h"

#include <memory>
#include <mutex>
#include <string>
#include <utility>

/*
 * Remote -- the child that makes its parent a SURFACE of an entity in another
 * runtime (ontology/Remote.h says what that is, and why the parent is the
 * real type and not a stand-in for one).
 *
 *   spawn PaintProvider::PaintNode canvas           the same type as the far one
 *   canvas.spawn(NetworkProvider::Remote remote)
 *   remote.Bind(canvas @peer)                        the name it is published by
 *
 * From Bind until Unbind, or this child going, every action asked of `canvas`
 * runs on the far entity, and so does either half of a stream pair that names
 * it. On the host's side it is the Room and the guest's name:
 * `remote.Bind(mail @room alice)` is what alice published on her Peer.
 *
 * The far side refuses a surface that is not the same code, or that does not
 * carry the same wrappers in the same order; they are attached here like any
 * child, before Bind.
 *
 * WHEN THE LINK IS LOST the surface stays bound to the name. What was running
 * has ended, and the next thing asked binds it again on the link that is
 * there by then, or fails if there is none.
 *
 * The far entity's state does not come across with a bind: a surface starts
 * as it was made, and shows what is asked for.
 */
class Remote : public RemoteBase<Remote>, public LifecycleBase<Remote>
{
public:
    WIRE_TYPE_IDENTITY(Remote);

    // The relation lands on one thing: the surface it is a child of.
    ETCS::Buffer TargetsConcrete() const override
    { return getParent() ? getParent()->getSourceTag() : ETCS::Buffer(""); }

    bool Bind(const std::string& name, ETCS::RID via, const std::string& guest, const ETCS::SignalContext& ctx)
    {
        ETCS::Entity* surface = getParent();
        if (!surface) { ETCS_LOG("Remote", "Bind: nothing to bind -- spawn this under the surface."); return false; }
        if (ETCS::MirrorBuffer::localFrame(surface))
        { ETCS_LOG("Remote", "Bind: a " << surface->getSourceTag().toString() << " is of the local frame and does not cross."); return false; }
        Unbind();
        {
            std::lock_guard<std::mutex> lock(mu_);
            name_ = name; via_ = via; guest_ = guest; bound_.reset(); opened_ = 0;
        }
        if (!BindStandIn(surface->getRID()) || !Apply(*surface, ctx)) return false;
        surface->setRemoteWire(this);
        ETCS_LOG("Remote", surface->getSourceTag().toString() << " RID:" << surface->getRID()
                 << " is the surface of '" << name << "'.");
        return true;
    }
    // Asks the far side for the bind, on the link that is there now.
    bool ApplyConcrete(ETCS::Entity& surface, ETCS::SignalContext ctx) override
    {
        std::string why, name;
        if (link(surface, ctx, name, why)) return true;
        ETCS_LOG("Remote", "Bind '" << name << "': " << why);
        return false;
    }
    void Unbind()
    {
        if (ETCS::Entity* surface = getParent())
            if (surface->remoteWire() == static_cast<ETCS::IWireRemote*>(this)) surface->setRemoteWire(nullptr);
    }
    // Whether an action asked of the surface now would reach the far entity.
    bool IsBound() const
    {
        const ETCS::Entity* surface = getParent();
        if (!surface || surface->remoteWire() != static_cast<const ETCS::IWireRemote*>(this)) return false;
        auto e = edge();
        return e && e->isOpen();
    }

    bool RemoteWorkConcrete(const ETCS::Buffer& action, ETCS::Buffer& data, const ETCS::SignalContext& ctx) override
    {
        ETCS::Entity& surface = *getParent();
        std::string why, name;
        auto e = link(surface, ctx, name, why);
        if (e && e->work(name, action.toString(), data, surface, ctx, why)) return true;
        ETCS_LOG("Remote", name << "." << action.toString() << ": " << why);
        data.reset();
        return false;
    }
    int RemoteStreamConcrete(const ETCS::Buffer& action, const ETCS::Buffer&, bool, const ETCS::SignalContext& ctx) override
    {
        std::string why, name;
        auto e = link(*getParent(), ctx, name, why);
        const int fd = e ? e->channel(name) : -1;
        if (fd < 0) ETCS_LOG("Remote", name << " " << action.toString() << ": " << (why.empty() ? "the link is not open" : why));
        return fd;
    }

    void ReleaseConcrete() { Unbind(); }
    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "NetworkProvider:Remote", this }(); }

    // The link its name is reached over now: a Peer's one, or a Room's to the
    // guest.
    std::shared_ptr<etcs_link::Edge> edge() const
    {
        ETCS::RID via; std::string guest;
        { std::lock_guard<std::mutex> lock(mu_); via = via_; guest = guest_; }
        if (Peer* p = etcs_link::as<Peer>(via, "Peer")) return p->edge();
        if (Room* r = etcs_link::as<Room>(via, "Room")) return r->edgeOf(guest);
        return nullptr;
    }

private:
    // That link with this surface bound on it, binding it if it is a new one.
    std::shared_ptr<etcs_link::Edge> link(ETCS::Entity& surface, const ETCS::SignalContext& ctx,
                                          std::string& name, std::string& why)
    {
        auto e = edge();
        const uint64_t now = e ? e->opened() : 0;
        {
            std::lock_guard<std::mutex> lock(mu_);
            name = name_;
            if (e && bound_.lock() == e && opened_ == now) return e;
        }
        if (!e) { why = "there is no link there"; return nullptr; }
        if (!e->bind(name, surface, ctx, why)) return nullptr;
        std::lock_guard<std::mutex> lock(mu_);
        bound_ = e; opened_ = now;
        return e;
    }

    mutable std::mutex             mu_;
    std::string                    name_, guest_;
    ETCS::RID                      via_ = 0;
    std::weak_ptr<etcs_link::Edge> bound_;        // the link it is bound on
    uint64_t                       opened_ = 0;   // and which opening of it
};

#endif // NETWORKPROVIDER_REMOTE_H__
