#ifndef CHESSPROVIDER_CHESSSESSION_H__
#define CHESSPROVIDER_CHESSSESSION_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"

#include <atomic>
#include <cstdio>
#include <deque>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <vector>

/*
 * A GAME SHARED BETWEEN RUNTIMES, on what entered it.
 *
 * AN INPUT IS "<seat> <words>", and Enter is its one way in
 * (ontology/EnvironmentalBase.h). What was refused is no input. The same inputs
 * in the same order are the same game, so a copy is handed them and nothing else,
 * and a kept game is gone on with by handing them over again.
 *
 *   begin           everything as made: one board, both sides its one seat's
 *   open            that seat hosts the game as it stands; the others' seats are free
 *   join <nonce>    a guest is here. The nonce is how one knows its own seat
 *   leave           it is gone
 *   any other       an act, the leaf's to judge
 *
 * THE HOST IS THE WITNESS. What it takes, in the order it takes it, is what
 * happened. A guest's words reach it on the guest's own stream (Emit -> Take) and
 * come back as the host's inputs (Inputs -> Follow). A guest's copy changes by
 * those alone.
 *
 * A SEAT IS A STREAM. A guest is here from the first words of its stream until
 * the stream ends, however it ends.
 *
 * ONE LOCK, the tree's order of inputs: whoever reads the game waits for an input
 * that is being taken. NO POLLING: what a stream here waits for crosses.
 *
 * Everything named Locked is called with the lock held.
 */
template <class Leaf>
class ChessSession
{
public:
    using Lock = std::lock_guard<std::recursive_mutex>;

    static constexpr const char* kAlone = "player";     // the seat of a board nobody else is at

    // A board of one's own, as made.
    void Practice()
    {
        Lock g(mu());
        clearLocked();
        m_me = kAlone; m_authority = true;
        takeLocked(m_me, "begin");
    }
    // This runtime's own game as it stands, for others to follow and sit at.
    bool Host(const std::string& name)
    {
        Lock g(mu());
        if (!goodSeat(name) || !m_authority) return false;
        clearLocked();
        m_me = name; m_session = true;
        return takeLocked(name, "open");
    }
    // A copy of `owner`'s game, with a place at it as `name`.
    bool Join(const std::string& name, const std::string& owner)
    {
        if (!goodSeat(name) || !goodSeat(owner) || name == owner) return false;
        std::random_device rd;
        char n[17];
        std::snprintf(n, sizeof n, "%08x%08x", rd(), rd());
        Lock g(mu());
        clearLocked();
        m_authority = false;
        m_me = name; m_owner = owner; m_session = true; m_nonce = n;
        m_outbox.push_back(m_nonce + " " + name);
        return true;
    }
    // Away from the others. A host keeps its game; a guest's copy is only to look at.
    void Leave()
    {
        Lock g(mu());
        if (m_authority)
            for (const auto& [seat, n] : std::map<std::string, int>(m_here)) takeLocked(seat, "leave");
        clearLocked();
    }

    // Who is linked to this copy, one a line: a host's guests, a guest's host.
    std::string Here()
    {
        Lock g(mu());
        std::string out;
        for (const auto& [who, n] : m_here) out += who + "\n";
        return out;
    }

    // Environmental's: one input, taken or refused.
    bool TakeInputLocked(const ETCS::Buffer& input)
    {
        Lock g(mu());
        const std::string in = input.toString();
        const size_t sp = in.find(' ');
        if (sp == std::string::npos) return false;
        const std::string seat = in.substr(0, sp), words = in.substr(sp + 1);
        if (!goodSeat(seat) || words.empty()) return false;
        if (words == "begin")     { m_first = leaf().EnteredHead() + 1; leaf().BeginConcrete(seat); }
        else if (words == "open") leaf().OpenConcrete(seat);
        else if (words.compare(0, 5, "join ") == 0)
        {
            if (!m_nonce.empty() && words.substr(5) == m_nonce) m_me = seat;
            leaf().JoinedConcrete(seat);
        }
        else if (words == "leave") leaf().LeftConcrete(seat);
        else if (!leaf().ApplyConcrete(seat, words)) return false;
        ++m_version;
        return true;
    }

    // Moves whenever what this copy is, or whose it is, does.
    uint64_t Version() const { return m_version.load(); }

    // ── the streams ─────────────────────────────────────────────────────
    uint64_t Generation() { Lock g(mu()); return m_gen; }

