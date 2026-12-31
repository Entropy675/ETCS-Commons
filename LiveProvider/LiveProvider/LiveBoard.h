#ifndef LIVEPROVIDER_LIVEBOARD_H__
#define LIVEPROVIDER_LIVEBOARD_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"
#include "LiveSeam.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <vector>

/*
 * ── LiveBoard: a board of life, kept by one runtime and followed by others ──
 *
 * ONE TYPE, TWO BUILDS. A server holds one, compiled for its machine, and every
 * tab on the front page holds one, the same source compiled to WebAssembly. A
 * tab can as well keep a board of its own, and other tabs follow that. Only
 * inputs cross: each side works the generations out for itself, and the two say
 * what they came to as a number.
 *
 * AN INPUT IS A PRESS OR A TICK. A press puts a shape down with a tool. A tick
 * is one generation, and whoever keeps the board says when: the server on a
 * slow beat its script asks the kernel for, a tab's own board on its frames.
 * The keeper takes inputs one at a time, and that order is the order.
 *
 * A CELL IS ITS AGE: 0 dead, else how many generations it has lived, up to
 * kOld. The age colours it, goes with the board to whoever joins, and is in the
 * hash, so two sides that agree also show the same colours.
 *
 * A LIVELY BOARD, the server's, is also stirred: every kStir'th tick drops a
 * glider where the count alone says, and a shape pressed on it runs kBurst
 * generations at once, so it answers while the beat is slow. A drawn or erased
 * cell is only put there, so a drag leaves its stroke. Both sides work both out
 * from the input, so neither crosses.
 *
 *   keeper.Inputs() -> tab.Follow()    the board as it is, then each input
 *   tab.Emit()      -> keeper.Take()   a tab's presses, for as long as it is here
 *
 * The words, one to a slot:
 *   keeper: w <build>  |  z <cols> <rows> <count> <lively>  |  s <cell> <ages, one letter each>  |  e
 *           |  p <count> <x> <y> <tool> <seat>  |  t <count>  |  h <count> <hash> <here>  |  full
 *   tab:    seat <name>  |  p <x> <y> <tool>
 *
 * WHAT IS KEPT is the board and the last kLog inputs, so a server that runs for
 * a month is the size it was when it started. A tab that fell further behind
 * than that is sent the board again.
 *
 * WHAT IS DRAWN is this runtime's alone and enters no hash, save the ages it is
 * drawn from. The cells go as
 * pixels on a stream (ProducePixels), only the rows that changed. The words and
 * the two boxes with their wires are RenderProvider's verbs on the frame edge.
 */
class LiveBoard : public LifecycleBase<LiveBoard>
{
public:
    WIRE_TYPE_IDENTITY(LiveBoard);

    static constexpr int      kCols = 160, kRows = 88;          // unless Create says
    static constexpr int      kMaxCols = 800, kMaxRows = 450;
    static constexpr int      kBurst = 6;            // generations a press is worth on a lively board
    static constexpr uint64_t kStir = 16;            // ticks between the gliders a lively board drops
    static constexpr size_t   kLog = 512;            // inputs kept for a tab that is behind: a drag is many
    static constexpr int      kOld = 63;             // the oldest a cell counts to: one letter on the wire
    static constexpr int      kChunk = 200;          // cells of a board to one word
    static constexpr size_t   kOnWay = 256;          // presses a tab has out at once
#if defined(__EMSCRIPTEN__)
    static constexpr int      kGuests = 8;           // tabs at once on a tab's own board
#else
    static constexpr int      kGuests = 32;          // tabs at once: each holds a worker (LiveProvider.h)
#endif

    enum Tool { Draw, Glider, Ship, Gun, Seed, Soup, Erase, Wipe, Scatter, kTools };
    static const char* toolName(int t)
    {
        static constexpr const char* names[kTools] = { "draw", "glider", "spaceship", "gun", "seed", "soup", "erase", "wipe", "scatter" };
        return t >= 0 && t < kTools ? names[t] : "?";
    }
    static int toolOf(const std::string& s)
    {
        for (int t = 0; t < kTools; ++t) if (s == toolName(t)) return t;
        return -1;
    }

    using Lock  = std::lock_guard<std::mutex>;
    using Board = std::vector<uint8_t>;

    // Create <cols> <rows> -- 0 leaves the usual size. Columns go up to a multiple of four.
    bool Create(int cols, int rows)
    {
        {
            Lock g(m_mu);
            if (m_role != Idle) return false;
            sizeLocked(cols > 0 ? cols : kCols, rows > 0 ? rows : kRows);
        }
        Establish();
        return true;
    }

    // ── the keeper ────────────────────────────────────────────────────────

