#ifndef FORUMWEBSITEPROVIDER_FORUMNODE_H__
#define FORUMWEBSITEPROVIDER_FORUMNODE_H__
#include "ForumSelf.h"
#include <mutex>

// ── ForumNode: the host ───────────────────────────────────────────────────────
// Owns the selves and the board, does all path parsing, and holds the stream
// everything in the forum runs on.
//
// This is the CENTRALIZATION ARTIFACT, and named as one: a node hosting many selves is a forum server, and a node
// hosting exactly one self is a peer. Nothing else about the arrangement
// changes between those two cases -- same types, same edges, same routing -- so
// the P2P transition is a change of cardinality plus a change in what an edge
// resolves to, not a restructure.
//
// Path: /<mount>/<self>/<thread>/<verb>[/<rest...>]
// Self comes FIRST because it is the segment that becomes implicit when the
// request arrives at your own machine: a peer's own URL is just
// /<thread>/<verb>.
//
// ── What lasts and what does not ──────────────────────────────────────────────
// The selves are sessions and end with the process. What was said is on the
// board (ForumBoard.h), which keeps each entry that changed it as an input.
// Storing them and handing them over again is wired in the script, on the
// board; nothing in this module names a store.
class ForumNode :
    public LifecycleBase<ForumNode>,
    public GateBase<ForumNode>
{
    friend struct ForumStream;
    friend class  ForumThread;
    friend class  ForumBoard;
    friend class  ForumSelf;

public:
    WIRE_TYPE_IDENTITY(ForumNode);

    using Kind  = ForumInEvent::Kind;
    using Clock = ForumThread::Clock;

    ForumNode()          = default;
    virtual ~ForumNode() = default;

    // ── THE ordering domain ───────────────────────────────────────────────
    // One stream per node, not one per module and not one per thread.
    //
    // Per-module asserts a causal relation between unrelated conversations and
    // charges head-of-line blocking proportional to total traffic. Per-thread
    // would be the finest correct domain in isolation, but this node touches
    // every thread it hosts -- renderIndexLocked, renderVerifyLocked and
    // reapLocked all walk the registry -- so a boundary between node and
    // threads would turn every one of those into an unsynchronised cross-domain
    // read, requiring a published read model to repair. Putting the boundary AT
    // the node means they stay plain calls on one thread and no read model is
    // needed.
    //
    // The justification that survives the P2P transition is NOT "a host is
    // shared between participants" -- in the peer case it is not shared, each
    // participant runs their own. It is that a node is ONE PARTICIPANT'S LOCAL
    // ORDERING DOMAIN, and therefore also the unit a remote peer syncs against:
    // replay is node-to-node, so the sync unit and the ordering domain have to
    // be the same object or a peer following three threads needs three
    // channels.
    //
    // It follows that contention is proportional to how centralized the
    // deployment is: one self on the node, none; N selves, N-way. The
    // centralization claim becomes a latency term you can measure rather than a
    // paragraph asserting it.
    //
    // Started lazily under call_once rather than in the constructor: two pool
    // threads can reach a freshly created node concurrently, and start() is not
    // idempotent. Lazy also keeps a node that is configured but never used from
    // costing a thread.
    ForumStream& stream() const
    {
        std::call_once(stream_started_, [this]
        {
            stream_.start(ETCS::MemoryArena::getInstance());
        });
        return stream_;
    }

    // ── GateBase: the skin's standing state ───────────────────────────────
    // What FilterBase was is Gate's Accepts now, so this type claims the skin.
    // It judges crossings and has no open/closed axis of its own -- that
    // belongs to the server in front of it -- so its skin stands open for as
    // long as it exists and refuses to be closed.
    bool OpenConcrete(const ETCS::Buffer&) { return true; }
    bool CloseConcrete()                   { return false; }
    bool IsOpenConcrete() const            { return true; }

    // One filter for everything under the mount. Deliberately NOT routed
    // through the stream: it runs for every request on the server, including
    // paths that turn out not to be ours, and a round trip would serialize all
    // path matching behind forum logic.
    bool AcceptsConcrete(ETCS::Buffer& io) const
    {
        const std::string desc = io.restAsString();
        size_t i = 0;
        while (i < desc.size() && desc[i] == '/') ++i;
        size_t j = desc.find('/', i);
        if (j == std::string::npos) j = desc.size();
        if (desc.compare(i, j - i, mount_) != 0) { io.reset(); return false; }
        io.writeString(mount_.c_str());
        return true;
    }

    // ── Public surface: serialized on the shared forum stream ─────────────
    // A path that asks for a change is an entry on the board; every other one
    // is only read.
    std::string Request(const std::string& path)
    {
        ForumEntry e;
        return asksChange(path, e) ? Change(e) : op(Kind::NodeRequest, path);
    }
    std::string Index(const std::string& c = "")  const { return op(Kind::NodeIndex,  c); }
    std::string Selves(const std::string& c = "") const { return op(Kind::NodeSelves, c); }
    std::string Verify(const std::string& c = "") const { return op(Kind::NodeVerify, c); }

    // Say `e` to the board, now, and then note on the session of whoever said
    // it what they did. The session is not part of the entry: a resume hands
    // the entry over again and nobody has come back by that.
    //
    // It comes into the board and goes out again in this node's order, so a
    // Delete of the board lands before all of it or after (unboardLocked). It is
    // said from the caller's thread: the board's own order is taken before the
    // stream's by everybody who hands it an entry, and the call that waits for
    // the entry to be stored is the caller's.
    std::string Change(ForumEntry e)
    {
        const std::string no = ForumOpEvent{&stream(), Kind::NodeEnter, this}();
        if (!no.empty()) return no;
        e.made = static_cast<int64_t>(std::time(nullptr));
        const std::string said = board_->Say(e);
        ForumOpEvent{&stream(), Kind::NodeSaid, this, said, "", &e}();
        return said;
    }

    const std::string& MountPath() const { return mount_; }
    void SetMount(const std::string& m)  { mount_ = m; }   // setup only

    bool DeleteConcrete()
    {
        std::string conjugate_key = this->getSourceModule().toString() + ":"
                                  + this->getSourceTag().toString();
        ETCS_LOG("ForumNode", "Delete: firing self-DestroyEvent for RID:"
                 << getRID() << " (" << conjugate_key << ")");
        ETCS::DestroyEvent{conjugate_key.c_str(), this, true}();
        return true;
    }

private:
    // A session is a session; a thread is the record. Selves expire, threads do
    // not -- see ForumSelf's own comment.
    static constexpr int    kSession    = 900;   // self dropped this long after last request
    static constexpr int    kReaderIdle = 60;    // counted as "here" for this long

    std::string op(Kind k, const std::string& arg = "") const
    {
        return ForumOpEvent{&stream(), k, const_cast<ForumNode*>(this), arg}();
    }

    // Whether `path` asks to change a thread, and if so what it says:
    //
    //   /<mount>/<self>/new[/<title>]
    //   /<mount>/<self>/<tkey>/post/<text> | title/<text> | tomb/<seq> | lock | reset
    //
    // Text is decoded and flattened here, so an entry holds what was said and
    // not how it was sent.
    bool asksChange(const std::string& path, ForumEntry& e) const
    {
        std::vector<std::string> seg;
        ForumThread::splitPath(path, seg);
        if (seg.size() < 3 || seg[0] != mount_ || isReserved(seg[1])) return false;
        e.who = seg[1];
        using Verb = ForumEntry::Verb;
        if (seg[2] == "new") { e.verb = Verb::New; e.text = title(remainder(seg, 3)); return true; }
        if (seg.size() < 4 || seg[2] == "list" || seg[2] == "me") return false;
        const std::string& verb = seg[3];
        const std::string  rest = remainder(seg, 4);
        e.thread = seg[2];
        if      (verb == "post")  { e.verb = Verb::Post;  e.text = body(rest);  }
        else if (verb == "title") { e.verb = Verb::Title; e.text = title(rest); }
        else if (verb == "tomb")  { e.verb = Verb::Tomb;  e.text = rest; }
        else if (verb == "lock")  { e.verb = Verb::Lock;  }
        else if (verb == "reset") { e.verb = Verb::Reset; }
        else return false;
        return true;
    }

    static bool isReserved(const std::string& who)
    { return who == "index" || who == "selves" || who == "verify"; }

    static std::string body(const std::string& encoded)
    { return ForumThread::flatten(ForumThread::percentDecode(encoded)); }
    static std::string title(const std::string& encoded)
    { return ForumThread::flatten(ForumThread::percentDecode(encoded), ForumEntry::kMaxTitle); }

    // Everything from segment `from` onward, rejoined. A post body is one
    // logical argument that may legitimately contain '/', and taking one
    // segment of it would silently truncate at the first one.
    static std::string remainder(const std::vector<std::string>& seg, size_t from)
    {
        std::string out;
        for (size_t i = from; i < seg.size(); ++i)
        { if (i > from) out += '/'; out += seg[i]; }
        return out;
    }

    // ── Ordering thread only, from here down ──────────────────────────────

    // ── Lookups ───────────────────────────────────────────────────────────

    ForumSelf* findSelfLocked(const std::string& s) const
    {
        for (const auto& [k, p] : selves_) if (k == s) return p;
        return nullptr;
    }

    // addTag from here blocks on the LOADER's ordering thread -- a different
    // thread with no cycle back, so it completes rather than deadlocking. It
    // stalls forum dispatch for the duration, acceptable for something that
    // happens once per self rather than once per request.
    ForumSelf* createSelfLocked(const std::string& s)
    {
        ForumSelf* p = addTag<ForumSelf>();
        if (!p) { ETCS_LOG("ForumNode", "addTag<ForumSelf> failed for '" << s << "'"); return nullptr; }
        p->self_ = s;
        p->node_ = this;
        selves_.emplace_back(s, p);
        ETCS_LOG("ForumNode", "self joined: '" << s << "' RID:" << p->getRID()
                 << " (" << selves_.size() << " live)");
        return p;
    }

    ForumSelf* selfLocked(const std::string& s)
    {
        ForumSelf* p = findSelfLocked(s);
        if (!p) p = createSelfLocked(s);
        if (p)  p->touchLocked();
        return p;
    }

    // The board a script spawned under this node; nullptr when there is none, or
    // it is being deleted.
    ForumBoard* boardLocked()
    {
        if (!board_)
        {
            std::vector<std::pair<ETCS::Buffer, ETCS::RID>> children;
            getTypedChildren(children);
            for (const auto& c : children)
                if (c.first == ETCS::Buffer("ForumBoard"))
                    if (ETCS::LifetimeHold held = holdTypedChild(c.first, c.second))
                        if (ForumBoard* b = static_cast<ForumBoard*>(held.get()->getTrueType()); !b->left_)
                        { board_ = b; break; }
        }
        return board_ && !board_->left_ ? board_ : nullptr;
    }

    // What an entry means for the session of whoever said it: they are here,
    // they are in that thread, and a post is one of theirs. `said` is the
    // board's answer.
    void saidLocked(const ForumEntry& e, const std::string& said)
    {
        reapLocked();
        if (e.who.empty() || e.fault()) return;
        ForumBoard*  b  = boardLocked();
        if (!b) return;
        ForumSelf*   me = selfLocked(e.who);
        ForumThread* t  = b->findThreadLocked(e.verb == ForumEntry::Verb::New ? said : e.thread);
        if (!me || !t) return;
        me->addEdgeLocked(t->thread_key_, t);
        t->touchLocked(e.who);
        if (e.verb != ForumEntry::Verb::Post || said.compare(0, 3, "OK ") != 0) return;
        const size_t seq = ForumWire::parseCursor(said.substr(3, said.find(' ', 3) - 3));
        for (const auto& p : t->posts_)
            if (p.seq == seq) me->recordPostLocked(t->thread_key_, p.ihash);
    }

    // `b` is being deleted. `e` is answered, and the Delete goes on, once nobody
    // is in the board.
    void unboardLocked(ForumBoard* b, ForumInEvent& e)
    {
        b->left_ = true;
        if (b != board_) { e.answer(""); return; }
        leaving_.push_back(&e);
        if (!in_) letGoLocked();
    }
    void wentOutLocked() { if (!--in_ && !leaving_.empty()) letGoLocked(); }
    // The board goes, and its threads with it.
    void letGoLocked()
    {
        for (auto& s : selves_) if (s.second) s.second->edges_.clear();
        board_ = nullptr;
        for (ForumInEvent* e : std::exchange(leaving_, {})) e->answer("");
    }

    // The FULL deterministic string; the window is applied by the caller.
    std::string renderSelvesLocked() const
    {
        std::string out;
        for (const auto& [k, p] : selves_) { if (p) { out += p->profileLocked(); out += "\n"; } }
        return out;
    }

    // Drop selves whose session has expired. Threads are untouched: they are
    // the record, not the session, and nobody has to be present for one to
    // exist.
    void reapLocked()
    {
        for (size_t i = 0; i < selves_.size(); )
        {
            ForumSelf* p = selves_[i].second;
            if (p && p->idleSecondsLocked() >= kSession)
            {
                ETCS_LOG("ForumNode", "session expired, dropping self '" << p->self_
                         << "' (" << p->posts_ << " posts; threads untouched)");
                selves_.erase(selves_.begin() + static_cast<long>(i));
                p->Delete();
                continue;
            }
            ++i;
        }
    }

    // ── Routing ───────────────────────────────────────────────────────────

    // /<mount>/index|selves|verify [/<cursor>]
    // /<mount>/<self>/list [/<cursor>] | me
    // /<mount>/<self>/<tkey>[/read[/<cursor>] | /status | /head]
    //
    // "index", "selves" and "verify" are reserved selves; "list", "me" and
    // "new" are reserved threads. A token is capped, because an
    // identity is an identifier -- letting it be arbitrarily long makes it a
    // second payload channel that bypasses every cap on the first.
    std::string requestLocked(const std::string& path)
    {
        std::vector<std::string> seg;
        ForumThread::splitPath(path, seg);
        if (seg.empty() || seg[0] != mount_) return "NOT FOUND";

        ForumBoard* const b = boardLocked();
        if (!b) return "NO BOARD";
        reapLocked();

        const std::string who = (seg.size() > 1) ? seg[1] : "";
        if (who.empty()) return "NOT FOUND";

        const std::string cur = (seg.size() > 2) ? seg[2] : "";
        if (who == "index")  return windowOrEnd(b->renderIndexLocked(kReaderIdle), cur);
        if (who == "selves") return windowOrEnd(renderSelvesLocked(), cur);
        if (who == "verify") return windowOrEnd(b->renderVerifyLocked(), cur);

        if (who.size() > ForumEntry::kMaxIdent) return "IDENT TOO LONG";

        ForumSelf* me = selfLocked(who);
        if (!me) return "FAILED";

        const std::string tkey = (seg.size() > 2) ? seg[2] : "";
        if (tkey.empty() || tkey == "list")
            return windowOrEnd(me->renderListLocked(), (seg.size() > 3) ? seg[3] : "");
        if (tkey == "me")  return me->profileLocked();

        ForumThread* t = b->findThreadLocked(tkey);
        if (!t) return "NOT FOUND";

        // Visiting a thread IS the edge join. There is no separate step, which
        // is what makes a shared link work: following it puts the thread on
        // your own self without anyone granting you anything.
        me->addEdgeLocked(tkey, t);

        const std::string verb = (seg.size() > 3) ? seg[3] : "";
        const std::string arg  = remainder(seg, 4);
        return t->verbLocked(who, verb, arg);
    }

    static std::string windowOrEnd(const std::string& full, const std::string& cursor)
    { return ForumWire::window(full, ForumWire::parseCursor(cursor)); }

    std::string mount_ = "forum";
    std::vector<std::pair<std::string, ForumSelf*>>   selves_;

    // mutable: stream() is const because every read verb is, and call_once is
    // the mutation. The stream itself is logically part of this node's
    // identity, not part of its observable state.
    mutable ForumStream    stream_;
    mutable std::once_flag stream_started_;

    // The board, and how many are in it. It changes only while nobody is, so
    // whoever is reads it from any thread. `leaving_` is the Deletes that wait.
    ForumBoard*                board_ = nullptr;
    uint32_t                   in_    = 0;
    std::vector<ForumInEvent*> leaving_;
};

