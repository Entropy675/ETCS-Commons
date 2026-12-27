#ifndef NETWORKPROVIDER_LOBBY_H__
#define NETWORKPROVIDER_LOBBY_H__
#include "../../../ontology.h"
#include "Edge.h"
#include "Export.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

/*
 * Name -- one name in a Lobby: what it is called, the address it is reached
 * at, and how full it is. What else is true of it is its tags, as on any
 * entity (`casual`, `chess`): that is what a search goes by.
 *
 * A child of the Lobby. One that came over a link goes when that link does.
 */
class Name : public LifecycleBase<Name>
{
public:
    WIRE_TYPE_IDENTITY(Name);
    Name() = default;
    Name(std::string name, std::string address, std::shared_ptr<etcs_link::Edge> via)
        : name_(std::move(name)), address_(std::move(address)), via_(std::move(via)), here_(!via_.lock()) {}

    const std::string& Is() const      { return name_; }
    const std::string& Address() const { return address_; }
    int  Players() const { return players_.load(); }
    int  Places() const  { return places_.load(); }
    void Seats(int players, int places) { players_.store(players); places_.store(places); }
    // Whether whoever asks -- the edge they came over, or this runtime -- is
    // who put it here.
    bool Of(etcs_link::Edge* asks) const { return asks ? via_.lock().get() == asks : here_; }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "NetworkProvider:Name", this }(); }

private:
    std::string                    name_, address_;
    std::weak_ptr<etcs_link::Edge> via_;
    bool                           here_ = true;
    std::atomic<int>               players_{ 0 }, places_{ 0 };
};

/*
 * Lobby -- the name server: who can be reached, and where. Its Names are its
 * children, so what the listing holds is what stands there: a name arriving
 * or leaving is a child arriving or leaving, seen as any other is.
 *
 * Published in a Room like anything else, and reached from another runtime by
 * a surface of it (Remote.h): `hall.Advertise(...)` there runs here. A Name
 * put here over a link lasts as long as the link. One put here by this
 * runtime lasts until it is withdrawn.
 *
 * A name is whoever's took it first. Nobody else replaces or withdraws it.
 */
class Lobby : public LifecycleBase<Lobby>
{
public:
    WIRE_TYPE_IDENTITY(Lobby);

    bool Advertise(const std::string& name, const std::string& address, const std::vector<std::string>& tags,
                   std::string& why)
    {
        if (name.empty() || name.size() > 64 || address.empty() || address.size() > 160)
        { why = "a name of up to 64 and an address of up to 160 are needed"; return false; }
        for (const std::string& t : tags)
            if (!tag(t)) { why = "'" + t + "' is not a tag: a word that starts in lower case"; return false; }
        etcs_link::Edge* by = etcs_link::Edge::caller();
        // One name to one Name, whoever asks at the same moment.
        std::lock_guard<std::mutex> lock(taking_);
        if (const At at = find(name); at.rid)
        {
            if (!at.mine) { why = "'" + name + "' is taken"; return false; }
            etcs_link::destroy("NetworkProvider:Name", at.rid);
        }
        Name* n = addTag<Name>(name, address, by ? by->shared_from_this() : nullptr);
        if (!n) { why = "it could not be listed"; return false; }
        const ETCS::RID rid = n->getRID();
        for (const std::string& t : tags) n->addTag(ETCS::Buffer(t.c_str()));
        if (by && !by->keep("NetworkProvider:Name", rid))
        {
            etcs_link::destroy("NetworkProvider:Name", rid);
            why = "the link was lost";
            return false;
        }
        ETCS_LOG("Lobby", "'" << name << "' is at " << address << (by ? ", says '" + by->farName() + "'." : "."));
        return true;
    }
    bool Withdraw(const std::string& name)
    {
        std::lock_guard<std::mutex> lock(taking_);
        const At at = find(name);
        return at.rid && at.mine && etcs_link::destroy("NetworkProvider:Name", at.rid);
    }
    bool Seats(const std::string& name, int players, int places)
    {
        bool done = false;
        each([&](Name& n)
        {
            if (n.Is() != name) return true;
            if (n.Of(etcs_link::Edge::caller())) { n.Seats(players, places); done = true; }
            return false;
        });
        return done;
    }
    // The address of that name, or nothing.
    std::string Resolve(const std::string& name) const
    {
        std::string a;
        each([&](Name& n) { if (n.Is() != name) return true; a = n.Address(); return false; });
        return a;
    }
    struct Found { std::string name, address; int players, places; };
    // The names that carry every one of `tags`, in the tree's order, from the
    // `from`-th for as long as `take` says yes. How many there are in all.
    template <typename F>
    size_t Find(const std::vector<std::string>& tags, size_t from, F&& take) const
    {
        size_t n = 0;
        bool   more = true;
        each([&](Name& x)
        {
            for (const std::string& t : tags) if (!x.hasTag(ETCS::Buffer(t.c_str()))) return true;
            if (n++ >= from && more) more = take(Found{ x.Is(), x.Address(), x.Players(), x.Places() });
            return true;
        });
        return n;
    }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "NetworkProvider:Lobby", this }(); }

    static bool tag(const std::string& t)
    {
        return !t.empty() && t.size() <= 64 && t[0] >= 'a' && t[0] <= 'z'
            && t.compare(0, 13, ETCS::ScopeTag::kPrefix) != 0;
    }

private:
    template <typename F> void each(F&& f) const { etcs_link::each_child<Name>(getRID(), "Name", std::forward<F>(f)); }
    struct At { ETCS::RID rid = 0; bool mine = false; };
    At find(const std::string& name) const
    {
        At at;
        each([&](Name& n)
        {
            if (n.Is() != name) return true;
            at = { n.getRID(), n.Of(etcs_link::Edge::caller()) };
            return false;
        });
        return at;
    }
    std::mutex taking_;
};

#endif // NETWORKPROVIDER_LOBBY_H__