    // This one is a board others follow. `lively`: it is stirred, its presses run
    // a few generations, and no press may wipe it.
    bool Open(bool lively)
    {
        Lock g(m_mu);
        if (m_role != Idle) return false;
        if (m_cells.empty()) sizeLocked(kCols, kRows);
        m_role = Host;
        m_lively = lively;
        stamp(m_cells, m_w, m_h, 0, 0, Scatter, 0);
        for (int i = 0; i < 2 * kBurst; ++i) step(m_cells, m_next, m_w, m_h);
        m_dirty = true;
        return true;
    }
    // A press taken here. `seat` is whose, "-" for this runtime's own.
    bool Apply(int x, int y, int tool, const std::string& seat)
    {
        {
            Lock g(m_mu);
            if (m_role != Host || !inside(x, y) || tool < 0 || tool >= kTools) return false;
            if (m_lively && (tool == Wipe || tool == Scatter)) return false;
            take(x, y, tool, nullptr);
            keepLocked("p " + std::to_string(m_count) + " " + std::to_string(x) + " " + std::to_string(y) + " "
                       + std::to_string(tool) + " " + seat);
        }
        ETCS::Cross();
        return true;
    }
    // One generation, if this runtime keeps the board.
    bool Step()
    {
        {
            Lock g(m_mu);
            if (m_role != Host) return false;
            tickLocked();
        }
        ETCS::Cross();
        return true;
    }
    // A generation every `ms` of this runtime's frames, 0 none. For a board that draws.
    bool Pace(int ms)
    {
        Lock g(m_mu);
        if (m_role != Host || ms < 0) return false;
        m_pace = ms == 0 ? 0 : std::max(ms, 30);
        m_tick_owed = 0.0;
        m_stale = true;
        return true;
    }
    // Whether anybody follows: a server's beat is let pass when nobody does.
    bool Watched() { Lock g(m_mu); return m_watching > 0; }

    struct Told { uint64_t count = 0, here_at = 0; bool first = true; };

    // What the keeper has to say since `told`.
    void Say(Told& told, std::vector<std::string>& out)
    {
        Lock g(m_mu);
        const bool behind = m_count > told.count && (m_log.empty() || countOf(m_log.front()) > told.count + 1);
        if (told.first) out.push_back(std::string("w ") + Build());
        if (told.first || behind)
        {
            out.push_back("z " + std::to_string(m_w) + " " + std::to_string(m_h) + " " + std::to_string(m_count)
                          + " " + (m_lively ? "1" : "0"));
            // A stretch with nothing alive in it says nothing: it arrives dead.
            for (size_t at = 0; at < m_cells.size(); at += kChunk)
            {
                const std::string ages = agesFrom(m_cells, at);
                if (!ages.empty()) out.push_back("s " + std::to_string(at) + " " + ages);
            }
            out.push_back("e");
            told.count = m_count;
        }
        else
            for (const std::string& one : m_log)
                if (countOf(one) > told.count) { out.push_back(one); told.count = countOf(one); }
        if (!out.empty() || told.here_at != m_here_at)
        {
            out.push_back("h " + std::to_string(m_count) + " " + hashLocked() + " " + std::to_string(m_here));
            told.here_at = m_here_at;
        }
        told.first = false;
    }
    // One place for one more watching, and its giving back.
    bool Watch()
    {
        Lock g(m_mu);
        if (m_role != Host || m_watching >= kGuests) return false;
        ++m_watching;
        return true;
    }
    void Unwatch() { Lock g(m_mu); --m_watching; }
    // A tab that says presses is here, from its first word until its stream ends.
    bool Sit(const std::string& first, std::string& seat)
    {
        if (first.compare(0, 5, "seat ") != 0) return false;
        seat = first.substr(5);
        if (seat.empty() || seat.size() > 24 || seat.find_first_not_of("0123456789abcdef") != std::string::npos) return false;
        {
            Lock g(m_mu);
            if (m_role != Host || m_here >= kGuests) return false;
            ++m_here; ++m_here_at;
            m_stale = true;
        }
        ETCS::Cross();
        return true;
    }
    void Rise() { { Lock g(m_mu); --m_here; ++m_here_at; m_stale = true; } ETCS::Cross(); }
    void Heard(const std::string& seat, const std::string& word)
    {
        int x = 0, y = 0, tool = 0;
        if (std::sscanf(word.c_str(), "p %d %d %d", &x, &y, &tool) == 3) Apply(x, y, tool, seat);
    }

    // ── a tab ─────────────────────────────────────────────────────────────

