#ifndef FORUMWEBSITEPROVIDER_FORUMBOARD_H__
#define FORUMWEBSITEPROVIDER_FORUMBOARD_H__
#include "ForumThread.h"

#include <cstring>
#include <mutex>
#include <utility>

// ── ForumEntry: one thing said to a board ─────────────────────────────────────
// Everything a forum holds came from entries, and an entry is the whole of what
// the outside did: who, to which thread, what, and when. It is what the board
// keeps as its input (ontology/Environmental.h), so the board and its threads
// can be made again by handing the entries over again.
//
// What does not change a thread is not one: reading, visiting, listing and
// being here leave no entry.
struct ForumEntry
{
    enum class Verb : uint8_t { New, Post, Title, Lock, Tomb, Reset };

    static constexpr size_t kMaxIdent = 48;    // a token is an identifier, not a payload
    static constexpr size_t kMaxTitle = 96;

    Verb        verb = Verb::Post;
    int64_t     made = 0;      // epoch seconds. Said here because the outside is the only
                               // one who can say it: applying an entry reads no clock
    std::string who;
    std::string thread;        // its key; empty for New
    std::string text;          // the body, the title, or the number of the post to take down

    // A post without its text, which was taken down: what it hashed to is left.
    bool        bare  = false;
    uint64_t    chash = 0;

    // As bytes: verb, made, the two lengths, then who, thread, text to the end.
    // That is no longer than the shortest path that asks for the same thing, so
    // whatever a request can carry fits. A bare post has kBare on its verb and
    // the hash where the text was.
    static constexpr size_t  kHead = 1 + sizeof(int64_t) + 1 + 1;
    static constexpr uint8_t kBare = 0x80;

    // Why this cannot be an entry, or nullptr.
    const char* fault() const
    {
        if (who.size() > kMaxIdent)            return "IDENT TOO LONG";
        if (!is_text(who) || !is_text(thread)) return "BAD IDENT";
        if (!is_text(text))                    return "NOT TEXT";
        const bool titled = verb == Verb::New || verb == Verb::Title;
        if (thread.size() > 255 || (titled && text.size() > kMaxTitle)
            || kHead + who.size() + thread.size() + text.size() > ETCS::Buffer::bufsize) return "TOO LONG";
        return nullptr;
    }

    void into(ETCS::Buffer& out) const
    {
        const uint8_t lens[2] = { static_cast<uint8_t>(who.size()), static_cast<uint8_t>(thread.size()) };
        std::string b(1, static_cast<char>(static_cast<uint8_t>(verb) | (bare ? kBare : 0)));
        b.append(reinterpret_cast<const char*>(&made), sizeof made);
        b.append(reinterpret_cast<const char*>(lens), sizeof lens);
        b += who + thread;
        if (bare) b.append(reinterpret_cast<const char*>(&chash), sizeof chash);
        else      b += text;
        out.clear();
        out.writeRaw(b.data(), b.size());
    }

    // False when the bytes are not an entry.
    bool from(const ETCS::Buffer& in)
    {
        if (in.written < kHead) return false;
        const uint8_t v = static_cast<uint8_t>(in.buf[0]) & static_cast<uint8_t>(~kBare);
        bare = (static_cast<uint8_t>(in.buf[0]) & kBare) != 0;
        if (v > static_cast<uint8_t>(Verb::Reset) || (bare && v != static_cast<uint8_t>(Verb::Post))) return false;
        verb = static_cast<Verb>(v);
        std::memcpy(&made, in.buf + 1, sizeof made);
        const size_t w = static_cast<uint8_t>(in.buf[kHead - 2]), t = static_cast<uint8_t>(in.buf[kHead - 1]);
        if (kHead + w + t > in.written) return false;
        const char* at = in.buf + kHead;
        who.assign(at, w);
        thread.assign(at + w, t);
        const size_t rest = in.written - kHead - w - t;
        text.clear();
        if (!bare) text.assign(at + w + t, rest);
        else if (rest != sizeof chash) return false;
        else std::memcpy(&chash, at + w + t, sizeof chash);
        return !fault();
    }

private:
    // No control character: the fields of a post's hash are joined with one.
    static bool is_text(const std::string& s)
    {
        for (char c : s) if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) return false;
        return true;
    }
};

