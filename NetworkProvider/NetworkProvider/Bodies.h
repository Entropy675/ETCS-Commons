#ifndef NETWORKPROVIDER_BODIES_H__
#define NETWORKPROVIDER_BODIES_H__
#include "../../../ontology.h"

#include <atomic>
#include <cerrno>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#include <poll.h>
#if defined(__EMSCRIPTEN__)
#include <vector>
#else
#include <sys/eventfd.h>
#endif
#include <unistd.h>

/*
 * THE BODIES UNDER A LINK: threads that wait on a socket for as long as a link
 * lasts, and the three things that let them wait with no clock.
 *
 *   Bell    what such a thread waits on beside its socket. Rung to say there
 *           is something to look at, or to stop.
 *   Watch   stops a bell once a context is raised. A socket wait does not see
 *           a signal; this is how it hears one.
 *   Bodies  every such thread, so the module joins them before its code goes.
 */
namespace etcs_link
{

class Bell
{
public:
#if defined(__EMSCRIPTEN__)
    // No eventfd there. A pipe is waited on the same way.
    Bell() { int p[2]; if (::pipe(p) == 0) { fd_ = p[0]; rung_ = p[1]; } }
    ~Bell() { if (fd_ >= 0) { ::close(fd_); ::close(rung_); } }
#else
    Bell() : fd_(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)), rung_(fd_) {}
    ~Bell() { if (fd_ >= 0) ::close(fd_); }
#endif
    Bell(const Bell&)            = delete;
    Bell& operator=(const Bell&) = delete;

    int  fd() const { return fd_; }
    void ring()
    {
        const uint64_t one = 1;
        while (::write(rung_, &one, sizeof one) < 0 && errno == EINTR) {}
    }
    // Rung for good: every wait on this bell from now on answers Stopped.
    void stop() { stopped_.store(true, std::memory_order_release); ring(); }
    bool stopped() const { return stopped_.load(std::memory_order_acquire); }
    void hush()
    {
        uint64_t n = 0;
#if defined(__EMSCRIPTEN__)
        while (::read(fd_, &n, sizeof n) > 0) {}      // a pipe keeps every ring
#else
        while (::read(fd_, &n, sizeof n) < 0 && errno == EINTR) {}
#endif
    }

    enum class Woke { Socket, Rung, Stopped, Quiet };
    // Asleep until `fd` answers `events`, the bell rings, or -- where the wait
    // is on the network's own patience -- `quiet_ms` pass with neither.
    Woke wait(int fd, short events, int quiet_ms = -1)
    {
        // With no `fd` only the bell is asked about: a page's poll answers for
        // a descriptor that is none, where the kernel passes over it.
        pollfd p[2] = { { fd_, POLLIN, 0 }, { fd, events, 0 } };
        while (true)
        {
            if (stopped()) return Woke::Stopped;
            const int r = ::poll(p, fd < 0 ? 1 : 2, quiet_ms);
            if (r < 0 && errno == EINTR) continue;
            if (r == 0) return Woke::Quiet;
            if (p[0].revents) { hush(); if (stopped()) return Woke::Stopped; if (!p[1].revents) return Woke::Rung; }
            return Woke::Socket;
        }
    }

private:
    int               fd_   = -1;     // waited on
    int               rung_ = -1;     // written to
    std::atomic<bool> stopped_{ false };
};

