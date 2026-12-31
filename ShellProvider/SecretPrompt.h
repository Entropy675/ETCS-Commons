#ifndef SHELLPROVIDER_SECRETPROMPT_H__
#define SHELLPROVIDER_SECRETPROMPT_H__
#include "../../ontology.h"

#include <cerrno>
#include <mutex>
#include <string>
#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#include "Linux/LinuxTerminal.h"
#include <csignal>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>
#endif

/*
 * SecretPrompt -- a secret a person types at the terminal, or in a page's own
 * field, held Private.
 *
 *     typed.Ask(password)          "password: " and a line that is not shown
 *     me.SignIn('ann@example.org' @typed)
 *
 * It reads the terminal itself (/dev/tty), so what is typed is never a script's
 * word, an argument, a pipe's or a line of the log. A script names this, and
 * whoever needs the material asks for it (ontology/Private.h).
 *
 * In a page there is no terminal to read: Ask(label) takes what is in the field
 * marked data-secret="<label>" and empties it.
 *
 *     <input type="password" data-secret="password">
 *
 * Ask is refused while something is held, without a terminal or such a field,
 * for an empty line and for one longer than a Buffer. Ctrl-C ends it, and is the
 * runtime's too.
 */
class SecretPrompt : public PrivateBase<SecretPrompt>, public LifecycleBase<SecretPrompt>
{
public:
    WIRE_TYPE_IDENTITY(SecretPrompt);
    ~SecretPrompt() { ResetConcrete(); }

    bool Ask(const std::string& label, const ETCS::SignalContext& ctx)
    {
        std::lock_guard<std::mutex> one(asking_);
        if (IsActiveConcrete()) { ETCS_LOG("SecretPrompt", "Ask: something is held -- Reset it first."); return false; }
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
        const int tty = ::open("/dev/tty", O_RDWR | O_CLOEXEC | O_NOCTTY);
        if (tty < 0) { ETCS_LOG("SecretPrompt", "Ask: there is no terminal to ask at."); return false; }
        ETCS::Buffer typed;
        const char* why = line(tty, (label.empty() ? std::string("secret") : label) + ": ", typed, ctx);
        ::close(tty);
        if (!why && !ReceiveConcrete(typed)) why = "nothing was typed";
        typed.clear();
        wipe(typed);
        if (why) ETCS_LOG("SecretPrompt", "Ask: " << why << ".");
        return !why;
#elif defined(__EMSCRIPTEN__)
        (void)ctx;
        ETCS::Buffer typed;
        const char* why = field(label.empty() ? std::string("secret") : label, typed);
        if (!why && !ReceiveConcrete(typed)) why = "nothing was typed";
        typed.clear();
        wipe(typed);
        if (why) ETCS_LOG("SecretPrompt", "Ask: " << why << ".");
        return !why;
#else
        (void)label; (void)ctx;
        ETCS_LOG("SecretPrompt", "Ask: there is no terminal to ask at.");
        return false;
#endif
    }

    bool IsActiveConcrete() const { std::lock_guard<std::mutex> l(mu_); return held_.written != 0; }
    bool ResetConcrete()          { std::lock_guard<std::mutex> l(mu_); held_.clear(); wipe(held_); return true; }
    bool RevealConcrete(ETCS::Buffer& out) const
    {
        std::lock_guard<std::mutex> l(mu_);
        return held_.written != 0 && out.writeRaw(held_.buf, held_.written);
    }
    bool ReceiveConcrete(const ETCS::Buffer& in)
    {
        std::lock_guard<std::mutex> l(mu_);
        if (held_.written != 0 || in.written == 0) return false;
        held_ = in;
        return true;
    }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "ShellProvider:SecretPrompt", this }(); }

private:
    // Zeroes that stay, where the compiler sees nobody read them.
    static void wipe(ETCS::Buffer& b)
    { for (volatile char* p = b.buf; p != b.buf + ETCS::Buffer::bufsize; ++p) *p = 0; }

#if defined(__EMSCRIPTEN__)
    // What the page's field holds, which is emptied. Null, or why there is none.
    static const char* field(const std::string& label, ETCS::Buffer& typed)
    {
        const int n = MAIN_THREAD_EM_ASM_INT({
            const el = Array.from(document.querySelectorAll('[data-secret]')).find((e) => e.dataset.secret === UTF8ToString($0));
            if (!el) return -1;
            const size = lengthBytesUTF8(el.value);
            if (size >= $2) return -2;
            stringToUTF8(el.value, $1, $2);
            el.value = "";
            return size;
        }, label.c_str(), typed.buf, static_cast<int>(ETCS::Buffer::bufsize));
        if (n == -1) return "the page has no field for that";
        if (n == -2) return "that is longer than a Buffer holds";
        typed.written = static_cast<size_t>(n);
        return nullptr;
    }
#endif

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    // Reads one line with nothing shown. Null, or why there is none. The
    // terminal is put back however it ends.
    static const char* line(int tty, const std::string& say, ETCS::Buffer& typed, const ETCS::SignalContext& ctx)
    {
        termios was{};
        if (::tcgetattr(tty, &was) != 0) return "that is not a terminal";
        // Whole characters as they come, Ctrl-C among them, and no echo.
        termios quiet = was;
        quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO | ECHONL | ICANON | ISIG);
        quiet.c_iflag |= ICRNL;
        quiet.c_cc[VMIN] = 1; quiet.c_cc[VTIME] = 0;
        ::tcsetattr(tty, TCSAFLUSH, &quiet);
        put(tty, say);

        const char* why = nullptr;
        bool interrupt = false, whole = false;
        while (!why && !whole)
        {
            if (!lsh::readable(tty, ctx)) { why = "interrupted"; break; }
            char c = 0;
            const ssize_t n = ::read(tty, &c, 1);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0 || c == 4)                 why = "the terminal closed";
            else if (c == 3)                      { why = "interrupted"; interrupt = true; }
            else if (c == '\n' || c == '\r')      whole = true;
            else if (c == 8 || c == 127)          rub(typed);
            else if (c == 21)                     typed.clear();                          // Ctrl-U
            else if (typed.written + 1 >= ETCS::Buffer::bufsize) why = "that is longer than a Buffer holds";
            else                                  typed.writeRaw(&c, 1);
            c = 0;
        }
        put(tty, "\n");
        ::tcsetattr(tty, TCSAFLUSH, &was);
        if (interrupt) ::raise(SIGINT);
        return why;
    }
    static void put(int tty, const std::string& s) { (void)!::write(tty, s.data(), s.size()); }
    // One character back, all of its bytes.
    static void rub(ETCS::Buffer& b)
    {
        while (b.written > 0)
        {
            const unsigned char c = static_cast<unsigned char>(b.buf[--b.written]);
            b.buf[b.written] = '\0';
            if ((c & 0xC0) != 0x80) return;
        }
    }
#endif

    std::mutex         asking_;
    mutable std::mutex mu_;
    ETCS::Buffer       held_;
};

#endif // SHELLPROVIDER_SECRETPROMPT_H__
