#ifndef KARTPROVIDER_KARTSESSION_H__
#define KARTPROVIDER_KARTSESSION_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"

#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <vector>

/*
 * A MATCH SHARED BETWEEN RUNTIMES, on what entered it.
 *
 * AN INPUT IS "<count> <seat> <words>", and Enter is its one way in
 * (ontology/EnvironmentalBase.h). The count is the step the battle had come to
 * when it landed. A copy handed the same input steps to that count and then
 * takes it, so the steps between two inputs are never sent and never kept:
 * the count says them. A session begins with an input too ("begin"), which is
 * everything as made at count 0.
 *
 * THE HOST IS THE WITNESS. What it takes, at the count it takes it, is what
 * happened. A guest's words reach it on the guest's own stream (Emit -> Take)
 * and come back as the host's inputs (Inputs -> Follow). A guest never decides:
 * it steps as far as the host says it has come, and no further.
 *
 * THE HOST'S STREAM says three things:
 *   i <input>          one that entered, as it was kept
 *   t <count>          nothing more landed before this one: step to it
 *   h <count> <hash>   what the battle was at that count
 * and `end` when the session is over. A guest whose own hash at that count is
 * another replays its inputs from the session's first. If that gives the same
 * wrong hash again it says so, once.
 *
 * A SEAT IS A STREAM. A guest is here from the first words of its stream until
 * the stream ends, however it ends, and its leaving is then an input.
 *
 * ONE LOCK, the tree's order of inputs: whoever reads the battle waits for an
 * input that is being taken, and an input for whoever reads.
 *
 * NO POLLING. Whatever a stream here waits for crosses (ETCS::Cross).
 *
 * The leaf says what a line does (ApplyConcrete), what "as made" is
 * (RestartConcrete), one step (StepConcrete) and the battle as a number
 * (HashConcrete). Everything named Locked is called with the lock held.
 */
template <class Leaf>
class KartSession
{
public:
    using Lock = std::lock_guard<std::recursive_mutex>;

    // Alone: the host of a session nobody follows.
    void Practice(const std::string& name) { Lock g(mu()); beginLocked(name, false); }
    bool Host(const std::string& name)
    {
        if (!goodSeat(name)) return false;
        Lock g(mu());
        beginLocked(name, true);
        return true;
    }
    // A copy of `owner`'s battle, seated in it as `name`. It is everything as made
    // when the host's first input comes.
    bool Join(const std::string& name, const std::string& owner)
    {
        if (!goodSeat(name) || !goodSeat(owner) || name == owner) return false;
        std::random_device rd;
        char n[17];
        std::snprintf(n, sizeof n, "%08x%08x", rd(), rd());
        Lock g(mu());
        clearLocked();
        m_me = name; m_owner = owner; m_session = true; m_nonce = n;
        m_outbox.push_back(m_nonce + " " + name);
        return true;
    }
    void Leave() { Lock g(mu()); clearLocked(); }

    std::string Here()
    {
        Lock g(mu());
        std::string out;
        for (const auto& [who, n] : m_here) out += who + "\n";
        return out;
    }
    std::string Snapshot() { Lock g(mu()); return std::to_string(m_snap_at) + " " + m_snap_hash; }
    // The host's steps by hand: what a run with no picture drives a battle with.
    void Run(uint32_t steps)
    {
        { Lock g(mu()); if (m_authority) for (uint32_t i = 0; i < steps; ++i) stepOnceLocked(); m_ran = m_tick; }
        ETCS::Cross();
    }

    // Environmental's: one input, taken or refused.
    bool TakeInputLocked(const ETCS::Buffer& input)
    {
        Lock g(mu());
        uint64_t at = 0; std::string seat, words;
        if (!parse(input.toString(), at, seat, words)) return false;
        if (words == "begin") { restartLocked(); m_owner = seat; return true; }
        if (at < m_tick) return false;
        while (m_tick < at) stepOnceLocked();
        return takeWordsLocked(seat, words);
    }

    // ── the streams ─────────────────────────────────────────────────────
    uint64_t Generation() { Lock g(mu()); return m_gen; }

