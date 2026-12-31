#ifndef CHESSPROVIDER_CHESSBOARD_H__
#define CHESSPROVIDER_CHESSBOARD_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include "ChessGame.h"
#include "ChessPieces.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

/*
 * THE BOARD, AS SOMEBODY SEES IT AND TOUCHES IT, looking as the classic page's
 * did. It judges nothing and holds no game: what it shows is its game's
 * (BindGame), and what a press comes to is an act the game takes or refuses.
 *
 *     board.ProducePixels() -> <compositor>.ConsumePixels()    its picture
 *     window.ProducePointer() -> board.ConsumePointer()        presses
 *     window.ProduceEvents() -> board.ConsumeKeys()            the arrows, Home, End, Esc
 *     view.BeforeFrame(@board Frame)                           the time its pulses move by
 *
 * WHAT IS ONLY HERE is the picked square, the piece being chosen for a pawn at
 * the end of its way, which way up the board is, and the position looked back at.
 * None of it is anybody else's, so none of it enters the game. A move that lands
 * takes the board back to the game as it stands.
 *
 * BESIDE IT, when the script binds them: the controls (BindPanel, a
 * RenderProvider::Menu) and the last lines of what happened and was said (AddRow,
 * a label each), reached by their verbs. The picture is the board alone, at the
 * origin of the window's own frame.
 *
 * SIZES ARE THE CLASSIC STYLE'S: a length it states in CSS pixels is stated here
 * the same way, against a square of 64, and scaled to this raster's 128.
 */

// The stream's layout, as the consumer declares it for itself
// (RenderProvider/Pictures.h).
struct ChessPictureHead
{
    uint32_t magic;
    uint32_t kind;          // 1 image, 2 picture, 4 show
    uint64_t id;
    uint32_t bytes;
    uint32_t channels;
    uint32_t w, h;
    int32_t  x, y;
    uint32_t rw, rh;
    uint32_t draws;
    uint32_t part;
};

struct ChessPictureDraw
{
    uint32_t kind;          // 2 rectangle, 3 image
    uint8_t  rgba[4];
    int32_t  x, y;
    uint32_t w, h;
    uint64_t image;
    float    zoom;
    float    opacity;
    int32_t  at_x, at_y;
    uint32_t text, text_len;
    uint32_t size;
    uint32_t part;
};

// window.ProducePointer / ProduceEvents (WindowProvider)
struct InputEvent
{
    uint16_t key;
    uint8_t  action;
    uint8_t  buttons;
    int16_t  x;
    int16_t  y;
};
static constexpr uint8_t INPUT_DOWN = 1;
static constexpr uint8_t INPUT_MOTION = 2;
static constexpr uint8_t INPUT_BUTTON_DOWN = 3;

class ChessBoard : public LifecycleBase<ChessBoard>
{
public:
    WIRE_TYPE_IDENTITY(ChessBoard);

    static constexpr uint32_t CELL = CHESS_PIECE_CELL;   // a square, in the node's pixels
    static constexpr float    SCALE = CELL / 64.0f;      // of the classic style's CSS pixels
    static constexpr int32_t  FLASH_MS = 1150;
    static constexpr int32_t  PICK_X = 2 * CELL, PICK_Y = 7 * static_cast<int32_t>(CELL) / 2;   // the four pieces of the picker

    struct Shown
    {
        ETCS::RID node = 0;
        char      cells[64] = {};     // rank 8 first; 0 empty, else a FEN letter
        int32_t   picked = -1;        // square index, -1 none
        int32_t   last = -1;          // where the last move landed
        bool      flipped = false;
        bool      back = false;       // looked back at: not the game as it stands
        char      choosing = 0;       // the piece to be chosen is for 'w' or 'b'
        int32_t   flash = -1;         // ms into the two pulses, -1 at rest
        uint64_t  version = 0;
    };

