#ifndef NETWORKPROVIDER_LINKHUB_H__
#define NETWORKPROVIDER_LINKHUB_H__
#include "../../../ontology.h"
#include "Link.h"
#include "Room.h"
#include "SocketConnectionState.h"
#include "WebSocket.h"

#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

/*
 * Splice -- a guest and its host joined through this runtime when the host is
 * in another one: what one WebSocket brings goes out on the other. What
 * passes is sealed between those two (Edge.h), and this side has no key to
 * it. Until the host has come for the guest, the guest waits here, for as
 * long as both it and the host's line stay.
 *
 * A child of the LinkHub, gone when either side is.
 */
class Splice : public LifecycleBase<Splice>
{
public:
    WIRE_TYPE_IDENTITY(Splice);
    Splice() = default;
    explicit Splice(std::string room) : room_(std::move(room)) {}

    // What the host comes for this guest by. Not to be guessed: whoever says
    // it is the guest's host.
    bool Id(std::string& id)
    {
        if (!etcs_ws::random_bytes(&token_, sizeof token_)) return false;
        char t[40];
        std::snprintf(t, sizeof t, "%llu-%016llx", static_cast<unsigned long long>(getRID()),
                      static_cast<unsigned long long>(token_));
        id = t;
        return true;
    }
    static bool parse(const std::string& id, ETCS::RID& rid, uint64_t& token)
    {
        unsigned long long r = 0, t = 0;
        if (std::sscanf(id.c_str(), "%llu-%16llx", &r, &t) != 2) return false;
        rid = r; token = t;
        return true;
    }

    void Park(std::unique_ptr<etcs_ws::Wire> guest)
    {
        Establish();
        std::shared_ptr<etcs_ws::Wire> g = std::move(guest);
        etcs_link::Body::start(body_, this, "Splice", bell_,
            [g, met = met_, bell = bell_] { join(*g, *met, *bell); },
            [rid = getRID()] { etcs_link::destroy("NetworkProvider:Splice", rid); });
    }
    bool awaits(uint64_t token) const { return token == token_ && parked(); }
    void Meet(std::unique_ptr<etcs_ws::Wire> host)
    {
        std::lock_guard<std::mutex> lock(met_->mu);
        if (met_->had) return;
        met_->host = std::move(host);
        met_->had  = true;
        bell_->ring();
    }
    bool parked() const { std::lock_guard<std::mutex> lock(met_->mu); return !met_->had; }
    const std::string& room() const { return room_; }
    void end() { bell_->stop(); }

    const std::shared_ptr<etcs_link::Body>& body() const { return body_; }
    void ReleaseConcrete() { if (body_) body_->forget(); bell_->stop(); }
    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "NetworkProvider:Splice", this }(); }