// ── Deferred definitions ──────────────────────────────────────────────────────
// These need both the self and the node complete.

// "<tkey> <posts> <here> <open|locked> <head16> <title...>" per line -- my
// threads, from my side. Read off the shared thread today; once the threads are
// separate the same fields come from the edge itself, which is why it is
// reported per-self rather than as a property of the thread.
inline std::string ForumSelf::renderListLocked() const
{
    std::string out;
    for (const auto& [k, t] : edges_)
    {
        if (!t) continue;
        out += k;
        out += " " + std::to_string(t->posts_.size());
        out += " " + std::to_string(t->liveReadersLocked(60));
        out += t->Locked() ? " locked" : " open";
        out += " " + ForumHash::hex16(t->headLocked());
        out += " " + (t->title_.empty() ? std::string("-") : t->title_);
        out += "\n";
    }
    return out;
}

inline ForumNode* ForumBoard::host()
{
    if (ForumNode* n = node_.load(std::memory_order_acquire)) return n;
    ETCS::Entity* up = getParent();
    if (!up || up->getSourceTag() != ETCS::Buffer("ForumNode")) return nullptr;
    node_.store(static_cast<ForumNode*>(up->getTrueType()), std::memory_order_release);
    return node_.load(std::memory_order_acquire);
}

inline bool ForumBoard::EnterConcrete(const ETCS::Buffer& input)
{
    ForumEntry e;
    ForumNode* n = host();
    if (!n || !e.from(input)) return false;
    ForumOpEvent said{&n->stream(), Kind::Entry, this, "", "", &e};
    said_ = said();
    return said.changed;
}

