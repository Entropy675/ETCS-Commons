#ifndef MCPCONSOLE_H__
#define MCPCONSOLE_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <deque>
#include <fcntl.h>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <poll.h>
#include <streambuf>
#include <string>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

/*
 * McpConsole -- the console, with a language model at it.
 *
 * MCP over standard input and output is JSON-RPC, one message to a line. This
 * file is the whole of it: above read_line there are only lines, as from a
 * keyboard, and no JSON leaves this header.
 *
 * TWO TOOLS, because this runtime has two surfaces and they share no parser
 * (THE BROWSE / SCRIPT SPLIT, core/CommandExecutor.h):
 *
 *   run      lines of a script. They run on the shell that Shell.Mcp was called
 *            on, and what they may name is what it was bound (Shell::RunText).
 *   prompt   one line at the prompt. The navigator asked for a line and gets it.
 *
 * WHAT A CALL ANSWERS is what this thread printed until it wanted the next
 * line. What other threads print, a detached script or a server's, goes where
 * it went before, as it does for a session on a socket.
 *
 * A CANCELLED CALL IS A CTRL-C, and the end of the input is a hangup. So a
 * second thread reads: the one that runs the line is busy with it.
 */
namespace lsh {
namespace mcp {

// The JSON a request is made of: what it says at a name, and a string's text.
struct Json
{
    std::string raw;       // a scalar, as written
    std::string text;      // a string, decoded
    bool        is_string = false;
    std::vector<std::pair<std::string, Json>> has;   // an object's members

    const Json& operator[](const char* name) const
    {
        static const Json none;
        for (const auto& m : has) if (m.first == name) return m.second;
        return none;
    }

    static bool read(const std::string& s, Json& out)
    {
        Reader r{ s.data(), s.data() + s.size() };
        return r.value(out, 0) && (r.space(), r.p == r.end);
    }

private:
    struct Reader
    {
        const char* p;
        const char* end;

        void space() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p; }
        bool take(char c) { space(); if (p == end || *p != c) return false; ++p; return true; }

        bool hex4(uint32_t& v)
        {
            v = 0;
            for (int i = 0; i < 4; ++i, ++p)
            {
                if (p == end) return false;
                const char c = *p;
                const int  d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                             : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                if (d < 0) return false;
                v = v << 4 | static_cast<uint32_t>(d);
            }
            return true;
        }
        static void utf8(uint32_t c, std::string& to)
        {
            if (c < 0x80)         to += static_cast<char>(c);
            else if (c < 0x800)   { to += static_cast<char>(0xC0 | c >> 6);  to += static_cast<char>(0x80 | (c & 63)); }
            else if (c < 0x10000) { to += static_cast<char>(0xE0 | c >> 12); to += static_cast<char>(0x80 | (c >> 6 & 63));
                                    to += static_cast<char>(0x80 | (c & 63)); }
            else                  { to += static_cast<char>(0xF0 | c >> 18); to += static_cast<char>(0x80 | (c >> 12 & 63));
                                    to += static_cast<char>(0x80 | (c >> 6 & 63)); to += static_cast<char>(0x80 | (c & 63)); }
        }
        bool string(std::string& to)
        {
            if (!take('"')) return false;
            while (p < end && *p != '"')
            {
                if (static_cast<unsigned char>(*p) < 0x20) return false;
                if (*p != '\\') { to += *p++; continue; }
                if (++p == end) return false;
                const char c = *p++;
                static const char from[] = "\"\\/bfnrt", is[] = "\"\\/\b\f\n\r\t";
                if (const char* at = c ? std::char_traits<char>::find(from, 8, c) : nullptr) { to += is[at - from]; continue; }
                uint32_t u = 0, low = 0;
                if (c != 'u' || !hex4(u)) return false;
                if (u >= 0xD800 && u < 0xDC00)
                {
                    if (end - p < 2 || *p++ != '\\' || *p++ != 'u' || !hex4(low) || low < 0xDC00 || low > 0xDFFF) return false;
                    u = 0x10000 + ((u - 0xD800) << 10) + (low - 0xDC00);
                }
                utf8(u, to);
            }
            return p < end && *p++ == '"';
        }
        bool value(Json& out, int depth)
        {
            space();
            if (p == end || depth > 32) return false;
            const char* from = p;
            if (*p == '"')
            {
                out.is_string = true;
                if (!string(out.text)) return false;
                out.raw.assign(from, p);
                return true;
            }
            if (*p == '{' || *p == '[')
            {
                const bool named = *p++ == '{';
                if (take(named ? '}' : ']')) return true;
                do
                {
                    std::string name;
                    Json        one;
                    if (named && !(string(name) && take(':'))) return false;
                    if (!value(one, depth + 1)) return false;
                    if (named) out.has.emplace_back(std::move(name), std::move(one));
                } while (take(','));
                return take(named ? '}' : ']');
            }
            while (p < end && ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') || *p == 'E'
                               || *p == '-' || *p == '+' || *p == '.')) ++p;
            out.raw.assign(from, p);
            return !out.raw.empty();
        }
    };
};

