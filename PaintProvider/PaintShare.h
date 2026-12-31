#ifndef PAINTPROVIDER_PAINTSHARE_H__
#define PAINTPROVIDER_PAINTSHARE_H__

// Read in place by PaintProvider.h, after everything a shared page is made of.

#include <cstdio>
#include <deque>
#include <map>
#include <random>

/*
 * ── bytes for another runtime ────────────────────────────────────────────────
 *
 * VALUES, AS A RECORD STATES THEM (ontology/Record.h), so what crosses is the
 * list a type already has. Runs of one pixel are said once: a page is mostly
 * paper, and a layer is mostly empty.
 */
class PaintPacker
{
public:
    void Number(uint64_t n) { for (; n > 127; n >>= 7) m_out.push_back(static_cast<char>(n | 128)); m_out.push_back(static_cast<char>(n)); }
    void Text(const char* p, size_t n) { Number(n); m_out.insert(m_out.end(), p, p + n); }
    void Runs(const std::vector<char>& all)
    {
        const size_t words = all.size() / 4;
        const char*  p = all.data();
        const auto same = [p](size_t a, size_t b) { return ::std::memcmp(p + a * 4, p + b * 4, 4) == 0; };
        Number(all.size());
        for (size_t at = 0; at < words; )
        {
            size_t end = at + 1;
            while (end < words && same(end, at)) ++end;
            if (end - at > 2) { Number((end - at) << 1 | 1); m_out.insert(m_out.end(), p + at * 4, p + at * 4 + 4); at = end; continue; }
            while (end < words && !(end + 2 < words && same(end, end + 1) && same(end, end + 2))) ++end;
            Number((end - at) << 1);
            m_out.insert(m_out.end(), p + at * 4, p + end * 4);
            at = end;
        }
        m_out.insert(m_out.end(), p + words * 4, p + all.size());
    }
    void State(const ETCS::EnvironmentState& state)
    {
        Number(state.values.size());
        for (const ETCS::EnvironmentValue& v : state.values)
        {
            Number(v.rid);
            Text(v.name.buf, v.name.written);
            Runs(v.value);
        }
    }
    std::vector<char> Done() { return std::move(m_out); }

private:
    std::vector<char> m_out;
};

class PaintUnpacker
{
public:
    explicit PaintUnpacker(const std::vector<char>& in) : m_in(in) {}
    bool Fine() const { return m_fine; }
    bool Done() const { return m_fine && m_at == m_in.size(); }

    uint64_t Number()
    {
        uint64_t n = 0;
        for (int shift = 0; shift < 64; shift += 7)
        {
            if (m_at >= m_in.size()) break;
            const uint8_t c = static_cast<uint8_t>(m_in[m_at++]);
            n |= static_cast<uint64_t>(c & 127) << shift;
            if (!(c & 128)) return n;
        }
        m_fine = false;
        return 0;
    }
    std::string Text()
    {
        const uint64_t n = Number();
        if (!has(n)) return std::string();
        const std::string out(m_in.data() + m_at, n);
        m_at += n;
        return out;
    }
    std::vector<char> Runs()
    {
        std::vector<char> out;
        const uint64_t size = Number();
        std::string    why;
        if (size > MOST || !paint_heap_can_take(static_cast<size_t>(size), why)) { m_fine = false; return out; }
        out.reserve(size);
        while (m_fine && size - out.size() >= 4)
        {
            const uint64_t said = Number(), words = said >> 1;
            if (!m_fine || words == 0 || words > (size - out.size()) / 4 || !has(said & 1 ? 4 : words * 4)) { m_fine = false; break; }
            const char* p = m_in.data() + m_at;
            if (said & 1) { for (uint64_t i = 0; i < words; ++i) out.insert(out.end(), p, p + 4); m_at += 4; }
            else          { out.insert(out.end(), p, p + words * 4); m_at += words * 4; }
        }
        const uint64_t rest = size - out.size();
        if (!has(rest)) return out;
        out.insert(out.end(), m_in.data() + m_at, m_in.data() + m_at + rest);
        m_at += rest;
        return out;
    }
    void State(ETCS::EnvironmentState& state)
    {
        const uint64_t n = Number();
        size_t held = 0;
        for (uint64_t i = 0; i < n && m_fine && held <= MOST; ++i)
        {
            ETCS::EnvironmentValue v;
            v.rid  = Number();
            const std::string name = Text();
            if (name.size() >= ETCS::Buffer::bufsize) { m_fine = false; return; }
            v.name  = ETCS::Buffer(name.c_str());
            v.value = Runs();
            held += v.value.size();
            state.values.push_back(std::move(v));
        }
        if (held > MOST) m_fine = false;
    }

private:
    static constexpr uint64_t MOST = 1ull << 30;   // no page is more than that
    bool has(uint64_t n) { if (n > m_in.size() - m_at) m_fine = false; return m_fine; }

    const std::vector<char>& m_in;
    size_t m_at   = 0;
    bool   m_fine = true;
};

