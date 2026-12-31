#ifndef LINUXTERMINAL_H__
#define LINUXTERMINAL_H__


#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/time.h>
#include <termios.h>
#include <unistd.h>
#include <poll.h>
#include <fcntl.h>
#include <cerrno>
#include <cstring>
#include <thread>
#include <chrono>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include <algorithm>
#include <filesystem>
#include <atomic>
#include <cstdint>

#include "McpConsole.h"

// ---------------------------------------------------------------------------
// LinuxTerminal — the tty half of a shell, and nothing else.
//
// Raw mode, what is typed, the attach relay. The line itself, with its history
// and completion, is ../LineEditor.h, as on Windows (Win/WinTerminal.h).
//
// WHAT THIS FILE IS ALLOWED TO KNOW. It reads keystrokes and returns lines. It
// does not know what a module is, what an entity is, or what a line means --
// the navigator asks for a line and this answers, which is the seam
// ReplLineSource named long before the terminal had anywhere else to live.
//
// HOW THE LOADER REACHES THESE. Through ordinary dispatch, and through nothing
// else. ShellProvider.cc wraps them as four actions on the Shell tag --
// ReadLine, Attach, OpenConsole, CloseConsole -- so the loader calls
// `shell->call("Shell.ReadLine", data, sig)` exactly as a script calls any
// other action. No export, no dlsym, no registry, no hook: a terminal is
// something a Shell DOES, and the dispatch table already carries what a Shell
// does.
//
// The buffer is in/out (WorkFunc takes `Buffer&`) and the SignalContext crosses
// by value, which is what makes a prompt-in/line-out call the natural shape
// rather than an imposed one. The one-byte status protocol on the reply is
// documented at THE SHELL SEAM, core/CommandExecutor.h.
//
// A header-inline global could not have carried it in either direction: under
// -Bsymbolic each DSO resolves its own copy, so a module assigning "the"
// terminal pointer writes into itself and the loader goes on reading null. The
// node the loader receives is the one address both sides share.
// ---------------------------------------------------------------------------

namespace lsh {

// ── Character source ────────────────────────────────────────────────────────
//
// Asleep until `fd` has something to say, its end included: true, and a read
// answers at once, also where it answers with an error. False once `ctx` is
// raised (ThreadPool::wait_fd).
inline bool readable(int fd, const ETCS::SignalContext& ctx)
{
    while (!ctx.isInterrupted() && !ctx.isTerminated())
    {
        const int r = ETCS::etcs_wait_fd(fd, POLLIN, ctx);
        if (r > 0 || (r < 0 && errno != EINTR)) return true;
    }
    return false;
}

// The next byte of stdin, or -1 when there are no more: the input ended, or the
// context was raised. A terminal and a pipe are read the same way.
inline int next_char(const ETCS::SignalContext& ctx)
{
    unsigned char c = 0;
    while (readable(STDIN_FILENO, ctx))
    {
        const ssize_t n = ::read(STDIN_FILENO, &c, 1);
        if (n == 1) return c;
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        break;
    }
    return -1;
}

// Keys as they come and no echo, while a line is being typed. Nothing for a
// stdin that is not a terminal.
struct RawMode
{
    termios was{};
    bool    on = false;
    RawMode()
    {
        if (!isatty(STDIN_FILENO) || tcgetattr(STDIN_FILENO, &was) < 0) return;
        termios raw = was;
        raw.c_lflag &= ~(ICANON | ECHO);
        raw.c_cc[VMIN]  = 1;
        raw.c_cc[VTIME] = 0;
        on = tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0;
    }
    ~RawMode() { if (on) tcsetattr(STDIN_FILENO, TCSANOW, &was); }
    RawMode(const RawMode&)            = delete;
    RawMode& operator=(const RawMode&) = delete;
};

} // namespace lsh

#include "../LineEditor.h"