private:
    struct Met { std::mutex mu; std::unique_ptr<etcs_ws::Wire> host; bool had = false; };
    static constexpr size_t kHeld    = 64 * 1024;     // what a guest may say before its host is there
    static constexpr size_t kBacklog = 1024 * 1024;
    static constexpr int    kQuietMs = 20000;

    static void join(etcs_ws::Wire& guest, Met& met, etcs_link::Bell& bell)
    {
        std::unique_ptr<etcs_ws::Wire> host;
        std::string in;
        int  quiet = 0;
        bool open  = true;
        while (open)
        {
            if (!host)
            {
                std::lock_guard<std::mutex> lock(met.mu);
                host = std::move(met.host);
            }
            if (host && !in.empty()) { host->put(in.data(), in.size()); in.clear(); }
            if (!guest.flush() || (host && !host->flush())) break;
            const auto wants = [](etcs_ws::Wire& w, bool room)
            { return static_cast<short>((room ? POLLIN : 0) | (w.owes() ? POLLOUT : 0)); };
            const bool hear_guest = host ? host->backlog() < kBacklog : in.size() < kHeld;
            const bool hear_host  = host && guest.backlog() < kBacklog;
            pollfd p[3] = { { bell.fd(), POLLIN, 0 },
                            { guest.fd(), wants(guest, hear_guest), 0 },
                            { host ? host->fd() : -1, host ? wants(*host, hear_host) : short(0), 0 } };
            const bool more = (hear_guest && guest.more()) || (hear_host && host->more());
            const int  r    = ::poll(p, 3, more ? 0 : kQuietMs);
            if (r < 0 && errno != EINTR) break;
            if (bell.stopped()) break;
            if (p[0].revents) bell.hush();
            if (r == 0 && !more)
            {
                if (++quiet == 2) break;
                guest.probe();
                if (host) host->probe();
                continue;
            }
            // Either side answering counts for itself only: a dead one is the
            // kernel's to notice (TCP_USER_TIMEOUT) while the other talks.
            quiet = 0;
            if (hear_guest && (p[1].revents || guest.more())) open = guest.take(in);
            if (host && !in.empty()) { host->put(in.data(), in.size()); in.clear(); }
            if (hear_host && (p[2].revents || host->more()))
            {
                std::string back;
                open = host->take(back) && open;
                if (!back.empty()) guest.put(back.data(), back.size());
            }
            // A side that is gone while it is not being read.
            const short kGone = POLLERR | POLLHUP | POLLNVAL;
            if ((!hear_guest && (p[1].revents & kGone)) || (!hear_host && (p[2].revents & kGone))) open = false;
        }
        guest.flush(); guest.bye();
        if (host) { host->flush(); host->bye(); }
    }

    std::string                      room_;
    uint64_t                         token_ = 0;
    std::shared_ptr<Met>             met_  = std::make_shared<Met>();
    std::shared_ptr<etcs_link::Bell> bell_ = std::make_shared<etcs_link::Bell>();
    std::shared_ptr<etcs_link::Body> body_;
};

/*
 * Route -- one room a LinkHub answers for, by name: a Room in this runtime,
 * or the standing line of a host in another one, which is told on it when a
 * guest is waiting. A child of the LinkHub; a line's Route goes when the line
 * does.
 */
class Route : public LifecycleBase<Route>
{
public:
    WIRE_TYPE_IDENTITY(Route);
    Route() = default;
    Route(std::string name, ETCS::RID room) : name_(std::move(name)), room_(room) {}

    const std::string& Name() const { return name_; }
    ETCS::RID          Here() const { return room_; }      // 0: hosted elsewhere
    bool               Live() const
    { return room_ ? etcs_link::as<Room>(room_, "Room") != nullptr : !bell_->stopped(); }

    void Line(ETCS::RID hub, std::unique_ptr<etcs_ws::Wire> host);
    // Tells the host that a guest waits under that id.
    void Send(const std::string& id)
    {
        std::lock_guard<std::mutex> lock(out_->mu);
        out_->s += id + "\n";
        bell_->ring();
    }

    const std::shared_ptr<etcs_link::Body>& body() const { return body_; }
    void ReleaseConcrete() { if (body_) body_->forget(); bell_->stop(); }
    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "NetworkProvider:Route", this }(); }

private:
    struct Out { std::mutex mu; std::string s; };
    std::string                      name_;
    ETCS::RID                        room_ = 0;
    std::shared_ptr<Out>             out_  = std::make_shared<Out>();
    std::shared_ptr<etcs_link::Bell> bell_ = std::make_shared<etcs_link::Bell>();
    std::shared_ptr<etcs_link::Body> body_;
};

/*
 * LinkHub -- the router: which room a link coming in on this server's port
 * goes to, by the name in its path. A child of the HttpServer it serves
 * (`web.spawn(NetworkProvider::LinkHub links)`), which finds it among its
 * children as it does its pages, and offers it every WebSocket upgrade.
 *
 *   /link/<room>               a guest for <room>
 *   /link/<room>/host          a host elsewhere, offering <room>
 *   /link/<room>/accept/<id>   that host, coming for guest <id>
 *
 * WHO COMES IN. A hub with a desk named (Require) takes a guest only with a
 * live session there: the desk's Enter is asked about the `etcs-in` cookie,
 * and the account it answers goes to the room with the guest (Room::Whose).
 * A page's cookie is used only from a page of this server. Each hub says for
 * itself: one with no desk named takes anyone. A host is never asked.
 *
 * Its Routes are its children, and so are the Splices it carries for hosts
 * elsewhere. A guest cannot tell which kind of room it came to.
 *
 * A name goes to whoever took it first, until that Room or that line is gone.
 */
