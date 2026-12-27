#ifndef NETWORKPROVIDER_EXPORT_H__
#define NETWORKPROVIDER_EXPORT_H__
#include "../../../ontology.h"

#include <set>
#include <string>
#include <utility>
#include <vector>

/*
 * Export -- one thing this runtime lets the far side of a link reach: a name,
 * the entity it stands for, and which of its actions. A child of the Room or
 * the Peer it was published on, so what is published there is what stands
 * there, and taking it back is deleting it.
 *
 * The actions listed are the whole of what is reached: a verb or a stream that
 * is not among them is refused, and with none listed everything is. The far
 * side sees one that is not listed as one the entity does not have.
 */
class Export : public LifecycleBase<Export>
{
public:
    WIRE_TYPE_IDENTITY(Export);

    Export() = default;
    Export(std::string name, ETCS::RID target, std::set<std::string> actions)
        : name_(std::move(name)), target_(target), actions_(std::move(actions)) {}

    const std::string&           Name() const    { return name_; }
    ETCS::RID                    Target() const  { return target_; }
    const std::set<std::string>& Actions() const { return actions_; }

    bool DeleteConcrete() override
    { return ETCS::DestroyEvent{ "NetworkProvider:Export", this }(); }

private:
    std::string           name_;
    ETCS::RID             target_ = 0;
    std::set<std::string> actions_;
};

namespace etcs_link
{

// The live children of `parent` that are Ts, each held while `each` looks at
// it: in T's own order (operator<) if it has one, by RID if not. `each`
// answers false to stop. Nothing that waits on the loader's order
// may be called from it.
template <typename T, typename F>
inline void each_child(ETCS::RID parent, const char* tag, F&& each)
{
    ETCS::LifetimeHold up = ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), parent);
    if (!up) return;
    std::vector<std::pair<ETCS::Buffer, ETCS::RID>> children;
    up.get()->getOrderedTypedChildren(children);
    const ETCS::Buffer want(tag);
    for (auto& [t, rid] : children)
    {
        if (!(t == want)) continue;
        ETCS::LifetimeHold held = up.get()->holdTypedChild(t, rid);
        if (held && !each(*static_cast<T*>(held.get()->getTrueType()))) return;
    }
}

// What a name reaches: the entity, and the actions if they were listed.
struct Reach
{
    ETCS::RID             rid = 0;
    std::set<std::string> actions;
    bool allows(const std::string& action) const { return actions.count(action) > 0; }
};
inline Reach reach(ETCS::RID publisher, const std::string& name)
{
    Reach r;
    each_child<Export>(publisher, "Export", [&](Export& x)
    {
        if (x.Name() != name) return true;
        r.rid = x.Target(); r.actions = x.Actions();
        return false;
    });
    return r;
}

// Deletes an entity by name of type and RID, from a thread that need not
// know whether it is still there.
inline bool destroy(const char* key, ETCS::RID rid) { return ETCS::DestroyEvent{ key, rid }(); }

// The entity of that RID as a T, if it is one of this module's.
template <typename T>
inline T* as(ETCS::RID rid, const char* tag)
{
    ETCS::Entity* e = ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), rid);
    return e && e->getSourceModule() == ETCS::Buffer("NetworkProvider") && e->getSourceTag() == ETCS::Buffer(tag)
         ? static_cast<T*>(e->getTrueType()) : nullptr;
}

} // namespace etcs_link

#endif // NETWORKPROVIDER_EXPORT_H__