inline bool ForumBoard::DeleteConcrete()
{
    std::string conjugate_key = this->getSourceModule().toString() + ":"
                              + this->getSourceTag().toString();
    ETCS_LOG("ForumBoard", "Delete: firing self-DestroyEvent for RID:"
             << getRID() << " (" << conjugate_key << ")");
    if (ForumNode* n = host()) ForumOpEvent{&n->stream(), Kind::Unboard, this}();
    ETCS::DestroyEvent{conjugate_key.c_str(), this, true}();
    return true;
}

// A thread's ordering domain is its node's.
inline ForumStream* ForumThread::streamOf() const
{
    ForumNode* n = board_ ? board_->host() : nullptr;
    return n ? &n->stream() : nullptr;
}

// What a thread is asked to change it asks its board, so it is kept like what
// came by a path.
inline std::string ForumThread::change(ForumEntry e)
{
    ForumNode* n = board_ ? board_->host() : nullptr;
    if (!n) return "NO NODE";
    e.thread = thread_key_;
    return n->Change(std::move(e));
}
inline std::string ForumThread::PostBody(const std::string& text, const std::string& tok)
{ return change({ ForumEntry::Verb::Post, 0, tok, "", ForumNode::body(text) }); }
inline std::string ForumThread::SetTitle(const std::string& text, const std::string& tok)
{ return change({ ForumEntry::Verb::Title, 0, tok, "", ForumNode::title(text) }); }
inline std::string ForumThread::LockThread(const std::string& tok)
{ return change({ ForumEntry::Verb::Lock, 0, tok, "", "" }); }
inline std::string ForumThread::Tombstone(const std::string& seq, const std::string& tok)
{ return change({ ForumEntry::Verb::Tomb, 0, tok, "", seq }); }
inline bool ForumThread::ResetConcrete()
{ return change({ ForumEntry::Verb::Reset, 0, "", "", "" }) != "BUSY"; }