class LinkHub : public LifecycleBase<LinkHub>
{
public:
    WIRE_TYPE_IDENTITY(LinkHub);

    void SetPrefix(const std::string& p)
    { std::lock_guard<std::mutex> lock(mu_); prefix_ = p.empty() ? "link" : p; }

    // Guests from here on hold a session `desk` knows. A desk that is gone lets
    // no one in.
    bool Require(ETCS::RID desk)
    {
        if (!ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), desk)) return false;
        std::lock_guard<std::mutex> lock(mu_);
        desk_ = desk;
        return true;
    }

    // `room` is hosted by that Room, here.
    bool Host(const std::string& name, ETCS::RID room)
    {
        if (!word(name) || !etcs_link::as<Room>(room, "Room")) return false;
        std::lock_guard<std::mutex> lock(taking_);
        return !route(name).rid && addTag<Route>(name, room);
    }

    // The connection `c`, asking for `path`: taken off the server's hands for
    // good, or false and untouched.
    bool Upgrade(SocketConnectionState& c, const std::string& path, const ETCS::SignalContext& ctx)
    {
        const PicoHTTPParser& p = c.GetParser();
        const std::string key(p.GetHeader("Sec-WebSocket-Key"));
        const auto up = p.GetHeader("Upgrade");
        if (key.empty() || up.size() != 9 || strncasecmp(up.data(), "websocket", 9) != 0) return false;

        std::vector<std::string> seg;
        for (size_t at = 0; at < path.size(); )
        {
            const size_t next = std::min(path.find('/', at + 1), path.size());
            seg.push_back(path.substr(at + 1, next - at - 1));
            at = next;
        }
        { std::lock_guard<std::mutex> lock(mu_); if (seg.empty() || seg[0] != prefix_) return false; }
        if (seg.size() < 2 || !word(seg[1])) return false;
        const std::string& name = seg[1];
        const bool host   = seg.size() == 3 && seg[2] == "host";
        const bool accept = seg.size() == 4 && seg[2] == "accept";
        if (!host && !accept && seg.size() != 2) return false;

        if (host)
        {
            std::lock_guard<std::mutex> lock(taking_);
            if (route(name).rid) return false;
            Route* r = addTag<Route>(name, ETCS::RID(0));
            auto wire = r ? wireOf(c, key) : nullptr;
            if (!wire) { if (r) r->Delete(); return left(c); }
            ETCS_LOG("LinkHub", "'" << name << "' is hosted elsewhere, and its line is up.");
            r->Line(getRID(), std::move(wire));
            return true;
        }
        if (accept)
        {
            ETCS::RID rid = 0; uint64_t token = 0;
            if (!Splice::parse(seg[3], rid, token)) return false;
            etcs_link::each_child<Splice>(getRID(), "Splice", [&](Splice& s)
            {
                if (s.getRID() != rid || s.room() != name || !s.awaits(token)) return true;
                if (auto wire = wireOf(c, key)) s.Meet(std::move(wire));
                return false;
            });
            return left(c);
        }
        const At at = route(name);
        if (!at.rid) return false;
        std::string account;
        if (!admitted(p, ctx, account)) { ETCS_LOG("LinkHub", "'" << name << "' takes no one who is not signed in."); return false; }
        if (at.here)
        {
            if (auto wire = wireOf(c, key)) Room::TakeAt(at.here, std::move(wire), account);
            return left(c);
        }
        size_t waiting = 0;
        etcs_link::each_child<Splice>(getRID(), "Splice", [&](Splice& s)
        { waiting += s.room() == name && s.parked(); return true; });
        if (waiting >= kWaiting) { ETCS_LOG("LinkHub", "'" << name << "' has " << waiting << " guests waiting already."); return false; }
        Splice* s = addTag<Splice>(name);
        std::string id;
        auto wire = s && s->Id(id) ? wireOf(c, key) : nullptr;
        if (!wire) { if (s) s->Delete(); return left(c); }
        s->Park(std::move(wire));
        etcs_link::each_child<Route>(getRID(), "Route", [&](Route& r)
        { if (r.getRID() != at.rid) return true; r.Send(account.empty() ? id : id + " " + account); return false; });
        return true;
    }

    // Whether this request may be a guest, and if a desk says so, whose.
    bool admitted(const PicoHTTPParser& p, const ETCS::SignalContext& ctx, std::string& account)
    {
        ETCS::RID desk = 0;
        { std::lock_guard<std::mutex> lock(mu_); desk = desk_; }
        if (!desk) return true;

        // A browser says where the page came from. Another site's page must not
        // open a link with the cookie of this one.
        const std::string_view origin = p.GetHeader("Origin");
        if (!origin.empty())
        {
            const size_t at = origin.find("://");
            if (at == std::string_view::npos || origin.substr(at + 3) != p.GetHeader("Host")) return false;
        }
        const std::string cookies = "; " + std::string(p.GetHeader("Cookie"));
        const size_t at = cookies.find("; etcs-in=");
        if (at == std::string::npos) return false;
        const std::string_view hex = std::string_view(cookies).substr(at + 10, cookies.find(';', at + 10) - (at + 10));

        ETCS::Buffer data;
        if (hex.size() % 2 || hex.size() / 2 > ETCS::Buffer::bufsize) return false;
        for (size_t i = 0; i < hex.size(); i += 2)
        {
            const int a = nibble(hex[i]), b = nibble(hex[i + 1]);
            if (a < 0 || b < 0) return false;
            const char byte = static_cast<char>(a * 16 + b);
            data.writeRaw(&byte, 1);
        }
        ETCS::LifetimeHold held = ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), desk);
        if (!held) return false;
        const std::string enter = held.get()->getSourceTag().toString() + ".Enter";
        try { ETCS::Entity::callFromOutside(held.get(), ETCS::Buffer(enter.c_str()), data, ctx); }
        catch (const std::exception& x) { ETCS_LOG("LinkHub", enter << " failed: " << x.what()); return false; }
        const std::string said(data.buf, data.written);
        if (said.compare(0, 3, "ok ") != 0 || !word(said.substr(3))) return false;
        account = said.substr(3);
        return true;
    }
    static int nibble(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

    // How many rooms are answered for. The rest is said in the log.
    size_t Info()
    {
        size_t n = 0, links = 0;
        etcs_link::each_child<Splice>(getRID(), "Splice", [&](Splice&) { ++links; return true; });
        ETCS_LOG("LinkHub", "RID:" << getRID() << " carries " << links << " link(s) for hosts elsewhere");
        etcs_link::each_child<Route>(getRID(), "Route", [&](Route& r)
        {
            if (!r.Live()) return true;
            ETCS_LOG("LinkHub", "  '" << r.Name() << "' " << (r.Here() ? "Room RID:" + std::to_string(r.Here()) : std::string("elsewhere")));
            ++n;
            return true;
        });
        return n;
    }

    bool DeleteConcrete() override
    {
        etcs_link::close_children<Route>(getRID(), "Route");
        etcs_link::close_children<Splice>(getRID(), "Splice");
        return ETCS::DestroyEvent{ "NetworkProvider:LinkHub", this }();
    }

private:
    static constexpr size_t kWaiting = 32;    // guests waiting for one host

    // Whether the connection's socket has been taken from it, whatever came of
    // that: then there is nothing left to answer the request on.
    static bool left(SocketConnectionState& c) { return c.GetClientFd() == -1; }
    static bool word(const std::string& s)
    {
        return !s.empty() && s.size() <= 64
            && s.find_first_of(" /?#\n\r\t") == std::string::npos;
    }
    struct At { ETCS::RID rid = 0, here = 0; };
    // The live route to `name`; one whose Room is gone goes with it.
    At route(const std::string& name)
    {
        At at;
        ETCS::RID dead = 0;
        etcs_link::each_child<Route>(getRID(), "Route", [&](Route& r)
        {
            if (r.Name() != name) return true;
            if (!r.Live()) { dead = r.getRID(); return true; }
            at = { r.getRID(), r.Here() };
            return false;
        });
        if (dead) etcs_link::destroy("NetworkProvider:Route", dead);
        return at;
    }
    // The connection's socket, and its TLS session if it has one, as a wire of
    // this runtime's, answered 101. The pooled connection it was accepted on
    // is given back empty.
    static std::unique_ptr<etcs_ws::Wire> wireOf(SocketConnectionState& c, const std::string& key)
    {
        const std::string accept = etcs_ws::accept_key(key);
        if (accept.empty()) return nullptr;
        // An emscripten socket asks for this protocol, and hangs up without it.
        const bool binary = c.GetParser().GetHeader("Sec-WebSocket-Protocol").find("binary") != std::string_view::npos;
        const bool tls    = c.GetTLS().IsEstablished();
        const int  fd     = c.TakeClientFd();
        if (fd < 0) return nullptr;
        std::unique_ptr<etcs_ws::Socket> s;
        if (tls)
        {
            auto t = std::make_unique<etcs_ws::TlsSocket>(fd);
            const bool over = t->tls().TakeFrom(c.GetTLS());
            c.Reset();
            if (!over) return nullptr;
            s = std::move(t);
        }
        else { s = std::make_unique<etcs_ws::PlainSocket>(fd); c.Reset(); }
        const int one = 1; const unsigned gone_ms = 60000;
        ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        ::setsockopt(fd, IPPROTO_TCP, TCP_USER_TIMEOUT, &gone_ms, sizeof gone_ms);
        auto w = std::make_unique<etcs_ws::Wire>(std::move(s), etcs_ws::Wire::Speaks::Server);
        w->raw("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
               "Sec-WebSocket-Accept: " + accept + "\r\n"
               + (binary ? "Sec-WebSocket-Protocol: binary\r\n" : "") + "\r\n");
        return w;
    }

    std::mutex  mu_;
    std::string prefix_ = "link";
    ETCS::RID   desk_ = 0;       // 0: anyone comes in
    std::mutex  taking_;      // two asking for one name at one moment
};

