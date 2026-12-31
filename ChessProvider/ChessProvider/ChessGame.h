#ifndef CHESSPROVIDER_CHESSGAME_H__
#define CHESSPROVIDER_CHESSGAME_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include "ChessRules.h"
#include "ChessSession.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

/*
 * A GAME OF CHESS: the position, who holds which side, how it ended, and what was
 * said over it. The position's rules are ChessRules.h; whose inputs these are and
 * how another runtime has the same game is ChessSession.h.
 *
 * An act is an input, "<seat> <act>":
 *
 *   move <e2e4 | e7e8q>   by whoever holds the side to move. A free side is
 *                         taken by its first legal move
 *   sit white|black       take a free side without moving
 *   resign, draw, decline
 *   say <text>
 *   reset                 a new game with both sides free
 *   fen <position>        go on from that position
 *
 * reset and fen put away the game that is on the board, so they are for whoever
 * holds a side in it, or for anyone once it is over.
 *
 * As made it is one board for two: both sides are the one seat there is.
 *
 * Two flags, two questions:
 *   active  it has moved since its first state (Ephemeral's IsActive): a side was
 *           taken, a move made or a position loaded. Reset takes it down. Who is
 *           watching, and what is said, does not count.
 *   over    it is decided: mate, stalemate, a resignation or an agreed draw.
 */