namespace lsh {

inline void release_console(uint64_t rid)
{
    if (!unclaim_console(rid)) return;
    if (mcp::console() && mcp::console()->leave()) mcp::console().reset();
}

// The next line, typed or a model's.
inline bool read_line(const std::string& prompt, ETCS::SignalContext ctx, std::string& input)
{
    if (mcp::Console* model = mcp::console().get()) return model->read_line(prompt, ctx, input);
    return type_line(prompt, ctx, input);
}

// A model at the console instead of a person (McpConsole.h), from the next line
// that is asked for. False when one is there already, or when `out` isn't a
// descriptor this process was started with: one that closes on exec can't be, so
// a number that wasn't handed over is never one of the runtime's own.
inline bool speak_mcp(int out, ETCS::SignalFlag* stop, std::function<bool(const std::string&)> run)
{
    const int flags = ::fcntl(out, F_GETFD);
    if (flags < 0 || (flags & FD_CLOEXEC) || mcp::console()) return false;
    mcp::console() = std::make_unique<mcp::Console>(out, stop, std::move(run));
    return true;
}

// ── Attach ──────────────────────────────────────────────────────────────────
// attach <socket> -- drive ANOTHER runtime's control socket from this one.
//
// The far end is an `etcs --listen <socket>` process. A session there IS the
// navigator, from the moment it connects -- there is no line-interpreter mode
// to opt out of any more, because the browse surface no longer executes trace
// lines at all. So what arrives over this link is that runtime's own menus,
// rendered where the entity graph is and sent here as text.
//
// IT LIVES HERE, NOT IN CORE, and the reason is exact: the relay borrows this
// process's own line editor. Everything it needs is a terminal, and the only
// thing it hands back is "the operator typed detach". A runtime with no
// terminal has no attach verb, which is now a runtime fact rather than a build
// one (the navigator's `attach` branch checks ETCS::g_shell_attach).
//
// FOREGROUND, one at a time -- the prompt itself is the thing being lent out.
// The REMOTE's prompt is displayed; this side prints none of its own, because
// the far runtime's position in its own menus is the authority on where input
// is landing. Local escape word is `detach`; everything else forwards verbatim,
// including `exit`, which ends the REMOTE session rather than this one.
inline bool attach(const std::string& path, ETCS::SignalContext sig)
{
    int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
    {
        std::cerr << "attach: socket() failed: " << std::strerror(errno) << "\n";
        return false;
    }

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (path.size() >= sizeof(addr.sun_path))
    {
        std::cerr << "attach: path too long (" << path.size()
                  << " >= " << sizeof(addr.sun_path) << ")\n";
        ::close(fd);
        return false;
    }
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);

    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0)
    {
        std::cerr << "attach: connect('" << path << "') failed: "
                  << std::strerror(errno)
                  << " -- is that runtime running with --listen?\n";
        ::close(fd);
        return false;
    }

    // Same 300ms wake-up the far side uses, for the same reason: a quiet peer
    // must not park this loop past a Ctrl+C.
    struct timeval tv { 0, 300000 };
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    auto send_all = [fd](const std::string& s) -> bool
    {
        size_t off = 0;
        while (off < s.size())
        {
            ssize_t n = ::send(fd, s.data() + off, s.size() - off, MSG_NOSIGNAL);
            if (n <= 0) return false;
            off += static_cast<size_t>(n);
        }
        return true;
    };

    // Waits for the remote's PROMPT, not merely for the socket to go quiet. A
    // slow command emits output in bursts with gaps between them, and stopping
    // at the first gap would print half a response and then hand back an input
    // line the remote isn't ready for -- with the rest of its output arriving
    // on top of whatever you typed next. Returns false when the peer closes.
    auto pump_until_prompt = [&]() -> bool
    {
        std::string acc;
        char buf[4096];
        while (true)
        {
            if (sig.isInterrupted() || sig.isTerminated()) return false;
            ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
            if (n == 0) return false;                       // peer closed
            if (n < 0)
            {
                if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
                    continue;                               // still working -- keep waiting
                return false;
            }
            std::cout << std::string(buf, static_cast<size_t>(n)) << std::flush;
            acc.append(buf, static_cast<size_t>(n));
            if (acc.size() >= 2 && acc.compare(acc.size() - 2, 2, "> ") == 0)
                return true;
        }
    };

    ETCS_LOG("Shell", "attached to " << path
             << " -- 'detach' returns here, 'exit' ends the remote session.");

    if (!pump_until_prompt())
    {
        std::cerr << "attach: remote closed immediately.\n";
        ::close(fd);
        return false;
    }

    while (!(sig.isInterrupted() || sig.isTerminated()))
    {
        // Empty local prompt -- the remote printed its own just above.
        std::string line;
        if (!read_line("", sig, line)) break;
        if (line == "detach") break;

        if (!send_all(line + "\n"))
        {
            std::cerr << "attach: send failed -- remote gone.\n";
            break;
        }
        if (!pump_until_prompt())
        {
            ETCS_LOG("Shell", "attach: remote session ended.");
            break;
        }
    }

    ::close(fd);
    ETCS_LOG("Shell", "detached from " << path);
    return true;
}

} // namespace lsh

#endif // LINUXTERMINAL_H__