    // From here on this one is a tab's copy, and has things to say.
    bool Guest()
    {
        {
            Lock g(m_mu);
            if (m_role == Host) return false;
            if (m_role == Tab) return true;
            guestLocked();
        }
        ETCS::Cross();
        return true;
    }
    // A tab's own board is given up for another's: what a shared link does (session.js).
    bool Join()
    {
        {
            Lock g(m_mu);
            m_pace = 0;
            guestLocked();
        }
        ETCS::Cross();
        return true;
    }
    // A press by this runtime: taken by a keeper, sent by a tab.
    bool Press(int x, int y, int tool)
    {
        bool here = false;
        {
            Lock g(m_mu);
            if (m_role == Idle || !inside(x, y) || tool < 0 || tool >= kTools) return false;
            here = m_role == Host;
            if (!here)
            {
                // Never more on the way than a keeper would answer in a moment.
                if (!m_linked || m_sent.size() >= kOnWay) return false;
                m_outbox.push_back("p " + std::to_string(x) + " " + std::to_string(y) + " " + std::to_string(tool));
                m_sent.push_back(Clock::now());
                if (m_pulses.size() < 24) m_pulses.push_back(Pulse{ true, 0.0f, true });
            }
        }
        if (here) return Apply(x, y, tool, "-");
        ETCS::Cross();
        return true;
    }
    // The next word for the keeper, or none yet.
    bool NextWord(std::string& out)
    {
        Lock g(m_mu);
        out.clear();
        if (m_role != Tab) return false;
        if (!m_outbox.empty()) { out = std::move(m_outbox.front()); m_outbox.pop_front(); }
        return true;
    }
    void Hear(const std::string& word)
    {
        Lock g(m_mu);
        if (m_role != Tab || word.empty()) return;
        std::istringstream in(word.size() > 2 ? word.substr(2) : std::string());
        switch (word[0])
        {
        case 'w': m_server = word.size() > 2 ? word.substr(2) : std::string(); break;
        case 'z':
        {
            int w = 0, h = 0, lively = 0; uint64_t count = 0;
            in >> w >> h >> count >> lively;
            if (w <= 0 || h <= 0 || w > kMaxCols || h > kMaxRows || w % 4) return;
            m_staging.assign(static_cast<size_t>(w) * h, 0);
            m_staging_w = w; m_staging_h = h; m_staging_count = count; m_staging_lively = lively != 0;
            break;
        }
        case 's':
        {
            long long at = -1; std::string ages;
            in >> at >> ages;
            if (!m_staging.empty()) fromAges(ages, m_staging, at);
            break;
        }
        case 'e':
        {
            if (m_staging.empty()) return;
            if (m_staging_w != m_w || m_staging_h != m_h) sizeLocked(m_staging_w, m_staging_h);
            m_cells.swap(m_staging);
            m_staging.clear();
            m_count = m_staging_count;
            m_lively = m_staging_lively;
            m_frames.clear();
            m_linked = true;
            m_match = 0;
            m_dirty = true;
            break;
        }
        case 'p':
        {
            uint64_t count = 0; int x = 0, y = 0, tool = 0; std::string seat;
            in >> count >> x >> y >> tool >> seat;
            if (!m_linked || count != m_count + 1 || !inside(x, y) || tool < 0 || tool >= kTools) return;
            take(x, y, tool, &m_frames);
            trimFramesLocked();
            const bool mine = seat == m_seat;
            if (mine && !m_sent.empty())
            {
                m_round_ms = std::chrono::duration<double, std::milli>(Clock::now() - m_sent.front()).count();
                m_sent.pop_front();
            }
            if (m_pulses.size() < 24) m_pulses.push_back(Pulse{ false, 0.0f, mine });
            break;
        }
        case 't':
        {
            uint64_t count = 0;
            in >> count;
            if (!m_linked || count != m_count + 1) return;
            ++m_count;
            advance(m_cells);
            m_frames.push_back(m_cells);
            trimFramesLocked();
            if (m_pulses.size() < 24) m_pulses.push_back(Pulse{ false, 0.0f, false });
            break;
        }
        case 'h':
        {
            uint64_t count = 0; std::string hash; int here = 0;
            in >> count >> hash >> here;
            m_here = here;
            if (count == m_count && m_linked)
            {
                m_theirs = hash;
                m_ours = hashLocked();
                m_match = m_ours == m_theirs ? 1 : -1;
                if (m_match < 0) ETCS_LOG("LiveBoard", "at " << count << " this tab has " << m_ours << " and the keeper " << m_theirs << ".");
            }
            break;
        }
        default: return;
        }
        m_stale = true;
    }
    void Full() { Lock g(m_mu); m_full = true; m_stale = true; }
    void Unlinked() { Lock g(m_mu); m_linked = false; m_stale = true; }

    // ── what is drawn ─────────────────────────────────────────────────────