    struct Said { uint64_t next = 0, count = 0, hash = 0; bool first = true; };
    // What the host has to say since `said`. False once the session is another.
    bool SayLocked(uint64_t gen, Said& said, std::vector<std::string>& out)
    {
        Lock g(mu());
        if (gen != m_gen || !m_session) return false;
        if (said.first) { said.next = m_first; said.first = false; }
        uint64_t place = 0;
        ETCS::Buffer one;
        for (; out.size() < 256 && leaf().Entered(said.next, place, one); ++said.next) out.push_back("i " + one.toString());
        if (out.size() >= 256) return true;
        if (m_tick >= said.count + kEvery || (m_tick > said.count && (m_tick % kEvery == 0 || m_tick == m_ran)))
        {
            said.count = m_tick;
            out.push_back("t " + std::to_string(m_tick));
        }
        if (m_snap_at > said.hash)
        {
            said.hash = m_snap_at;
            out.push_back("h " + std::to_string(m_snap_at) + " " + m_snap_hash);
        }
        return true;
    }
    // One of them, on a guest. False once the session is another.
    bool Hear(uint64_t gen, const std::string& word)
    {
        Lock g(mu());
        if (gen != m_gen || m_authority || word.size() < 3) return false;
        const std::string rest = word.substr(2);
        if (word[0] == 'i')
        {
            uint64_t at = 0; std::string seat, words;
            const bool begins = parse(rest, at, seat, words) && words == "begin";
            if (begins) { if (m_following) return true; m_following = true; m_first = leaf().EnteredHead(); m_skip = 0; }
            // A stream opened again starts from the first: what was heard already is passed over.
            else if (m_skip) { --m_skip; return true; }
            if (!leaf().Enter(ETCS::Buffer(rest.c_str())))
                ETCS_LOG("KartSession", "'" << rest << "' refused here: this copy is not " << m_owner << "'s.");
        }
        else if (word[0] == 't')
        {
            const uint64_t to = std::strtoull(rest.c_str(), nullptr, 10);
            while (m_tick < to) stepOnceLocked();
        }
        else if (word[0] == 'h')
        {
            const size_t sp = rest.find(' ');
            if (sp != std::string::npos) { m_told[std::strtoull(rest.c_str(), nullptr, 10)] = rest.substr(sp + 1); compareLocked(); }
        }
        return true;
    }
    // A guest's stream from the host opened, and ended.
    void FollowOpened()
    {
        Lock g(mu());
        m_skip = m_following ? leaf().EnteredHead() - m_first - 1 : 0;
        arriveLocked(m_owner);
    }
    void FollowEnded(uint64_t gen, bool over)
    {
        Lock g(mu());
        if (gen != m_gen) return;
        departLocked(m_owner);
        if (over) leaf().EndedConcrete(); else leaf().LostConcrete();
    }
    bool ReadyToFollow(uint64_t gen) { Lock g(mu()); return gen != m_gen || leaf().ReadyConcrete(); }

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
        if (guestsLocked() >= kGuests) { leaf().FullConcrete(label); return ""; }
        std::string seat = label;
        for (int n = 2; seat == m_me || m_here.count(seat); ++n) seat = label + "." + std::to_string(n);
        takeLocked(seat, "seat " + nonce + " " + label);
        arriveLocked(seat);
        takeLocked(seat, "join");
        return seat;
    }
    bool Heard(uint64_t gen, const std::string& seat, const std::string& words)
    {
        Lock g(mu());
        if (gen != m_gen) return false;
        if (words != "begin" && words.compare(0, 5, "seat ") != 0 && words != "join" && words != "leave") takeLocked(seat, words);
        return true;
    }
    void Rise(uint64_t gen, const std::string& seat)
    {
        Lock g(mu());
        if (gen != m_gen || !m_here.count(seat)) return;
        takeLocked(seat, "leave");
        departLocked(seat);
    }

    /*
     * HOW FULL THIS HOST'S BATTLE IS, said to the hall that lists it under the
     * host's own name: once on coming here, and again whenever a seat arrives or
     * leaves, which it sleeps on. It lasts as long as the session. Whether the
     * list shows it (`open`) is the session's listing, said the same way.
     *
     * The hall is a link away, so it is told with the order let go: the battle
     * goes on, and seats that come while it is being told are said together.
     */
    void TellHall(ETCS::RID hall, ETCS::RID session, const ETCS::SignalContext& ctx)
    {
        const uint64_t gen = Generation();
        int shown = -1;          // the listing as it was last said
        for (size_t said = 0;;)
        {
            const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
            size_t players = 0;
            std::string me;
            bool listed = false;
            {
                Lock g(mu());
                if (gen != m_gen || !m_authority || !m_session) return;
                me = m_me;
                players = 1 + guestsLocked();
                listed = m_listed;
            }
            if (ctx.isInterrupted() || ctx.isTerminated()) return;
            if (shown != static_cast<int>(listed))
            {
                shown = listed;
                listedSaid(session, listed, ctx);
                said = 0;        // listed again, so without its seats
                continue;
            }
            if (players == said) { ETCS::WaitCrossing(seen); continue; }
            said = players;
            if (!seatsSaid(hall, me, players, ctx))
                ETCS_LOG("KartSession", "the hall lists no '" << me << "' of this runtime's: how full it is goes unsaid.");
        }
    }