inline ETCS::Content PaintPage::Pack()
{
    const ETCS::RecordMembers nobody;
    ETCS::EnvironmentState    state;
    ETCS::Values              v(1, nobody, ETCS::Buffer("page"), state);
    ValuesOf(v);
    PaintPacker out;
    out.State(state);
    return ETCS::Content(out.Done());
}

inline bool PaintPage::Unpack(const std::vector<char>& bytes)
{
    const ETCS::RecordMembers nobody;
    ETCS::EnvironmentState    state;
    PaintUnpacker             in(bytes);
    in.State(state);
    if (!in.Done()) return false;
    { ETCS::Values ask(1, nobody, state, false); ValuesOf(ask); if (ask.missing().written) return false; }
    ETCS::Values take(1, nobody, state, true);
    ValuesOf(take);
    const auto fits = [](uint32_t w, uint32_t h) { return w && h && w <= PAINT_IMAGE_MAX_SIDE && h <= PAINT_IMAGE_MAX_SIDE; };
    return fits(w, h) && !layers.empty() && std::all_of(layers.begin(), layers.end(), [&](const Layer& l)
    { return fits(l.image.w, l.image.h) && l.image.rgba.size() == static_cast<size_t>(l.image.w) * l.image.h * 4; });
}

/*
 * ── PaintShare ───────────────────────────────────────────────────────────────
 *
 * ONE PAGE, SEVERAL PEOPLE, EACH AT A RUNTIME OF THEIR OWN.
 *
 * WHAT CROSSES IS WHAT EACH OF THEM DOES TO THE PAGE: their gestures on it, in
 * its own coordinates, their brush, and the verbs that change it. Where one
 * looks, the menus and the ruler are nobody else's, and stay
 * (PaintInput::offered, PaintDocument::Crosses).
 *
 * AN ACT IS "<count> <seat> <words>", and Enter is its one way in
 * (ontology/EnvironmentalBase.h). The count is how many there were before it, so
 * a copy handed the same acts in the same order is the same page.
 *
 * THE HOST IS THE WITNESS. It gives every act its count, its own among them, and
 * does it. A guest's words reach it on the guest's stream (Emit -> Take) and
 * come back as an act with everybody else's (Inputs -> Follow); only then are
 * they done here. So a mark is on every copy or on none.
 *
 * A SEAT IS A HAND ON THE PAGE (PaintSeat): the layer one is on, one's
 * selection, clipboard and steps back, with a tool and a gesture. Every copy has
 * everybody's, which is why what two people do at the same time comes out the
 * same everywhere. It is there from the first words of a guest's stream until
 * that ends, however it ends.
 *
 * WHO COMES LATER GETS THE PAGE AS IT STANDS, and the acts from there on: the
 * values of all that is on it, seats and half-made gestures with them. So the
 * acts before it need not be kept, and are let go when every stream has said them.
 *
 * THE HOST'S STREAM, a line to a slot:
 *   c<bytes>            some of what the next line names by its hash
 *   p <count> <hash>    the page as it stood then
 *   i <act>             one more
 *   h <count> <hash>    what the page is at that count
 *   end                 the host has stopped sharing
 * A copy that is something else at that count asks for the page again, and has
 * it at the same place among the acts as the others.
 *
 * A GUEST'S STREAM: `j <nonce> <name>`, the name being the one it would like, then
 * `c` as above and `w <words>`.
 *
 * NOTHING HERE READS A CLOCK OR POLLS. What a stream waits for crosses
 * (ETCS::Cross). One lock, the tree's order of inputs.
 */
