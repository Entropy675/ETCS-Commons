#ifndef LINEEDITOR_H__
#define LINEEDITOR_H__

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

// ---------------------------------------------------------------------------
// One line, typed at a console: who holds it, its history, its completion.
//
// The same on every console with keys (Linux/LinuxTerminal.h, Win/WinTerminal.h).
// Two things differ, and the terminal states them before it includes this:
//
//   int next_char(const ETCS::SignalContext&)   the next byte typed, asleep until
//                                               there is one; -1 once the input
//                                               ended or the context was raised.
//                                               An arrow is ESC [ A, B, C or D.
//   struct RawMode                              keys as they come and no echo,
//                                               for as long as one stands.
// ---------------------------------------------------------------------------

namespace lsh {

namespace fs = std::filesystem;

// ── Who holds stdin ─────────────────────────────────────────────────────────
//
// A process has ONE console, and a Shell is an ordinary entity of which there
// can be many -- every detached script is one. So the console is claimed, by
// RID, and a second Shell asking to read gets refused rather than racing the
// first for keystrokes.
//
// Not a security boundary and not pretending to be one: it is the same kind of
// statement Pixels_ makes about owning its buffer. The loader already knows
// which Shell is driving the console (repl_console_shell); this is the module's
// own half of that fact, so a shell that was never handed the console cannot
// take it by asking.
inline std::atomic<uint64_t> g_console_owner{0};

inline bool claim_console(uint64_t rid)
{
    uint64_t expected = 0;
    return g_console_owner.compare_exchange_strong(expected, rid,
                                                   std::memory_order_acq_rel);
}

// False where `rid` wasn't holding it.
inline bool unclaim_console(uint64_t rid)
{
    uint64_t expected = rid;
    return g_console_owner.compare_exchange_strong(expected, 0, std::memory_order_acq_rel);
}

inline bool owns_console(uint64_t rid)
{
    return g_console_owner.load(std::memory_order_acquire) == rid;
}

// ── History ─────────────────────────────────────────────────────────────────
//
// Loaded on Open rather than at process start, which is where it belongs and
// was not: shell_startup() used to read .etcs_history in every interactive
// binary whether or not a prompt was ever shown.
inline std::vector<std::string> g_history;
inline const std::string HISTORY_FILE = ".etcs_history";
static constexpr size_t MAX_HISTORY_BYTES = 16 * 1024;

inline void prune_history()
{
    size_t total = 0;
    for (const auto& line : g_history) total += line.size() + 1;
    size_t drop_from_front = 0;
    while (total > MAX_HISTORY_BYTES && drop_from_front < g_history.size())
    {
        total -= g_history[drop_from_front].size() + 1;
        ++drop_from_front;
    }
    if (drop_from_front > 0)
        g_history.erase(g_history.begin(),
                        g_history.begin() + static_cast<long>(drop_from_front));
}

inline void load_history()
{
    g_history.clear();
    std::ifstream hfile(HISTORY_FILE);
    std::string line;
    while (std::getline(hfile, line))
        if (!line.empty()) g_history.push_back(line);
    prune_history();
}

inline void save_history()
{
    prune_history();
    std::ofstream hfile(HISTORY_FILE);
    for (const auto& line : g_history) hfile << line << "\n";
}

// ── Completion ──────────────────────────────────────────────────────────────
//
// Local copies rather than reaching for CommandExecutor.h's: completion is
// about what is on the disk in front of THIS terminal, and a shell's tab key
// has no business depending on the executor's notion of anything.
inline bool is_module_file(const fs::directory_entry& entry)
{
    auto ext = entry.path().extension().string();
    return (ext == ".so" || ext == ".dll" || ext == ".dylib");
}

inline bool iequals_prefix(const std::string& full, const std::string& partial)
{
    if (partial.size() > full.size()) return false;
    return std::equal(partial.begin(), partial.end(), full.begin(),
                      [](char a, char b) {
                          return std::tolower((unsigned char)a)
                              == std::tolower((unsigned char)b);
                      });
}

// ── One line ────────────────────────────────────────────────────────────────
//
// Takes the SignalContext BY VALUE, which is what lets this be reached through
// a plain function pointer from the other side of a dlopen: a SignalContext is
// a set of pointers the runtime already copies across that edge in every
// WorkFunc.
//
// False when there is no line: the context was raised, or the input ended with
// nothing left. What stood before the end without a newline is still a line.
inline bool type_line(const std::string& prompt, ETCS::SignalContext ctx, std::string& input)
{
    input.clear();
    std::cout << prompt << std::flush;
    RawMode raw;

    std::vector<std::string> current_matches;
    int cycle_index   = -1;
    int history_index = static_cast<int>(g_history.size());
    std::string original_partial, prefix_before_partial;

    auto refresh_line = [&](const std::string& new_text) {
        std::cout << "\r" << std::string(prompt.size() + input.size() + 5, ' ') << "\r";
        std::cout << prompt << new_text << std::flush;
        input = new_text;
    };

    while (true)
    {
        const int c = next_char(ctx);
        if (ctx.isInterrupted() || ctx.isTerminated()) return false;
        if (c < 0) return !input.empty();

        if (c == 27)
        {
            int seq[2];
            if ((seq[0] = next_char(ctx)) >= 0 && (seq[1] = next_char(ctx)) >= 0)
            {
                if (seq[0] == '[' && seq[1] == 'A' && history_index > 0)
                    { history_index--; refresh_line(g_history[history_index]); }
                else if (seq[0] == '[' && seq[1] == 'B')
                {
                    if (history_index < (int)g_history.size() - 1)
                        { history_index++; refresh_line(g_history[history_index]); }
                    else
                        { history_index = static_cast<int>(g_history.size()); refresh_line(""); }
                }
            }
            continue;
        }
        if (c == 0) continue;   // a NUL is not a keystroke

        if (c == '\r' || c == '\n')
        {
            std::cout << std::endl;
            if (!input.empty() && (g_history.empty() || input != g_history.back()))
            {
                g_history.push_back(input);
                save_history();
            }
            break;
        }
        else if (c == 8 || c == 127)
        {
            if (!input.empty()) { input.pop_back(); std::cout << "\b \b" << std::flush; }
            cycle_index = -1;
        }
        else if (c == '\t')
        {
            if (cycle_index == -1)
            {
                size_t last_space = input.find_last_of(" \t");
                prefix_before_partial = (last_space == std::string::npos)
                    ? "" : input.substr(0, last_space + 1);
                original_partial = (last_space == std::string::npos)
                    ? input : input.substr(last_space + 1);
                current_matches.clear();
                std::vector<std::string> exact, case_insens;
                try {
                    for (const auto& entry : fs::directory_iterator("."))
                    {
                        std::string name = entry.path().filename().string();
                        std::string cand = entry.is_directory()
                            ? name + "/"
                            : (is_module_file(entry) ? entry.path().stem().string() : name);
                        if (cand.size() >= original_partial.size()
                            && cand.substr(0, original_partial.size()) == original_partial)
                            exact.push_back(cand);
                        else if (iequals_prefix(cand, original_partial))
                            case_insens.push_back(cand);
                    }
                } catch (...) {}
                current_matches = exact.empty() ? case_insens : exact;
                std::sort(current_matches.begin(), current_matches.end());
                if (!current_matches.empty()) cycle_index = 0;
            }
            else
                cycle_index = (cycle_index + 1) % static_cast<int>(current_matches.size());

            if (cycle_index != -1)
            {
                size_t word_len = input.size() - prefix_before_partial.size();
                for (size_t i = 0; i < word_len; ++i) std::cout << "\b \b";
                input = prefix_before_partial + current_matches[cycle_index];
                std::cout << current_matches[cycle_index] << std::flush;
            }
        }
        else
        {
            input += static_cast<char>(c);
            std::cout << static_cast<char>(c) << std::flush;
            cycle_index = -1;
        }
    }
    return true;
}

} // namespace lsh

#endif // LINEEDITOR_H__