protected:
    // How many guests a host has. Each one's Inputs holds a worker for as long as
    // it is here, and one that finds none sits down and hears nothing. A page has
    // eight workers for all it does, and its own streams hold three.
#if defined(__EMSCRIPTEN__)
    static constexpr size_t kGuests = 5;
#else
    static constexpr size_t kGuests = 7;
#endif

    std::recursive_mutex& mu() { return leaf().TreeOrder().mu; }
    bool m_listed = true;    // what is hosted here is on the public list

    // An input at the step the battle has come to: the host's act.
    bool takeLocked(const std::string& seat, const std::string& words)
    {
        const std::string in = std::to_string(m_tick) + " " + seat + " " + words;
        return in.size() < ETCS::Buffer::bufsize && leaf().Enter(ETCS::Buffer(in.c_str()));
    }
    // This runtime's own words: taken by a host, sent by a guest.
    void proposeLocked(const std::string& words)
    {
        if (m_authority) { takeLocked(m_me, words); return; }
        if (!m_session) return;
        m_outbox.push_back(words);
        ETCS::Cross();
    }
    // The host's time: whole steps of it, a few at most, so a stalled picture is
    // time lost and not a lurch.
    void clockLocked(double ms)
    {
        if (!m_authority) return;
        const double step = 1000.0 / Leaf::kHz;
        m_owed += ms;
        int due = static_cast<int>(m_owed / step);
        m_owed -= due * step;
        if (due > Leaf::kMaxCatchUp) due = Leaf::kMaxCatchUp;
        for (int i = 0; i < due; ++i) stepOnceLocked();
        if (due && m_session) ETCS::Cross();   // whoever streams this battle is asleep on it
    }
    std::string labelLocked(const std::string& seat) const
    {
        auto it = m_labels.find(seat);
        return it == m_labels.end() ? seat : it->second;
    }
    double owedLocked() const { return m_owed; }   // the host's time since its last step, in ms
    uint64_t inputsLocked() { return leaf().EnteredHead() - m_first; }
    bool replayingLocked() const { return m_replaying; }

    uint64_t    m_tick = 0;                // the step this copy has come to
    std::string m_me, m_owner;             // this runtime's seat; the host's
    bool        m_authority = false, m_session = false;

