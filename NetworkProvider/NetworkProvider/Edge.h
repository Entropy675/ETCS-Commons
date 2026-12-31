#ifndef NETWORKPROVIDER_EDGE_H__
#define NETWORKPROVIDER_EDGE_H__
#include "../../../ontology.h"
#include "../../../libs/monocypher.h"
#include "Bodies.h"
#include "Export.h"
#include "WebSocket.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <poll.h>
#include <sys/socket.h>

/*
 * THE EDGE BETWEEN TWO RUNTIMES: one socket, and everything they ask of each
 * other on it. However many surfaces are bound over a link, however many
 * verbs run and streams are open, it is this one connection, and one thread
 * that speaks on it.
 *
 *   B  id name type hash wrappers    bind a surface to what `name` reaches
 *   C  id name action payload        run an action there
 *   R  id ok body | reason           the answer to either
 *   O  ch name                       a stream channel to what `name` reaches
 *   D  ch bytes                      the channel's bytes
 *   A  ch n                          n of them have been read there
 *   E  ch                            no more will come
 *   X  ch reason                     the end that was there is gone
 *
 * A STREAM IS A CHANNEL. Each half of a remote pair sits on one end of a
 * local socketpair and is the ordinary pair machinery, the offer and the
 * wrappers included (Entity::callRemote, serveRemoteStream); the edge carries
 * that socketpair's bytes and reads none of them. A channel may have kWindow
 * bytes on the way, and its reader gives back what it has taken ('A'), so a
 * slow stream holds back its own producer and nothing else on the link.
 *
 * SYMMETRIC. Either side publishes and either side asks. They differ in who
 * dialled, which is only told by which channel numbers each one opens.
 *
 * SEALED. The hello makes a fresh key each way (X25519) and every frame after
 * it is sealed under them and numbered (XChaCha20-Poly1305), so a hub that
 * passes a link on (LinkHub.h) carries bytes it cannot read, and a frame
 * altered, dropped or repeated ends the link. It says nothing about WHO is
 * there: neither side proves an identity.
 *
 * ONE EPOCH. Both sides send a digest of the core and the ontology they were
 * built from, and a link between two that differ is refused.
 *
 * A LINK LOST ENDS WHAT RAN ON IT: its streams see their end, whoever waits
 * for an answer is told there is none, a verb still running for the far side
 * is interrupted, and what the far side made here to last as long as its link
 * (keep) is deleted.
 */
namespace etcs_link
{

// ── Fields in a frame ───────────────────────────────────────────────────────
struct Writer
{
    std::string s;
    explicit Writer(char op) : s(1, op) {}
    template <typename T> Writer& num(T v) { s.append(reinterpret_cast<const char*>(&v), sizeof v); return *this; }
    Writer& str(std::string_view v) { num(static_cast<uint32_t>(v.size())); s.append(v); return *this; }
    Writer& rest(std::string_view v) { s.append(v); return *this; }
};
struct Reader
{
    std::string_view s;
    bool             ok = true;
    template <typename T> T num()
    {
        T v{};
        if (s.size() < sizeof v) { ok = false; return v; }
        std::memcpy(&v, s.data(), sizeof v);
        s.remove_prefix(sizeof v);
        return v;
    }
    std::string str()
    {
        const uint32_t n = num<uint32_t>();
        if (!ok || s.size() < n) { ok = false; return {}; }
        std::string v(s.substr(0, n));
        s.remove_prefix(n);
        return v;
    }
};

// What both sides must have been built from: every core and ontology header.
inline const std::string& epoch()
{
    static const std::string e = []
    {
        std::map<std::string, std::string> held;
        for (auto const& [key, hash] : ETCS::Entity::getManifest())
        {
            const std::string k = key.toString();
            if (k.compare(0, 5, "CORE:") == 0 || k.compare(0, 9, "ONTOLOGY:") == 0) held[k] = hash.toString();
        }
        std::string all;
        for (auto& [k, h] : held) all += k + "=" + h + "\n";
        std::string out(32, '\0');
        etcs_monocypher::crypto_blake2b(reinterpret_cast<uint8_t*>(&out[0]), out.size(),
                                        reinterpret_cast<const uint8_t*>(all.data()), all.size());
        return out;
    }();
    return e;
}

// One direction's seal: a key, and how many frames it has sealed.
class SealedWay
{
public:
    ~SealedWay() { etcs_monocypher::crypto_wipe(key_, sizeof key_); }
    void key(const uint8_t k[32]) { std::memcpy(key_, k, 32); n_ = 0; }
    static constexpr size_t kMac = 16;