inline void Route::Line(ETCS::RID hub, std::unique_ptr<etcs_ws::Wire> host)
{
    Establish();
    std::shared_ptr<etcs_ws::Wire> w = std::move(host);
    etcs_link::Body::start(body_, this, "Route", bell_,
        [w, out = out_, bell = bell_]
        {
            using etcs_link::Bell;
            std::string in;
            for (int quiet = 0; !bell->stopped(); )
            {
                {
                    std::lock_guard<std::mutex> lock(out->mu);
                    if (!out->s.empty()) { w->put(out->s.data(), out->s.size()); out->s.clear(); }
                }
                if (!w->flush()) break;
                const auto woke = bell->wait(w->fd(), static_cast<short>(POLLIN | (w->owes() ? POLLOUT : 0)), 20000);
                if (woke == Bell::Woke::Quiet) { if (++quiet == 2) break; w->probe(); continue; }
                if (woke != Bell::Woke::Socket) continue;
                quiet = 0;
                in.clear();                         // a host says nothing on its line
                if (!w->take(in)) break;
            }
            w->bye();
            bell->stop();
        },
        [hub, name = name_, rid = getRID()]
        {
            ETCS_LOG("LinkHub", "'" << name << "' lost its host.");
            // Who still waits for that host waits for nothing now.
            etcs_link::each_child<Splice>(hub, "Splice", [&](Splice& s)
            { if (s.room() == name && s.parked()) s.end(); return true; });
            etcs_link::destroy("NetworkProvider:Route", rid);
        });
}

#endif // NETWORKPROVIDER_LINKHUB_H__
