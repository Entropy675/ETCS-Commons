#ifndef NETWORKPROVIDER_LINK_H__
#define NETWORKPROVIDER_LINK_H__
#include "../../../ontology.h"
#include "Bodies.h"
#include "Edge.h"

#include <functional>
#include <future>
#include <memory>
#include <string>
#include <utility>

namespace etcs_link
{

/*
 * A BODY THAT RUNS UNDER AN ENTITY, on a thread of its own: a scope there
 * (core/Bundles.h) for as long as it runs, so the shell sees it, `kill`
 * reaches it, and deleting the entity waits for it. `bell` is stopped by a
 * raise of that scope; the body is whatever waits on it.
 *
 * The entity can also go with its parent, on the loader's ordering thread,
 * which waits for no body: forget() is its Release's to call, after which the
 * body reads nothing of the entity's.
 */
class Body
{
public:
    // Kept in `at`, a member of `self`. `after` runs once the scope is gone,
    // so it may delete the entity -- even before this returns: it is the last
    // thing the caller does with `self`.
    static void start(std::shared_ptr<Body>& at, ETCS::Entity* self, const char* label, std::shared_ptr<Bell> bell,
                      std::function<void()> run, std::function<void()> after = {})
    {
        auto b = std::shared_ptr<Body>(new Body(self, label, bell));
        at = b;
        Bodies::get().start(bell, [b, run = std::move(run), after = std::move(after)]
        {
            run();
            b->watch_.drop();
            b->scope_.reset();
            b->left_.set_value();
            if (after) after();
        });
    }
    void forget() { watch_.drop(); }
    // Returns once the body has left its entity. Not from the body's thread.
    void join() const { gone_.wait(); }

private:
    Body(ETCS::Entity* self, const char* label, std::shared_ptr<Bell> bell)
        : scope_(std::make_unique<ETCS::ScopeTag>(self, label, self->getContext())),
          watch_(scope_->ctx(), std::move(bell)) {}
    std::unique_ptr<ETCS::ScopeTag> scope_;
    Watch                   watch_;
    std::promise<void>              left_;
    std::shared_future<void>        gone_ = left_.get_future().share();
};

// Ends every T under `parent` -- a type with one Body -- and deletes it once
// its body has left. One that is already leaving by itself is waited for the
// same way, so nothing of theirs runs past this.
template <typename T>
inline void close_children(ETCS::RID parent, const char* tag)
{
    std::vector<std::pair<ETCS::RID, std::shared_ptr<Body>>> all;
    each_child<T>(parent, tag, [&](T& t) { t.Release(); all.emplace_back(t.getRID(), t.body()); return true; });
    const std::string key = std::string("NetworkProvider:") + tag;
    for (auto& [rid, body] : all)
    {
        if (body) body->join();
        destroy(key.c_str(), rid);
    }
}

} // namespace etcs_link

/*
 * Link -- one connection to another runtime, as an entity: a child of the
 * Room it was taken in, or of the Peer that dialled it. Everything that
 * crosses is its Edge's (Edge.h). Deleting it closes the connection, and so
 * does deleting what it is under.
 *
 * One that was taken goes by itself when the connection does. One that was
 * dialled stays, and dials again, until it is deleted.
 */
class Link : public LifecycleBase<Link>
{
public:
    WIRE_TYPE_IDENTITY(Link);

    void Serve(ETCS::RID publisher, const std::string& name, std::unique_ptr<etcs_ws::Wire> wire,
               etcs_link::Edge::Admit admit)
    {
        edge_ = std::make_shared<etcs_link::Edge>(publisher, name);
        std::shared_ptr<etcs_ws::Wire> w = std::move(wire);
        Establish();
        etcs_link::Body::start(body_, this, "Link", edge_->bell(),
            [edge = edge_, w, admit = std::move(admit)]() mutable
            {
                edge->serve(std::move(w), admit);
            },
            [rid = getRID()] { etcs_link::destroy("NetworkProvider:Link", rid); });
    }
    // `cookie` answers the Cookie header for a dial, asked before each.
    void Dial(ETCS::RID publisher, const std::string& name, const std::string& url, bool insecure,
              std::function<std::string()> cookie = {})
    {
        edge_ = std::make_shared<etcs_link::Edge>(publisher, name);
        Establish();
        etcs_link::Body::start(body_, this, "Link", edge_->bell(),
            [edge = edge_, url, insecure, cookie = std::move(cookie)] { edge->dial(url, insecure, cookie); });
    }
    const std::shared_ptr<etcs_link::Edge>& edge() const { return edge_; }
    // Of a guest that was taken: the account it came in with. Set before Serve.
    void SetAccount(const std::string& a) { account_ = a; }
    const std::string& Account() const { return account_; }

    const std::shared_ptr<etcs_link::Body>& body() const { return body_; }

    void ReleaseConcrete()
    {
        if (body_) body_->forget();
        if (edge_) edge_->end();
    }
    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "NetworkProvider:Link", this }(); }

private:
    std::shared_ptr<etcs_link::Edge> edge_;
    std::shared_ptr<etcs_link::Body> body_;
    std::string                      account_;
};

#endif // NETWORKPROVIDER_LINK_H__