    void lock(std::string_view plain, std::string& out)
    {
        uint8_t nonce[24] = {};
        std::memcpy(nonce, &n_, sizeof n_); ++n_;
        const size_t at = out.size();
        out.resize(at + kMac + plain.size());
        auto* p = reinterpret_cast<uint8_t*>(&out[at]);
        etcs_monocypher::crypto_aead_lock(p + kMac, p, key_, nonce, nullptr, 0,
                                          reinterpret_cast<const uint8_t*>(plain.data()), plain.size());
    }
    bool open(std::string_view sealed, std::string& plain)
    {
        if (sealed.size() < kMac) return false;
        uint8_t nonce[24] = {};
        std::memcpy(nonce, &n_, sizeof n_); ++n_;
        plain.resize(sealed.size() - kMac);
        const auto* p = reinterpret_cast<const uint8_t*>(sealed.data());
        return etcs_monocypher::crypto_aead_unlock(reinterpret_cast<uint8_t*>(&plain[0]), p, key_, nonce, nullptr, 0,
                                                   p + kMac, plain.size()) == 0;
    }
private:
    uint8_t  key_[32] = {};
    uint64_t n_ = 0;
};

// The kernel's word on who is at the far end of a socket file.
struct Credentials
{
    bool     known = false;
    uint32_t uid   = 0;
    int32_t  pid   = 0;
    static Credentials of(int fd)
    {
        Credentials c;
#if defined(__EMSCRIPTEN__)
        (void)fd;
#else
        sockaddr_storage at{};
        socklen_t        len = sizeof at;
        ucred            cr{};
        socklen_t        clen = sizeof cr;
        if (::getsockname(fd, reinterpret_cast<sockaddr*>(&at), &len) == 0 && at.ss_family == AF_UNIX
            && ::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &clen) == 0)
        { c.known = true; c.uid = cr.uid; c.pid = cr.pid; }
#endif
        return c;
    }
};

// ── A node's wrappers on a link ─────────────────────────────────────────────
// The stages every frame to or from a node passes (ontology/Wrapper.h): its
// Wrapper children that apply to a socket, in order. A stream's are walked by
// its MirrorBuffer; a verb's here.
struct Stages
{
    std::vector<ETCS::Entity*>       at;
    std::vector<ETCS::IWireWrapper*> stage;

    explicit Stages(ETCS::Entity& node)
    {
        std::vector<std::pair<ETCS::Buffer, ETCS::RID>> children;
        node.getTypedChildren(children);
        static const ETCS::Buffer kWrapper("Wrapper");
        for (auto& [tag, rid] : children)
        {
            ETCS::Entity* c = node.getTypedChild(tag, rid);
            void* w = c && c->hasTag(kWrapper) ? c->getInterfacePointer(kWrapper) : nullptr;
            if (!w) continue;
            auto* s = static_cast<ETCS::IWireWrapper*>(w);
            if (!(static_cast<uint8_t>(s->Scope()) & static_cast<uint8_t>(ETCS::WireScope::Socket))) continue;
            at.push_back(c);
            stage.push_back(s);
        }
    }
    // "Module:Type Module:Type": what a surface must carry too.
    std::string names() const
    {
        std::string s;
        for (ETCS::Entity* e : at) s += e->getSourceModule().toString() + ":" + e->getSourceTag().toString() + " ";
        return s;
    }
    bool wrap(ETCS::MBuffer& io, const ETCS::SignalContext& ctx)
    {
        for (auto* s : stage) if (!s->Wrap(io, ctx)) return false;
        return true;
    }
    bool unwrap(ETCS::MBuffer& io, const ETCS::SignalContext& ctx)
    {
        for (size_t i = stage.size(); i-- > 0; ) if (!stage[i]->Unwrap(io, ctx)) return false;
        return true;
    }
    // Each stage is a gate (ontology/Gate.h), and an opening on this link is a
    // crossing it judges: "<uid> <pid>" of the far side where the kernel says,
    // and nothing where it does not.
    bool accept(const Credentials& who) const
    {
        for (ETCS::Entity* e : at)
        {
            void* g = e->getInterfacePointer(ETCS::Buffer("Gate"));
            if (!g) continue;
            ETCS::Buffer probe;
            if (who.known) probe << who.uid << who.pid;
            if (!static_cast<Gate_*>(g)->Accepts(probe)) return false;
        }
        return true;
    }
};

class Edge : public std::enable_shared_from_this<Edge>
{
public:
    // `publisher`: the Room or Peer whose Exports the far side may reach.
    // `name`: what this side is called in the hello.
    Edge(ETCS::RID publisher, std::string name) : publisher_(publisher), name_(std::move(name)) {}

    std::shared_ptr<Bell> bell() const { return bell_; }
    void end() { bell_->stop(); }

    enum class State { Dialling, Open, Lost, Over };
    State       state() const   { std::lock_guard<std::mutex> l(mu_); return state_; }
    bool        isOpen() const  { return state() == State::Open; }
    std::string farName() const { std::lock_guard<std::mutex> l(mu_); return far_name_; }
    size_t      channels() const { return channel_count_.load(std::memory_order_relaxed); }
    // A name one side says at the hello belongs to its edge from then until
    // that edge is over.
    void claim(const std::string& n)        { std::lock_guard<std::mutex> l(mu_); far_name_ = n; }
    bool claims(const std::string& n) const { std::lock_guard<std::mutex> l(mu_); return state_ < State::Lost && far_name_ == n; }
    Credentials who() const     { std::lock_guard<std::mutex> l(mu_); return who_; }
    // Counts the times this edge has opened: what was bound on an earlier one
    // binds again.
    uint64_t    opened() const  { std::lock_guard<std::mutex> l(mu_); return opened_; }
    // Why the last attempt did not open, in a line.
    std::string why() const     { std::lock_guard<std::mutex> l(mu_); return why_; }