    // Grid <node> <left> <top> <px> -- the node the cells' pixels go to, where it
    // lies on the canvas (for the pointer), and how many pixels a cell is.
    void Grid(ETCS::RID node, int left, int top, int px)
    {
        Lock g(m_mu);
        m_grid = node; m_left = left; m_top = top; m_px = std::max(1, px);
        m_dirty = true; ++m_version;
    }
    // The wide picture's boxes and wires, drawn into `sheet` (the front page).
    void Bind(ETCS::RID sheet) { Lock g(m_mu); m_sheet = sheet; m_fresh = true; m_stale = true; }
    void BindCount(ETCS::RID label)  { Lock g(m_mu); m_count_label = label; m_stale = true; }
    void BindMatch(ETCS::RID label)  { Lock g(m_mu); m_match_label = label; m_stale = true; }
    void BindServer(ETCS::RID label) { Lock g(m_mu); m_server_label = label; m_stale = true; }
    // What a press on the canvas puts down from now on.
    bool UseTool(const std::string& name)
    {
        const int t = toolOf(name);
        if (t < 0) return false;
        Lock g(m_mu);
        m_tool = t; m_stale = true;
        return true;
    }
    // The tool in hand, put down at a cell; or at the middle, for a whole-board one.
    bool Put(int tool)
    {
        int x, y;
        { Lock g(m_mu); x = m_w / 2; y = m_h / 2; }
        return Press(x, y, tool);
    }
    bool PressHere(int x, int y) { int t; { Lock g(m_mu); t = m_tool; } return Press(x, y, t); }

    // A press, a drag and its end on the canvas, in its pixels.
    void Pointer(const InputEvent& ev)
    {
        const bool down = ev.action == INPUT_BUTTON_DOWN && ev.key == 0;
        int x, y, tool, fx, fy;
        {
            Lock g(m_mu);
            if (ev.action == INPUT_BUTTON_UP && ev.key == 0) m_down = false;
            if (!down && !(ev.action == INPUT_MOTION && m_down)) return;
            tool = m_tool;
            x = ev.x < m_left ? -1 : (ev.x - m_left) / m_px;
            y = ev.y < m_top  ? -1 : (ev.y - m_top) / m_px;
            // Off the grid, a stroke is broken: it starts again where it comes back.
            if (!inside(x, y)) { if (down) m_down = false; m_last_x = m_last_y = -1; return; }
            // Only the two brushes go on under a moving pointer, and once a cell.
            if (down) m_down = true;
            else if ((tool != Draw && tool != Erase) || (x == m_last_x && y == m_last_y)) return;
            fx = down || m_last_x < 0 ? x : m_last_x;
            fy = down || m_last_y < 0 ? y : m_last_y;
            m_last_x = x; m_last_y = y;
        }
        // The pointer is told where it is now and then: the cells between are
        // pressed too. The eraser is wide, so it needs only every fourth.
        const int far = std::max(std::abs(x - fx), std::abs(y - fy));
        if (far == 0) { Press(x, y, tool); return; }
        const int stride = tool == Erase ? 4 : 1;
        for (int i = stride; i < far + stride; i += stride)
        {
            const int k = std::min(i, far);
            Press(fx + (x - fx) * k / far, fy + (y - fy) * k / far, tool);
        }
    }

    // Before each frame, on the thread that draws: what moved, by `ms`.
    void Frame(double ms)
    {
        std::vector<Op> ops;
        ETCS::RID sheet = 0;
        bool cross = false;
        {
            Lock g(m_mu);
            sheet = m_sheet;
            if (!sheet && !m_grid) return;
            // A tab's own board keeps its own time, by the frames it is shown.
            if (m_role == Host && m_pace > 0)
            {
                m_tick_owed += ms;
                if (m_tick_owed >= m_pace)
                {
                    tickLocked();
                    m_tick_owed = std::min(m_tick_owed - m_pace, static_cast<double>(m_pace));
                    cross = true;
                }
            }
            cross = showLocked(ms) || cross;
            if (sheet)
            {
                if (m_fresh) { paintStillLocked(ops); m_fresh = false; }
                movePulsesLocked(ms, ops);
            }
            if (m_stale) { sayTextLocked(ops); m_stale = false; }
        }
        for (const Op& op : ops) verb(op.to ? op.to : sheet, op.name, op.args);
        if (cross) ETCS::Cross();
    }

    // What has changed on the grid since `sent`: each run of rows as one rectangle
    // of pixels. False when there is nothing new to say.
    struct Sent { uint64_t version = 0; Board rows; };
    struct Patch { LivePixelHead head; std::vector<uint8_t> rgba; };
    bool Picture(Sent& sent, std::vector<Patch>& out)
    {
        Lock g(m_mu);
        out.clear();
        if (!m_grid || m_version == sent.version || m_look.size() != m_cells.size()) return false;
        sent.version = m_version;
        const bool all = sent.rows.size() != m_look.size();
        if (all) sent.rows.assign(m_look.size(), 0xff);
        const auto changed = [&](int y) { return std::memcmp(&sent.rows[static_cast<size_t>(y) * m_w], &m_look[static_cast<size_t>(y) * m_w], m_w) != 0; };
        for (int y = 0; y < m_h; )
        {
            if (!changed(y)) { ++y; continue; }
            int end = y + 1;
            while (end < m_h && changed(end)) ++end;
            out.push_back(patchLocked(y, end - y));
            y = end;
        }
        std::memcpy(sent.rows.data(), m_look.data(), m_look.size());
        return !out.empty();
    }