// ── ForumBoard: what was said ─────────────────────────────────────────────────
// Owns the threads, and nothing else. It is the part of a forum that has to
// last: the node in front of it holds the sessions, which do not, so the two
// are two entities and only this one is kept.
//
// ── How it is kept ────────────────────────────────────────────────────────────
// It takes one kind of input, an entry, and keeps each one that changed
// something. Kept in a store by the script it stands in
// (ShellProvider/scripts/keep_run.etcs) and handed over again on a resume, the
// entries make the same threads, with the same posts, times
// and hashes. This module knows no store.
//
// A post is kept without its text, which lies beside it, so that taking the
// post down takes the text out of the store as well. Its hash stays, and that is
// what the thread's chain is made of.
//
// Because an entry makes threads, the board after some of them is not what its
// script made, so a Record of it can not stand in for the entries before it.
// It is there to check a replay by.
//
// An entry is applied on the node's stream like everything else here, so what
// is said and what is read have one order.
class ForumBoard :
    public LifecycleBase<ForumBoard>,
    public ObservableBase<ForumBoard>,
    public EnvironmentalBase<ForumBoard>,
    public RecordBase<ForumBoard>
{
    friend struct ForumStream;
    friend class  ForumThread;
    friend class  ForumNode;

public:
    WIRE_TYPE_IDENTITY(ForumBoard);

    using Kind = ForumInEvent::Kind;

    ForumBoard()          = default;
    virtual ~ForumBoard() = default;

    // Say one entry and get the answer to it. The tree's order is held over
    // both, so the answer is this entry's.
    std::string Say(const ForumEntry& e)
    {
        if (const char* why = e.fault()) return why;
        ETCS::Buffer in;
        e.into(in);
        std::lock_guard<std::recursive_mutex> lk(TreeOrder().mu);
        said_ = "NO NODE";
        Enter(in);
        return std::exchange(said_, std::string());
    }

    // ── EnvironmentalBase ─────────────────────────────────────────────────
    // Defined at the bottom of ForumNode.h: the stream is the node's.
    bool EnterConcrete(const ETCS::Buffer& input);

    ETCS::Buffer KeepConcrete(const ETCS::Buffer& input, ETCS::Buffer& loose) const
    {
        ForumEntry e;
        if (!e.from(input) || e.verb != ForumEntry::Verb::Post || e.bare) return input;
        loose.writeRaw(e.text.data(), e.text.size());
        e.chash = ForumHash::of(e.text);
        e.bare  = true;
        ETCS::Buffer kept;
        e.into(kept);
        return kept;
    }
    ETCS::Buffer WholeConcrete(const ETCS::Buffer& kept, const ETCS::Buffer& loose) const
    {
        ForumEntry e;
        if (!loose.written || !e.from(kept) || !e.bare) return kept;
        e.text.assign(loose.buf, loose.written);
        e.bare = false;
        ETCS::Buffer whole;
        e.into(whole);
        return whole;
    }

    // ── RecordBase ────────────────────────────────────────────────────────
    // The threads state their own.
    void ValuesConcrete(ETCS::Values& v) { v("counter", counter_); }

    bool DeleteConcrete();

private:
    static constexpr size_t kMaxThreads = 512;   // see createThreadLocked

    // Ordering thread only. A Delete of it was asked for: nobody new comes in.
    bool left_ = false;

    // The node this stands under; nullptr when a script put it somewhere else.
    ForumNode* host();

    // ── Ordering thread only, from here down ──────────────────────────────

    std::string applyLocked(const ForumEntry& e, bool& changed)
    {
        using Verb = ForumEntry::Verb;
        if (e.verb == Verb::New) return newThreadLocked(e, changed);
        ForumThread* t = findThreadLocked(e.thread);
        if (!t) return "NOT FOUND";
        switch (e.verb)
        {
            case Verb::Post:  return t->appendLocked(e.text, e.bare ? e.chash : ForumHash::of(e.text), e.who, e.made,
                                                     PlaceTaken(), changed);
            case Verb::Title: return t->titleLocked(e.text, e.who, changed);
            case Verb::Lock:  return t->lockLocked(e.who, changed);
            case Verb::Tomb:
            {
                uint64_t place = 0;
                const std::string said = t->tombLocked(e.text, e.who, place, changed);
                if (changed) LetGo(place);
                return said;
            }
            case Verb::Reset: changed = t->resetLocked(); return t->statusLocked();
            case Verb::New:   break;
        }
        return "NOT FOUND";
    }

    ForumThread* findThreadLocked(const std::string& t) const
    {
        for (const auto& [k, p] : threads_) if (k == t) return p;
        return nullptr;
    }

    // Unlike chess, threads are never auto-created by being visited. A chess
    // match that does not exist yet is harmless to conjure -- it is an empty
    // board. A thread conjured by a typo'd URL is a permanent empty record in a
    // durable index, so creation is an explicit verb and only that.
    //
    // The counter moves only when a thread was made: a refused entry is not
    // kept, so a number it used up would be free again in a replay.
    std::string newThreadLocked(const ForumEntry& e, bool& changed)
    {
        const std::string tkey = "t" + std::to_string(counter_ + 1);
        ForumThread* t = createThreadLocked(tkey);
        if (!t) return "FAILED";
        ++counter_;
        changed = true;
        if (!e.text.empty()) t->titleLocked(e.text, e.who, changed);
        return tkey;
    }

    // addTag from here blocks on the LOADER's ordering thread -- a different
    // thread with no cycle back, so it completes rather than deadlocking.
    //
    // REFUSES past the cap rather than evicting: an evicted thread would
    // present as one that existed a moment ago and now 404s.
    ForumThread* createThreadLocked(const std::string& tkey)
    {
        if (threads_.size() >= kMaxThreads)
        {
            ETCS_LOG("ForumBoard", "thread cap " << kMaxThreads << " reached -- REFUSING to open '" << tkey << "'.");
            return nullptr;
        }
        ForumThread* t = addTag<ForumThread>();
        if (!t) { ETCS_LOG("ForumBoard", "addTag<ForumThread> failed for '" << tkey << "'"); return nullptr; }
        t->thread_key_ = tkey;
        t->board_      = this;
        threads_.emplace_back(tkey, t);
        ETCS_LOG("ForumBoard", "thread opened: '" << tkey << "' RID:" << t->getRID()
                 << " (" << threads_.size() << " live)");
        return t;
    }

    // ── Renderings ────────────────────────────────────────────────────────
    // Each builds the FULL deterministic string; the window is applied by the
    // caller. Same discipline as ForumThread::renderLocked, so a cursor means
    // one thing everywhere.

    // "<tkey> <posts> <here> <open|locked> <head16> <title...>"
    // Title last, because it is the only field that can contain spaces.
    std::string renderIndexLocked(int reader_idle) const
    {
        std::string out;
        for (const auto& [k, t] : threads_)
        {
            if (!t) continue;
            out += k;
            out += " " + std::to_string(t->posts_.size());
            out += " " + std::to_string(t->liveReadersLocked(reader_idle));
            out += t->Locked() ? " locked" : " open";
            out += " " + ForumHash::hex16(t->headLocked());
            out += " " + (t->title_.empty() ? std::string("-") : t->title_);
            out += "\n";
        }
        return out;
    }

    // The integrity report, and the reason the two hashes are separate.
    //
    // Content is checked against chash; the chain is recomputed from scratch
    // and checked against each ihash. A tombstoned post has no content to check
    // and MUST still verify on the chain -- if it did not, a removal would be
    // indistinguishable from a rewrite, and the tombstone would be worthless.
    std::string renderVerifyLocked() const
    {
        std::string out;
        for (const auto& [k, t] : threads_)
        {
            if (!t) continue;
            std::string fault;
            uint64_t prev = 0;

            for (const auto& p : t->posts_)
            {
                if (!p.gone() && ForumHash::of(p.body) != p.chash)
                { fault = "content seq " + std::to_string(p.seq); break; }

                std::string pre = ForumHash::hex16(prev);
                pre += '\x1F'; pre += std::to_string(p.seq);
                pre += '\x1F'; pre += p.author;
                pre += '\x1F'; pre += ForumHash::hex16(p.chash);
                if (ForumHash::of(pre) != p.ihash)
                { fault = "chain seq " + std::to_string(p.seq); break; }
                prev = p.ihash;
            }

            out += k;
            out += fault.empty() ? (" ok " + ForumHash::hex16(t->headLocked()))
                                 : (" BAD " + fault);
            out += "\n";
        }
        return out;
    }

    std::vector<std::pair<std::string, ForumThread*>> threads_;
    unsigned    counter_ = 0;
    std::string said_;                         // the answer to the entry being said
    std::atomic<ForumNode*> node_{ nullptr };
};

#endif // FORUMWEBSITEPROVIDER_FORUMBOARD_H__
