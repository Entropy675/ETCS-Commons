#ifndef WINTERMINAL_H__
#define WINTERMINAL_H__
#include "../../../ontology.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

/*
 * WinTerminal -- a shell's terminal in a Windows console. The same `lsh` seam as
 * Linux/LinuxTerminal.h: claim_console, read_line, attach, history.
 *
 * The console sends an arrow as the escape a Linux terminal sends, once it is
 * asked to, so the line is typed and edited in the same place
 * (../LineEditor.h). Ctrl+C stays the console's own: it goes to the runtime's
 * handler (core/SignalContext.h) and is never a key here.
 */
namespace lsh {

/*
 * WHAT IS TYPED, on its way to the prompt. A read of a console or a pipe cannot
 * be waited on together with a raise, so a thread of its own stands in the read,
 * and what arrives is a crossing, as a raise is: the prompt sleeps on the one
 * word and nothing looks at a clock.
 *
 * It reads for as long as the process runs. Nothing can call it back from a
 * read, so the module it runs in stays mapped, and the exit ends it there.
 */
class Typed
{
public:
    static Typed& get() { static Typed typed; return typed; }

    // The next byte, or -1 once the input ended or `ctx` was raised.
    int next(const ETCS::SignalContext& ctx)
    {
        while (true)
        {
            const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
            if (ctx.isInterrupted() || ctx.isTerminated()) return -1;
            {
                std::lock_guard<std::mutex> lock(mu_);
                if (!bytes_.empty())
                {
                    const unsigned char c = static_cast<unsigned char>(bytes_.front());
                    bytes_.pop_front();
                    return c;
                }
                if (ended_) return -1;
            }
            ETCS::WaitCrossing(seen);
        }
    }

    Typed(const Typed&)            = delete;
    Typed& operator=(const Typed&) = delete;

private:
    // A console gives its keys as they come, unechoed, from the first prompt to
    // the end of the process. A pipe and a file have no mode to change.
    Typed() : in_(GetStdHandle(STD_INPUT_HANDLE)), console_(GetConsoleMode(in_, &was_) != 0)
    {
        if (console_)
            SetConsoleMode(in_, (was_ & ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT))
                                | ENABLE_PROCESSED_INPUT | ENABLE_VIRTUAL_TERMINAL_INPUT);
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&Typed::get), &self);
        std::thread([this] { read(); }).detach();
    }
    ~Typed() { if (console_) SetConsoleMode(in_, was_); }

    void read()
    {
        char  got[4096];
        DWORD n = 0;
        while (console_ ? keys(got, n) : ReadFile(in_, got, sizeof got, &n, nullptr) && n > 0)
        {
            {
                std::lock_guard<std::mutex> lock(mu_);
                bytes_.insert(bytes_.end(), got, got + n);
            }
            ETCS::Cross();
        }
        {
            std::lock_guard<std::mutex> lock(mu_);
            ended_ = true;
        }
        ETCS::Cross();
    }

    // Keys as UTF-8. A character outside the BMP comes as two, which can be two
    // reads. No key in it is a Ctrl+C that went to the handler.
    bool keys(char (&out)[4096], DWORD& n)
    {
        wchar_t typed[1024];
        DWORD   got = 0;
        if (half_) typed[0] = half_;
        const DWORD had = half_ ? 1 : 0;
        if (!ReadConsoleW(in_, typed + had, 1024 - had, &got, nullptr)) return false;
        got += had;
        half_ = got && IS_HIGH_SURROGATE(typed[got - 1]) ? typed[--got] : L'\0';
        n = got ? static_cast<DWORD>(WideCharToMultiByte(CP_UTF8, 0, typed, static_cast<int>(got),
                                                         out, sizeof out, nullptr, nullptr)) : 0;
        return true;
    }

    HANDLE            in_;
    DWORD             was_ = 0;
    const bool        console_;
    wchar_t           half_ = L'\0';
    std::mutex        mu_;
    std::deque<char>  bytes_;        // not taken yet
    bool              ended_ = false;
};

inline int next_char(const ETCS::SignalContext& ctx) { return Typed::get().next(ctx); }

// The keys come raw from the first prompt on (Typed).
struct RawMode { RawMode() { Typed::get(); } };

} // namespace lsh

#include "../LineEditor.h"

namespace lsh {

inline void release_console(uint64_t rid) { unclaim_console(rid); }

inline bool read_line(const std::string& prompt, ETCS::SignalContext ctx, std::string& input)
{
    return type_line(prompt, ctx, input);
}

// A model at the console reads and answers on descriptors (Linux/McpConsole.h).
inline bool speak_mcp(int, ETCS::SignalFlag*, std::function<bool(const std::string&)>) { return false; }

// The far end is a Unix socket, which `etcs --listen` opens on Linux only.
inline bool attach(const std::string& path, ETCS::SignalContext)
{
    std::cerr << "[Shell] attach: no control sockets on Windows (" << path << ").\n";
    return false;
}

} // namespace lsh

#endif // WINTERMINAL_H__