// `s` as a JSON string. A byte that is no UTF-8 becomes a '?': one of them would
// make the whole answer unreadable to the other side.
inline std::string json_text(const std::string& s)
{
    std::string o = "\"";
    for (size_t i = 0; i < s.size();)
    {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == '"' || c == '\\') { o += '\\'; o += s[i++]; continue; }
        if (c == '\n') { o += "\\n"; ++i; continue; }
        if (c == '\t') { o += "\\t"; ++i; continue; }
        if (c < 0x20)  { static const char h[] = "0123456789abcdef"; o += "\\u00"; o += h[c >> 4]; o += h[c & 15]; ++i; continue; }
        const size_t n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
        bool whole = n && i + n <= s.size();
        for (size_t k = 1; whole && k < n; ++k) whole = (static_cast<unsigned char>(s[i + k]) & 0xC0) == 0x80;
        if (!whole) { o += '?'; ++i; continue; }
        o.append(s, i, n);
        i += n;
    }
    return o + "\"";
}

// Takes what one thread prints, and passes on what any other does.
class Said : public std::streambuf
{
public:
    Said(std::string& to, std::ostream& of) : to_(to), of_(of), was_(of.rdbuf(this)) {}
    ~Said() override { of_.rdbuf(was_); }

protected:
    int overflow(int c) override
    {
        const char ch = static_cast<char>(c);
        return c == traits_type::eof() || xsputn(&ch, 1) == 1 ? traits_type::not_eof(c) : traits_type::eof();
    }
    std::streamsize xsputn(const char* s, std::streamsize n) override
    {
        if (std::this_thread::get_id() != mine_) return was_->sputn(s, n);
        to_.append(s, static_cast<size_t>(n));
        return n;
    }
    int sync() override { return std::this_thread::get_id() == mine_ ? 0 : was_->pubsync(); }

private:
    std::string&          to_;
    std::ostream&         of_;
    const std::thread::id mine_ = std::this_thread::get_id();
    std::streambuf* const was_;
};

class Console
{
public:
    // Runs lines and says whether they all ran.
    using Run = std::function<bool(const std::string& lines)>;

    // `out` is where the answers go, and `stop` ends lines that `run` is in.
    Console(int out, ETCS::SignalFlag* stop, Run run) : out_(out), stop_(stop), run_(std::move(run)) {}
    ~Console()
    {
        if (!reader_.joinable()) return;
        answer(true);                  // a line that ended the prompt is still answered
        ::close(wake_[1]);
        reader_.join();
        ::close(wake_[0]);
    }

    // The prompt is not this shell's any more. True when the caller is the
    // console's own thread and may take it down; any other ends the read.
    bool leave()
    {
        if (std::this_thread::get_id() == at_ || !reader_.joinable()) return true;
        left_.store(true, std::memory_order_release);
        ETCS::Cross();
        return false;
    }