class ChessGame :
    public ChessSession<ChessGame>,
    public EnvironmentalBase<ChessGame>,
    public EphemeralBase<ChessGame>,
    public LifecycleBase<ChessGame>
{
public:
    WIRE_TYPE_IDENTITY(ChessGame);

    ChessGame()
    {
        m_white = m_black = kAlone;
        rootLocked();
    }
    virtual ~ChessGame() = default;

    // An act of this runtime's own seat: "ok"; "sent", to a host who answers with
    // the game itself; or why not, in capitals.
    std::string Act(const std::string& words)
    {
        Lock g(mu());
        if (!judgedLocked()) return "NOT AT A TABLE";
        // A guest asks for nothing that its copy says is refused. The host still judges.
        if (followsLocked())
        {
            ChessPosition to;
            const std::string why = whyNotLocked(m_me, words, to);
            if (!why.empty()) return why;
        }
        m_why.clear();
        if (proposeLocked(words)) return m_authority ? "ok" : "sent";
        return m_why.empty() ? "TOO LONG" : std::exchange(m_why, std::string());
    }

    // ── what it is ────────────────────────────────────────────────────────
    std::string Fen()  { Lock g(mu()); return m_at.fen; }
    // "<w|b> <ok|check|how it ended> <role> <white open|taken> <black ..> <draw: none|mine|theirs>
    // <who holds white|-> <who holds black|->", as `seat` sees it ("" this runtime's own).
    std::string Status(const std::string& seat) { Lock g(mu()); return statusLocked(seat.empty() ? m_me : seat); }
    // The two growing ones in pages, "<first kept> <next to ask for>" and then whole lines.
    std::string History(size_t from) { Lock g(mu()); return page(m_plies, m_plies_gone, from); }
    std::string Chat(size_t from)    { Lock g(mu()); return page(m_chat, m_chat_gone, from); }
    // "<number> <inputs>": what two copies have to agree on, and how many inputs made it.
    std::string Hash()
    {
        Lock g(mu());
        const std::string all = m_at.fen + "|" + m_white + "|" + m_black + "|" + m_offer + "|" + stateLocked();
        char h[17];
        std::snprintf(h, sizeof h, "%016llx", static_cast<unsigned long long>(XXH3_64bits(all.data(), all.size())));
        return std::string(h) + " " + std::to_string(inputsLocked());
    }

    // All of it, for the board that shows it.
    struct Look
    {
        uint64_t version = 0;
        uint64_t root = 0;                      // which game this is: another one begins at another root
        bool     whites_turn = true, over = false, playing = false;   // `playing`: somebody judges what is done
        std::string me, role, state, offer, white, black;
        std::vector<std::string> plies, chat;   // "<uci|-> <fen>" a ply; the last lines said
        size_t   first = 0;                     // the first ply's index
    };
    Look See(size_t said)
    {
        Lock g(mu());
        Look l;
        l.version = Version(); l.root = m_root;
        l.whites_turn = m_at.white(); l.over = Over();
        l.playing = judgedLocked();
        l.me = m_me; l.role = roleLocked(m_me); l.state = stateLocked(); l.offer = offerLocked(m_me);
        l.white = m_white; l.black = m_black;
        l.plies = m_plies; l.first = m_plies_gone;
        l.chat.assign(m_chat.end() - static_cast<long>(std::min(said, m_chat.size())), m_chat.end());
        return l;
    }

    // ── EphemeralBase / LifecycleBase ─────────────────────────────────────
    bool ResetConcrete() { const std::string r = Act("reset"); return r == "ok" || r == "sent"; }
    bool IsActiveConcrete() const { return hasTag("active"); }
    bool Over() const { return hasTag("over"); }

    bool DeleteConcrete()
    {
        Leave();        // its streams end with the session
        const std::string key = getSourceModule().toString() + ":" + getSourceTag().toString();
        return ETCS::DestroyEvent{key.c_str(), this, true}();
    }

    // ── EnvironmentalBase ─────────────────────────────────────────────────
    bool EnterConcrete(const ETCS::Buffer& input) { return TakeInputLocked(input); }

    // ── the session's (ChessSession.h) ────────────────────────────────────
    void BeginConcrete(const std::string& seat)
    {
        m_white = m_black = seat;
        m_chat.clear(); m_chat_gone = 0;
        newGameLocked();
    }
    void OpenConcrete(const std::string& seat)
    {
        if (m_white == m_black) { m_white.clear(); m_black.clear(); }
        if (m_white != seat) m_white.clear();
        if (m_black != seat) m_black.clear();
        m_offer.clear();
        logLocked(seat + "'s table is open");
    }
    void JoinedConcrete(const std::string& seat) { logLocked(seat + " is here"); }
    void LeftConcrete(const std::string& seat)
    {
        if (m_offer == seat) m_offer.clear();
        std::string* side = m_white == seat ? &m_white : m_black == seat ? &m_black : nullptr;
        logLocked(seat + " left" + (side ? std::string(" -- ") + (side == &m_white ? "white" : "black") + " is open" : std::string()));
        if (side) side->clear();
    }
    void EndedConcrete(bool over) { logLocked(over ? "the table is closed" : "the link to the table was lost"); }
    void DiffersConcrete()        { logLocked("this copy is not the host's any more"); }
    bool ApplyConcrete(const std::string& seat, const std::string& words)
    {
        ChessPosition to;
        m_why = whyNotLocked(seat, words, to);
        if (!m_why.empty()) return false;
        doLocked(seat, words, to);
        return true;
    }

private:
    static constexpr size_t kChatLines    = 200;
    static constexpr size_t kHistoryPlies = 600;   // past the longest tournament game
    static constexpr size_t kPage         = 200;   // of an answer, which is one Buffer
    static constexpr size_t kSaid         = 160;

    static void split(const std::string& words, std::string& act, std::string& arg)
    {
        const size_t sp = words.find(' ');
        act = words.substr(0, sp);
        arg = sp == std::string::npos ? std::string() : words.substr(sp + 1);
    }

    // Why that seat may not do that, or nothing. It changes nothing: the position
    // that a move or a fen comes to is left in `to`.
    std::string whyNotLocked(const std::string& seat, const std::string& words, ChessPosition& to) const
    {
        std::string act, arg;
        split(words, act, arg);
        const bool whites = m_at.white(), seated = seat == m_white || seat == m_black;
        if (act == "say") return arg.empty() || arg.size() > kSaid || !plain(arg) ? "NOT SAID" : "";
        if (act == "reset" || act == "fen")
        {
            if (!seated && !Over()) return "NOT YOUR SEAT";
            if (act == "reset") return arg.empty() ? "" : "NOT FOUND";
            return to.Load(arg) ? "" : "INVALID";
        }
        if (act != "move" && act != "sit" && act != "resign" && act != "draw" && act != "decline") return "NOT FOUND";
        if (Over()) return "GAME OVER";
        if (act == "move")
        {
            const std::string& side = whites ? m_white : m_black, &other = whites ? m_black : m_white;
            if (side != seat && other == seat) return "NOT YOUR TURN";
            if (side != seat && !side.empty()) return "NOT YOUR SEAT";
            to = m_at;
            return to.Move(arg);
        }
        if (act == "sit")
        {
            if (arg != "white" && arg != "black") return "NOT FOUND";
            const std::string& side = arg == "white" ? m_white : m_black;
            if (seated) return "ALREADY SEATED";
            return side.empty() ? "" : "TAKEN";
        }
        if (!seated) return "NOT YOUR SEAT";
        if (act == "decline" && (m_offer.empty() || m_offer == seat)) return "NO OFFER";
        if (act == "draw" && m_offer == seat) return "ALREADY OFFERED";
        return "";
    }

    void doLocked(const std::string& seat, const std::string& words, const ChessPosition& to)
    {
        std::string act, arg;
        split(words, act, arg);
        if (act == "say") { keepLineLocked(seat + ": " + arg); return; }
        if (act == "reset")
        {
            if (m_white.empty() || m_white != m_black) { m_white.clear(); m_black.clear(); }
            newGameLocked();
            logLocked("a new game");
            return;
        }
        if (act == "fen")
        {
            m_at = to; m_ended.clear(); m_offer.clear();
            rootLocked();
            movedLocked();
            logLocked(seat + " set up a position");
            return;
        }
        if (act == "move") { moveLocked(seat, arg, to); return; }
        if (act == "sit")  { sitLocked(seat, arg == "white"); return; }
        const std::string role = roleLocked(seat);
        if (act == "resign")
        {
            m_ended = "resign-" + role;
            logLocked(role + " resigns -- " + (role == "white" ? "black" : "white") + " wins");
        }
        // The one at a board for two answers for both.
        else if (act == "draw" && (!m_offer.empty() || m_white == m_black))
        {
            m_ended = "draw";
            logLocked("drawn by agreement");
        }
        else if (act == "draw") { m_offer = seat; logLocked(role + " offers a draw"); return; }
        else logLocked(role + " declines the draw");
        m_offer.clear();
        overLocked();
    }

    void moveLocked(const std::string& seat, const std::string& mv, const ChessPosition& to)
    {
        const bool whites = m_at.white();
        if ((whites ? m_white : m_black).empty()) sitLocked(seat, whites);
        const std::string line = m_at.number() + (whites ? ". white" : "... black") + " plays " + mv
                               + (to.mate ? "#" : to.check ? "+" : "");
        m_at = to;
        m_offer.clear();       // playing on is declining
        m_plies.push_back(mv + " " + m_at.fen);
        if (m_plies.size() > kHistoryPlies) { m_plies.erase(m_plies.begin()); ++m_plies_gone; }
        logLocked(line);
        if (to.mate)  logLocked(std::string(whites ? "white" : "black") + " wins by checkmate");
        if (to.stale) logLocked("stalemate -- drawn");
        movedLocked();
        overLocked();
    }
    void sitLocked(const std::string& seat, bool white)
    {
        (white ? m_white : m_black) = seat;
        logLocked(seat + " sits as " + (white ? "white" : "black"));
        movedLocked();
    }
    void newGameLocked()
    {
        m_at = ChessPosition();
        m_ended.clear(); m_offer.clear();
        rootLocked();
        if (hasTag("active")) removeTag("active");
    }
    // The position now is the first of a game: what came before does not lead to it.
    void rootLocked()
    {
        ++m_root;
        m_plies.assign(1, "- " + m_at.fen);
        m_plies_gone = 0;
        overLocked();
    }
    void movedLocked() { if (!hasTag("active")) addTag("active"); }
    void overLocked()
    {
        const bool over = !m_ended.empty() || m_at.mate || m_at.stale;
        if (over != Over()) over ? addTag("over") : removeTag("over");
    }

    std::string roleLocked(const std::string& seat) const
    {
        if (seat == m_white && seat == m_black) return m_at.white() ? "white" : "black";
        return seat == m_white ? "white" : seat == m_black ? "black" : "viewer";
    }
    std::string stateLocked() const
    { return !m_ended.empty() ? m_ended : m_at.mate ? "checkmate" : m_at.stale ? "stalemate" : m_at.check ? "check" : "ok"; }
    std::string offerLocked(const std::string& seat) const { return m_offer.empty() ? "none" : m_offer == seat ? "mine" : "theirs"; }
    std::string statusLocked(const std::string& seat) const
    {
        const auto held = [](const std::string& s) { return s.empty() ? " open" : " taken"; };
        const auto who  = [](const std::string& s) { return " " + (s.empty() ? std::string("-") : s); };
        return std::string(m_at.white() ? "w " : "b ") + stateLocked() + " " + roleLocked(seat) + held(m_white) + held(m_black)
             + " " + offerLocked(seat) + who(m_white) + who(m_black);
    }

    // What happened goes among what was said, marked "* ": no line of anybody's
    // begins so.
    void logLocked(const std::string& text) { keepLineLocked("* " + text); }
    void keepLineLocked(std::string line)
    {
        m_chat.push_back(std::move(line));
        if (m_chat.size() > kChatLines) { m_chat.erase(m_chat.begin()); ++m_chat_gone; }
    }
    static bool plain(const std::string& s)
    {
        for (char c : s) if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) return false;
        return true;
    }
    // "<first kept> <next to ask for>\n" then whole lines, as many as an answer
    // holds. A line longer than that is cut: whoever reads has to get past it.
    static std::string page(const std::vector<std::string>& all, size_t gone, size_t from)
    {
        size_t i = from < gone ? 0 : std::min(from - gone, all.size());
        std::string body;
        for (; i < all.size() && (body.empty() || body.size() + all[i].size() + 1 <= kPage); ++i)
            body += all[i].substr(0, kPage) + "\n";
        return std::to_string(gone) + " " + std::to_string(gone + i) + "\n" + body;
    }

    ChessPosition m_at;
    std::string   m_white, m_black;      // who holds each side ("" = free)
    std::string   m_ended;               // resign-white | resign-black | draw: what no position says
    std::string   m_offer;               // who offered a draw ("" = nobody)
    std::string   m_why;                 // why the input being taken is refused
    uint64_t      m_root = 0;
    std::vector<std::string> m_plies;    // "<uci> <fen>" a ply, the first "- <fen>"
    std::vector<std::string> m_chat;
    size_t        m_plies_gone = 0, m_chat_gone = 0;   // lines dropped off the front
};

#endif // CHESSPROVIDER_CHESSGAME_H__