#if defined(__EMSCRIPTEN__)
// The same promise where the pool takes no ops. A raise is a crossing there as
// anywhere, so one thread of this module's waits for those, and at each looks
// at what the live Watches hold.
class Watch
{
public:
    Watch(const ETCS::SignalContext& ctx, std::shared_ptr<Bell> bell) : ctx_(ctx), bell_(std::move(bell))
    { All::get().add(this); }
    ~Watch() { drop(); }
    Watch(const Watch&)            = delete;
    Watch& operator=(const Watch&) = delete;
    void drop() { All::get().drop(this); }

private:
    class All
    {
    public:
        static All& get() { static All a; return a; }
        void add(Watch* w)
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (w->raised()) { w->bell_->stop(); return; }
            live_.push_back(w);
            if (!thread_.joinable()) thread_ = std::thread([this] { look(); });
        }
        void drop(Watch* w)
        {
            std::lock_guard<std::mutex> lock(mu_);
            for (size_t i = 0; i < live_.size(); ++i)
                if (live_[i] == w) { live_.erase(live_.begin() + static_cast<long>(i)); w->bell_->stop(); return; }
        }
        ~All()
        {
            { std::lock_guard<std::mutex> lock(mu_); over_ = true; }
            ETCS::Cross();
            if (thread_.joinable()) thread_.join();
        }
    private:
        void look()
        {
            for (;;)
            {
                const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
                {
                    std::lock_guard<std::mutex> lock(mu_);
                    if (over_) return;
                    for (size_t i = live_.size(); i-- > 0; )
                        if (live_[i]->raised())
                        { live_[i]->bell_->stop(); live_.erase(live_.begin() + static_cast<long>(i)); }
                }
                ETCS::WaitCrossing(seen);
            }
        }
        std::mutex          mu_;
        std::vector<Watch*> live_;
        std::thread         thread_;
        bool                over_ = false;
    };
    bool raised() const { return ctx_.isInterrupted() || ctx_.isTerminated(); }

    const ETCS::SignalContext ctx_;
    std::shared_ptr<Bell>     bell_;
};
#else
// Stops `bell` once `ctx` is raised, for as long as this is held. An op of the
// pool's on the bell itself, which is never ready for no events at all: a raise
// ends it, where it ends every op (ThreadPool::cancel_signalled_io).
class Watch : private ETCS::IOWait
{
public:
    Watch(const ETCS::SignalContext& ctx, std::shared_ptr<Bell> bell) : bell_(std::move(bell))
    {
        ETCS::IOSubmission op{};
        op.op       = ETCS::IOOp::Poll;
        op.fd       = bell_->fd();
        op.priority = 0;
        op.ctx      = ctx;
        op.wait     = this;
        // Refused by a pool that is stopping: nothing would tell it later.
        if (!ETCS::ThreadPool::getInstance().submit(std::move(op))) end(-ECANCELED);
    }
    ~Watch() { drop(); }
    Watch(const Watch&)            = delete;
    Watch& operator=(const Watch&) = delete;
    // From any thread, any number of times: once it returns, nothing `ctx`
    // points at is read again. The bell is stopped by then.
    void drop() { ETCS::ThreadPool::getInstance().end_wait(*this); }

private:
    void end(int r) override { bell_->stop(); IOWait::end(r); }
    std::shared_ptr<Bell> bell_;
};
#endif

class Bodies
{
public:
    static Bodies& get() { static Bodies b; return b; }

    // Runs `body` on a thread of its own. `bell` is what stops it: rung for
    // good when the module goes, if nothing has before.
    void start(std::shared_ptr<Bell> bell, std::function<void()> body)
    {
        std::lock_guard<std::mutex> lock(mu_);
        reap();
        if (over_) return;
        live_.emplace_back();
        One& one = live_.back();
        one.bell = std::move(bell);
        one.thread = std::thread([&one, body = std::move(body)]
        {
            try { body(); }
            catch (const std::exception& e) { ETCS_LOG("Link", "a link's thread ended on: " << e.what()); }
            one.done.store(true, std::memory_order_release);
        });
    }

    ~Bodies()
    {
        std::list<One> all;
        {
            std::lock_guard<std::mutex> lock(mu_);
            over_ = true;
            for (One& o : live_) o.bell->stop();
            all.swap(live_);   // the nodes move, not the threads' references to them
        }
        for (One& o : all) if (o.thread.joinable()) o.thread.join();
    }

private:
    struct One
    {
        std::shared_ptr<Bell> bell;
        std::thread           thread;
        std::atomic<bool>     done{ false };
    };
    void reap()
    {
        for (auto it = live_.begin(); it != live_.end(); )
        {
            if (!it->done.load(std::memory_order_acquire)) { ++it; continue; }
            it->thread.join();
            it = live_.erase(it);
        }
    }
    std::mutex     mu_;
    std::list<One> live_;
    bool           over_ = false;
};

} // namespace etcs_link

#endif // NETWORKPROVIDER_BODIES_H__