    struct Said { uint64_t next = 0; bool first = true; };
    // What entered the host's game since `said`. False once the session is another.
    bool Says(uint64_t gen, Said& said, std::vector<std::string>& out)
    {
        Lock g(mu());
        if (gen != m_gen || !m_session || !m_authority) return false;
        if (said.first) { said.next = m_first; said.first = false; }
        uint64_t place = 0;
        ETCS::Buffer one;
        for (; out.size() < 256 && leaf().Entered(said.next, place, one); ++said.next) out.push_back(one.toString());
        return true;
    }
    // One of them, on a guest. False once the session is another, or this copy is not the host's.
    bool Hear(uint64_t gen, const std::string& input)
    {
        Lock g(mu());
        if (gen != m_gen || m_authority) return false;
        if (!m_following) { m_following = true; m_skip = 0; takeLocked(kAlone, "begin"); }
        // A stream opened again starts from the first: what was heard already is passed over.
        else if (m_skip) { --m_skip; return true; }
        if (leaf().Enter(ETCS::Buffer(input.c_str()))) return true;
        ETCS_LOG("ChessSession", "'" << input << "' refused here: this copy is not " << m_owner << "'s.");
        leaf().DiffersConcrete();
        ++m_version;
        return false;
    }
    void FollowOpened()
    {
        Lock g(mu());
        m_skip = m_following ? leaf().EnteredHead() - m_first : 0;
        ++m_here[m_owner];
    }
    // `over`: the host said so. Else its stream was lost.
    void FollowEnded(uint64_t gen, bool over)
    {
        {
            Lock g(mu());
            if (gen != m_gen) return;
            m_here.erase(m_owner);
            leaf().EndedConcrete(over);
            ++m_version;
        }
        ETCS::Cross();
    }
    // What a guest has to say, its seat first. False once the session is another.
    bool NextWords(uint64_t gen, std::string& out)
    {
        Lock g(mu());
        out.clear();
        if (gen != m_gen || !m_session || m_authority) return false;
        if (!m_outbox.empty()) { out = std::move(m_outbox.front()); m_outbox.pop_front(); }
        return true;
    }
    // A guest's stream into the host: its seat ("" if refused), its words, its end.
    std::string Sit(uint64_t gen, const std::string& first)
    {
        Lock g(mu());
        const size_t sp = first.find(' ');
        if (gen != m_gen || !m_authority || !m_session || sp == std::string::npos) return "";
        const std::string nonce = first.substr(0, sp), label = first.substr(sp + 1);
        if (!goodSeat(nonce) || !goodSeat(label)) return "";
        if (m_here.size() >= kGuests) { ETCS_LOG("ChessSession", "no room for '" << label << "': " << kGuests << " are here."); return ""; }
        std::string seat = label;
        for (int n = 2; seat == m_me || m_here.count(seat); ++n) seat = label + "." + std::to_string(n);
        if (!takeLocked(seat, "join " + nonce)) return "";
        ++m_here[seat];
        return seat;
    }
    bool Heard(uint64_t gen, const std::string& seat, const std::string& words)
    {
        Lock g(mu());
        if (gen != m_gen) return false;
        if (!sessionWords(words)) takeLocked(seat, words);
        return true;
    }
    void Rise(uint64_t gen, const std::string& seat)
    {
        Lock g(mu());
        if (gen != m_gen || !m_here.count(seat)) return;
        m_here.erase(seat);
        takeLocked(seat, "leave");
    }

protected:
    // How many guests a host has: each one's Inputs holds a worker for as long as
    // it is here. A page has eight workers for all it does.
#if defined(__EMSCRIPTEN__)
    static constexpr size_t kGuests = 5;
#else
    static constexpr size_t kGuests = 7;
#endif

    std::recursive_mutex& mu() { return leaf().TreeOrder().mu; }

    bool takeLocked(const std::string& seat, const std::string& words)
    {
        const std::string in = seat + " " + words;
        return in.size() < ETCS::Buffer::bufsize && leaf().Enter(ETCS::Buffer(in.c_str()));
    }
    // This runtime's own act: taken by whoever judges, sent by a guest. False when
    // it is refused here.
    bool proposeLocked(const std::string& words)
    {
        if (sessionWords(words)) return false;
        if (m_authority) return takeLocked(m_me, words);
        if (!m_session || m_me.size() + 1 + words.size() >= ETCS::Buffer::bufsize) return false;
        m_outbox.push_back(words);
        ETCS::Cross();
        return true;
    }
    // A guest that has heard its host: its copy is the host's game.
    bool followsLocked() const { return m_following; }
    // Somebody judges what is done here: this runtime, or a host that is still heard.
    bool judgedLocked() const { return m_authority || (m_session && (!m_following || m_here.count(m_owner))); }
    uint64_t inputsLocked() { return leaf().EnteredHead() - m_first; }

    std::string m_me = kAlone, m_owner;              // this runtime's seat; whose table it is a guest at
    bool        m_authority = true, m_session = false;

private:
    Leaf& leaf() { return static_cast<Leaf&>(*this); }

    static bool sessionWords(const std::string& w)
    { return w == "begin" || w == "open" || w == "leave" || w.compare(0, 5, "join ") == 0; }
    static bool goodSeat(const std::string& n)
    {
        return !n.empty() && n.size() <= 64
            && n.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") == std::string::npos;
    }
    void clearLocked()
    {
        ++m_gen;
        m_owner.clear(); m_nonce.clear(); m_outbox.clear(); m_here.clear();
        m_session = m_following = false;
        ++m_version;
        ETCS::Cross();
    }

    uint64_t    m_gen = 0;                 // the session's number: a stream of another one ends
    uint64_t    m_first = 0;               // the first input after the last `begin`
    uint64_t    m_skip = 0;                // inputs heard before, on a stream opened again
    bool        m_following = false;
    std::string m_nonce;
    std::deque<std::string>    m_outbox;
    std::map<std::string, int> m_here;     // who is linked, and how many streams of it are open
    std::atomic<uint64_t>      m_version{ 1 };
};

// One word of a session's stream, a Buffer of text to a slot.
template <class Stream>
inline bool chess_say(Stream& stream, const std::string& word)
{
    ETCS::Buffer b;
    b.writeString(word.c_str());
    return stream.writeRaw(b);
}
template <class Stream>
inline bool chess_hear(Stream& stream, std::string& word)
{
    ETCS::Buffer b;
    if (!stream.readRaw(b)) return false;
    word = b.toString();
    return true;
}
inline bool chess_told(const ETCS::SignalContext& ctx) { return ctx.isInterrupted() || ctx.isTerminated(); }

#endif // CHESSPROVIDER_CHESSSESSION_H__