    // The next line for the prompt. Asking for it is the answer to the one
    // before: everything printed since, and the prompt.
    bool read_line(const std::string& prompt, const ETCS::SignalContext& ctx, std::string& line)
    {
        if (!reader_.joinable())
        {
            if (::pipe2(wake_, O_CLOEXEC) != 0) return false;
            at_   = std::this_thread::get_id();
            cout_ = std::make_unique<Said>(said_, std::cout);
            cerr_ = std::make_unique<Said>(said_, std::cerr);
            reader_ = std::thread([this] { listen(); });
        }
        said_ += prompt;
        answer(true);
        for (;;)
        {
            const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
            if (ctx.isInterrupted() || ctx.isTerminated() || left_.load(std::memory_order_acquire)) return false;
            if (!next()) { ETCS::WaitCrossing(seen); continue; }
            if (!open_.lines) { line = open_.text; return true; }
            answer(run_(open_.text));
        }
    }

private:
    struct Call { std::string id, text; bool lines = false; };

    // What a Ctrl-C raises while `c` runs.
    ETCS::SignalFlag* ends(const Call& c) const { return c.lines ? stop_ : ETCS::RootSignalContext().interrupt; }

    // The end of a long answer, since that is where a script says why it
    // stopped. A small model on a small card reads every byte of it.
    static constexpr size_t MOST = 4000;