    // ── The bodies: run on a thread of Bodies, until the edge is over ───────
    // The far side dialled. `admit` answers why its name may not link, or
    // nothing.
    using Admit = std::function<std::string(const std::string& far_name)>;
    void serve(std::shared_ptr<etcs_ws::Wire> wire, const Admit& admit)
    {
        std::string in, why;
        if (greeted(*wire, in, why, admit)) run(*wire, in, false);
        else ETCS_LOG("Edge", "a link was not taken: " << why);
        over(why);
    }
    // This side dials, and dials again whenever the link is lost, until the
    // edge is ended or the two turn out to be of different epochs. The first
    // try is not repeated: whoever asked for it is waiting on the answer.
    void dial(const std::string& url, bool insecure, const std::function<std::string()>& cookie = {})
    {
        int  wait_ms = kFirstWaitMs;
        bool ever    = false;
        while (!bell_->stopped())
        {
            std::string in, why;
            bool parted = false;
            auto wire = etcs_ws::dial(url, insecure, *bell_, why, cookie ? cookie() : std::string());
            if (wire && greet(*wire, in, why, parted))
            {
                ETCS_LOG("Edge", (ever ? "linked again to '" : "linked to '") << farName() << "' at " << url << ".");
                ever    = true;
                wait_ms = kFirstWaitMs;
                run(*wire, in, true);
                wire.reset();
                if (bell_->stopped()) break;
                ETCS_LOG("Edge", "lost the link to " << url << " -- dialling again.");
            }
            else
            {
                if (!ever || parted) { over(why); return; }
                ETCS_LOG("Edge", url << ": " << why << " -- again in " << wait_ms / 1000 << " s.");
                set(State::Lost, why);
            }
            if (bell_->wait(-1, 0, wait_ms) == Bell::Woke::Stopped) break;
            wait_ms = std::min(wait_ms * 2, kLastWaitMs);
        }
        over("closed");
    }
    // Waits for the first try to open or fail.
    bool opens(const ETCS::SignalContext& ctx, std::string& why)
    {
        auto one = std::make_shared<Bell>();
        Watch heard(ctx, one);
        {
            std::lock_guard<std::mutex> l(mu_);
            if (state_ == State::Dialling) opener_ = one;
        }
        while (state() == State::Dialling)
            if (one->wait(-1, 0) == Bell::Woke::Stopped) { why = "interrupted"; return false; }
        std::lock_guard<std::mutex> l(mu_);
        why = why_;
        return state_ == State::Open;
    }

    // ── Asking the far side ─────────────────────────────────────────────────
    bool bind(const std::string& name, ETCS::Entity& surface, const ETCS::SignalContext& ctx, std::string& why)
    {
        const ETCS::Buffer tag = surface.getSourceTag();
        std::string none;
        return ask('B', Writer(0).str(name).str(surface.getSourceModule().toString() + ":" + tag.toString())
                                 .num<uint64_t>(surface.tagHash(tag)).str(Stages(surface).names()).s,
                   ctx, none, why);
    }
    // Runs `action` on what `name` reaches, through the surface's own stages.
    bool work(const std::string& name, const std::string& action, ETCS::Buffer& data, ETCS::Entity& surface,
              const ETCS::SignalContext& ctx, std::string& why)
    {
        Stages stages(surface);
        ETCS::MBuffer io;
        io.writeRaw(data.buf, data.written);
        if (!stages.wrap(io, ctx)) { why = "a wrapper here would not let it out"; return false; }
        std::string answer;
        if (!ask('C', Writer(0).str(name).str(action).rest({ io.buf, io.written }).s, ctx, answer, why)) return false;
        io.reset();
        if (answer.size() > ETCS::MBuffer::bufsize || !io.writeRaw(answer.data(), answer.size()) || !stages.unwrap(io, ctx))
        { why = "a wrapper here would not take the answer"; return false; }
        data.reset();
        if (!data.writeRaw(io.buf, io.written)) { why = "the answer is larger than a Buffer"; return false; }
        return true;
    }
    // A connected fd whose far end is what `name` reaches. The caller's; -1
    // when the link is not open.
    int channel(const std::string& name)
    {
        int sv[2];
        if (!etcs_ws::pair(sv)) return -1;
        etcs_ws::set_nonblocking(sv[1]);
        {
            std::lock_guard<std::mutex> l(mu_);
            if (state_ == State::Open)
            {
                next_channel_ += 2;
                newcomers_.emplace_back(next_channel_, sv[1]);
                outbox_.push_back(Writer('O').num(next_channel_).str(name).s);
                bell_->ring();
                return sv[0];
            }
        }
        ::close(sv[0]);
        ::close(sv[1]);
        return -1;
    }

    // ── What the far side does here ─────────────────────────────────────────
    // The edge that what runs on this thread was asked for over -- a verb, or
    // the taking end of a stream -- or null for what was run in this runtime.
    static Edge* caller() { return caller_; }
    // Deletes that entity when the link is lost or closed. False when it has
    // been already, and the entity is then the caller's to delete.
    bool keep(const char* key, ETCS::RID rid)
    {
        std::lock_guard<std::mutex> l(mu_);
        if (state_ != State::Open) return false;
        // Not the ones that have gone since: a guest may make and lose any
        // number of them on one link.
        kept_.erase(std::remove_if(kept_.begin(), kept_.end(), [](const auto& k)
        { return !ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), k.second); }), kept_.end());
        kept_.emplace_back(key, rid);
        return true;
    }

    // Run each time the link opens again after a loss, on a pool thread.
    void onOpened(std::function<void()> f) { std::lock_guard<std::mutex> l(mu_); on_opened_.push_back(std::move(f)); }