class PaintShare : public LifecycleBase<PaintShare>, public ObservableBase<PaintShare>,
                   public EnvironmentalBase<PaintShare>, public RecordBase<PaintShare>
{
public:
    WIRE_TYPE_IDENTITY(PaintShare);

    PaintShare() = default;
    bool DeleteConcrete() override { Leave(); return ETCS::DestroyEvent{ "PaintProvider:PaintShare", this }(); }

    // The canvas whose page this shares: its input has the page, the view, the
    // layer window and the pages one keeps for oneself.
    bool Create(ETCS::RID input)
    {
        ETCS::Entity* raw = paint_resolve_tag("PaintInput", input);
        Lock g(mu());
        m_input = raw ? static_cast<PaintInput*>(raw->getTrueType()) : nullptr;
        m_page  = m_input ? m_input->document() : nullptr;
        if (!m_page) ETCS_LOG("PaintShare", "Create: no PaintInput with a page at RID:" << input);
        return m_page;
    }

    // This page, for whoever comes.
    bool Host(const std::string& name) { return wants(name_ok(name) ? "host " + name : ""); }
    // The page of `owner`, once it is here. The one that is here is kept in one's pages.
    bool Join(const std::string& name, const std::string& owner)
    {
        if (!name_ok(name) || !name_ok(owner) || name == owner) return wants("");
        std::random_device rd;
        char nonce[17];
        std::snprintf(nonce, sizeof nonce, "%08x%08x", rd(), rd());
        return wants("join " + std::string(nonce) + " " + name + " " + owner);
    }
    // What Host or Join said, done. By the script that sets up the network's half
    // of it and not by those two: they are called by the page itself, whose thread
    // is the one a browser's storage needs, and an input is done when it is stored.
    bool Begin()
    {
        Lock g(mu());
        const std::string said = std::exchange(m_wanted, std::string());
        return !said.empty() && Enter(ETCS::Buffer(said.c_str()));
    }
    // One's own again. What is on it stays.
    void Leave() { Lock g(mu()); if (m_session) Enter(ETCS::Buffer("alone")); }

    // Who is at the page, one a line, oneself first.
    std::string Here()
    {
        Lock g(mu());
        std::string out;
        PaintSeat* const me = mine();
        if (me) out = me->name + "\n";
        for (PaintSeat* s : seats()) if (s != me) out += s->name + "\n";
        return out;
    }
    // "<count> <hash>", now. Empty where there is no page.
    std::string Stands() { Lock g(mu()); return m_page ? std::to_string(m_count) + " " + hash() : std::string(); }

    // What this runtime's person does to a shared page (PaintDocument::crosses).
    // False: it is not shared, or this is what an act does.
    bool Say(const std::string& words, const ETCS::Content& what)
    {
        Lock g(mu());
        if (!m_page || !m_page->shared()) return false;
        const std::string said = what.none() ? words : words + " " + what.hash;
        if (m_authority) { take(m_me, said, what); return true; }
        if (!mine()) { if (!std::exchange(m_told, true)) ETCS_LOG("PaintShare", "no seat at " << m_owner << "'s page: this copy only shows it."); return true; }
        if (said.size() >= LONGEST) { too_long(said); return true; }
        m_outbox.push_back({ said, what });
        ETCS::Cross();
        return true;
    }

    // ontology/Record.h
    void ValuesConcrete(ETCS::Values& v)
    {
        v("count", m_count)("me", m_me)("owner", m_owner)("nonce", m_nonce)("seats", m_seat_seq)
         ("authority", m_authority)("session", m_session)("landed", m_landed);
        if (m_page)  v.reaches(m_page->getRID());
        if (m_input) v.reaches(m_input->getRID());
    }

    bool EnterConcrete(const ETCS::Buffer& input) { return enter(input.toString(), ETCS::Content()); }
    bool TakeConcrete(const ETCS::Buffer& kept, const ETCS::Content& beside) { return enter(kept.toString(), beside); }

    // ── the streams ─────────────────────────────────────────────────────
    struct Line { std::string words; ETCS::Content what; };
    struct Reader { uint64_t id = 0, next = 0; };

    uint64_t Generation() { Lock g(mu()); return m_gen; }

    // What the host has to say to one that has read as far as `to`. False once
    // the page is no longer shared.
    bool Says(uint64_t gen, Reader& to, std::vector<Line>& out)
    {
        Lock g(mu());
        if (gen != m_gen || !m_authority) return false;
        if (!to.id)
        {
            to.id   = ++m_reader_seq;
            to.next = m_count;
            ETCS::Content page = pack();
            out.push_back({ "p " + std::to_string(m_count) + " " + page.hash, page });
            out.push_back({ "h " + Stands(), {} });
        }
        for (; to.next < m_count && out.size() < 256; ++to.next)
        {
            const Act& one = m_log[to.next - m_log_from];
            out.push_back({ "i " + one.words, one.what });
            if (!one.hash.empty()) out.push_back({ "h " + std::to_string(to.next + 1) + " " + one.hash, {} });
        }
        m_readers[to.id] = to.next;
        trim();
        return true;
    }
    void Unread(const Reader& r) { Lock g(mu()); m_readers.erase(r.id); trim(); }

    // One of those lines, on a guest. False once the session is another.
    bool Hear(uint64_t gen, const std::string& line, const ETCS::Content& what)
    {
        Lock g(mu());
        if (gen != m_gen || m_authority || !m_session || line.size() < 3) return false;
        const std::string rest = line.substr(2);
        if (line[0] == 'p') return Enter(ETCS::Buffer(line.c_str()), what);
        if (line[0] == 'i')
        {
            if (Enter(ETCS::Buffer(rest.c_str()), what)) return true;
            ETCS_LOG("PaintShare", "'" << rest.substr(0, 80) << "' does not fit this copy.");
            ask();
        }
        else if (line[0] == 'h' && rest != Stands())
        {
            ETCS_LOG("PaintShare", "this copy is " << Stands() << " and " << m_owner << "'s is " << rest << ".");
            ask();
        }
        return true;
    }
    // A guest's stream from the host has ended: it stopped sharing, or the link broke.
    void Lost(uint64_t gen, bool over)
    {
        Lock g(mu());
        if (gen != m_gen) return;
        ETCS_LOG("PaintShare", (over ? "'" + m_owner + "' has stopped sharing" : "the link to '" + m_owner + "' is gone")
                 << ". The page here is yours now.");
        Leave();
    }

    // What a guest has to say, its nonce first. False once the session is another.
    bool Next(uint64_t gen, Line& out)
    {
        Lock g(mu());
        out = Line();
        if (gen != m_gen || !m_session || m_authority) return false;
        if (!m_outbox.empty()) { out = std::move(m_outbox.front()); m_outbox.pop_front(); }
        return true;
    }
    // A guest's stream into the host: its seat ("" if refused), its words, its end.
    std::string Sit(uint64_t gen, const std::string& first)
    {
        Lock g(mu());
        const size_t sp = first.find(' ');
        if (gen != m_gen || !m_authority || sp == std::string::npos) return "";
        const std::string nonce = first.substr(0, sp), label = first.substr(sp + 1);
        if (!name_ok(nonce) || !name_ok(label)) return "";
        if (seats().size() > GUESTS) { ETCS_LOG("PaintShare", "'" << label << "' finds no seat: " << GUESTS << " guests are here."); return ""; }
        std::string seat = label;
        for (int n = 2; m_page->Seat(seat); ++n) seat = label + "." + std::to_string(n);
        return take(seat, "join " + std::to_string(m_seat_seq + 1) + " " + nonce, ETCS::Content()) ? seat : "";
    }
    bool Heard(uint64_t gen, const std::string& seat, const std::string& words, const ETCS::Content& what)
    {
        Lock g(mu());
        if (gen != m_gen) return false;
        if (words.compare(0, 6, "again ") == 0)
        {
            // The same page answers everybody who asked before it was said.
            if (std::strtoull(words.c_str() + 6, nullptr, 10) < m_again_at) return true;
            const std::string now = hash();
            const ETCS::Content page = pack();
            m_again_at = m_count + 1;
            take(m_me, "again " + now + " " + page.hash, page);
        }
        else if (words.compare(0, 5, "join ") != 0 && words != "leave") take(seat, words, what);
        return true;
    }
    void Rise(uint64_t gen, const std::string& seat)
    {
        Lock g(mu());
        if (gen == m_gen && m_page->Seat(seat)) take(seat, "leave", ETCS::Content());
    }

private:
    using Lock = std::lock_guard<std::recursive_mutex>;
    struct Act { std::string words; ETCS::Content what; std::string hash; };

    // How many guests a host has. Each one's Inputs holds a worker for as long as
    // it is here. A page has eight, and its own streams hold some.
#if defined(__EMSCRIPTEN__)
    static constexpr size_t GUESTS = 2;
#else
    static constexpr size_t GUESTS = 7;
#endif
    static constexpr size_t   LONGEST = ETCS::Buffer::bufsize - 96;   // words that fit an act, a name and a count
    static constexpr uint64_t EVERY   = 64;                           // acts between two hashes, within one gesture

    std::recursive_mutex& mu() { return TreeOrder().mu; }
    bool wants(const std::string& said) { Lock g(mu()); m_wanted = said; return !said.empty(); }

    static bool name_ok(const std::string& n)
    { return !n.empty() && n.size() <= 64 && n.find_first_of(" \t\r\n") == std::string::npos; }
    static void too_long(const std::string& said)
    { ETCS_LOG("PaintShare", "'" << said.substr(0, 60) << "...' is too long to say to a shared page. Nothing was done."); }

    std::vector<PaintSeat*> seats() { return m_page ? m_page->seats() : std::vector<PaintSeat*>(); }
    PaintSeat* mine()
    {
        for (PaintSeat* s : seats()) if (m_authority ? s->name == m_me : !m_nonce.empty() && s->nonce == m_nonce) return s;
        return nullptr;
    }

    // ── one input ───────────────────────────────────────────────────────
    bool enter(const std::string& said, const ETCS::Content& what)
    {
        if (!m_page) return false;
        std::istringstream in(said);
        std::string first;
        in >> first;
        if (first == "alone") { alone(); return true; }
        if (first == "host")
        {
            std::string name;
            if (!(in >> name)) return false;
            alone();
            m_me = m_owner = name;
            m_authority = m_session = m_landed = true;
            m_page->NumberLayers();
            seated(m_page->Sit(++m_seat_seq, name, ""), true);
            shared();
            ETCS_LOG("PaintShare", "'" << name << "' shares '" << m_page->name() << "'.");
            return true;
        }
        if (first == "join")
        {
            std::string nonce, name, owner;
            if (!(in >> nonce >> name >> owner)) return false;
            alone();
            m_nonce = nonce; m_me = name; m_owner = owner;
            m_session = true;
            m_outbox.push_back({ nonce + " " + name, {} });
            return true;
        }
        uint64_t    at = 0;
        std::string hash;
        if (first == "p") return m_session && !m_authority && (in >> at >> hash) && names(hash, what) && land(at, what);

        // An act.
        const size_t sp = said.find(' '), more = sp == std::string::npos ? sp : said.find(' ', sp + 1);
        if (!m_session || !m_landed || more == std::string::npos || first.find_first_not_of("0123456789") != std::string::npos) return false;
        at = std::strtoull(first.c_str(), nullptr, 10);
        const std::string seat = said.substr(sp + 1, more - sp - 1), words = said.substr(more + 1);
        // One that has missed an act has the page again with this, wherever it is.
        const bool again = words.compare(0, 6, "again ") == 0;
        if (again ? at < m_count : at != m_count) return false;
        if (again ? !catch_up(at, words.substr(6), what) : !act(seat, words, what)) return false;
        m_count = at + 1;
        if (m_authority) keep(said, words, what);
        return true;
    }

    static bool names(const std::string& hash, const ETCS::Content& what) { return !what.none() && hash == what.hash && what.bytes; }

    // The host gives an act its place.
    bool take(const std::string& seat, const std::string& words, const ETCS::Content& what)
    {
        const std::string in = std::to_string(m_count) + " " + seat + " " + words;
        if (words.size() >= LONGEST) { too_long(words); return false; }
        return what.none() ? Enter(ETCS::Buffer(in.c_str())) : Enter(ETCS::Buffer(in.c_str()), what);
    }
    // And keeps it for the streams that have not said it yet.
    void keep(const std::string& said, const std::string& words, const ETCS::Content& what)
    {
        if (m_readers.empty()) { m_log.clear(); m_log_from = m_count; return; }
        const bool passing = words.compare(0, 3, "e m") == 0 || words.compare(0, 2, "b ") == 0;
        m_log.push_back({ said, what, !passing || m_count % EVERY == 0 ? hash() : std::string() });
        ETCS::Cross();
    }
    void trim()
    {
        uint64_t from = m_count;
        for (const auto& r : m_readers) from = std::min(from, r.second);
        for (; m_log_from < from && !m_log.empty(); ++m_log_from) m_log.pop_front();
        if (m_log.empty()) m_log_from = m_count;
    }

    // ── what an act does ────────────────────────────────────────────────
    bool act(const std::string& who, const std::string& words, const ETCS::Content& what)
    {
        const size_t      sp   = words.find(' '), last = words.rfind(' ');
        const std::string verb = words.substr(0, sp), rest = sp == std::string::npos ? "" : words.substr(sp + 1);
        PaintSeat* seat = m_page->Seat(who);
        if (verb == "join")
        {
            std::istringstream in(rest);
            uint32_t number = 0; std::string nonce;
            if (seat || !(in >> number >> nonce)) return false;
            seat = m_page->Sit(number, who, nonce);
            if (!seat) return false;
            m_seat_seq = number;
            if (!m_authority && nonce == m_nonce) seated(seat, false);
            ETCS_LOG("PaintShare", "'" << who << "' is at the page.");
            return true;
        }
        if (!seat) return false;
        const bool own = seat == mine();
        if (verb == "leave")
        {
            m_page->Rise(seat);
            ETCS_LOG("PaintShare", "'" << who << "' has left the page.");
            return true;
        }

        PaintInput* const input = seat->input;
        PaintPages* const pages = m_input->pages();
        const bool other_page = verb == "page", picture = verb == "import" && rest[0] == '1';
        PaintPage  page;
        if (other_page && (!names(rest, what) || !page.Unpack(*what.bytes))) return false;
        if (other_page || picture)
        {
            PaintDocument::Work work(*m_page, seat->hand);
            m_page->DropSelections();
            if (pages) pages->Keep();     // nobody loses a page to somebody else's
        }
        bool did = false;
        {
            PaintDocument::Work work(*m_page, seat->hand);
            if (other_page) did = m_page->ShowPage(page) != 0;
            else if (verb == "import")
            {
                WindowSize size{ 0, 0 };
                did = last > sp && names(words.substr(last + 1), what)
                   && m_page->ImportBytes(*what.bytes, words.substr(sp + 3, last - sp - 3), rest[0] == '1', size);
                if (did) m_page->SelectRect(0, 0, static_cast<int32_t>(size.width) - 1, static_cast<int32_t>(size.height) - 1);
            }
            else if (verb == "v") did = verbed(rest);
            else did = input->Said(words);
        }
        if (other_page && pages) pages->Shown(own);
        if (picture && pages && did) pages->Fresh();
        return did;
    }

    // "<layer> <Type.Verb> <what it takes>": a verb that changes the page, and
    // no other one.
    bool verbed(const std::string& said)
    {
        std::istringstream in(said);
        uint32_t    on = 0;
        std::string verb;
        if (!(in >> on >> verb)) return false;
        PaintDocument& d = *m_page;
        const auto rest  = [&in] { std::string s; if (in.peek() == ' ') in.get(); std::getline(in, s, '\0'); return s; };
        const auto layer = [&in, &d]() -> PaintLayer* { char mark = 0; uint32_t n = 0; return in >> mark >> n && mark == '#' ? d.Layer(n) : nullptr; };
        const auto whole = [&in](auto&... v) { return static_cast<bool>((in >> ... >> v)); };
        int32_t  a = 0, b = 0, c = 0, e = 0;
        uint32_t n = 0, m = 0;
        float    red = 0, green = 0, blue = 0, alpha = 0;
        if (on)
        {
            PaintLayer* const l = d.Layer(on);
            if (!l) return false;
            if (verb == "PaintLayer.SetOrder")      return whole(a) && (l->SetOrder(a), true);
            if (verb == "PaintLayer.SetName")       return l->SetName(rest()), true;
            if (verb == "PaintLayer.SetVisible")    return whole(a) && (l->SetVisible(a != 0), true);
            if (verb == "PaintLayer.ToggleVisible") return l->ToggleVisible(), true;
            if (verb == "PaintLayer.SetOpacity")    return whole(alpha) && (l->SetOpacity(alpha), true);
            if (verb == "PaintLayer.Clear")         return whole(red, green, blue, alpha) && (l->Clear(red, green, blue, alpha), true);
            if (verb == "PaintLayer.DrawPixel")     return whole(a, b, red, green, blue, alpha) && (l->DrawPixel(a, b, red, green, blue, alpha), true);
            if (verb == "PaintLayer.DrawLine")
                return whole(a, b, c, e, red, green, blue, alpha) && (l->DrawLine(a, b, c, e, red, green, blue, alpha), true);
            return false;
        }
        if (verb == "PaintDocument.NewLayer")        return d.NewLayer(), true;
        if (verb == "PaintDocument.ClearSelection")  return d.ClearSelection(), true;
        if (verb == "PaintDocument.CopySelection")   return d.CopySelection(), true;
        if (verb == "PaintDocument.CutSelection")    return d.CutSelection(), true;
        if (verb == "PaintDocument.PasteSelection")  return d.PasteSelection(), true;
        if (verb == "PaintDocument.DeleteSelection") return d.DeleteSelection(), true;
        if (verb == "PaintDocument.Undo")            return d.Undo(), true;
        if (verb == "PaintDocument.Redo")            return d.Redo(), true;
        if (verb == "PaintDocument.SelectTextBox")   return whole(n) && (d.SelectTextBox(n), true);
        if (verb == "PaintDocument.RemoveTextBox")   return whole(n) && (d.RemoveTextBox(n), true);
        if (verb == "PaintDocument.SetTextBoxSize")  return whole(n, m) && d.SetTextBoxSize(n, m);
        if (verb == "PaintDocument.StepTextBoxSize") return whole(n, a) && d.StepTextBoxSize(n, a);
        if (verb == "PaintDocument.SetTextBoxColor") return whole(n, red, green, blue) && d.SetTextBoxColor(n, red, green, blue);
        if (verb == "PaintDocument.SetTextBoxText")  return whole(n) && (d.SetTextBoxText(n, rest()), true);
        if (verb == "PaintDocument.AddTextBox")      return whole(a, b, c, e) && (d.AddTextBox(a, b, c, e), true);
        if (verb == "PaintDocument.SelectRect")      return whole(a, b, c, e) && (d.SelectRect(a, b, c, e), true);
        if (verb == "PaintDocument.SelectEllipse")   return whole(a, b, c, e) && (d.SelectEllipse(a, b, c, e), true);
        if (verb == "PaintDocument.SelectColor")     return whole(a, b, n) && (d.SelectColor(a, b, n), true);
        if (verb == "PaintDocument.MoveSelection")   return whole(a, b) && (d.MoveSelection(a, b), true);
        if (verb == "PaintDocument.Resize")          return whole(n, m, a) && (d.Resize(n, m, a), true);
        if (verb == "PaintDocument.New")             return whole(n, m) && (d.New(n, m), true);
        if (verb == "PaintDocument.SelectPath")
        {
            std::vector<PaintStrokePoint> path;
            for (PaintStrokePoint at{}; in >> at.x >> at.y; ) path.push_back(at);
            return d.SelectPath(path), true;
        }
        PaintLayer* const l = layer();
        if (!l) return false;
        if (verb == "PaintDocument.SetActiveLayer")  return d.SetActiveLayer(l->getRID()), true;
        if (verb == "PaintDocument.RemoveLayer")     return d.RemoveLayer(l->getRID()), true;
        if (verb == "PaintDocument.MergeLayer")      return whole(a) && d.MergeLayer(l->getRID(), a != 0);
        if (verb == "PaintDocument.RenameLayer")     return d.RenameLayer(l->getRID(), rest()), true;
        if (verb == "PaintDocument.MoveLayerTo")     return whole(a) && (d.MoveLayerTo(l->getRID(), a), true);
        if (verb == "PaintDocument.ClearLayer")
            return whole(red, green, blue, alpha) && (d.ClearLayer(l->getRID(), red, green, blue, alpha), true);
        return false;
    }

    // ── the session ─────────────────────────────────────────────────────
    void alone()
    {
        if (m_landed)
        {
            for (PaintSeat* s : seats()) m_page->Rise(s, s == mine());
            m_page->Share(nullptr);
            m_input->PageIsAnother();
        }
        ++m_gen;
        m_count = m_log_from = m_again_at = m_asked = 0;
        m_seat_seq = 0;
        m_me.clear(); m_owner.clear(); m_nonce.clear();
        m_authority = m_session = m_landed = m_told = false;
        m_outbox.clear(); m_log.clear(); m_readers.clear();
        ETCS::Cross();
    }
    // The page is a shared one from here on.
    void shared()
    {
        m_page->Share(this);
        m_input->PageIsAnother();
    }
    // This runtime's person is at `seat`.
    void seated(PaintSeat* seat, bool with_what_they_held)
    {
        if (!seat) return;
        m_page->Mine(seat, with_what_they_held);
        seat->input->SeenOn(m_input->surface());
        m_told = false;
    }

    // ── the page as it stands ───────────────────────────────────────────
    //
    // EVERYTHING ON IT HAS A NUMBER that is the same on every copy: a layer its
    // own, a seat its own, and the page 1. RIDs are each runtime's.
    static constexpr ETCS::RID LAYERS = 1u << 20, SEATS = 1ull << 40;

    std::vector<std::pair<ETCS::RID, ETCS::Entity*>> all()
    {
        std::vector<std::pair<ETCS::RID, ETCS::Entity*>> out{ { 1, m_page.get() } };
        for (PaintLayer* l : m_page->layers()) out.emplace_back(LAYERS + l->number(), l);
        for (PaintSeat* s : m_page->seats())
        {
            const ETCS::RID at = SEATS + 4 * static_cast<ETCS::RID>(s->number);
            out.emplace_back(at, s);
            out.emplace_back(at + 1, s->tool.get());
            out.emplace_back(at + 2, s->input.get());
        }
        std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        return out;
    }
    template <typename F>
    void each(F&& f)
    {
        const auto members = all();
        ETCS::RecordMembers in;
        for (const auto& [n, e] : members) { in.local[e->getRID()] = n; in.here[n] = e->getRID(); }
        for (const auto& [n, e] : members) f(n, *etcs_record_of(e), in);
    }

    std::string hash()
    {
        if (m_authority) m_page->NumberLayers();
        uint64_t h = 0;
        each([&h](ETCS::RID n, Record_& r, const ETCS::RecordMembers& in)
        {
            ETCS::Values v(n, in);
            r.Values(v);
            const uint64_t link[2] = { h, v.hash() };
            h = XXH64(link, sizeof link, 0);
        });
        char out[17];
        std::snprintf(out, sizeof out, "%016llx", static_cast<unsigned long long>(h));
        return out;
    }

    ETCS::Content pack()
    {
        m_page->NumberLayers();
        PaintPacker out;
        const std::vector<PaintLayer*> stack = m_page->layers();
        out.Number(stack.size());
        for (PaintLayer* l : stack) out.Number(l->number());
        const std::vector<PaintSeat*> here = seats();
        out.Number(here.size());
        for (PaintSeat* s : here) out.Number(s->number);
        ETCS::EnvironmentState state;
        each([&state](ETCS::RID n, Record_& r, const ETCS::RecordMembers& in) { ETCS::Values v(n, in, ETCS::Buffer(), state); r.Values(v); });
        out.State(state);
        return ETCS::Content(out.Done());
    }

    // The host's page as it stood at `count`, in the place of what is here.
    bool land(uint64_t count, const ETCS::Content& what)
    {
        PaintUnpacker in(*what.bytes);
        const auto numbers = [&in]
        {
            std::vector<uint32_t> out;
            for (uint64_t n = in.Number(); n && in.Fine(); --n) out.push_back(static_cast<uint32_t>(in.Number()));
            std::sort(out.begin(), out.end());
            if (std::adjacent_find(out.begin(), out.end()) != out.end()) out.clear();
            return out;
        };
        const std::vector<uint32_t> layers = numbers(), here = numbers();
        ETCS::EnvironmentState state;
        in.State(state);
        if (!in.Done() || layers.empty() || layers.size() > 4096 || here.size() > 64)
        { ETCS_LOG("PaintShare", "what came from '" << m_owner << "' is no page."); return false; }

        if (!m_landed) if (PaintPages* pages = m_input->pages()) { m_page->DropSelections(); pages->Keep(); }
        bool whole = true;
        {
            PaintWork work;
            for (PaintSeat* s : seats()) m_page->Rise(s);
            m_page->DestroyLayers(layers.size());
            while (m_page->layers().size() < layers.size()) if (!m_page->addTag<PaintLayer>(true)) return false;
            std::vector<PaintLayer*> stack = m_page->layers();
            std::sort(stack.begin(), stack.end(), [](PaintLayer* a, PaintLayer* b) { return a->getRID() < b->getRID(); });
            for (size_t i = 0; i < stack.size(); ++i) stack[i]->Number(layers[i]);
            for (uint32_t n : here) if (!m_page->Sit(n, "", "")) return false;
            each([&](ETCS::RID n, Record_& r, const ETCS::RecordMembers& all)
            { ETCS::Values v(n, all, state, false); r.Values(v); whole = whole && !v.missing().written; });
            if (whole) each([&](ETCS::RID n, Record_& r, const ETCS::RecordMembers& all) { ETCS::Values v(n, all, state, true); r.Values(v); });
            whole = whole && m_page->Sound();
            if (!whole) m_page->Blank();
            m_page->ClearIsolate();      // the host's pointer over the layer window is the host's
        }
        if (!whole)
        {
            ETCS_LOG("PaintShare", "the page of '" << m_owner << "' is not one this build can show.");
            alone();
            if (PaintPages* pages = m_input->pages()) if (const int64_t kept = pages->current()) pages->Load(kept);
            return false;
        }
        const bool first = !std::exchange(m_landed, true);
        m_count = count;
        seated(mine(), false);
        // The gesture whose preview is up may be over on the page that came.
        if (!first) { if (PaintSurface* view = m_input->surface()) view->Render(); return true; }
        shared();
        if (PaintPages* pages = m_input->pages()) pages->Shown(false);
        ETCS_LOG("PaintShare", "at '" << m_owner << "'s page, '" << m_page->name() << "' " << m_page->width() << "x" << m_page->height() << ".");
        return true;
    }

    // "<hash of the page> <hash of the bytes>" at `at`: the page again, for a copy
    // that is another one.
    bool catch_up(uint64_t at, const std::string& hashes, const ETCS::Content& what)
    {
        const size_t sp = hashes.find(' ');
        if (sp == std::string::npos || !names(hashes.substr(sp + 1), what)) return false;
        if (m_authority) return true;
        if (at == m_count && hash() == hashes.substr(0, sp)) return true;
        ETCS_LOG("PaintShare", "this copy takes the page from '" << m_owner << "' again, at " << at << ".");
        return land(at, what);
    }
    // At most once for so many acts, however different the two are.
    void ask()
    {
        if (m_asked && m_count < m_asked + EVERY) return;
        m_asked = m_count + 1;
        m_outbox.push_back({ "again " + std::to_string(m_count), {} });
        ETCS::Cross();
    }

    PaintRef<PaintInput>    m_input;
    PaintRef<PaintDocument> m_page;

    uint64_t    m_count = 0;                // the acts so far
    std::string m_me, m_owner, m_nonce;     // this runtime's name; the host's; how a guest knows its seat
    std::string m_wanted;                   // what Host or Join asked for, until Begin
    uint32_t    m_seat_seq = 0;             // seats so far
    bool        m_authority = false, m_session = false;
    bool        m_landed = false;           // the page here is the shared one
    bool        m_told   = false;           // that there is no seat for this one

    uint64_t              m_gen = 0;        // the session's number: a stream of another one ends
    std::deque<Line>      m_outbox;         // a guest's
    std::deque<Act>       m_log;            // a host's, from m_log_from on
    uint64_t              m_log_from = 0;
    std::map<uint64_t, uint64_t> m_readers; // how far each stream has read
    uint64_t              m_reader_seq = 0;
    uint64_t              m_again_at = 0;   // the count after the page was last said again
    uint64_t              m_asked = 0;      // a guest's: the count after it last asked for that
};

