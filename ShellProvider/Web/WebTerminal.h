#ifndef WEBSHELL_TERMINAL_H__
#define WEBSHELL_TERMINAL_H__
#include "../../../ontology.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <iostream>
#include <string>

#include <emscripten.h>

/*
 * WebTerminal -- a shell's terminal in a page. The same `lsh` seam as
 * LinuxTerminal.h: claim_console, read_line, attach, history.
 *
 * WHAT CROSSES. Out goes what the runtime prints, one piece per turn of the
 * page's thread, and in come lines the page collected whole: there is no
 * terminal below this to edit one in. Both ends are the loader's
 * (loaders/etcs.cc): it hands print() the pieces and keeps the typed lines.
 *
 * The page carries the elements (scripts/www/terminal.js); what they show is
 * decided here.
 */

// The loader's, in the browser's main module.
extern "C" {
void etcs_web_terminal(void (*terminal)(const char* text, int size));
int  etcs_web_take_line(char* out, int cap);
}

namespace lsh {

/*
 * THE COLOURS ARE THE TERMINAL'S OWN ESCAPES, read into markup. The runtime
 * states colour one way, SGR, for every console it has (ETCS::color_enabled),
 * and this is the console that has to say it in a page's words. A class names
 * the colour and terminal.css gives it its shade.
 *
 * The state is kept between pieces, because a piece can end anywhere, an
 * escape's middle included. Any other escape moves a cursor there isn't, and is
 * dropped.
 *
 * EACH LINE IS A BLOCK. A browser lays a block out by itself, so a new line
 * costs that line. In one run of text it costs all the text before it again.
 */
class WebScreen
{
public:
    // The page's thread only (etcs_web_terminal).
    static void print(const char* text, int size)
    {
        static WebScreen screen;
        std::string rest;    // of the line that is open
        std::string lines;   // the ones after it, a block each
        screen.markup(text, static_cast<size_t>(size), rest, lines);
        EM_ASM({
            const out = document.getElementById('etcs-out');
            if (!out) return;
            const end = out.scrollHeight - out.scrollTop - out.clientHeight < 40;
            const line = out.lastElementChild || out.appendChild(document.createElement('div'));
            line.insertAdjacentHTML('beforeend', UTF8ToString($0));
            out.insertAdjacentHTML('beforeend', UTF8ToString($1));
            while (out.childNodes.length > 4000) out.firstChild.remove();
            if (end) out.scrollTop = out.scrollHeight;
        }, rest.c_str(), lines.c_str());
    }

private:
    void markup(const char* text, size_t size, std::string& rest, std::string& lines)
    {
        std::string html;
        html.reserve(size + size / 4);
        bool first = true;
        open(html);
        for (size_t i = 0; i < size; ++i)
        {
            const char c = text[i];
            if (!escape_.empty())
            {
                escape_ += c;
                const bool more = escape_.size() == 2 ? c == '[' : (c < '@' || c > '~');
                if (more && escape_.size() < 32) continue;
                if (c == 'm')
                {
                    html += "</span>";
                    state(escape_.substr(2, escape_.size() - 3));
                    open(html);
                }
                escape_.clear();
            }
            else if (c == '\033') escape_ = c;
            else if (c == '&') html += "&amp;";
            else if (c == '<') html += "&lt;";
            else if (c == '>') html += "&gt;";
            else if (c == '\n')
            {
                html += "\n</span>";
                if (first) { rest = std::move(html); html.clear(); first = false; }
                else       html += "</div>";
                html += "<div>";
                open(html);
            }
            else if (c != '\r' && c != '\0') html += c;
        }
        html += "</span>";
        if (first) rest = std::move(html);
        else       lines = std::move(html) + "</div>";
    }

    void open(std::string& html) const
    {
        html += "<span class=\"";
        if (colour_ >= 0) html += "c" + std::to_string(colour_ + (bold_ && colour_ < 8 ? 8 : 0));
        if (bold_)        html += " b";
        html += "\">";
    }

    void state(const std::string& codes)
    {
        size_t at = 0;
        while (at <= codes.size())
        {
            const size_t end = std::min(codes.find(';', at), codes.size());
            const int    n   = std::atoi(codes.substr(at, end - at).c_str());
            if (n == 0)                   { colour_ = -1; bold_ = false; }
            else if (n == 1)              bold_ = true;
            else if (n == 22)             bold_ = false;
            else if (n == 39)             colour_ = -1;
            else if (n >= 30 && n <= 37)  colour_ = n - 30;
            else if (n >= 90 && n <= 97)  colour_ = n - 90 + 8;
            at = end + 1;
        }
    }

    std::string escape_;        // one that has begun and not ended
    int         colour_ = -1;
    bool        bold_   = false;
};

inline std::atomic<uint64_t> g_console_owner{0};

inline bool claim_console(uint64_t rid)
{
    uint64_t expected = 0;
    if (!g_console_owner.compare_exchange_strong(expected, rid, std::memory_order_acq_rel)) return false;
    etcs_web_terminal(&WebScreen::print);
    return true;
}

inline void release_console(uint64_t rid)
{
    uint64_t expected = rid;
    if (g_console_owner.compare_exchange_strong(expected, 0, std::memory_order_acq_rel))
        etcs_web_terminal(nullptr);
}

inline bool owns_console(uint64_t rid)
{
    return g_console_owner.load(std::memory_order_acquire) == rid;
}

// The loader keeps the typed lines (etcs_web_recall_line).
inline void load_history() {}
inline void save_history() {}

/*
 * The prompt, and then the next line typed. Asleep on the crossing word until
 * there is one: a line that arrives is a crossing, and so is a raise. Not on
 * the page's own thread, which cannot sleep; the session's loop runs on
 * another (drive_main_loop_then_exit, core/CommandExecutor.h).
 */
inline bool read_line(const std::string& prompt, ETCS::SignalContext ctx, std::string& line)
{
    std::cout << prompt << std::flush;
    char typed[4096];
    while (true)
    {
        const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
        if (ctx.isInterrupted() || ctx.isTerminated()) return false;
        if (etcs_web_take_line(typed, sizeof typed))
        {
            line = typed;
            std::cout << line << "\n" << std::flush;    // the transcript shows what was typed
            return true;
        }
        ETCS::WaitCrossing(seen);
    }
}

// A browser has no socket to another runtime's console.
inline bool attach(const std::string& path, ETCS::SignalContext)
{
    std::cerr << "[Shell] attach: no control sockets in a browser (" << path << ").\n";
    return false;
}

// Nor has it a descriptor to answer a model on (Linux/McpConsole.h).
inline bool speak_mcp(int, ETCS::SignalFlag*, std::function<bool(const std::string&)>) { return false; }

} // namespace lsh

#endif // WEBSHELL_TERMINAL_H__