private:
    static constexpr int    kFirstWaitMs = 1000;
    static constexpr int    kLastWaitMs  = 30000;
    static constexpr int    kQuietMs     = 20000;         // silence before the far side is asked for a word
    static constexpr size_t kBodyMax     = 128 * 1024;    // the largest frame taken
    static constexpr size_t kPiece       = 32 * 1024;     // the most of a channel's bytes in one
    static constexpr size_t kWindow      = 256 * 1024;    // a channel's bytes on the way
    static constexpr size_t kBacklog     = 1024 * 1024;   // unsent bytes above which no channel is read
    static constexpr size_t kChannels    = 256;           // open at once, both sides' together
    static constexpr int    kVerbs       = 64;            // running here at once for the far side

    // One connection's time: what runs here for the far side is under `ctx`,
    // raised when the connection goes.
    struct Span
    {
        ETCS::SignalFlag    ended{ 0 };
        ETCS::SignalContext ctx;
        std::atomic<int>    verbs{ 0 };
        Span() { ctx.setParent(&ETCS::RootSignalContext()); ctx.interrupt = &ended; }
    };
    struct Ask
    {
        Bell        bell;
        bool        done = false, ok = false;
        std::string body;
    };
    struct Channel
    {
        int         fd = -1;
        std::string in;              // from the far side, not yet written to fd
        size_t      at     = 0;      // of `in`, written
        size_t      taken  = 0;      // written since the last 'A'
        size_t      credit = kWindow;
        bool        ended    = false;   // 'E' sent: nothing more to read from fd
        bool        far_ends = false;   // 'E' or 'X' came: shut fd's writing once `in` is out
        bool        far_gone = false;   // 'X' came
        bool        shut     = false;
        bool        hung     = false;   // the end here is gone
        size_t left() const { return in.size() - at; }
    };

    void set(State s, const std::string& why)
    {
        std::shared_ptr<Bell> told;
        {
            std::lock_guard<std::mutex> l(mu_);
            state_ = s;
            why_   = why;
            if (s != State::Dialling) told.swap(opener_);
        }
        if (told) told->ring();
    }
    void over(const std::string& why) { set(State::Over, why); }

    // ── The hello ───────────────────────────────────────────────────────────
    //   dialler    'H' name epoch key        accepter   'W' name epoch key
    //                                                or 'N' reason
    // Everything after is sealed.
    struct Exchange
    {
        uint8_t secret[32], pub[32];
        bool made;
        Exchange() : made(etcs_ws::random_bytes(secret, 32)) { etcs_monocypher::crypto_x25519_public_key(pub, secret); }
        ~Exchange() { etcs_monocypher::crypto_wipe(secret, 32); }
        std::string_view key() const { return { reinterpret_cast<const char*>(pub), 32 }; }
    };
    // Both directions' keys, from the shared secret and all that was said.
    bool keys(const Exchange& mine, const std::string& theirs, const std::string& said, bool dialled)
    {
        uint8_t shared[32], out[64];
        if (theirs.size() != 32) return false;
        etcs_monocypher::crypto_x25519(shared, mine.secret, reinterpret_cast<const uint8_t*>(theirs.data()));
        uint8_t any = 0;
        for (uint8_t b : shared) any |= b;
        std::string m("ETCS link", 9);
        m.append(reinterpret_cast<const char*>(shared), 32);
        m += said;
        etcs_monocypher::crypto_blake2b(out, sizeof out, reinterpret_cast<const uint8_t*>(m.data()), m.size());
        sends_.key(dialled ? out : out + 32);
        takes_.key(dialled ? out + 32 : out);
        etcs_monocypher::crypto_wipe(&m[0], m.size());
        etcs_monocypher::crypto_wipe(shared, sizeof shared);
        etcs_monocypher::crypto_wipe(out, sizeof out);
        return any != 0;
    }
    static void plain(etcs_ws::Wire& w, const std::string& body)
    {
        const uint32_t n = static_cast<uint32_t>(body.size());
        std::string f(reinterpret_cast<const char*>(&n), 4);
        f += body;
        w.put(f.data(), f.size());
    }
    // The next whole body at the front of `in`, waiting for it `patience` ms
    // of silence at most.
    bool hear(etcs_ws::Wire& w, std::string& in, std::string& body, int patience, std::string& why)
    {
        while (true)
        {
            uint32_t n = 0;
            if (in.size() >= 4) std::memcpy(&n, in.data(), 4);
            if (n > 4096) { why = "the far side does not speak this"; return false; }
            if (in.size() >= 4 && in.size() >= 4 + n) { body.assign(in, 4, n); in.erase(0, 4 + n); return true; }
            if (!w.flush()) { why = "the connection went during the hello"; return false; }
            switch (bell_->wait(w.fd(), static_cast<short>(POLLIN | (w.owes() ? POLLOUT : 0)), patience))
            {
                case Bell::Woke::Stopped: why = "interrupted"; return false;
                case Bell::Woke::Quiet:   why = "nothing was said"; return false;
                case Bell::Woke::Rung:    continue;
                case Bell::Woke::Socket:  break;
            }
            if (!w.take(in) && in.size() < 4) { why = "the connection closed during the hello"; return false; }
        }
    }
    bool greeted(etcs_ws::Wire& w, std::string& in, std::string& why, const Admit& admit)
    {
        std::string said;
        if (!hear(w, in, said, etcs_ws::kStepMs, why)) return false;
        Reader r{ said };
        const char  op    = r.num<char>();
        std::string name  = r.str(), theirs = r.str(), key = r.str();
        const auto  no    = [&](const std::string& reason)
        { why = reason; plain(w, Writer('N').str(reason).s); w.flush(); return false; };
        const bool word = !name.empty() && name.size() <= 64
            && std::all_of(name.begin(), name.end(), [](unsigned char c) { return c > ' ' && c < 0x7F; });
        if (!r.ok || op != 'H' || !word) return no("that is not a hello");
        if (theirs != epoch()) return no("another epoch: a different core or ontology");
        if (std::string bar = admit ? admit(name) : std::string(); !bar.empty()) return no(bar);
        Exchange x;
        if (!x.made) return no("no randomness here");
        const std::string answer = Writer('W').str(name_).str(epoch()).str(x.key()).s;
        if (!keys(x, key, said + answer, false)) return no("that is not a key");
        plain(w, answer);
        begin(name, w.fd());
        return true;
    }
    bool greet(etcs_ws::Wire& w, std::string& in, std::string& why, bool& parted)
    {
        Exchange x;
        if (!x.made) { why = "no randomness here"; return false; }
        const std::string mine = Writer('H').str(name_).str(epoch()).str(x.key()).s;
        plain(w, mine);
        // No limit on the wait for the welcome: a host reached through a hub
        // comes for a guest when it gets to it. The connection going, or this
        // edge ending, ends it.
        std::string said;
        if (!hear(w, in, said, -1, why)) return false;
        Reader r{ said };
        const char op = r.num<char>();
        if (op == 'N')
        {
            why    = r.str();
            parted = why.compare(0, 13, "another epoch") == 0;
            return false;
        }
        const std::string name = r.str(), theirs = r.str(), key = r.str();
        if (!r.ok || op != 'W')  { why = "the far side does not speak this"; return false; }
        if (theirs != epoch())   { why = "another epoch: a different core or ontology"; parted = true; return false; }
        if (!keys(x, key, mine + said, true)) { why = "the far side's key is not one"; return false; }
        begin(name, w.fd());
        return true;
    }
    void begin(const std::string& far, int fd)
    {
        {
            std::lock_guard<std::mutex> l(mu_);
            far_name_ = far;
            who_      = Credentials::of(fd);
            ++opened_;
            span_ = std::make_shared<Span>();
            outbox_.clear();
        }
        set(State::Open, "");
        std::vector<std::function<void()>> told;
        std::shared_ptr<Span>              span;   // each task holds what its context points at
        { std::lock_guard<std::mutex> l(mu_); span = span_; if (opened_ > 1) told = on_opened_; }
        for (auto& f : told)
            try { ETCS::ThreadPool::getInstance().enqueue(ETCS::Priority::Medium, span->ctx, [span, f] { f(); }); }
            catch (const std::exception&) {}    // the pool is stopping, and so is this
    }

    // ── The link, open ──────────────────────────────────────────────────────
    void run(etcs_ws::Wire& w, std::string& in, bool dialled)
    {
        {
            std::lock_guard<std::mutex> l(mu_);
            next_channel_ = dialled ? 1u : 2u;
        }
        bool open  = frames(in);
        int  quiet = 0;
        std::vector<pollfd>   polled;
        std::vector<uint32_t> which;
        while (open && !bell_->stopped())
        {
            post(w);
            if (!w.flush()) break;
            polled.assign(2, pollfd{});
            polled[0] = { bell_->fd(), POLLIN, 0 };
            polled[1] = { w.fd(), static_cast<short>(POLLIN | (w.owes() ? POLLOUT : 0)), 0 };
            which.clear();
            const bool room = w.backlog() < kBacklog;
            for (auto& [id, c] : channels_)
            {
                short ev = 0;
                if (!c.ended && c.credit > 0 && room) ev |= POLLIN;
                if (c.left() > 0) ev |= POLLOUT;
                if (!ev && c.hung) continue;       // told already, and nothing to do for it yet
                polled.push_back({ c.fd, ev, 0 });
                which.push_back(id);
            }
            const int r = ::poll(polled.data(), polled.size(), w.more() ? 0 : w.probes() ? kQuietMs : -1);
            if (r < 0 && errno != EINTR) break;
            if (r == 0 && !w.more())
            {
                // Silence, twice: once to ask for a word, once for none coming.
                if (++quiet == 2) { ETCS_LOG("Edge", "'" << farName() << "' has gone quiet -- the link is lost."); break; }
                w.probe();
                continue;
            }
            if (polled[0].revents) bell_->hush();
            if (polled[1].revents || w.more())
            {
                quiet = 0;
                const bool more = w.take(in);
                if (!frames(in) || !more) break;
            }
            for (size_t i = 0; i < which.size(); ++i)
                if (polled[i + 2].revents) moved(which[i], polled[i + 2].revents);
        }
        w.bye();
        finish();
    }

    // Everything waiting to go, sealed in the order it was said.
    void post(etcs_ws::Wire& w)
    {
        std::vector<std::string> out;
        {
            std::lock_guard<std::mutex> l(mu_);
            for (auto& [id, fd] : newcomers_) channels_[id].fd = fd;
            newcomers_.clear();
            out.swap(outbox_);
        }
        channel_count_.store(channels_.size(), std::memory_order_relaxed);
        std::string f;
        for (const std::string& b : out)
        {
            const uint32_t n = static_cast<uint32_t>(b.size() + SealedWay::kMac);
            f.append(reinterpret_cast<const char*>(&n), 4);
            sends_.lock(b, f);
        }
        if (!f.empty()) w.put(f.data(), f.size());
    }
    void say(std::string body)
    {
        std::lock_guard<std::mutex> l(mu_);
        if (state_ != State::Open) return;
        outbox_.push_back(std::move(body));
        bell_->ring();
    }

    // Every whole frame at the front of `in`. False ends the link.
    bool frames(std::string& in)
    {
        size_t at = 0;
        std::string body;
        bool ok = true;
        while (ok && in.size() - at >= 4)
        {
            uint32_t n = 0;
            std::memcpy(&n, in.data() + at, 4);
            if (n > kBodyMax) { ETCS_LOG("Edge", "a frame too large to be one -- closing."); ok = false; break; }
            if (in.size() - at - 4 < n) break;
            if (!takes_.open({ in.data() + at + 4, n }, body))
            { ETCS_LOG("Edge", "a frame that was altered, dropped or repeated -- closing."); ok = false; break; }
            at += 4 + n;
            ok = heard(body);
        }
        in.erase(0, at);
        return ok;
    }
    bool heard(const std::string& body)
    {
        Reader r{ body };
        const char op = r.num<char>();
        const uint32_t id = r.num<uint32_t>();
        if (!r.ok) return false;
        if (op == 'B' || op == 'C' || op == 'O')
        {
            const std::string name = r.str();
            if (!r.ok) return false;
            if (op == 'O') return streamed(id, name);
            return op == 'B' ? bound(id, name, r) : called(id, name, r);
        }
        if (op == 'R')
        {
            std::shared_ptr<Ask> a;
            const bool ok = r.num<char>() != 0;
            {
                std::lock_guard<std::mutex> l(mu_);
                auto it = asks_.find(id);
                if (it == asks_.end()) return true;    // its asker has stopped waiting
                a = it->second;
                asks_.erase(it);
                a->done = true; a->ok = ok; a->body = std::string(r.s);
            }
            a->bell.ring();
            return true;
        }
        auto it = channels_.find(id);
        if (it == channels_.end()) return true;        // both sides let go of it at once
        Channel& c = it->second;
        switch (op)
        {
            case 'D':
                if (c.far_ends || c.left() + r.s.size() > kWindow) return false;
                if (c.hung) { say(Writer('A').num(id).num(static_cast<uint32_t>(r.s.size())).s); return true; }
                c.in.append(r.s);
                fill(id, c);
                return true;
            case 'A': c.credit = std::min(kWindow, c.credit + r.num<uint32_t>()); return r.ok;
            case 'E': c.far_ends = true; fill(id, c); return true;
            case 'X':
                if (!r.s.empty()) ETCS_LOG("Edge", "'" << farName() << "' refused a stream: " << r.s);
                c.far_ends = c.far_gone = true;
                // A producer here is writing to nobody: it is told now.
                etcs_ws::shut(c.fd, SHUT_RD);
                c.ended = true;
                fill(id, c);
                return true;
            default:  return false;
        }
    }

    // ── Channels ────────────────────────────────────────────────────────────
    // Bytes from the far side into the end here, as many as it takes.
    void fill(uint32_t id, Channel& c)
    {
        while (c.left() > 0 && !c.hung)
        {
            const ssize_t w = ::send(c.fd, c.in.data() + c.at, c.left(), MSG_NOSIGNAL);
            if (w < 0) { if (errno == EINTR) continue; if (errno != EAGAIN && errno != EWOULDBLOCK) lost(id, c); break; }
            c.at += static_cast<size_t>(w);
            c.taken += static_cast<size_t>(w);
        }
        if (c.left() == 0) { c.in.clear(); c.at = 0; }
        else if (c.at > kWindow) { c.in.erase(0, c.at); c.at = 0; }
        if (c.taken >= kWindow / 2 || (c.taken > 0 && c.left() == 0 && c.taken >= kPiece))
        {
            say(Writer('A').num(id).num(static_cast<uint32_t>(c.taken)).s);
            c.taken = 0;
        }
        if (c.left() == 0 && c.far_gone) { drop(id); return; }
        if (c.left() == 0 && c.far_ends && !c.shut) { etcs_ws::shut(c.fd, SHUT_WR); c.shut = true; }
    }
    // The end here is gone: what was on its way to it is dropped, and given
    // back, so the far side is not left waiting on credit.
    void lost(uint32_t id, Channel& c)
    {
        c.hung = true;
        const size_t back = c.left() + c.taken;
        if (back) say(Writer('A').num(id).num(static_cast<uint32_t>(back)).s);
        c.in.clear(); c.at = c.taken = 0;
    }
    void moved(uint32_t id, short ev)
    {
        auto it = channels_.find(id);
        if (it == channels_.end()) return;
        Channel& c = it->second;
        if (ev & POLLOUT)
        {
            fill(id, c);
            if (channels_.find(id) == channels_.end()) return;
        }
        if ((ev & (POLLHUP | POLLERR)) && !c.hung) lost(id, c);
        while (!c.ended && c.credit > 0 && (ev & (POLLIN | POLLHUP)))
        {
            char buf[kPiece];
            const ssize_t n = ::recv(c.fd, buf, std::min(sizeof buf, c.credit), 0);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
            if (n <= 0) { c.ended = true; if (!c.hung) say(Writer('E').num(id).s); break; }
            c.credit -= static_cast<size_t>(n);
            say(Writer('D').num(id).rest({ buf, static_cast<size_t>(n) }).s);
            if (static_cast<size_t>(n) < sizeof buf) break;
        }
        // Gone, and all it wrote is on its way: the far end may go too.
        if (c.hung && c.ended) { say(Writer('X').num(id).s); drop(id); }
    }
    void drop(uint32_t id)
    {
        auto it = channels_.find(id);
        if (it == channels_.end()) return;
        ::close(it->second.fd);
        channels_.erase(it);
    }

    // ── Asked by the far side ───────────────────────────────────────────────
    // What a name reaches here, judged by its own wrappers.
    ETCS::Entity* node(const std::string& name, Reach& r, std::string& why)
    {
        r = reach(publisher_, name);
        ETCS::Entity* e = ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), r.rid);
        if (!e) { why = "nothing is published as '" + name + "'"; return nullptr; }
        if (ETCS::MirrorBuffer::localFrame(e)) { why = "'" + name + "' is of the local frame"; return nullptr; }
        if (!Stages(*e).accept(who())) { why = "'" + name + "' does not take this side"; return nullptr; }
        return e;
    }
    bool answer(uint32_t id, bool ok, std::string_view body)
    {
        say(Writer('R').num(id).num<char>(ok ? 1 : 0).rest(body).s);
        return true;
    }
    bool bound(uint32_t id, const std::string& name, Reader& r)
    {
        const std::string type = r.str();
        const uint64_t    hash = r.num<uint64_t>();
        const std::string wraps = r.str();
        if (!r.ok) return false;
        Reach at;
        std::string why;
        ETCS::Entity* e = node(name, at, why);
        if (!e) return answer(id, false, why);
        const std::string here = e->getSourceModule().toString() + ":" + e->getSourceTag().toString();
        if (type != here) return answer(id, false, "'" + name + "' is a " + here + ", not a " + type);
        if (hash == 0 || hash != e->tagHash(e->getSourceTag()))
            return answer(id, false, here + " is not the same code on both sides");
        if (const std::string own = Stages(*e).names(); wraps != own)
            return answer(id, false, "the surface must carry " + (own.empty() ? "no wrapper" : own));
        return answer(id, true, "");
    }
    bool called(uint32_t id, const std::string& name, Reader& r)
    {
        const std::string action = r.str();
        if (!r.ok) return false;
        Reach at;
        std::string why;
        ETCS::Entity* e = node(name, at, why);
        if (!e) return answer(id, false, why);
        const std::string  key = e->getSourceTag().toString() + "." + action;
        if (!at.allows(action) || e->actionHash(ETCS::Buffer(key.c_str())) == 0)
            return answer(id, false, "'" + name + "' has no " + action + " here");
        if (r.s.size() > ETCS::MBuffer::bufsize) return false;
        std::shared_ptr<Span> span = span_;
        if (span->verbs.fetch_add(1, std::memory_order_acq_rel) >= kVerbs)
        {
            span->verbs.fetch_sub(1, std::memory_order_acq_rel);
            return answer(id, false, "too many calls at once");
        }
        try
        {
            ETCS::ThreadPool::getInstance().enqueue(ETCS::Priority::Medium, span->ctx,
                [self = shared_from_this(), span, id, rid = at.rid, key, payload = std::string(r.s)]
                { self->verb(*span, id, rid, key, payload); });
        }
        catch (const std::exception&) { return answer(id, false, "this runtime is stopping"); }
        return true;
    }
    // A verb for the far side, on a pool thread.
    void verb(Span& span, uint32_t id, ETCS::RID rid, const std::string& key, const std::string& payload)
    {
        struct Out { Span& s; ~Out() { s.verbs.fetch_sub(1, std::memory_order_acq_rel); } } out{ span };
        ETCS::Entity* e = ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), rid);
        if (!e || span.ctx.isInterrupted()) { answer(id, false, "it is gone"); return; }
        ETCS::MBuffer io;
        io.writeRaw(payload.data(), payload.size());
        {
            Stages stages(*e);
            if (!stages.unwrap(io, span.ctx) || io.written > ETCS::Buffer::bufsize)
            { answer(id, false, "a wrapper refused the call"); return; }
        }
        ETCS::Buffer data;
        data.writeRaw(io.buf, io.written);
        {
            As as(this);
            // The far side is outside: a tree that keeps what enters keeps this too.
            try { ETCS::Entity::callFromOutside(e, ETCS::Buffer(key.c_str()), data, span.ctx); }
            catch (const std::exception& x) { answer(id, false, std::string("it failed: ") + x.what()); return; }
        }
        // Looked up again: the verb may have been what deleted it, and then
        // there is no wrapper left to answer through.
        e = ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), rid);
        io.reset();
        io.writeRaw(data.buf, data.written);
        if (e && !Stages(*e).wrap(io, span.ctx)) { answer(id, false, "a wrapper refused the answer"); return; }
        answer(id, true, e ? std::string_view(io.buf, io.written) : std::string_view());
    }
    bool streamed(uint32_t id, const std::string& name)
    {
        const auto no = [&](const std::string& why) { say(Writer('X').num(id).rest(why).s); return true; };
        if (channels_.count(id)) return false;
        if (channels_.size() >= kChannels) return no("too many streams at once");
        Reach at;
        std::string why;
        if (!node(name, at, why)) return no(why);
        int sv[2];
        if (!etcs_ws::pair(sv)) return no("no descriptor left here");
        etcs_ws::set_nonblocking(sv[1]);
        channels_[id].fd = sv[1];
        // The core's half: it reads the offer, asks whether that action is
        // reached, and runs it on sv[0] until either end is done.
        Bodies::get().start(bell_, [edge = shared_from_this(), span = span_, at, fd = sv[0]]
        {
            As as(edge.get());
            ETCS::Entity* e = ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), at.rid);
            if (!e) { ::close(fd); return; }
            e->serveRemoteStream(fd, span->ctx,
                                 [&at](const ETCS::Buffer& a) { return at.allows(a.toString()); });
        });
        return true;
    }

    bool ask(char op, const std::string& fields, const ETCS::SignalContext& ctx, std::string& body, std::string& why)
    {
        auto a = std::make_shared<Ask>();
        auto bell = std::shared_ptr<Bell>(a, &a->bell);
        uint32_t id = 0;
        {
            std::lock_guard<std::mutex> l(mu_);
            if (state_ != State::Open) { why = "the link is not open"; return false; }
            id = ++next_ask_;
            asks_[id] = a;
            outbox_.push_back(Writer(op).num(id).rest(std::string_view(fields).substr(1)).s);
            bell_->ring();
        }
        Watch heard(ctx, bell);
        while (true)
        {
            const bool stopped = a->bell.wait(-1, 0) == Bell::Woke::Stopped;
            std::lock_guard<std::mutex> l(mu_);
            if (a->done) { (a->ok ? body : why) = std::move(a->body); return a->ok; }
            if (stopped) { asks_.erase(id); why = "interrupted"; return false; }
        }
    }

    // The connection is gone: everything that hung on it hears so.
    void finish()
    {
        std::map<uint32_t, std::shared_ptr<Ask>>       asks;
        std::vector<std::pair<const char*, ETCS::RID>> kept;
        std::shared_ptr<Span> span;
        {
            std::lock_guard<std::mutex> l(mu_);
            state_ = State::Lost;
            asks.swap(asks_);
            kept.swap(kept_);
            span.swap(span_);
            for (auto& [id, fd] : newcomers_) channels_[id].fd = fd;
            newcomers_.clear();
            outbox_.clear();
            for (auto& [id, a] : asks) { a->done = true; a->ok = false; a->body = "the link was lost"; }
        }
        span->ended.store(1);
        for (auto& [id, a] : asks) a->bell.ring();
        for (auto& [id, c] : channels_) ::close(c.fd);
        channels_.clear();
        channel_count_.store(0, std::memory_order_relaxed);
        for (auto& [key, rid] : kept) destroy(key, rid);
    }

    static inline thread_local Edge* caller_ = nullptr;
    struct As { Edge* was; explicit As(Edge* e) : was(caller_) { caller_ = e; } ~As() { caller_ = was; } };

    const ETCS::RID             publisher_;
    const std::string           name_;
    const std::shared_ptr<Bell> bell_ = std::make_shared<Bell>();

    mutable std::mutex mu_;                      // guards from here ...
    State              state_  = State::Dialling;
    std::string        far_name_, why_;
    Credentials        who_;
    uint64_t           opened_ = 0;
    std::shared_ptr<Bell> opener_;
    std::shared_ptr<Span> span_;
    std::vector<std::string>                       outbox_;
    std::vector<std::pair<uint32_t, int>>          newcomers_;
    std::map<uint32_t, std::shared_ptr<Ask>>       asks_;
    std::vector<std::pair<const char*, ETCS::RID>> kept_;
    std::vector<std::function<void()>>             on_opened_;
    uint32_t           next_ask_ = 0, next_channel_ = 0;   // ... to here

    // The body's alone: only the thread that speaks on the wire touches these.
    std::map<uint32_t, Channel> channels_;
    std::atomic<size_t>         channel_count_{ 0 };
    SealedWay                   sends_, takes_;
};

} // namespace etcs_link

#endif // NETWORKPROVIDER_EDGE_H__