// ── the parts of a document that are a shared page's ─────────────────────────

inline std::unique_lock<std::recursive_mutex> PaintDocument::Still() const
{
    PaintShare* const share = m_share;
    return share ? std::unique_lock<std::recursive_mutex>(share->TreeOrder().mu) : std::unique_lock<std::recursive_mutex>();
}

inline bool PaintDocument::crosses(const std::string& words, const ETCS::Content& what)
{
    PaintShare* const share = m_share;
    return share && share->Say(words, what);
}

inline PaintSeat* PaintDocument::Sit(uint32_t number, const std::string& name, const std::string& nonce)
{
    PaintSeat* const seat = this->addTag<PaintSeat>();
    if (!seat) { ETCS_LOG("PaintDocument", "could not spawn a seat for '" << name << "'."); return nullptr; }
    PaintTool*  const tool  = seat->addTag<PaintTool>();
    PaintInput* const input = seat->addTag<PaintInput>();
    seat->number = number;
    seat->name   = name;
    seat->nonce  = nonce;
    seat->tool   = tool;
    seat->input  = input;
    if (input) input->Place(this, tool);
    seat->hand.sel.Reset(m_width, m_height);
    const std::vector<PaintLayer*> stack = layers();
    if (!stack.empty()) seat->hand.active = stack.back();
    return seat;
}

inline void PaintDocument::Rise(PaintSeat* seat, bool stays)
{
    {
        Work work(*this, seat->hand);
        if (PaintInput* input = seat->input) input->LetGo();
        DropSelection();
    }
    if (m_mine == &seat->hand) Mine(nullptr, stays);
    const auto end = [](const char* key, auto* one)
    { if (one && !ETCS::DestroyEvent{ key, one }()) ETCS_LOG("PaintDocument", key << " would not go."); };
    end("PaintProvider:PaintInput", seat->input.get());
    end("PaintProvider:PaintTool", seat->tool.get());
    end("PaintProvider:PaintSeat", seat);
}

#endif // PAINTPROVIDER_PAINTSHARE_H__
