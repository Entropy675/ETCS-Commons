#ifndef SOCKETCONNECTIONSTATE_H__
#define SOCKETCONNECTIONSTATE_H__
#include "../../../ontology.h"
#include "PicoHTTPParser.h"
#include "TLSServerContext.h"
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

// How many of a manager's connections are claimed, and the wait for none.
// Given back under the lock, whose release is the giver's last touch: a manager
// that has waited may be freed at once.
class ConnectionsInUse
{
public:
    int  count() const { return n_.load(std::memory_order_acquire); }
    void take()        { n_.fetch_add(1, std::memory_order_acq_rel); }
    void give()
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (n_.fetch_sub(1, std::memory_order_acq_rel) == 1) none_.notify_all();
    }
    void awaitNone()
    {
        std::unique_lock<std::mutex> lock(mu_);
        none_.wait(lock, [this] { return count() == 0; });
    }

private:
    std::atomic<int>        n_{0};
    std::mutex              mu_;
    std::condition_variable none_;
};

// SocketConnectionState — one open connection's runtime state, NetworkProvider's
// own type. What the ConnectionState family once declared (the fd, the page
// reference, whether it is still open) is this type's plain surface below: one
// provider has connections of this shape, so the shape is the provider's.
// Spawned exclusively via Entity::addTag<SocketConnectionState>() from a
// ConnectionManager's own accept completion (see ConnectionManager.h) — never
// top-level `spawn`ed on its own, though it IS independently listable/
// addressable once it exists (`list NetworkProvider::SocketConnectionState`),
// since it's registered as a full tag block like any other type.
//
// Its parent is the ConnectionManager that accepted it, which is what makes
// the whole set reachable by strong reference: a subscriber handed this
// connection's RID resolves the manager, then getTypedChild's its way back in.
// The RID is a weak reference crossing OUT of the manager's causal domain;
// everything inside that domain is parent/child.
//
// PARSER OWNERSHIP NOTE: each connection owns its own PicoHTTPParser rather
// than sharing one mutable parse-state instance. This used to be phrased as
// "rather than sharing the parent HTTPParser's" — no longer true in either
// direction: HTTPParser is now purely a parse state machine with no server role, and
// this type's parent is a ConnectionManager, which owns no parser at all.
//
// ARENA OWNERSHIP NOTE: every genuinely large piece of this connection's
// state (recv_buf_, send_buf_, and parser_'s own accum_) is allocated
// from THIS entity's own getArena() — never left as an inline member of
// the struct itself. addTag<SocketConnectionState>() bump-allocates the
// OUTER SHELL of this object (now small — a handful of pointers and
// scalars) into the CALLING entity's arena (HTTPParser's own), same as
// any addTag<T> child; if the large buffers were ALSO inline members,
// they'd ride along as part of that same outer-shell allocation, into
// HTTPParser's arena, where a bump allocator can never individually
// reclaim them — DeleteConcrete()'s own delete_children=true only
// reclaims THIS entity's own local_arena_, never bytes that were bump-
// allocated directly into its PARENT's. Routing the large buffers
// through getArena() instead means they live in the one arena that
// genuinely IS torn down, in full, the instant this specific connection
// is deleted — not accumulating in HTTPParser's arena for its entire
// running life regardless of connection churn.
//
// parser_ specifically needs its own arena bracketed via
// Entity::setPendingParentArena (see the guard pair immediately
// surrounding its own declaration below) so its OWN local_arena_ becomes
// a genuine CHILD of THIS entity's own arena, rather than an orphan of
// the global singleton. This used to be handled differently -- construct
// parser_ as an ordinary orphan, then explicitly reclaim its arena early
// via an evokeDestructor() call inside ~SocketConnectionState()'s own
// body. That was unsafe: C++ guarantees a destructor's own body always
// finishes before any member's own implicit destruction begins, so
// tearing down parser_'s own backing arena from THIS destructor's own
// body always ran too early -- before parser_'s own ~Entity() had a
// chance to safely destruct its own tags/flags_/interface_pointers_,
// which live in that same arena. A real, reproduced SIGSEGV this session
// traced to exactly that ordering (a use-after-free reading
// interface_pointers_'s own node storage from pages already unmapped by
// the explicit reclaim one call earlier). The redirect fixes this
// structurally: parser_'s own local_arena_ now gets torn down
// automatically, safely, as part of THIS entity's own normal arena
// teardown (evokeDestructor(&e->getArena()), called by registerDtor<T>'s
// own lambda strictly AFTER ~SocketConnectionState() -- including
// parser_'s own implicit destruction -- has already fully completed).
// LIFETIME: Ephemeral_ only, deliberately NOT Lifecycle_. A connection has no
// lifetime independent of the manager that accepted it -- nothing else can
// reach one, and it cannot outlive its parent. Claiming a deletable life forced a
// DestroyEvent (loader ordering thread) per connection on both accept and
// teardown; dropping it makes the manager's pool the lifetime authority and
// Reset the return path.
class SocketConnectionState : 
    public EphemeralBase<SocketConnectionState>
{
private:
    // Free / Serving / Draining, and the third is load-bearing. Reset is
    // ASYNCHRONOUS: it shuts the socket, but outstanding io_uring
    // submissions still have to retire before this object can be handed to a
    // new client. Draining is "not reusable yet, not serving anyone" -- with
    // only two states a reused connection could receive a completion belonging
    // to the previous client, which is a use-after-free against a live object
    // and so crashes nothing while corrupting both requests.
    //
    // Because the drain waits for io_inflight_ to reach zero before publishing
    // Free, no stale completion can exist at reacquire time -- which is why
    // there is no generation counter here.
    // Clearing is not bookkeeping: finalize has to touch this object AFTER the
    // drain completes (close the fd, reset the parser, zero the buffers), and
    // anything that publishes Free before that work is done hands a live object
    // to a claimer or to shrink's DestroyEvent mid-teardown. Free is stored
    // LAST, and the Draining->Clearing CAS is what makes the work exclusive
    // when Reset and the final NoteComplete race into finalize together.
    enum class Phase : uint8_t { Free, Serving, Draining, Clearing };
    std::atomic<Phase> phase_{Phase::Free};
    // Starts at 1, and finalize restores it to 1 before publishing Free: the
    // DISPATCH REFERENCE, held across the whole subscriber call() in
    // onConnection and released there once dispatch returns. It means a
    // Serving connection is never observable with zero references, which is
    // what makes "drained" and "claimed but not yet submitting" distinguishable.
    std::atomic<int>   io_inflight_{1};

    // Manager's in-use count. Decremented by finalizeIfDraining, which is the
    // only place a connection becomes reusable. Raw pointer rather than a back
    // reference to the manager: this type has no business knowing what a
    // ConnectionManager is.
    ConnectionsInUse*  pool_counter_ = nullptr;
    std::chrono::steady_clock::time_point last_activity_ = std::chrono::steady_clock::now();
public:
    // Public so Serve can advertise it in the Keep-Alive header -- a client
    // told the idle window can close on its own schedule instead of being
    // surprised by a reset mid-request. Raised from 10: under keep-alive this
    // is now an IDLE window between requests, not a whole-request budget, and
    // 10s would reap a connection between two of the chess client's own polls.
    static constexpr int TIMEOUT_SECONDS = 30;
private:

    // Capacities kept as named constants (not sizeof(recv_buf_) etc,
    // which would now just be sizeof(char*) = 8) — same fix PicoHTTPParser's
    // own accum_ needed for the identical reason.
    static constexpr size_t kRecvBufSize = ETCS_NETWORK_MAX_HEADER_SIZE;
    // The head of a response: its headers and as much of the body as fits
    // behind them, so a small page is one send. The rest of a larger body goes
    // out of the page's own bytes (SetSendTail) and never through here, which
    // is why no asset's size shows up in what a pooled connection holds.
    static constexpr size_t kSendBufSize = ETCS_NETWORK_MAX_HEADER_SIZE;
    // TLS ciphertext staging, in and out. ETCS_NETWORK_MAX_HEADER_SIZE
    // (64KB) comfortably covers several max-size (~16KB) TLS records
    // queued at once -- same "named constant, not sizeof(...)" discipline
    // kRecvBufSize/kSendBufSize already follow, for the identical reason:
    // these are now char* into the arena, not std::array members.
    static constexpr size_t kCipherBufSize = ETCS_NETWORK_MAX_HEADER_SIZE;

    // MutableByteSpan — trivial non-owning (pointer, length) pair, returned
    // BY VALUE from RecvBuffer()/SendBuffer() below. Exists purely so every
    // existing call site (conn->RecvBuffer().data(), conn->RecvBuffer().size())
    // keeps compiling and behaving identically after recv_buf_/send_buf_
    // stopped being std::array members with their own .data()/.size() --
    // a raw char* alone has neither. Deliberately NOT std::span (this
    // codebase's own build flags aren't confirmed C++20, and nothing else
    // here uses it) -- a two-line struct is simpler than adding that
    // dependency for one call site's worth of convenience.
    struct MutableByteSpan
    {
        char*  ptr;
        size_t len;
        char*  data() const { return ptr; }
        size_t size() const { return len; }
    };
    struct ByteRun { const char* ptr; size_t len; };

public:
    WIRE_TYPE_IDENTITY(SocketConnectionState);

    SocketConnectionState()
    {
        recv_buf_ = static_cast<char*>(getArena().allocateRaw(static_cast<long long>(kRecvBufSize)));
        send_buf_ = static_cast<char*>(getArena().allocateRaw(static_cast<long long>(kSendBufSize)));
        std::memset(recv_buf_, 0, kRecvBufSize);
        std::memset(send_buf_, 0, kSendBufSize);

        // TLS ciphertext staging -- arena-owned by THIS entity, same as
        // recv_buf_/send_buf_ immediately above, and bound into tls_ once
        // here rather than tls_ allocating its own (tls_ is a plain,
        // non-Entity composed member with no getArena() of its own -- see
        // TLSServerContext.h's own top comment). Bound unconditionally,
        // whether or not this listener ever enables TLS: the cost is two
        // pointer stores against buffers that simply go unused on a
        // plaintext-only gate, and it means tls_.Init() never has to run a
        // separate "did BindCipherBuffers already happen" check on every
        // claim.
        char* cipher_in_buf  = static_cast<char*>(getArena().allocateRaw(static_cast<long long>(kCipherBufSize)));
        char* cipher_out_buf = static_cast<char*>(getArena().allocateRaw(static_cast<long long>(kCipherBufSize)));
        std::memset(cipher_in_buf,  0, kCipherBufSize);
        std::memset(cipher_out_buf, 0, kCipherBufSize);
        tls_.BindCipherBuffers(cipher_in_buf, kCipherBufSize, cipher_out_buf, kCipherBufSize);

        // Replace parser_'s own default self-allocated accum_ buffer
        // with one drawn from THIS entity's own arena directly -- still
        // correct and safe without this (parser_'s own local_arena_ is
        // now a genuine child, not an orphan -- see the guard pair
        // around parser_'s own declaration below), just one fewer
        // nested-arena hop for this specific, large, hot-path buffer.
        char* accum_buf = static_cast<char*>(
            getArena().allocateRaw(static_cast<long long>(PicoHTTPParser::kAccumCapacity)));
        parser_.BindAccumBuffer(accum_buf);

        parser_.SetMode(PicoHTTPParser::Mode::Request);
    }
    virtual ~SocketConnectionState()
    {
        CloseConnection();

        // parser_'s own local_arena_ no longer needs (or safely CAN
        // have) an explicit reclaim here -- see this class's own
        // file-level comment for the full reasoning. It's a genuine
        // child of this entity's own arena now, torn down automatically,
        // safely, once this destructor (including parser_'s own
        // implicit destruction, which runs after this body returns) has
        // fully completed.
    }
    void markActive() { last_activity_ = std::chrono::steady_clock::now(); }

    // How many io references are still outstanding. Diagnostic only -- the
    // ONE number that distinguishes "this connection is taking a while to
    // drain" from "this connection can never drain because a reference was
    // leaked", which are indistinguishable from the outside otherwise and
    // look identical in a log. See ConnectionManager::reapIdle's own stuck
    // report, which is the only caller.
    int InflightCount() const { return io_inflight_.load(std::memory_order_acquire); }

    bool checkTimeout()
    {
        // ONLY a Serving connection can time out. Anything else has already
        // begun (or finished) teardown and there is nothing here to
        // contribute -- ResetConcrete's CAS would fail and it would return
        // true anyway, since it is idempotent by design and reports "the
        // transition is under way" rather than "I did something".
        //
        // Without this guard that idempotent `true` is indistinguishable
        // from a real reap, so a connection stuck mid-drain is re-reported
        // as freshly reaped on EVERY maintenance tick, forever: unbounded
        // identical log lines, and a "reaped N idle connection(s)" count
        // that keeps claiming progress while nothing is actually being
        // recycled. That turns the one signal that would name a stuck
        // connection into the noise that hides it.
        if (phase_.load(std::memory_order_acquire) != Phase::Serving) return false;

        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::seconds>(now - last_activity_).count() > TIMEOUT_SECONDS)
        {
            ETCS_LOG("Timeout reached, recycling RID: " << getRID());
            return ResetConcrete();
        }
        return false;
    }

    // --- Pool surface ---

    // Free -> Serving, atomically. Two accept completions can run on different
    // pool workers at once (submitAccept re-arms BEFORE onConnection), so the
    // claim has to be a CAS rather than a check-then-set.
    bool TryClaim(int fd)
    {
        Phase expect = Phase::Free;
        if (!phase_.compare_exchange_strong(expect, Phase::Serving,
                                            std::memory_order_acq_rel)) return false;
        // io_inflight_ is ALREADY 1 here -- the dispatch reference is seeded by
        // finalize before it publishes Free, and inherited by this CAS. Seeding
        // it after the CAS instead would leave the same hole one instruction
        // wide: a Reset landing there sees zero, finalizes, and republishes a
        // connection this claimer is still about to submit I/O on.
        SetClientFd(fd);
        markActive();
        return true;
    }

    void SetPoolCounter(ConnectionsInUse* c) { pool_counter_ = c; }

    // Bracket every IOSubmission that names this connection's fd. NoteComplete
    // must be the LAST thing a completion callback does: it can publish this
    // object as reusable, and anything touching it afterwards is racing a new
    // client's request.
    void NoteSubmit() { io_inflight_.fetch_add(1, std::memory_order_acq_rel); }
    void NoteComplete()
    {
        const int prev = io_inflight_.fetch_sub(1, std::memory_order_acq_rel);

        // An over-release is unrecoverable BY CONSTRUCTION, which is why it
        // is worth a branch on the hot path: finalizeIfDraining returns
        // early unless the count is exactly 0, so once it has gone negative
        // no ordinary sequence of releases can ever bring it back -- this
        // pool slot is permanently un-drainable from here on. That is the
        // "-2 io reference(s) outstanding" a reapIdle sweep reports much
        // later, by which point the frame that double-released is long
        // gone. Caught here it names the exact release that did it.
        //
        // Free: fetch_sub already returns the previous value and it was
        // already being compared, so this is one register test, no extra
        // atomic.
        if (prev <= 0)
        {
            ETCS_LOG("SocketConnectionState", "OVER-RELEASE RID:" << getRID()
                     << " io_inflight_ " << prev << " -> " << (prev - 1)
                     << " -- this connection can no longer drain.");
#ifdef ETCS_REFCOUNT_ABORT
            std::abort();   // opt-in: stop in the frame that caused it
#endif
            return;         // do not let a negative count reach finalize
        }
        if (prev == 1) finalizeIfDraining();
    }

    // --- EphemeralBase concrete surface ---

    // Begins the drain; does NOT complete it. Returns true once the transition
    // is under way, idempotent on an already-draining or free connection.
    // IsActive() stays true until the last completion retires.
    bool ResetConcrete()
    {
        // A reference of its own, before anything else and only from a live
        // one: while it is held the last completion cannot close the
        // descriptor and hand its number to a newer connection.
        int live = io_inflight_.load(std::memory_order_acquire);
        while (live > 0 && !io_inflight_.compare_exchange_weak(live, live + 1,
                                                               std::memory_order_acq_rel)) {}
        const bool held = live > 0;

        Phase expect = Phase::Serving;
        const bool mine = phase_.compare_exchange_strong(expect, Phase::Draining,
                                                         std::memory_order_acq_rel);
        // The shutdown completes a pending recv or send at once, instead of the
        // drain waiting on a peer that may never send again, and completes as
        // promptly one that a callback already past the phase submits after
        // it. A cancel would miss that one, and nobody would be left to end it.
        if (mine && held)
        {
            const int fd = client_fd_.load(std::memory_order_acquire);
            if (fd != -1) ::shutdown(fd, SHUT_RDWR);
        }
        if (held) { NoteComplete(); return true; }
        if (!mine) return true;

        finalizeIfDraining();
        return true;
    }

    // Anything but Free. A draining or clearing connection is not reusable, so
    // the pool must not see it as free -- this is the distinction
    // IsConnectionOpen() (fd validity) deliberately does not make.
    bool IsActiveConcrete() const
    { return phase_.load(std::memory_order_acquire) != Phase::Free; }

    // --- the connection's own surface ---
    // The OS-level fd this connection is communicating over, exposed so work
    // functions operating on this entity by RID can reach the transport.
    int  GetClientFd() const { return client_fd_.load(std::memory_order_acquire); }
    void SetClientFd(int fd) { client_fd_.store(fd, std::memory_order_release); }
    // The socket, leaving this connection for whoever speaks on it from here:
    // theirs to close. What is left is recycled as any connection is, by
    // Reset and the last reference.
    int  TakeClientFd() { return client_fd_.exchange(-1, std::memory_order_acq_rel); }
    // The RID of the page entity currently served on this connection.
    // 0 means "no page assigned yet" (caller should default).
    ETCS::RID GetPageRID() const       { return page_rid_; }
    void       SetPageRID(ETCS::RID r) { page_rid_ = r; }
    // Derived, not a second flag. open_ was written by Reset, by
    // CloseConnection and by SetClientFd from three different threads with no
    // ordering between them; phase_ already carries the same fact.
    bool IsConnectionOpen() const
    {
        return phase_.load(std::memory_order_acquire) == Phase::Serving
            && client_fd_.load(std::memory_order_acquire) != -1;
    }
    // --- Implementation surface used by NetworkProvider.h's consumer ---
    // Additional public methods, same pattern MbedTLSContext uses for
    // loadCACert beyond its own ontology surface.
    // exchange, not test-then-set: makes the close exactly-once even if two
    // paths reach it, which is what stops a double close silently killing an
    // fd number the kernel has already handed to a newer connection.
    void CloseConnection()
    {
        const int fd = client_fd_.exchange(-1, std::memory_order_acq_rel);
        if (fd != -1) ::close(fd);
    }
    PicoHTTPParser& GetParser() { return parser_; }
    MutableByteSpan RecvBuffer() { return MutableByteSpan{recv_buf_, kRecvBufSize}; }
    MutableByteSpan SendBuffer() { return MutableByteSpan{send_buf_, kSendBufSize}; }
    // TLS surface used by ConnectionManager's own handshake-phase driver
    // and HttpServer::Serve's do_recv/do_send (NetworkProvider.h) -- see
    // TLSServerContext.h's own top comment for why the actual io_uring
    // submissions live in THOSE files rather than here or inside tls_
    // itself. This type's own, same as
    // GetParser()/RecvBuffer()/SendBuffer() immediately above.
    TLSServerContext& GetTLS() { return tls_; }
    int  GetSendLen() const  { return send_len_; }
    void SetSendLen(int len) { send_len_ = len; }

    // THE RESPONSE IS TWO RUNS OF BYTES: send_buf_ up to send_len_, then what
    // is left of the body, read where the page keeps it. The tail holds a
    // share of those bytes, so a page that is reset, replaced or deleted
    // while they are going out lets go of its own share and the send still
    // reads what it started with. Dropped with the response: by
    // RecycleForNextRequest, or by finalizeIfDraining once no submission can
    // still be reading.
    void SetSendTail(std::shared_ptr<const std::string> bytes, size_t from)
    {
        tail_      = std::move(bytes);
        tail_from_ = from;
    }
    size_t SendTotal() const
    { return static_cast<size_t>(send_len_) + (tail_ ? tail_->size() - tail_from_ : 0); }
    // The unbroken run of the response that starts at offset. One send covers
    // at most this; an offset below SendTotal() always has one.
    ByteRun SendFrom(size_t offset) const
    {
        const size_t head = static_cast<size_t>(send_len_);
        if (offset < head || !tail_) return ByteRun{send_buf_ + offset, head - offset};
        const size_t at = tail_from_ + (offset - head);
        return ByteRun{tail_->data() + at, tail_->size() - at};
    }
    void SetRecvLen(int len) { recv_len_ = len; }

    // Keep-alive bookkeeping. Bounded so one client cannot hold a pooled
    // connection forever; the browser reconnects, which costs one handshake
    // per kMaxKeepAlive requests instead of one per request.
    static constexpr unsigned kMaxKeepAlive = 100;
    unsigned Served() const { return served_; }
    bool CanKeepAlive() const { return served_ < kMaxKeepAlive; }

    // Between two requests on the SAME connection: clear the parser and the
    // buffer lengths, keep the fd, the phase and the io references. Not
    // Reset() -- that tears the connection down.
    void RecycleForNextRequest()
    {
        ++served_;
        parser_.ResetConcrete();
        if (recv_len_ > 0) std::memset(recv_buf_, 0, static_cast<size_t>(recv_len_));
        if (send_len_ > 0) std::memset(send_buf_, 0, static_cast<size_t>(send_len_));
        recv_len_ = 0;
        send_len_ = 0;
        tail_.reset();
        markActive();
    }