private:
    static constexpr uint64_t kEvery = 2;  // steps between two counts said

    Leaf& leaf() { return static_cast<Leaf&>(*this); }

    static bool goodSeat(const std::string& n)
    {
        return !n.empty() && n.size() <= 64 && n.find_first_of(" \t\r\n") == std::string::npos;
    }
    static bool parse(const std::string& in, uint64_t& at, std::string& seat, std::string& words)
    {
        const size_t a = in.find(' '), b = a == std::string::npos ? a : in.find(' ', a + 1);
        if (b == std::string::npos) return false;
        char* end = nullptr;
        at = std::strtoull(in.c_str(), &end, 10);
        seat = in.substr(a + 1, b - a - 1);
        words = in.substr(b + 1);
        return end == in.c_str() + a && !seat.empty() && !words.empty();
    }
    bool takeWordsLocked(const std::string& seat, const std::string& words)
    {
        if (words.compare(0, 5, "seat ") != 0) return leaf().ApplyConcrete(seat, words);
        const size_t sp = words.find(' ', 5);
        if (sp == std::string::npos) return false;
        m_labels[seat] = words.substr(sp + 1);
        if (!m_nonce.empty() && words.substr(5, sp - 5) == m_nonce) m_me = seat;
        return true;
    }
    size_t guestsLocked() const
    {
        size_t n = 0;
        for (const auto& one : m_here) n += one.first != m_me;
        return n;
    }
    // Lobby.Seats: this runtime's, or the far hall's where `hall` is a surface of it.
    static bool seatsSaid(ETCS::RID hall, const std::string& name, size_t players, const ETCS::SignalContext& ctx)
    {
        ETCS::Entity* l = ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), hall);
        ETCS::LifetimeHold hold(l);
        if (!l || !hold) return false;
        ETCS::Buffer io;
        io.writeString((name + " " + std::to_string(players) + " " + std::to_string(kGuests + 1)).c_str());
        l->call(ETCS::Buffer("Lobby.Seats"), io, ctx);
        bool ok = false;
        io >> ok;
        return ok;
    }
    // Session.Listed: whether the hall's list shows what this session hosts.
    static void listedSaid(ETCS::RID session, bool listed, const ETCS::SignalContext& ctx)
    {
        ETCS::Entity* s = ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), session);
        ETCS::LifetimeHold hold(s);
        if (!s || !hold) return;
        ETCS::Buffer io;
        io.writeString(listed ? "1" : "0");
        s->call(ETCS::Buffer("Session.Listed"), io, ctx);
    }
    void clearLocked()
    {
        ++m_gen;
        m_me.clear(); m_owner.clear(); m_nonce.clear();
        m_authority = m_session = m_following = false;
        m_outbox.clear(); m_here.clear();
        ETCS::Cross();
    }
    void beginLocked(const std::string& name, bool session)
    {
        clearLocked();
        m_first = leaf().EnteredHead();
        m_me = name; m_owner = name; m_authority = true; m_session = session;
        m_tick = 0;
        takeLocked(name, "begin");
        takeLocked(name, "join");
    }
    void restartLocked()
    {
        m_tick = 0; m_owed = 0.0;
        m_labels.clear(); m_mine.clear(); m_told.clear();
        m_snap_at = 0; m_snap_hash = "-"; m_differed = false;
        leaf().RestartConcrete();
    }
    void stepOnceLocked()
    {
        ++m_tick;
        leaf().StepConcrete();
        if (m_tick % Leaf::kSnapEvery) return;
        m_snap_at = m_tick;
        m_snap_hash = leaf().HashConcrete();
        if (m_authority) return;
        m_mine[m_tick] = m_snap_hash;
        if (!m_replaying) compareLocked();
    }
    // What the host said the battle was, against what it was here, at each count both have come to.
    void compareLocked()
    {
        while (!m_told.empty() && !m_mine.empty())
        {
            const auto told = m_told.begin();
            const uint64_t at = told->first;
            while (!m_mine.empty() && m_mine.begin()->first < at) m_mine.erase(m_mine.begin());
            if (m_mine.empty()) return;
            const std::string theirs = told->second;
            m_told.erase(told);
            if (m_mine.begin()->first != at || m_differed || m_mine.begin()->second == theirs) continue;
            replayLocked();
            const auto again = m_mine.find(at);
            const std::string ours = again == m_mine.end() ? "-" : again->second;
            if (ours == theirs) leaf().ResyncedConcrete(at);
            else { m_differed = true; leaf().DiffersConcrete(at, ours, theirs); }
        }
    }
    // Everything as made, and this session's inputs again, up to the step it had come to.
    void replayLocked()
    {
        const uint64_t to = m_tick, last = leaf().EnteredHead();
        const std::map<uint64_t, std::string> told = m_told;
        m_replaying = true;
        uint64_t place = 0;
        ETCS::Buffer one;
        for (uint64_t i = m_first; i < last && leaf().Entered(i, place, one); ++i) TakeInputLocked(one);
        while (m_tick < to) stepOnceLocked();
        m_replaying = false;
        m_told = told;
    }
    void arriveLocked(const std::string& who) { if (!who.empty() && ++m_here[who] == 1) leaf().ArrivedConcrete(who); }
    void departLocked(const std::string& who)
    {
        auto it = m_here.find(who);
        if (it == m_here.end() || --it->second > 0) return;
        m_here.erase(it);
        leaf().DepartedConcrete(who);
    }

    uint64_t    m_gen = 0;                 // the session's number: a stream of another one ends
    uint64_t    m_first = 0;               // this session's first input, among all that entered
    uint64_t    m_skip = 0;                // inputs heard before, on a stream opened again
    bool        m_following = false;       // a guest that has heard the host's `begin`
    uint64_t    m_ran = 0;                 // where the last Run ended: said at once
    double      m_owed = 0.0;              // the host's time not yet a step
    std::string m_nonce;                   // how a guest knows which seat is its own
    std::deque<std::string>            m_outbox;
    std::map<std::string, std::string> m_labels;   // what each seat calls itself
    std::map<std::string, int>         m_here;     // who, and how many streams of it are open
    uint64_t    m_snap_at = 0;
    std::string m_snap_hash = "-";
    std::map<uint64_t, std::string>    m_mine, m_told;   // a guest's: hashes to compare, by count
    bool        m_differed = false, m_replaying = false;
};

// One word of a session's stream, a Buffer of text to a slot.
template <class Stream>
inline bool kart_say(Stream& stream, const std::string& word)
{
    ETCS::Buffer b;
    b.writeString(word.c_str());
    return stream.writeRaw(b);
}
template <class Stream>
inline bool kart_hear(Stream& stream, std::string& word)
{
    ETCS::Buffer b;
    if (!stream.readRaw(b)) return false;
    word = b.toString();
    return true;
}
inline bool kart_told(const ETCS::SignalContext& ctx) { return ctx.isInterrupted() || ctx.isTerminated(); }

#endif // KARTPROVIDER_KARTSESSION_H__