    bool next()
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (calls_.empty()) return false;
        open_ = std::move(calls_.front());
        calls_.pop_front();
        said_.clear();
        return true;
    }

    void answer(bool ok)
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (open_.id.empty()) return;
        // A stop that came as the call ended is not the next one's.
        if (cancelled_) if (ETCS::SignalFlag* f = ends(open_)) f->store(0, std::memory_order_release);
        if (said_.size() > MOST)
            said_ = "[the first " + std::to_string(said_.size() - MOST) + " bytes are left out]\n" + said_.substr(said_.size() - MOST);
        if (!cancelled_)
            send("{\"jsonrpc\":\"2.0\",\"id\":" + open_.id + ",\"result\":{\"content\":[{\"type\":\"text\",\"text\":"
                 + json_text(said_) + "}],\"isError\":" + (ok ? "false" : "true") + "}}\n");
        open_      = Call{};
        cancelled_ = false;
    }

    // Under mu_.
    void send(const std::string& s)
    {
        for (size_t off = 0; off < s.size();)
        {
            const ssize_t n = ETCS::fdio::write(out_, s.data() + off, s.size() - off);
            if (n > 0) off += static_cast<size_t>(n);
            else if (n == 0 || errno != EINTR) return;
        }
    }
    void reply(const std::string& id, const std::string& what)
    {
        std::lock_guard<std::mutex> lock(mu_);
        send("{\"jsonrpc\":\"2.0\",\"id\":" + (id.empty() ? std::string("null") : id) + "," + what + "}\n");
    }
    void refuse(const std::string& id, int code, const std::string& why)
    { reply(id, "\"error\":{\"code\":" + std::to_string(code) + ",\"message\":" + json_text(why) + "}"); }

    // ── the reading thread ──────────────────────────────────────────────────

    void listen()
    {
        pollfd      p[2] = { { STDIN_FILENO, POLLIN, 0 }, { wake_[0], POLLIN, 0 } };
        std::string got;
        char        chunk[4096];
        for (;;)
        {
            if (::poll(p, 2, -1) < 0) { if (errno == EINTR) continue; break; }
            if (p[1].revents) return;   // the console is being taken down
            const ssize_t n = ::read(STDIN_FILENO, chunk, sizeof chunk);
            if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
            if (n <= 0) break;
            got.append(chunk, static_cast<size_t>(n));
            size_t from = 0;
            for (size_t nl; (nl = got.find('\n', from)) != std::string::npos; from = nl + 1) hear(got.substr(from, nl - from));
            got.erase(0, from);
        }
        // Nobody is there any more: what a closed terminal does.
        if (ETCS::SignalFlag* end = ETCS::RootSignalContext().terminate) end->store(1, std::memory_order_release);
    }

    void hear(const std::string& message)
    {
        if (message.find_first_not_of(" \t\r") == std::string::npos) return;
        Json m;
        if (!Json::read(message, m)) { refuse("", -32700, "not JSON"); return; }
        const std::string& id     = m["id"].raw;
        const std::string& method = m["method"].text;
        const Json&        params = m["params"];
        if (id.empty())
        {
            if (method == "notifications/cancelled") cancel(params["requestId"].raw);
            else if (method.empty()) refuse("", -32600, "not a request");
            return;
        }
        if (method.empty()) return;   // an answer, and nothing was asked
        if (method == "ping") { reply(id, "\"result\":{}"); return; }
        if (method == "initialize")
        {
            const std::string& asked = params["protocolVersion"].text;
            const bool known = asked == "2024-11-05" || asked == "2025-06-18";
            reply(id, "\"result\":{\"protocolVersion\":" + json_text(known ? asked : "2025-11-25")
                      + ",\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"etcs\",\"version\":\"experimental\"}}");
            return;
        }
        if (method == "tools/list")
        {
            reply(id, R"j("result":{"tools":[)j"
                R"j({"name":"run","description":"Run lines of an ETCS script, one statement to a line. Stops at the first that fails. Names stay for later calls. Example: spawn ShellProvider::Shell a\na.Report() A wrong action name answers with the right ones.",)j"
                R"j("inputSchema":{"type":"object","properties":{"lines":{"type":"string"}},"required":["lines"]}},)j"
                R"j({"name":"prompt","description":"Type one line at the ETCS prompt and see the next screen. A module's name or number lists its tags, a tag its instances, an instance its actions. back goes up, jobs lists what is detached.",)j"
                R"j("inputSchema":{"type":"object","properties":{"line":{"type":"string"}},"required":["line"]}}]})j");
            return;
        }
        if (method != "tools/call") { refuse(id, -32601, "no method " + method); return; }
        const std::string& tool = params["name"].text;
        if (tool != "run" && tool != "prompt") { refuse(id, -32602, "no tool " + tool); return; }
        const Json& said = params["arguments"][tool == "run" ? "lines" : "line"];
        if (!said.is_string) { refuse(id, -32602, tool + (tool == "run" ? " needs lines" : " needs line")); return; }
        if (tool == "prompt" && said.text.find('\n') != std::string::npos) { refuse(id, -32602, "prompt takes one line"); return; }
        {
            std::lock_guard<std::mutex> lock(mu_);
            calls_.push_back(Call{ id, said.text, tool == "run" });
        }
        ETCS::Cross();   // a line from outside, and what the console sleeps on
    }

    void cancel(const std::string& id)
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (id.empty()) return;
        for (auto c = calls_.begin(); c != calls_.end(); ++c)
            if (c->id == id) { calls_.erase(c); return; }
        if (open_.id != id) return;
        cancelled_ = true;
        if (ETCS::SignalFlag* f = ends(open_)) f->store(1, std::memory_order_release);
    }

    const int               out_;
    ETCS::SignalFlag* const stop_;
    const Run               run_;

    std::string           said_;     // the console's thread only
    std::unique_ptr<Said> cout_, cerr_;

    std::mutex        mu_;           // the calls, and what is written to out_
    std::deque<Call>  calls_;
    Call              open_;         // changed by the console's thread only
    bool              cancelled_ = false;
    std::atomic<bool> left_{false};
    std::thread::id   at_;           // the console's thread
    int               wake_[2] = { -1, -1 };
    std::thread       reader_;
};

// The process has one console, so it has one of these, or none.
inline std::unique_ptr<Console>& console() { static std::unique_ptr<Console> c; return c; }

} // namespace mcp
} // namespace lsh

#endif // MCPCONSOLE_H__