    bool Create(ETCS::RID node)
    {
        if (!node) return false;
        change([&] { m_shown.node = node; });
        this->addTag("active");
        return true;
    }
    // False when that is no ChessGame.
    bool BindGame(ETCS::RID rid)
    {
        if (!isGame(ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), rid))) return false;
        { std::lock_guard<std::mutex> g(m_mu); m_game = rid; m_seen = ChessGame::Look(); m_ply = -1; }
        Refresh();
        return true;
    }
    void BindPanel(ETCS::RID menu) { { std::lock_guard<std::mutex> g(m_tell); m_panel = menu; m_panel_sent.clear(); } tell(); }
    // A label beside the board, placed under the one before it.
    void AddRow(ETCS::RID label)
    {
        {
            std::lock_guard<std::mutex> g(m_tell);
            verb(label, "SetPosition", std::to_string(8 * CELL + 16) + ", " + std::to_string(424 + 24 * m_rows.size()));
            m_rows.push_back(label);
            m_rows_sent.emplace_back();
        }
        tell();
    }

    // What the game has become since this last looked. Asked by whoever shows it,
    // on the crossing that changed it, and before a press is read.
    void Refresh()
    {
        ChessGame::Look now;
        {
            uint64_t  seen;
            ETCS::RID rid;
            { std::lock_guard<std::mutex> g(m_mu); seen = m_seen.version; rid = m_game; }
            ETCS::LifetimeHold held = ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), rid);
            if (!isGame(held)) return;
            ChessGame& game = *static_cast<ChessGame*>(held.get()->getTrueType());
            if (game.Version() == seen) return;
            now = game.See(kSaid);
        }
        change([&] {
            if (now.version <= m_seen.version) return;        // another thread was quicker
            const bool first = !m_seen.version, other = now.root != m_seen.root;
            const bool moved = other || now.first + now.plies.size() != m_seen.first + m_seen.plies.size();
            m_seen = std::move(now);
            if (moved)
            {
                m_ply = -1; m_shown.picked = -1; m_shown.choosing = 0; m_note.clear();
                m_shown.flash = !first && !other ? 0 : -1;
            }
            placeLocked();
        });
        tell();
    }

    // ── what a person does ────────────────────────────────────────────────
    void Pointer(const InputEvent& ev)
    {
        if (ev.action == INPUT_BUTTON_DOWN && ev.key == 0) Press(ev.x, ev.y);
        else if (ev.action == INPUT_MOTION) verb(panel(), "Hover", std::to_string(ev.x) + ", " + std::to_string(ev.y));
    }
    // A press at a point of the window: a square, a piece of the picker, or
    // whatever the panel says is there.
    void Press(int32_t x, int32_t y)
    {
        Refresh();
        if (x < 0 || y < 0) return;
        const int32_t file = x / static_cast<int32_t>(CELL), row = y / static_cast<int32_t>(CELL);
        if (file < 8 && row < 8) { square(x, y, row * 8 + file); return; }
        std::istringstream hit(verb(panel(), "Point", std::to_string(x) + ", " + std::to_string(y)));
        std::string id, part;
        hit >> id >> part;
        Control(id, part);
    }
    // A control by its name: ply prev|next|first|last, live, flip, resign, draw,
    // decline, new. False when there is no such one.
    bool Control(const std::string& id, const std::string& part)
    {
        Refresh();
        if (id == "ply" && part == "prev")  { look(-1); return true; }
        if (id == "ply" && part == "next")  { look(1); return true; }
        if (id == "ply" && part == "first") { Back(0); return true; }
        if ((id == "ply" && part == "last") || id == "live") { Back(-1); return true; }
        if (id == "flip") { change([&] { m_turned = !m_turned; placeLocked(); }); return true; }
        if (id == "resign" || id == "draw" || id == "decline") { act(id); return true; }
        if (id == "new")
        {
            bool at_a_table;
            ETCS::RID game;
            { std::lock_guard<std::mutex> g(m_mu); at_a_table = m_seen.playing; game = m_game; }
            if (at_a_table) act("reset"); else { verb(game, "Practice", ""); Refresh(); }
            return true;
        }
        return false;
    }
    // GLFW's codes.
    void Key(uint16_t code)
    {
        if (code == 263) Control("ply", "prev");
        else if (code == 262) Control("ply", "next");
        else if (code == 268) Control("ply", "first");
        else if (code == 269 || code == 256) Control("live", "");
    }
    // The position after that many plies, -1 the game as it stands. The last one is
    // the game as it stands.
    void Back(int64_t ply)
    {
        Refresh();
        change([&] {
            const int64_t first = static_cast<int64_t>(m_seen.first), last = first + static_cast<int64_t>(m_seen.plies.size()) - 1;
            m_ply = ply < 0 || ply >= last ? -1 : std::max(ply, first);
            m_shown.picked = -1; m_shown.choosing = 0; m_shown.flash = -1;
            m_note.clear();
            placeLocked();
        });
        tell();
    }
    // The frame edge: the last move's two pulses go on by that much.
    void Frame(float ms)
    {
        {
            std::lock_guard<std::mutex> g(m_mu);
            if (m_shown.flash < 0) return;
        }
        change([&] {
            if (m_shown.flash < 0) return;
            m_shown.flash += std::max(1, static_cast<int32_t>(std::lround(ms)));
            if (m_shown.flash >= FLASH_MS) m_shown.flash = -1;
        });
    }

    // "<placement> <live|back> <ply> <last ply> <w|b at the bottom> <picked|-> <last to|-> <choosing|-> <note...>"
    std::string Report()
    {
        Refresh();
        std::lock_guard<std::mutex> g(m_mu);
        std::string rows;
        int empty = 0;
        for (int i = 0; i < 64; ++i)
        {
            if (!m_shown.cells[i]) ++empty;
            else { if (empty) rows += std::to_string(empty); empty = 0; rows += m_shown.cells[i]; }
            if (i % 8 == 7) { if (empty) rows += std::to_string(empty); empty = 0; if (i < 63) rows += '/'; }
        }
        const auto name = [](int32_t i) { return i < 0 ? std::string("-") : std::string(1, static_cast<char>('a' + i % 8)) + static_cast<char>('8' - i / 8); };
        return rows + (m_shown.back ? " back " : " live ") + plyLocked() + " " + std::to_string(lastPlyLocked()) + (m_shown.flipped ? " b " : " w ")
             + name(m_shown.picked) + " " + name(m_shown.last) + " " + (m_shown.choosing ? m_shown.choosing : '-') + (m_note.empty() ? "" : " " + m_note);
    }

    Shown Read() const { std::lock_guard<std::mutex> g(m_mu); return m_shown; }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "ChessProvider:ChessBoard", this }(); }

    // ── what is said ──────────────────────────────────────────────────────
    struct Message { ChessPictureHead head{}; std::vector<uint8_t> bytes; };

    // What `now` needs that `before` did not send. Parts 0..11 are the pieces and 12
    // the last move's edge; the same, GREY on, as they are when looked back at.
    void Say(const Shown& now, const Shown& before, std::vector<Message>& out) const
    {
        out.clear();
        if (!now.node) return;
        const bool first = before.node != now.node;          // a node not told yet
        const uint32_t tone = now.back ? GREY : 0;

        if (first || before.back != now.back)
            for (uint32_t p = 0; p < 12; ++p) image(out, tone + p, toned(piece(p, std::lround(SCALE)), now.back));
        if (now.last >= 0 && (first || before.last < 0 || before.flash != now.flash || before.back != now.back))
            image(out, tone + 12, toned(edge(now.flash, SCALE), now.back));

        std::vector<ChessPictureDraw> draws;
        const auto fill = [&](int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t rgb) {
            uint8_t c[3] = { static_cast<uint8_t>(rgb >> 16), static_cast<uint8_t>(rgb >> 8), static_cast<uint8_t>(rgb) };
            if (now.back) grey(c);
            draws.push_back(rect(x, y, w, h, c[0], c[1], c[2]));
        };
        for (int i = 0; i < 64; ++i)
            fill(cellX(i, now.flipped), cellY(i, now.flipped), CELL, CELL, ((i % 8) + (i / 8)) % 2 ? 0x7a8a6f : 0xe8e2d5);
        // Under the glyph, as an inset shadow lies.
        if (now.last >= 0) draws.push_back(picture(tone + 12, cellX(now.last, now.flipped), cellY(now.last, now.flipped)));
        for (int i = 0; i < 64; ++i)
        {
            const int p = now.cells[i] ? kindOf(now.cells[i]) : -1;
            if (p >= 0) draws.push_back(picture(tone + static_cast<uint32_t>(p), cellX(i, now.flipped), cellY(i, now.flipped)));
        }
        // The outline: 3 px inside the square, over everything.
        if (now.picked >= 0)
        {
            const int32_t x = cellX(now.picked, now.flipped), y = cellY(now.picked, now.flipped);
            const uint32_t t = static_cast<uint32_t>(std::lround(3.0f * SCALE));
            fill(x, y, CELL, t, 0xc9b458);
            fill(x, y + CELL - t, CELL, t, 0xc9b458);
            fill(x, y + t, t, CELL - 2 * t, 0xc9b458);
            fill(x + CELL - t, y + t, t, CELL - 2 * t, 0xc9b458);
        }
        // The picker: the board under a veil, and the four in a box.
        if (now.choosing)
        {
            const int32_t pad = std::lround(16 * SCALE);
            draws.push_back(rect(0, 0, 8 * CELL, 8 * CELL, 0, 0, 0));
            draws.back().rgba[3] = 0x99;
            fill(PICK_X - pad - 2, PICK_Y - pad - 2, 4 * CELL + 2 * pad + 4, CELL + 2 * pad + 4, 0x3b3d31);
            fill(PICK_X - pad, PICK_Y - pad, 4 * CELL + 2 * pad, CELL + 2 * pad, 0x1b1c14);
            for (int i = 0; i < 4; ++i)
            {
                fill(PICK_X + i * static_cast<int32_t>(CELL) + 2, PICK_Y, CELL - 4, CELL, 0xe8e2d5);
                draws.push_back(picture(static_cast<uint32_t>(kindOf(kPicker[i]) + (now.choosing == 'b' ? 6 : 0)),
                                        PICK_X + i * static_cast<int32_t>(CELL), PICK_Y));
            }
        }

        Message& m = message(out, 2, now.node);
        m.head.draws = static_cast<uint32_t>(draws.size());
        m.bytes.resize(draws.size() * sizeof(ChessPictureDraw));
        std::memcpy(m.bytes.data(), draws.data(), m.bytes.size());
        message(out, 4, 0);
    }

