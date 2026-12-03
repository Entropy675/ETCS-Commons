#ifndef NETWORKPROVIDER_PEER_H__
#define NETWORKPROVIDER_PEER_H__
#include "../../../ontology.h"
#include "Edge.h"

#include <algorithm>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>

/*
 * Peer -- this runtime's link to a Room in another one: the side that dials.
 *
 * ONE PEER PER ADDRESS, and so one edge between the two runtimes: every
 * surface bound through it, every verb and every stream shares its socket
 * (Edge.h). A second Connect to an address another Peer already holds is
 * refused and names that Peer -- bind through it.
 *
 * A Peer may publish too; the edge is symmetric, so what it publishes the
 * far side can bind the same way.
 */
class Peer : public DeletableBase<Peer>
{
public:
    WIRE_TYPE_IDENTITY(Peer);

    Peer()
    {
        watch_ = etcs_link::EdgeWatch::get().add([this](uint64_t edge) { lost(edge); });
    }
    ~Peer()
    {
        etcs_link::EdgeWatch::get().remove(watch_);
        Close();
    }

    void SetName(const std::string& n) { if (!n.empty()) name_ = n; }

    bool Connect(const std::string& url, bool insecure)
    {
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (state_ == State::Healing) { ETCS_LOG("Peer", "healing its link to " << url_ << " -- Close first."); return false; }
            if (edge_ && edge_->isOpen()) { ETCS_LOG("Peer", "already linked to " << url_ << " -- Close first."); return false; }
            if (state_ == State::Closed || state_ == State::Parted) state_ = State::Unlinked;   // a new link, asked for
        }
        if (ETCS::RID other = holder(url); other && other != getRID())
        {
            ETCS_LOG("Peer", url << " is already linked by Peer RID:" << other << " -- bind through it.");
            return false;
        }
        std::string why;
        bool parted = false;
        std::shared_ptr<etcs_link::Edge> e = dial(url, insecure, why, parted);
        if (!e) { ETCS_LOG("Peer", "Connect " << url << ": " << why); return false; }
        {
            std::lock_guard<std::mutex> lock(mu_);
            edge_ = e; url_ = url; insecure_ = insecure;
            state_ = State::Linked;
            ++links_;
        }
        claim(url, getRID());
        ETCS_LOG("Peer", "linked to '" << e->farName() << "' at " << url << " (RID:" << getRID() << "), "
                 << etcs_link::describe(e->far()));
        return true;
    }

    // Ends the link on purpose: nothing heals it.
    void Close()
    {
        std::shared_ptr<etcs_link::Edge> e;
        std::string url;
        {
            std::lock_guard<std::mutex> lock(mu_);
            state_ = State::Closed;
            e.swap(edge_);
            url = url_;
            if (dialing_fd_ >= 0) ::shutdown(dialing_fd_, SHUT_RDWR);
        }
        cv_.notify_all();
        if (e) e->stop();
        threads_.wait();
        if (!url.empty()) release(url, getRID());
    }

    bool Publish(const std::string& name, ETCS::RID rid) { return exports_.Publish(name, rid); }
    bool Unpublish(const std::string& name)             { return exports_.Unpublish(name); }

    void Info()
    {
        std::lock_guard<std::mutex> lock(mu_);
        const char* st = state_ == State::Healing ? "healing its link to '" : state_ == State::Parted ? "parted (another epoch) from '"
                       : state_ == State::Closed ? "closed" : "not linked";
        ETCS_LOG("Peer", "RID:" << getRID() << " '" << name_ << "' "
                 << (edge_ && edge_->isOpen() ? "linked to '" + edge_->farName() + "' at " + url_
                                                + " channels:" + std::to_string(edge_->channels())
                                              : std::string(st) + (state_ == State::Healing || state_ == State::Parted ? url_ + "'" : ""))
                 << " (linked " << links_ << " time(s))");
    }

    // The link, for a Remote bound through this Peer (Remote.h).
    std::shared_ptr<etcs_link::Edge> edge() const { std::lock_guard<std::mutex> lock(mu_); return edge_; }
    // How many times this Peer has linked: a Remote bound on an earlier link binds again (Remote.h).
    uint64_t links() const { std::lock_guard<std::mutex> lock(mu_); return links_; }

    /*
     * After a stream on edge `was` ended: the edge to open it again on, once
     * this Peer's link has healed -- or null if there is nothing to wait for:
     * `was` is still up (the pair ended on its own), or the link was closed
     * on purpose, or parted for another epoch. Waits as long as the link is
     * healing and `ctx` is not interrupted.
     */
    std::shared_ptr<etcs_link::Edge> awaitHealed(const std::shared_ptr<etcs_link::Edge>& was, const ETCS::SignalContext& ctx)
    {
        std::unique_lock<std::mutex> lock(mu_);
        while (true)
        {
            if (edge_ && edge_ != was && edge_->isOpen()) return edge_;
            if (state_ != State::Linked && state_ != State::Healing) return nullptr;
            // Still the edge it ran on, and up: nothing was lost.
            if (state_ == State::Linked && edge_ == was && was && was->isOpen()) return nullptr;
            if (ctx.isInterrupted() || ctx.isTerminated()) return nullptr;
            cv_.wait_for(lock, std::chrono::milliseconds(250));
        }
    }

    // Told each time this Peer links again after a loss (Session re-announces).
    int onRelinked(std::function<void()> fn)
    {
        std::lock_guard<std::mutex> lock(mu_);
        relinked_[++next_relinked_] = std::move(fn);
        return next_relinked_;
    }
    void forgetRelinked(int k) { std::lock_guard<std::mutex> lock(mu_); relinked_.erase(k); }

    bool DeleteConcrete() override
    {
        Close();
        std::string key = getSourceModule().toString() + ":" + getSourceTag().toString();
        return ETCS::DestroyEvent{ key.c_str(), this }();
    }