    // ── asked ─────────────────────────────────────────────────────────────

    std::string Hash() { Lock g(m_mu); return std::to_string(m_count) + " " + hashLocked(); }
    int Here()         { Lock g(m_mu); return m_here; }

    static const char* Build()
    {
#if defined(__EMSCRIPTEN__)
        return "WebAssembly";
#elif defined(__aarch64__)
        return "native arm64";
#elif defined(_WIN32)
        return "native Windows";
#elif defined(__x86_64__)
        return "native x86-64";
#else
        return "native";
#endif
    }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "LiveProvider:LiveBoard", this }(); }
    void ReleaseConcrete() {}

private:
    using Clock = std::chrono::steady_clock;
    enum Role { Idle, Host, Tab };
    struct Pulse { bool out; float t; bool mine; };
    struct Op { ETCS::RID to; const char* name; std::string args; };

    bool inside(int x, int y) const { return x >= 0 && y >= 0 && x < m_w && y < m_h; }

    void sizeLocked(int cols, int rows)
    {
        m_w = std::min((std::max(cols, 16) + 3) / 4 * 4, kMaxCols);
        m_h = std::min(std::max(rows, 16), kMaxRows);
        m_cells.assign(static_cast<size_t>(m_w) * m_h, 0);
        m_next = m_cells;
        m_shown = m_cells;
        m_look = m_cells;
        m_frames.clear();
        m_dirty = true; m_fresh = true; ++m_version;
    }
    void guestLocked()
    {
        m_role = Tab;
        m_linked = false; m_full = false; m_match = 0; m_here = 0;
        m_sent.clear(); m_outbox.clear(); m_frames.clear(); m_staging.clear();
        std::random_device rd;
        char n[17];
        std::snprintf(n, sizeof n, "%08x%08x", rd(), rd());
        m_seat = n;
        m_outbox.push_back("seat " + m_seat);
        m_stale = true;
    }

    // ── the rule and the tools, the same in every build ───────────────────

    static void step(Board& b, Board& next, int w, int h)
    {
        next.resize(b.size());
        for (int y = 0; y < h; ++y)
        {
            const uint8_t* up  = &b[static_cast<size_t>((y + h - 1) % h) * w];
            const uint8_t* mid = &b[static_cast<size_t>(y) * w];
            const uint8_t* dn  = &b[static_cast<size_t>((y + 1) % h) * w];
            uint8_t* out = &next[static_cast<size_t>(y) * w];
            for (int x = 0; x < w; ++x)
            {
                const int l = x ? x - 1 : w - 1, r = x + 1 < w ? x + 1 : 0;
                const int n = !!up[l] + !!up[x] + !!up[r] + !!mid[l] + !!mid[r] + !!dn[l] + !!dn[x] + !!dn[r];
                out[x] = n == 3 || (n == 2 && mid[x]) ? static_cast<uint8_t>(std::min(mid[x] + 1, kOld)) : 0;
            }
        }
        b.swap(next);
    }
    // A number two builds agree on, from the inputs alone.
    static uint32_t mixed(uint64_t a, uint32_t b)
    {
        uint64_t z = a * 0x9E3779B97F4A7C15ull + b;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return static_cast<uint32_t>(z ^ (z >> 31));
    }
    static void cell(Board& b, int w, int h, int x, int y, uint8_t v)
    {
        b[static_cast<size_t>((y % h + h) % h) * w + ((x % w + w) % w)] = v;
    }
    // Cells of a shape, centred on (x, y) and turned a quarter at a time.
    static void shape(Board& b, int w, int h, int x, int y, int turn, const int8_t (*at)[2], size_t n, int cx, int cy)
    {
        for (size_t i = 0; i < n; ++i)
        {
            int dx = at[i][0] - cx, dy = at[i][1] - cy;
            for (int t = 0; t < (turn & 3); ++t) { const int was = dx; dx = -dy; dy = was; }
            cell(b, w, h, x + dx, y + dy, 1);
        }
    }
    static void soup(Board& b, int w, int h, int x, int y, uint64_t count)
    {
        for (int dy = -8; dy < 8; ++dy)
            for (int dx = -8; dx < 8; ++dx)
                cell(b, w, h, x + dx, y + dy, mixed(count, static_cast<uint32_t>((dy + 8) * 16 + dx + 8)) % 100 < 38);
    }
    static void stamp(Board& b, int w, int h, int x, int y, int tool, uint64_t count)
    {
        static constexpr int8_t glider[][2] = { {1,0},{2,1},{0,2},{1,2},{2,2} };
        static constexpr int8_t ship[][2] = { {1,0},{4,0},{0,1},{0,2},{4,2},{0,3},{1,3},{2,3},{3,3} };
        static constexpr int8_t pent[][2] = { {1,0},{2,0},{0,1},{1,1},{1,2} };
        static constexpr int8_t gun[][2] = {
            {24,0},{22,1},{24,1},{12,2},{13,2},{20,2},{21,2},{34,2},{35,2},{11,3},{15,3},{20,3},{21,3},{34,3},{35,3},
            {0,4},{1,4},{10,4},{16,4},{20,4},{21,4},{0,5},{1,5},{10,5},{14,5},{16,5},{17,5},{22,5},{24,5},
            {10,6},{16,6},{24,6},{11,7},{15,7},{12,8},{13,8} };
        const int turn = static_cast<int>(count & 3);
        switch (tool)
        {
        case Draw:   cell(b, w, h, x, y, 1); break;
        case Glider: shape(b, w, h, x, y, turn, glider, 5, 1, 1); break;
        case Ship:   shape(b, w, h, x, y, turn, ship, 9, 2, 1); break;
        case Gun:    shape(b, w, h, x, y, 0, gun, 36, 18, 4); break;
        case Seed:   shape(b, w, h, x, y, turn, pent, 5, 1, 1); break;
        case Soup:   soup(b, w, h, x, y, count); break;
        case Erase:  for (int dy = -5; dy <= 5; ++dy) for (int dx = -5; dx <= 5; ++dx) cell(b, w, h, x + dx, y + dy, 0); break;
        case Wipe:   std::fill(b.begin(), b.end(), 0); break;
        case Scatter:
            for (int i = 0, n = std::max(4, w * h / 2400); i < n; ++i)
                soup(b, w, h, static_cast<int>(mixed(count, 1000 + 2 * i) % w), static_cast<int>(mixed(count, 1001 + 2 * i) % h), count + i);
            break;
        }
    }
    // One tick's generation, with a lively board's stir.
    void advance(Board& b)
    {
        step(b, m_next, m_w, m_h);
        if (m_lively && m_count % kStir == 0)
            stamp(b, m_w, m_h, static_cast<int>(mixed(m_count, 1) % m_w), static_cast<int>(mixed(m_count, 2) % m_h),
                  Glider, mixed(m_count, 3));
    }
    // A press: the shape, and on a lively board a few generations of it.
    void take(int x, int y, int tool, std::deque<Board>* seen)
    {
        ++m_count;
        stamp(m_cells, m_w, m_h, x, y, tool, m_count);
        if (tool == Draw || tool == Erase)
        {
            // Shown at once, or with the last of the generations still playing.
            if (seen && !seen->empty()) seen->back() = m_cells;
            else m_dirty = true;
            return;
        }
        if (seen) seen->push_back(m_cells);
        if (m_lively)
            for (int i = 0; i < kBurst; ++i)
            {
                step(m_cells, m_next, m_w, m_h);
                if (seen) seen->push_back(m_cells);
            }
        if (!seen) m_dirty = true;
    }
    void tickLocked()
    {
        ++m_count;
        advance(m_cells);
        m_dirty = true; m_stale = true;
        keepLocked("t " + std::to_string(m_count));
    }
    void keepLocked(std::string word)
    {
        m_log.push_back(std::move(word));
        if (m_log.size() > kLog) m_log.pop_front();
        m_stale = true;
    }
    // A tab that fell behind the picture jumps toward the newest.
    void trimFramesLocked() { while (m_frames.size() > 2 * kBurst) m_frames.pop_front(); }

    std::string hashLocked() const
    {
        uint32_t h = 2166136261u;
        const auto eat = [&h](uint8_t c) { h = (h ^ c) * 16777619u; };
        for (int i = 0; i < 8; ++i) eat(static_cast<uint8_t>(m_count >> (8 * i)));
        for (uint8_t c : m_cells) eat(c);
        char s[9];
        std::snprintf(s, sizeof s, "%08x", h);
        return s;
    }
    // A stretch of the board, a cell's age to a letter; "" when all of it is dead.
    static constexpr char kLetters[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ+/";
    static std::string agesFrom(const Board& b, size_t at)
    {
        std::string out;
        bool any = false;
        for (size_t end = std::min(at + kChunk, b.size()); at < end; ++at) { out += kLetters[b[at] & 63]; any = any || b[at]; }
        return any ? out : std::string();
    }
    static void fromAges(const std::string& ages, Board& b, long long at)
    {
        if (at < 0) return;
        for (size_t i = static_cast<size_t>(at), k = 0; k < ages.size() && i < b.size(); ++k, ++i)
        {
            const char* found = ages[k] ? std::strchr(kLetters, ages[k]) : nullptr;
            if (!found) return;
            b[i] = static_cast<uint8_t>(found - kLetters);
        }
    }
    static uint64_t countOf(const std::string& word) { return std::strtoull(word.c_str() + 2, nullptr, 10); }

    // ── the picture ───────────────────────────────────────────────────────

    // What is on show: the next of a press's generations every so often, else the
    // board. A cell that has just died is shown faintly until the next one.
    bool showLocked(double ms)
    {
        const Board* to = nullptr;
        Board front;
        if (!m_frames.empty())
        {
            m_owed += ms;
            if (m_owed >= 70.0)
            {
                m_owed = 0.0;
                front = std::move(m_frames.front());
                m_frames.pop_front();
                to = &front;
                if (m_frames.empty()) m_dirty = true;
            }
        }
        else if (m_dirty) { to = &m_cells; m_dirty = false; }
        if (!to || to->size() != m_shown.size()) return false;
        m_look.resize(to->size());
        for (size_t i = 0; i < to->size(); ++i) m_look[i] = (*to)[i] ? (*to)[i] : (m_shown[i] ? kFaded : 0);
        m_shown = *to;
        ++m_version;
        return true;
    }
    Patch patchLocked(int y0, int rows) const
    {
        uint8_t colour[kFaded + 2][4] = { { 27, 28, 20, 255 } };                 // dead
        for (int age = 1; age <= kOld; ++age) rainbow(age, colour[age]);
        static constexpr uint8_t faded[4] = { 62, 60, 72, 255 }, gap[4] = { 40, 42, 32, 255 };
        std::memcpy(colour[kFaded], faded, 4);
        std::memcpy(colour[kFaded + 1], gap, 4);
        Patch p;
        const int px = m_px, W = m_w * px, H = rows * px;
        p.rgba.resize(static_cast<size_t>(W) * H * 4);
        for (int r = 0; r < H; ++r)
        {
            const uint8_t* look = &m_look[static_cast<size_t>(y0 + r / px) * m_w];
            uint8_t* out = &p.rgba[static_cast<size_t>(r) * W * 4];
            const bool gap_row = px >= 4 && r % px == px - 1;
            for (int x = 0; x < W; ++x, out += 4)
            {
                const int c = gap_row || (px >= 4 && x % px == px - 1) ? kFaded + 1 : look[x / px];
                std::memcpy(out, colour[c], 4);
            }
        }
        p.head = LivePixelHead{ LIVE_PIXEL_MAGIC, static_cast<uint32_t>(p.rgba.size()), m_grid, 0, y0 * px,
                                static_cast<uint32_t>(W), static_cast<uint32_t>(H) };
        return p;
    }

    // Red when born, round to violet: most of the way in the first few
    // generations, where cells differ, and violet for what has settled.
    static void rainbow(int age, uint8_t* out)
    {
        static constexpr int at[] = { 1, 2, 3, 5, 9, 17, 33 };
        static constexpr int rgb[][3] = { {235,87,87}, {242,153,74}, {242,201,76}, {111,207,151}, {86,204,242}, {75,128,237}, {165,100,230} };
        int i = 0;
        while (i < 5 && age >= at[i + 1]) ++i;
        const int span = at[i + 1] - at[i], in = std::max(0, std::min(age - at[i], span));
        for (int c = 0; c < 3; ++c) out[c] = static_cast<uint8_t>(rgb[i][c] + (rgb[i + 1][c] - rgb[i][c]) * in / span);
        out[3] = 255;
    }
    static constexpr int kFaded = kOld + 1;          // dead since the last picture

    struct Colour { float r, g, b; };
    static constexpr Colour kBack{ 0.078f, 0.082f, 0.059f }, kPanel{ 0.106f, 0.110f, 0.078f }, kLine{ 0.231f, 0.239f, 0.192f };
    static constexpr Colour kLive{ 0.561f, 0.749f, 0.478f }, kGold{ 0.788f, 0.706f, 0.345f };

    static void rect(std::vector<Op>& ops, int x, int y, int w, int h, Colour c)
    {
        char s[160];
        std::snprintf(s, sizeof s, "%d, %d, %d, %d, %.3f, %.3f, %.3f, 1.0", x, y, w, h, c.r, c.g, c.b);
        ops.push_back(Op{ 0, "DrawRect", s });
    }
    static void box(std::vector<Op>& ops, int x, int y, int w, int h, Colour edge, Colour fill)
    {
        rect(ops, x, y, w, h, edge);
        rect(ops, x + 2, y + 2, w - 4, h - 4, fill);
    }
    // The front page's picture: two boxes over the grid, and a wire each way.
    static constexpr int kWidth = 960, kHeight = 620;
    static constexpr int kNodeW = 240, kNodeH = 80, kTabX = 80, kServerX = 640, kNodeY = 20;
    static constexpr int kWireX = kTabX + kNodeW, kWireW = kServerX - kWireX, kOutY = 42, kInY = 74;

    void paintStillLocked(std::vector<Op>& ops)
    {
        rect(ops, 0, 0, kWidth, kHeight, kBack);
        box(ops, kTabX, kNodeY, kNodeW, kNodeH, kGold, kPanel);
        box(ops, kServerX, kNodeY, kNodeW, kNodeH, kLine, kPanel);
        rect(ops, kWireX, kOutY, kWireW, 2, kLine);
        rect(ops, kWireX, kInY, kWireW, 2, kLine);
        rect(ops, m_left - 2, m_top - 2, m_w * m_px + 3, m_h * m_px + 3, kLine);
        m_wired = false;
    }
    void movePulsesLocked(double ms, std::vector<Op>& ops)
    {
        if (m_pulses.empty() && !m_wired) return;
        rect(ops, kWireX, kOutY - 6, kWireW, 14, kBack);
        rect(ops, kWireX, kInY - 6, kWireW, 14, kBack);
        rect(ops, kWireX, kOutY, kWireW, 2, kLine);
        rect(ops, kWireX, kInY, kWireW, 2, kLine);
        const float step = static_cast<float>(ms / 420.0);
        for (Pulse& p : m_pulses)
        {
            p.t += step;
            if (p.t >= 1.0f) continue;
            const float at = p.out ? p.t : 1.0f - p.t;
            const int x = kWireX + static_cast<int>(at * (kWireW - 14));
            rect(ops, x, (p.out ? kOutY : kInY) - 5, 14, 12, p.mine ? kGold : kLive);
        }
        m_pulses.erase(std::remove_if(m_pulses.begin(), m_pulses.end(), [](const Pulse& p) { return p.t >= 1.0f; }), m_pulses.end());
        m_wired = !m_pulses.empty();
    }
    void sayTextLocked(std::vector<Op>& ops)
    {
        const auto say = [&](ETCS::RID to, std::string& had, const std::string& now)
        {
            if (!to || had == now) return;
            had = now;
            ops.push_back(Op{ to, "SetText", now });
        };
        std::string line = m_full ? std::string("that board is full, try again in a moment")
                         : m_role == Tab && !m_linked ? std::string("reaching the other board")
                         : "generation " + std::to_string(m_count) + "   others here " + std::to_string(m_role == Tab && m_lively ? std::max(0, m_here - 1) : m_here)
                           + "   tool " + toolName(m_tool);
        if (m_sheet && m_linked && m_round_ms >= 0.0) line += "   round trip " + std::to_string(static_cast<int>(m_round_ms + 0.5)) + " ms";
        say(m_count_label, m_count_said, line);
        say(m_server_label, m_server_said, m_server.empty() ? std::string("the server") : m_server);
        const int was = m_match_colour;
        if (m_match_label && m_match != 0)
        {
            say(m_match_label, m_match_said, m_match > 0 ? "same result here and there  " + m_ours
                                                         : "differs: here " + m_ours + " there " + m_theirs);
            m_match_colour = m_match;
            if (was != m_match)
                ops.push_back(Op{ m_match_label, "SetColor", m_match > 0 ? "0.561, 0.749, 0.478, 1.0" : "0.878, 0.478, 0.388, 1.0" });
        }
    }
    static void verb(ETCS::RID node, const char* name, const std::string& args)
    {
        ETCS::Entity* e = ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), node);
        if (!e) return;
        ETCS::Buffer action((e->getSourceTag().toString() + "." + name).c_str());
        ETCS::Buffer payload(args.c_str());
        try { e->call(action, payload); } catch (...) {}
    }

    std::mutex m_mu;            // everything below: the board, the words, the picture
    Role       m_role = Idle;
    int        m_w = 0, m_h = 0;
    Board      m_cells, m_next;
    uint64_t   m_count = 0;
    bool       m_lively = false;

    // keeper
    std::deque<std::string> m_log;
    int      m_here = 0, m_watching = 0;
    uint64_t m_here_at = 0;
    int      m_pace = 0;            // ms a generation on this runtime's frames, 0 none
    double   m_tick_owed = 0.0;

    // tab
    std::string m_seat, m_server, m_ours, m_theirs;
    std::deque<std::string>       m_outbox;
    std::deque<Clock::time_point> m_sent;      // drawn only: the round trip shown
    double m_round_ms = -1.0;
    bool   m_linked = false, m_full = false;
    int    m_match = 0;                        // 1 the same, -1 not, 0 not yet asked
    Board  m_staging;                          // a board on its way, row by row
    int    m_staging_w = 0, m_staging_h = 0;
    uint64_t m_staging_count = 0;
    bool   m_staging_lively = false;

    // drawn
    ETCS::RID m_grid = 0, m_sheet = 0, m_count_label = 0, m_match_label = 0, m_server_label = 0;
    int   m_left = 0, m_top = 0, m_px = 1;
    int   m_tool = Draw, m_last_x = -1, m_last_y = -1;
    bool  m_down = false, m_fresh = true, m_stale = true, m_wired = false, m_dirty = true;
    Board m_shown, m_look;                     // on show, and its colours
    uint64_t m_version = 1;
    std::deque<Board> m_frames;
    double m_owed = 0.0;
    std::deque<Pulse> m_pulses;
    std::string m_count_said, m_match_said, m_server_said;
    int m_match_colour = 0;
};

#endif // LIVEPROVIDER_LIVEBOARD_H__