private:
    static constexpr uint32_t GREY  = 16;
    static constexpr size_t   kSaid = 24;             // lines of what was said that are asked for
    static constexpr const char* kPicker = "QRBN";

    static bool isGame(const ETCS::LifetimeHold& held)
    { return held && held.get()->getSourceTag() == ETCS::Buffer("ChessGame") && held.get()->getSourceModule() == ETCS::Buffer("ChessProvider"); }

    template <typename F> void change(F f)
    {
        {
            std::lock_guard<std::mutex> g(m_mu);
            f();
            ++m_shown.version;
        }
        ETCS::Cross();      // the feed sleeps on it
    }

    // The answer of a verb of another's, by name; "" when there is nobody.
    static std::string verb(ETCS::RID to, const char* name, const std::string& args)
    {
        ETCS::Entity* e = to ? ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), to) : nullptr;
        if (!e) return "";
        ETCS::Buffer action((e->getSourceTag().toString() + "." + name).c_str()), io(args.c_str());
        e->call(action, io);
        return io.toString();
    }
    ETCS::RID panel() { std::lock_guard<std::mutex> g(m_tell); return m_panel; }

    void act(const std::string& words)
    {
        ETCS::RID game;
        { std::lock_guard<std::mutex> g(m_mu); game = m_game; }
        std::string said = verb(game, "Act", words);
        Refresh();
        if (said == "ok" || said == "sent") said.clear();
        for (char& c : said) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        change([&] { m_note = said; });
        tell();
    }
    void look(int by)
    {
        int64_t at;
        {
            std::lock_guard<std::mutex> g(m_mu);
            const int64_t last = lastPlyLocked();
            at = (m_ply < 0 ? last : m_ply) + by;
            if (at < 0) at = 0;
        }
        Back(at);
    }

    // A press on the board, `at` counted as it is drawn.
    void square(int32_t x, int32_t y, int at)
    {
        std::string words;
        bool live = false;
        change([&] {
            m_note.clear();
            if (m_shown.choosing)
            {
                const int32_t i = x >= PICK_X && y >= PICK_Y && y < PICK_Y + static_cast<int32_t>(CELL) ? (x - PICK_X) / static_cast<int32_t>(CELL) : 4;
                if (i < 4) words = "move " + m_choosing_for + static_cast<char>(kPicker[i] - 'A' + 'a');
                m_shown.choosing = 0; m_shown.picked = -1;
                return;
            }
            if (m_ply >= 0) { live = true; return; }
            const int sq = m_shown.flipped ? 63 - at : at;
            const char p = m_shown.cells[sq];
            const bool white = p >= 'A' && p <= 'Z', own = p && white == m_seen.whites_turn;
            if (m_shown.picked < 0 && !own) return;
            // Not this runtime's to move: said now, as the game would.
            const std::string side = m_seen.whites_turn ? "white" : "black";
            const bool open = (m_seen.whites_turn ? m_seen.white : m_seen.black).empty();
            if (m_seen.over)                                                 { m_note = "game over"; return; }
            if (m_seen.role != side && !(m_seen.role == "viewer" && open)) { m_note = m_seen.role == "viewer" ? "you are watching" : "not your turn"; return; }
            if (own) { m_shown.picked = m_shown.picked == sq ? -1 : sq; return; }
            const auto name = [](int i) { return std::string(1, static_cast<char>('a' + i % 8)) + static_cast<char>('8' - i / 8); };
            const char mover = m_shown.cells[m_shown.picked];
            const std::string mv = name(m_shown.picked) + name(sq);
            if ((mover == 'P' && sq / 8 == 0) || (mover == 'p' && sq / 8 == 7))
            {
                // Chosen for a move that can be made with any of the four.
                ChessPosition to;
                to.fen = fenLocked();
                if (to.Move(mv + "q").empty()) { m_choosing_for = mv; m_shown.choosing = mover == 'P' ? 'w' : 'b'; return; }
            }
            words = "move " + mv;
            m_shown.picked = -1;
        });
        if (live) { Back(-1); return; }
        if (!words.empty()) act(words); else tell();
    }

    int64_t lastPlyLocked() const { return static_cast<int64_t>(m_seen.first + m_seen.plies.size()) - 1; }
    std::string plyLocked() const { return std::to_string(m_ply < 0 ? lastPlyLocked() : m_ply); }
    std::string fenLocked() const { const std::string& l = m_seen.plies.back(); return l.substr(l.find(' ') + 1); }

    // The squares from the ply shown, and which way up.
    void placeLocked()
    {
        if (m_seen.plies.empty()) return;
        const int64_t first = static_cast<int64_t>(m_seen.first);
        if (m_ply >= 0) m_ply = std::clamp(m_ply, first, lastPlyLocked());
        const std::string& line = m_ply < 0 ? m_seen.plies.back() : m_seen.plies[static_cast<size_t>(m_ply - first)];
        const size_t sp = line.find(' ');
        ChessPosition at;
        at.fen = line.substr(sp + 1);
        const std::vector<char> cells = at.cells();
        std::memcpy(m_shown.cells, cells.data(), sizeof m_shown.cells);
        m_shown.last = ChessPosition::square(line.substr(0, sp), 2);
        m_shown.back = m_ply >= 0;
        // Black sees it from black's side, and so does whoever is about to be black.
        const bool black = m_seen.role == "black" || (m_seen.role == "viewer" && !m_seen.white.empty() && m_seen.black.empty());
        m_shown.flipped = (black && m_seen.white != m_seen.black) != m_turned;
    }

    // The controls and the lines beside the board, as far as they changed. Under
    // a lock of their own: what is told comes in the order it was made.
    void tell()
    {
        std::lock_guard<std::mutex> one(m_tell);
        std::vector<std::string> lines, said;
        {
            std::lock_guard<std::mutex> g(m_mu);
            if (!m_seen.version) return;
            const ChessGame::Look& s = m_seen;
            const std::string turn = s.whites_turn ? "white" : "black", other = s.whites_turn ? "black" : "white";
            const bool seated = s.role != "viewer", alone = s.white == s.black && !s.white.empty();
            lines.push_back("title|ACE chess");
            lines.push_back("sub|" + (!m_note.empty() ? m_note
                : m_ply >= 0                ? "looking back"
                : s.state == "checkmate"    ? other + " wins by checkmate"
                : s.state == "stalemate"    ? std::string("stalemate, drawn")
                : s.state == "draw"         ? std::string("drawn by agreement")
                : s.over                    ? s.state.substr(7) + " resigned"
                : turn + " to move" + (s.state == "check" ? ", check" : "")));
            lines.push_back("choice|ply|move|" + plyLocked() + " / " + std::to_string(lastPlyLocked()) + "|" + (s.plies.size() > 1 ? "1" : "0"));
            if (m_ply >= 0) lines.push_back("button|live|back to the game|1|1");
            if (seated && !s.over)
            {
                lines.push_back(s.offer == "theirs" ? "button|draw|accept the draw|1|1" : s.offer == "mine" ? "button|draw|draw offered|0|0" : "button|draw|offer a draw|1|0");
                if (s.offer == "theirs") lines.push_back("button|decline|decline|1|0");
                lines.push_back("button|resign|resign|1|0");
            }
            if (s.over || seated || !s.playing) lines.push_back(std::string("button|new|new game|1|") + (s.over || !s.playing ? "1" : "0"));
            lines.push_back("button|flip|turn the board|1|0");
            if (!alone) lines.push_back("hint|" + (s.white.empty() ? std::string("open") : s.white) + " v " + (s.black.empty() ? std::string("open") : s.black));
            // Long lines go on in the next row; the last rows are what is shown.
            for (std::string l : s.chat)
            {
                while (l.size() > kRow)
                {
                    const size_t sp = l.rfind(' ', kRow), cut = sp == std::string::npos || sp < kRow / 2 ? kRow : sp;
                    said.push_back(l.substr(0, cut));
                    l = "  " + l.substr(cut == sp ? cut + 1 : cut);
                }
                said.push_back(l);
            }
        }
        if (m_panel)
        {
            for (size_t i = 0; i < lines.size(); ++i)
                if (i >= m_panel_sent.size() || m_panel_sent[i] != lines[i]) verb(m_panel, "SetLine", std::to_string(i) + " " + lines[i]);
            if (lines.size() != m_panel_sent.size()) verb(m_panel, "SetLines", std::to_string(lines.size()));
            m_panel_sent = std::move(lines);
        }
        const size_t skip = said.size() > m_rows.size() ? said.size() - m_rows.size() : 0;
        for (size_t i = 0; i < m_rows.size(); ++i)
        {
            const std::string text = skip + i < said.size() ? said[skip + i] : "";
            if (text == m_rows_sent[i]) continue;
            verb(m_rows[i], "SetText", text);
            m_rows_sent[i] = text;
        }
    }

    // What the classic style's filter makes of a colour:
    // grayscale(1) brightness(.62) contrast(.9).
    static void grey(uint8_t* c)
    {
        const float l = (0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]) * 0.62f;
        c[0] = c[1] = c[2] = static_cast<uint8_t>((l - 127.5f) * 0.9f + 127.5f + 0.5f);
    }
    static std::vector<uint8_t> toned(std::vector<uint8_t> rgba, bool back)
    {
        if (back) for (size_t i = 0; i < rgba.size(); i += 4) grey(&rgba[i]);
        return rgba;
    }

    // 0..11: K Q R B N P white, then black.
    static int kindOf(char c)
    {
        static const char kinds[] = "KQRBNPkqrbnp";
        const char* at = c ? std::strchr(kinds, c) : nullptr;
        return at ? static_cast<int>(at - kinds) : -1;
    }
    static int32_t cellX(int i, bool flipped) { return ((flipped ? 63 - i : i) % 8) * CELL; }
    static int32_t cellY(int i, bool flipped) { return ((flipped ? 63 - i : i) / 8) * CELL; }

    static ChessPictureDraw rect(int32_t x, int32_t y, uint32_t w, uint32_t h, uint8_t r, uint8_t g, uint8_t b)
    {
        ChessPictureDraw d{};
        d.kind = 2; d.rgba[0] = r; d.rgba[1] = g; d.rgba[2] = b; d.rgba[3] = 255;
        d.x = x; d.y = y; d.w = w; d.h = h;
        return d;
    }
    ChessPictureDraw picture(uint32_t part, int32_t x, int32_t y) const
    {
        ChessPictureDraw d{};
        d.kind = 3; d.image = getRID(); d.part = part;
        d.x = x; d.y = y; d.zoom = 1.0f; d.opacity = 1.0f;
        return d;
    }

    static Message& message(std::vector<Message>& out, uint32_t kind, uint64_t id)
    {
        out.emplace_back();
        ChessPictureHead& h = out.back().head;
        h.magic = 0x31434950u;          // "PIC1"
        h.kind  = kind;
        h.id    = id;
        return out.back();
    }
    void image(std::vector<Message>& out, uint32_t part, std::vector<uint8_t>&& rgba) const
    {
        Message& m = message(out, 1, getRID());
        m.head.part = part;
        m.head.channels = 4;
        m.head.w = m.head.h = m.head.rw = m.head.rh = CELL;
        m.bytes = std::move(rgba);
    }

    // One piece as the page styles it: the glyph in its ink, over the same
    // glyph `drop` pixels lower in the faint light of text-shadow.
    static std::vector<uint8_t> piece(uint32_t which, int drop)
    {
        std::vector<uint8_t> cover;
        cover.reserve(CELL * CELL);
        const uint8_t* run = CHESS_PIECE_RUNS[which];
        for (uint32_t i = 0; i + 1 < CHESS_PIECE_BYTES[which]; i += 2)
            cover.insert(cover.end(), run[i], run[i + 1]);
        cover.resize(CELL * CELL, 0);

        const bool black = which >= 6;
        const uint8_t ink[3]    = { static_cast<uint8_t>(black ? 0x16 : 0x1c), static_cast<uint8_t>(black ? 0x16 : 0x1c),
                                    static_cast<uint8_t>(black ? 0x0f : 0x1a) };
        const uint8_t shade     = black ? 0x88 : 0xff;
        const uint32_t strength = black ? 0x66 : 0x66;       // #8886, #fff6
        std::vector<uint8_t> out(CELL * CELL * 4, 0);
        for (uint32_t y = 0; y < CELL; ++y)
            for (uint32_t x = 0; x < CELL; ++x)
            {
                const uint32_t top = cover[y * CELL + x];
                const uint32_t under = (y >= static_cast<uint32_t>(drop))
                    ? (cover[(y - drop) * CELL + x] * strength + 127) / 255 : 0;
                const uint32_t a = top + (under * (255 - top) + 127) / 255;
                if (!a) continue;
                uint8_t* d = &out[(y * CELL + x) * 4];
                for (int c = 0; c < 3; ++c)
                    d[c] = static_cast<uint8_t>((ink[c] * top + shade * (a - top) + a / 2) / a);
                d[3] = static_cast<uint8_t>(a);
            }
        return out;
    }

    // ── the last move's edge: `inset 0 0 blur spread colour` ──────────────
    struct Edge { float blur, spread, r, g, b, a; };

    // The page's keyframes: at rest at both ends, two brighter swells between,
    // each step eased in and out as a CSS animation eases it.
    static Edge edgeAt(int32_t ms)
    {
        static constexpr Edge rest{ 10, 2, 0x70, 0x50, 0x00, 0x80 };
        static constexpr Edge high{ 22, 7, 0xd9, 0xb4, 0x5c, 0xf0 };
        static constexpr Edge dip { 10, 2, 0x70, 0x50, 0x00, 0x60 };
        if (ms < 0) return rest;
        static constexpr float at[5] = { 0.0f, 0.18f, 0.40f, 0.62f, 1.0f };
        const Edge key[5] = { rest, high, dip, high, rest };
        const float t = static_cast<float>(ms) / FLASH_MS;
        int i = 0;
        while (i < 3 && t >= at[i + 1]) ++i;
        const float u = ease((t - at[i]) / (at[i + 1] - at[i]));
        const Edge& p = key[i];
        const Edge& q = key[i + 1];
        const auto mix = [u](float a, float b) { return a + (b - a) * u; };
        Edge e;
        e.blur = mix(p.blur, q.blur); e.spread = mix(p.spread, q.spread); e.a = mix(p.a, q.a);
        // Colours cross weighted by their alpha, as CSS mixes them.
        e.r = e.a > 0 ? mix(p.r * p.a, q.r * q.a) / e.a : 0;
        e.g = e.a > 0 ? mix(p.g * p.a, q.g * q.a) / e.a : 0;
        e.b = e.a > 0 ? mix(p.b * p.a, q.b * q.a) / e.a : 0;
        return e;
    }
    // cubic-bezier(0.42, 0, 0.58, 1)
    static float ease(float x)
    {
        float lo = 0.0f, hi = 1.0f;
        for (int i = 0; i < 20; ++i)
        {
            const float s = 0.5f * (lo + hi), r = 1.0f - s;
            const float bx = 3 * r * r * s * 0.42f + 3 * r * s * s * 0.58f + s * s * s;
            (bx < x ? lo : hi) = s;
        }
        const float s = 0.5f * (lo + hi);
        return 3 * (1.0f - s) * s * s + s * s * s;
    }
    static std::vector<uint8_t> edge(int32_t ms, float k)
    {
        const Edge e = edgeAt(ms);
        const float spread = e.spread * k, sigma = std::max(0.5f, e.blur * k * 0.5f);
        // The share of a blurred hole that reaches `x` along one side.
        const auto through = [&](float x) {
            const float s = sigma * 1.41421356f;
            return 0.5f * (std::erf((x - spread) / s) - std::erf((x - (CELL - spread)) / s));
        };
        float along[CELL];
        for (uint32_t i = 0; i < CELL; ++i) along[i] = through(i + 0.5f);
        std::vector<uint8_t> out(CELL * CELL * 4, 0);
        for (uint32_t y = 0; y < CELL; ++y)
            for (uint32_t x = 0; x < CELL; ++x)
            {
                uint8_t* d = &out[(y * CELL + x) * 4];
                d[0] = static_cast<uint8_t>(e.r + 0.5f);
                d[1] = static_cast<uint8_t>(e.g + 0.5f);
                d[2] = static_cast<uint8_t>(e.b + 0.5f);
                d[3] = static_cast<uint8_t>(e.a * std::clamp(1.0f - along[x] * along[y], 0.0f, 1.0f) + 0.5f);
            }
        return out;
    }

    static constexpr size_t kRow = 30;     // letters across a row beside the board

    mutable std::mutex m_mu;
    Shown              m_shown;
    ETCS::RID          m_game = 0;
    ChessGame::Look    m_seen;             // the game as this last saw it
    int64_t            m_ply = -1;         // the ply looked back at, -1 the game as it stands
    bool               m_turned = false;   // the other way up than it would be
    std::string        m_choosing_for;     // the move a piece is being chosen for
    std::string        m_note;             // why the last press came to nothing

    std::mutex               m_tell;       // taken before m_mu
    ETCS::RID                m_panel = 0;
    std::vector<ETCS::RID>   m_rows;
    std::vector<std::string> m_panel_sent, m_rows_sent;
};

#endif // CHESSPROVIDER_CHESSBOARD_H__