private:
    // Which Peer holds which address -- what keeps it one edge per pair.
    static std::mutex& reg_mu() { static std::mutex m; return m; }
    static std::map<std::string, ETCS::RID>& reg() { static std::map<std::string, ETCS::RID> m; return m; }
    static ETCS::RID holder(const std::string& url)
    {
        std::lock_guard<std::mutex> lock(reg_mu());
        auto it = reg().find(url);
        if (it == reg().end()) return 0;
        if (!ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), it->second)) { reg().erase(it); return 0; }
        return it->second;
    }
    static void claim(const std::string& url, ETCS::RID rid) { std::lock_guard<std::mutex> lock(reg_mu()); reg()[url] = rid; }
    static void release(const std::string& url, ETCS::RID rid)
    {
        std::lock_guard<std::mutex> lock(reg_mu());
        auto it = reg().find(url);
        if (it != reg().end() && it->second == rid) reg().erase(it);
    }

    enum class State { Unlinked, Linked, Healing, Parted, Closed };

    // The dial and the hello, as Connect does them and healing does again.
    std::shared_ptr<etcs_link::Edge> dial(const std::string& url, bool insecure, std::string& why, bool& parted)
    {
        std::string err;
        const int fd = etcs_ws::link_dial(url, insecure, err);
        if (fd < 0) { why = err; return nullptr; }
        // The hello waits as long as the socket lives (a host through a hub
        // comes for its guest when it gets to it); Close ends that wait.
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (state_ == State::Closed) { ::close(fd); why = "closed"; return nullptr; }
            dialing_fd_ = fd;
        }
        etcs_link::Link link;
        const bool hello = etcs_link::hello_dial(fd, name_, link, &why, &parted);
        { std::lock_guard<std::mutex> lock(mu_); dialing_fd_ = -1; }
        if (!hello)
        {
            if (why.empty()) why = "no room answered there.";
            ::close(fd);
            return nullptr;
        }
        auto e = std::make_shared<etcs_link::Edge>(fd, getArena(), true, link, &exports_);
        e->start();
        return e;
    }

    /*
     * A LINK LOST IS A LINK HEALED. Told by EdgeWatch whenever an edge
     * closes: if it was this Peer's, and this Peer did not close it, the link
     * was lost -- a hub restarted, a network dropped -- and is dialled again,
     * the wait between tries doubling from a second to half a minute, for as
     * long as this Peer is not closed. The wait paces the tries; it is no
     * deadline -- a site that comes back in an hour is linked to in an hour.
     *
     * Healing ends on a link, or on PARTED: the far side runs in another
     * epoch, which no dial mends. That is the loader's to heal (core/Trust.h,
     * recognize -> want_heal_for): the next line refused for it is where the
     * successor takes up. In a browser the loader's body is its page's, and
     * the page loads it again from the site (heal_page, core/Trust.h).
     */
    void lost(uint64_t edge)
    {
        std::string url;
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (!edge_ || edge_->id() != edge || state_ != State::Linked) return;
            state_ = State::Healing;
            url = url_;
        }
        cv_.notify_all();
        ETCS_LOG("Peer", "lost its link to " << url << " -- healing it.");
        threads_.start([this]() { heal(); });
    }
    void heal()
    {
        int wait_ms = 1000;
        for (int tries = 1;; ++tries)
        {
            std::string url;
            bool insecure = false;
            {
                std::unique_lock<std::mutex> lock(mu_);
                cv_.wait_for(lock, std::chrono::milliseconds(wait_ms), [&] { return state_ != State::Healing; });
                if (state_ != State::Healing) return;
                // what ends every link ends healing too [Pumps::links(), WebSocket.h]: a terminated
                // process does not go on dialling [2026-12-02, the same gap as Room's]
                if (etcs_ws::Pumps::links().isTerminated()) return;
                url = url_; insecure = insecure_;
            }
            std::string why;
            bool parted = false;
            std::shared_ptr<etcs_link::Edge> e = dial(url, insecure, why, parted);
            if (e)
            {
                std::shared_ptr<etcs_link::Edge> old;
                std::map<int, std::function<void()>> tell;
                {
                    std::lock_guard<std::mutex> lock(mu_);
                    if (state_ != State::Healing) { e->stop(); return; }
                    old.swap(edge_);
                    edge_ = e;
                    state_ = State::Linked;
                    ++links_;
                    tell = relinked_;
                }
                cv_.notify_all();
                ETCS_LOG("Peer", "linked again to '" << e->farName() << "' at " << url << " (try " << tries << "), "
                         << etcs_link::describe(e->far()));
                for (auto& [k, fn] : tell) fn();
                return;
            }
            if (parted)
            {
                { std::lock_guard<std::mutex> lock(mu_); if (state_ == State::Healing) state_ = State::Parted; }
                cv_.notify_all();
                ETCS_LOG("Peer", "not healing its link to " << url << ": " << why
                         << " -- the loader heals that (a browser's, by its page loading again), not a dial.");
                return;
            }
            wait_ms = std::min(wait_ms * 2, 30000);
            ETCS_LOG("Peer", "healing " << url << " (try " << tries << "): " << why
                     << " -- again in " << wait_ms / 1000 << " s.");
        }
    }

    mutable std::mutex               mu_;
    std::condition_variable          cv_;
    State                            state_ = State::Unlinked;
    std::shared_ptr<etcs_link::Edge> edge_;
    etcs_link::Exports               exports_;
    std::string                      url_;
    bool                             insecure_ = false;
    uint64_t                         links_ = 0;
    std::string                      name_ = "guest";
    std::map<int, std::function<void()>> relinked_;
    int                              next_relinked_ = 0;
    int                              watch_ = 0;
    int                              dialing_fd_ = -1;   // a dial's socket until its hello is done
    etcs_link::Threads               threads_;
};

#endif // NETWORKPROVIDER_PEER_H__