private:
    // Exactly once, by CAS. Reset and the last NoteComplete both call this and
    // can race.
    void finalizeIfDraining()
    {
        if (io_inflight_.load(std::memory_order_acquire) != 0) return;

        // Claim the teardown without publishing reusability. Draining and
        // Clearing are both IsActive(), so nothing can claim this connection
        // or shrink it away while the work below runs.
        Phase expect = Phase::Draining;
        if (!phase_.compare_exchange_strong(expect, Phase::Clearing,
                                            std::memory_order_acq_rel)) return;

        // No submission names this fd any more.
        CloseConnection();

        // TLS session teardown belongs exactly here, never in
        // RecycleForNextRequest -- this is the ONLY function that runs
        // when a connection is actually giving up its fd and returning to
        // the pool for a DIFFERENT, unrelated peer to claim (see
        // TryClaim's own comment: SetClientFd happens there, on
        // the NEXT peer's accept). A live mbedtls_ssl_context freed here
        // between two requests on the SAME connection would mean every
        // keep-alive request after the first re-handshakes from scratch
        // (best case) or, worse, races finalizeIfDraining freeing session
        // key material out from under a request that hasn't sent its
        // response yet (this function only runs once io_inflight_ has
        // provably reached zero, so that specific race can't happen, but
        // it would still silently break keep-alive's whole premise -- the
        // same TLS session serving many requests -- exactly as leaked
        // between two requests). No-op if TLS was never active on this
        // connection (see TLSServerContext::Free's own idempotency note).
        tls_.Free();

        page_rid_ = 0;
        parser_.ResetConcrete();
        // Only the bytes actually written. A blind memset of both buffers is
        // 128KB per request on a path otherwise bounded by syscalls; recv is
        // bounded by recv_len_ and send by send_len_, so nothing beyond those
        // is ever read.
        if (recv_len_ > 0) std::memset(recv_buf_, 0, static_cast<size_t>(recv_len_));
        if (send_len_ > 0) std::memset(send_buf_, 0, static_cast<size_t>(send_len_));
        recv_len_ = 0;
        send_len_ = 0;
        tail_.reset();

        ConnectionsInUse* const in_use = pool_counter_;

        // Seed the next claimer's dispatch reference BEFORE publishing Free.
        io_inflight_.store(1, std::memory_order_release);

        // LAST. Nothing may touch this object after this store.
        phase_.store(Phase::Free, std::memory_order_release);

        // The manager's count after Free, so a manager that reads none knows
        // that no connection of its is still being worked on.
        if (in_use) in_use->give();
    }

    std::atomic<int> client_fd_{-1};
    ETCS::RID   page_rid_  = 0;
    int         send_len_  = 0;
    int         recv_len_  = 0;
    unsigned    served_    = 0;   // requests served on this connection

    // Brackets parser_'s own construction immediately below -- see this
    // class's own file-level comment for the full reasoning. C++
    // constructs members in DECLARATION order regardless of
    // initializer-list order, so this pair's own placement (immediately
    // before and after parser_) is what actually brackets its
    // construction, not merely documents an intent. _set's own
    // constructor runs first (Entity's own base subobject is already
    // fully constructed by the time ANY member begins, so getArena() is
    // already valid here), redirecting Entity()'s own
    // s_pending_parent_arena_ check to THIS entity's own arena instead
    // of the global singleton; _restore's own constructor runs
    // immediately after parser_'s own construction finishes, putting it
    // back to whatever it was before -- same save/restore discipline
    // addTag<T> itself already uses (Entity.h), just bracketing a
    // composed MEMBER's construction instead of a typed CHILD's.
    struct ArenaRedirectSetGuard
    {
        ETCS::MemoryArena* saved;
        explicit ArenaRedirectSetGuard(ETCS::MemoryArena* target)
            : saved(ETCS::Entity::setPendingParentArena(target)) {}
    } _arena_redirect_set_{ &getArena() };

    PicoHTTPParser parser_;

    struct ArenaRedirectRestoreGuard
    {
        explicit ArenaRedirectRestoreGuard(ETCS::MemoryArena* restore)
        { ETCS::Entity::setPendingParentArena(restore); }
    } _arena_redirect_restore_{ _arena_redirect_set_.saved };

    char* recv_buf_ = nullptr;
    char* send_buf_ = nullptr;
    std::shared_ptr<const std::string> tail_;       // the page's bytes, shared
    size_t                             tail_from_ = 0;

    // Plain composed member, not arena-redirected the way parser_ is --
    // TLSServerContext is not an Entity (see its own top comment) and owns
    // no arena-allocatable state of its own beyond the two spans bound in
    // this entity's own constructor above. mbedtls's own internal
    // allocations (the ssl_ context's working buffers) go through
    // mbedtls's own allocator, exactly as they already do for
    // MbedTLSContext.h's client-side ssl_ member -- outside the ETCS arena
    // discipline, same as any other third-party library embedded here.
    TLSServerContext tls_;
};
#endif // SOCKETCONNECTIONSTATE_H__
