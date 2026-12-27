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
#include <sys/eventfd.h>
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
    Bell() : fd_(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)) {}
    ~Bell() { if (fd_ >= 0) ::close(fd_); }
    Bell(const Bell&)            = delete;
    Bell& operator=(const Bell&) = delete;

    int  fd() const { return fd_; }
    void ring()
    {
        const uint64_t one = 1;
        while (::write(fd_, &one, sizeof one) < 0 && errno == EINTR) {}
    }
    // Rung for good: every wait on this bell from now on answers Stopped.
    void stop() { stopped_.store(true, std::memory_order_release); ring(); }
    bool stopped() const { return stopped_.load(std::memory_order_acquire); }
    void hush()
    {
        uint64_t n = 0;
        while (::read(fd_, &n, sizeof n) < 0 && errno == EINTR) {}
    }

    enum class Woke { Socket, Rung, Stopped, Quiet };
    // Asleep until `fd` answers `events`, the bell rings, or -- where the wait
    // is on the network's own patience -- `quiet_ms` pass with neither.
    Woke wait(int fd, short events, int quiet_ms = -1)
    {
        pollfd p[2] = { { fd, events, 0 }, { fd_, POLLIN, 0 } };
        while (true)
        {
            if (stopped()) return Woke::Stopped;
            const int r = ::poll(p, 2, quiet_ms);
            if (r < 0 && errno == EINTR) continue;
            if (r == 0) return Woke::Quiet;
            if (p[1].revents) { hush(); if (stopped()) return Woke::Stopped; if (!p[0].revents) return Woke::Rung; }
            return Woke::Socket;
        }
    }

private:
    int               fd_;
    std::atomic<bool> stopped_{ false };
};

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