inline ETCS::DispatchResult ForumStream::on_event(ForumState&,
                                                  const ForumInEventPtr& evt,
                                                  uint64_t)
{
    ForumInEvent& e = *evt.ptr;
    const std::string arg = e.arg ? e.arg : "";
    const std::string tok = e.tok ? e.tok : "";
    std::string result;

    switch (e.kind)
    {
        case ForumInEvent::Kind::NodeRequest:
        {
            ForumNode* n = static_cast<ForumNode*>(e.target);
            if (n) result = n->requestLocked(arg);
            break;
        }
        case ForumInEvent::Kind::NodeIndex:
        {
            ForumNode* n = static_cast<ForumNode*>(e.target);
            ForumBoard* b = n ? n->boardLocked() : nullptr;
            result = b ? ForumNode::windowOrEnd(b->renderIndexLocked(ForumNode::kReaderIdle), arg) : "NO BOARD";
            break;
        }
        case ForumInEvent::Kind::NodeSelves:
        {
            ForumNode* n = static_cast<ForumNode*>(e.target);
            if (n) result = ForumNode::windowOrEnd(n->renderSelvesLocked(), arg);
            break;
        }
        case ForumInEvent::Kind::NodeVerify:
        {
            ForumNode* n = static_cast<ForumNode*>(e.target);
            ForumBoard* b = n ? n->boardLocked() : nullptr;
            result = b ? ForumNode::windowOrEnd(b->renderVerifyLocked(), arg) : "NO BOARD";
            break;
        }
        case ForumInEvent::Kind::NodeEnter:
        {
            ForumNode* n = static_cast<ForumNode*>(e.target);
            if (n->boardLocked()) ++n->in_; else result = "NO BOARD";
            break;
        }
        case ForumInEvent::Kind::NodeSaid:
        {
            ForumNode* n = static_cast<ForumNode*>(e.target);
            n->saidLocked(*e.entry, arg);
            n->wentOutLocked();
            break;
        }
        case ForumInEvent::Kind::Unboard:
        {
            ForumBoard* b = static_cast<ForumBoard*>(e.target);
            b->host()->unboardLocked(b, e);
            return {};
        }
        case ForumInEvent::Kind::Entry:
        {
            ForumBoard* b = static_cast<ForumBoard*>(e.target);
            if (b && e.entry) result = b->applyLocked(*e.entry, *e.changed);
            break;
        }

        default:
        {
            ForumThread* t = static_cast<ForumThread*>(e.target);
            if (!t) break;
            switch (e.kind)
            {
                case ForumInEvent::Kind::Read:   result = t->readLocked(arg, tok);       break;
                case ForumInEvent::Kind::Status: result = t->statusLocked();             break;
                case ForumInEvent::Kind::Head:   result = ForumHash::hex16(t->headLocked()); break;
                default: break;
            }
            break;
        }
    }

    e.answer(result);

    // Drop, not Inline: the work is finished and nothing downstream consumes an
    // emit, so a gap slot would reserve reorder capacity for nothing.
    return { ETCS::DispatchKind::Drop, nullptr };
}

#endif // FORUMWEBSITEPROVIDER_FORUMNODE_H__