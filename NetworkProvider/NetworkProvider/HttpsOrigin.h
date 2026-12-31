#ifndef NETWORKPROVIDER_HTTPSORIGIN_H__
#define NETWORKPROVIDER_HTTPSORIGIN_H__
#include "../../../ontology.h"
#include "Stranger.h"
#include "../picohttpparser/picohttpparser.h"

#include <atomic>
#include <cctype>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <strings.h>
#include <utility>
#include <vector>

/*
 * HttpsOrigin -- one web service elsewhere that this runtime asks things of:
 * one Foreign relation, spoken to in HTTPS.
 *
 *     spawn ShellProvider::SecretPrompt key
 *     key.Ask(api key)
 *     spawn NetworkProvider::HttpsOrigin api
 *     api.Secret(key @key)
 *     api.Header(Authorization 'Bearer {secret:key}')
 *     api.Open(https://api.example.org)
 *
 * ONE QUESTION IS ONE REQUEST (Exchange), on a connection of its own:
 *
 *     question   <METHOD> </path[?query]> [\n <body>]
 *     answer     <status> <body>
 *
 * True means the service answered, whatever its status says; the answer to a
 * redirect is the redirect. False means there is no whole answer, and then the
 * answer is empty: a request that changes something may still have arrived.
 * An answer that ends before its own length says, or that no goodbye under TLS
 * ends where it gave no length, was cut, and is none. So is one that a question's
 * Buffer does not hold.
 *
 * WHO IS ASKED IS FIXED. A question says a path and never a host, and an
 * origin once opened opens again only as the same one. So what a script wires
 * to this goes to that one service: its certificate is checked against its name.
 *
 * SECRETS ARE FILLED AT THE WIRE. {secret:<name>} in a path, a header or a body
 * is what the Private wired under that name holds, asked for at each request
 * and kept by nothing here. It is percent-encoded in a path, and goes as it is
 * elsewhere. A name with nothing behind it stops the request before the dial.
 *
 * [Foreign, Gate, Lifecycle]. A service that is only asked has no surface to
 * mirror, so the relation lands on nothing. Nothing here has a clock of its own:
 * the dial and the handshake are bounded as a link's are (WebSocket.h), and
 * after them a wait lasts until the service answers, a signal ends it, or this
 * is deleted.
 */
class HttpsOrigin : public ForeignBase<HttpsOrigin>, public GateBase<HttpsOrigin>, public LifecycleBase<HttpsOrigin>
{
public:
    WIRE_TYPE_IDENTITY(HttpsOrigin);

    // A certificate to trust besides the system's: a service of one's own.
    bool Trust(const std::string& pem)
    {
        std::lock_guard<std::mutex> l(mu_);
        far_.trust = pem;
        return !pem.empty();
    }
    bool Secret(const std::string& name, ETCS::RID held)
    {
        if (name.empty() || !held || name.find_first_of("{}: ") != std::string::npos) return false;
        std::lock_guard<std::mutex> l(mu_);
        far_.secrets[name] = held;
        return true;
    }
    // Sent with every request. One said again takes the place of the first.
    bool Header(const std::string& name, const std::string& value)
    {
        for (const char* own : { "host", "connection", "content-length", "transfer-encoding" })
            if (::strcasecmp(name.c_str(), own) == 0) { ETCS_LOG("HttpsOrigin", "Header: " << own << " is written here."); return false; }
        if (name.empty() || value.empty() || !printable(value)) return false;
        for (unsigned char c : name) if (!std::isalnum(c) && c != '-') return false;
        std::lock_guard<std::mutex> l(mu_);
        for (auto& h : far_.headers) if (::strcasecmp(h.first.c_str(), name.c_str()) == 0) { h.second = value; return true; }
        far_.headers.emplace_back(name, value);
        return true;
    }

    // https://<host>[:port]
    bool OpenConcrete(const ETCS::Buffer& config)
    {
        ETCS::Buffer in = config;
        std::string  url;
        in >> url;
        if (!url.empty() && url.back() == '/') url.pop_back();
        etcs_ws::Url at;
        if (url.compare(0, 8, "https://") != 0 || url.find_first_of("/?#@", 8) != std::string::npos
            || !etcs_ws::Url::parse("wss://" + url.substr(8), at))
        { ETCS_LOG("HttpsOrigin", "Open: an origin is https://host[:port]."); return false; }
        {
            std::lock_guard<std::mutex> l(mu_);
            if (!far_.at.host.empty() && (far_.at.host != at.host || far_.at.port != at.port))
            { ETCS_LOG("HttpsOrigin", "Open: this is " << far_.at.host << ":" << far_.at.port << ". Another service is another HttpsOrigin."); return false; }
            far_.at = at;
        }
        open_ = true;
        Establish();
        return true;
    }
    bool CloseConcrete()        { open_ = false; return true; }
    bool IsOpenConcrete() const { return open_; }

    // ── Relational / Kinship: there is no surface to stand in for it ────────
    ETCS::Buffer TargetsConcrete() const { return ETCS::Buffer(""); }
    bool ApplyConcrete(ETCS::Entity&, ETCS::SignalContext) { return false; }

    ETCS::Buffer SpeaksConcrete() const { return ETCS::Buffer("https"); }

    bool ExchangeConcrete(const ETCS::NBuffer& question, ETCS::NBuffer& answer, ETCS::SignalContext ctx)
    {
        answer.reset();
        if (!open_) return false;
        Far far;
        { std::lock_guard<std::mutex> l(mu_); far = far_; }
        // A Delete of this raises the scope, and waits for it.
        const ETCS::ScopeTag scope(this, "Exchange", ctx);

        std::string wire, why, body;
        bool        no_body = false;     // the answer to this has none, whatever it says
        int         status  = 0;
        const bool  answered = request(std::string(question.buf, question.written), far, wire, no_body, why)
                            && ask(far, wire, no_body, scope.ctx(), status, body, why);
        etcs_stranger::wipe(wire);
        if (!answered) { ETCS_LOG("HttpsOrigin", far.at.host << ": " << why); return false; }
        body.insert(0, std::to_string(status) + " ");
        return answer.writeRaw(body.data(), body.size());
    }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "NetworkProvider:HttpsOrigin", this }(); }

private:
    struct Far
    {
        etcs_ws::Url                                     at;
        std::string                                      trust;
        std::map<std::string, ETCS::RID>                 secrets;
        std::vector<std::pair<std::string, std::string>> headers;
    };
    static constexpr size_t kHead = 64 * 1024;                     // the longest head taken
    static constexpr size_t kBody = ETCS::NBuffer::bufsize - 5;    // behind "200 " and before a zero

    static bool printable(const std::string& s)
    { for (unsigned char c : s) if (c < ' ' || c == 0x7F) return false; return true; }

    // ── the question, as it goes on the wire ────────────────────────────────

    // The most that `text` can come to with its secrets in it, so that what
    // holds them is never moved and no copy of it is left behind.
    static size_t filled(const std::string& text)
    {
        size_t n = text.size();
        for (size_t at = 0; (at = text.find("{secret:", at)) != std::string::npos; at += 8) n += 3 * ETCS::Buffer::bufsize;
        return n;
    }
    enum class In { Path, Header, Body };
    static bool fill(const std::string& text, In in, const Far& far, std::string& out, std::string& why)
    {
        for (size_t at = 0; at < text.size(); )
        {
            const size_t from = text.find("{secret:", at), to = from == std::string::npos ? from : text.find('}', from);
            if (to == std::string::npos) { out.append(text, at, std::string::npos); break; }
            out.append(text, at, from - at);
            const std::string name = text.substr(from + 8, to - from - 8);
            const auto        it   = far.secrets.find(name);
            ETCS::Buffer      held;
            if (it == far.secrets.end() || !etcs_stranger::revealed(it->second, held)) { why = "nothing holds the secret '" + name + "'"; return false; }
            bool fits = true;
            for (size_t i = 0; i < held.written; ++i)
            {
                const unsigned char c = static_cast<unsigned char>(held.buf[i]);
                if (in == In::Path && !std::isalnum(c) && !(c && std::strchr("-._~", c)))
                { out += '%'; out += "0123456789ABCDEF"[c >> 4]; out += "0123456789ABCDEF"[c & 15]; continue; }
                fits = fits && (in == In::Body || (c >= ' ' && c != 0x7F));
                out += static_cast<char>(c);
            }
            etcs_stranger::wipe(held);
            if (!fits) { why = "the secret '" + name + "' cannot go in a header"; return false; }
            at = to + 1;
        }
        return true;
    }
    static bool request(const std::string& q, const Far& far, std::string& wire, bool& no_body, std::string& why)
    {
        const size_t line = std::min(q.find('\n'), q.size()), sp = q.find(' ');
        const std::string method = q.substr(0, std::min(sp, line));
        const std::string path   = sp < line ? q.substr(sp + 1, line - sp - 1) : std::string();
        const std::string said   = line < q.size() ? q.substr(line + 1) : std::string();
        bool ok = !method.empty() && !path.empty() && path[0] == '/' && method != "CONNECT";
        for (unsigned char c : method) ok = ok && c >= 'A' && c <= 'Z';
        for (unsigned char c : path)   ok = ok && c > ' ' && c < 0x7F;
        if (!ok) { why = "not a question: <METHOD> /path[?query]"; return false; }
        no_body = method == "HEAD";

        std::string head = method + " ", rest = " HTTP/1.1\r\nHost: ";
        rest += far.at.host.find(':') == std::string::npos ? far.at.host : "[" + far.at.host + "]";
        if (far.at.port != "443") rest += ":" + far.at.port;
        rest += "\r\nConnection: close\r\nUser-Agent: ETCS\r\nAccept: */*\r\n";
        size_t most = head.size() + rest.size() + filled(path) + filled(said) + 128;
        bool   typed = false;
        for (const auto& h : far.headers)
        {
            most += h.first.size() + filled(h.second) + 4;
            typed = typed || ::strcasecmp(h.first.c_str(), "content-type") == 0;
        }
        wire.reserve(most);
        wire += head;
        if (!fill(path, In::Path, far, wire, why)) return false;
        wire += rest;
        for (const auto& h : far.headers)
        {
            wire += h.first; wire += ": ";
            if (!fill(h.second, In::Header, far, wire, why)) return false;
            wire += "\r\n";
        }
        if (line < q.size() || method == "POST" || method == "PUT" || method == "PATCH")
        {
            std::string body;
            body.reserve(filled(said));
            const bool whole = fill(said, In::Body, far, body, why);
            if (!said.empty() && !typed) wire += "Content-Type: application/x-www-form-urlencoded\r\n";
            wire += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
            wire += body;
            etcs_stranger::wipe(body);
            return whole;
        }
        wire += "\r\n";
        return true;
    }

    // ── the answer ──────────────────────────────────────────────────────────

    static bool ask(const Far& far, std::string& wire, bool no_body, const ETCS::SignalContext& ctx,
                    int& status, std::string& body, std::string& why)
    {
        auto bell = std::make_shared<etcs_link::Bell>();
        etcs_link::Watch raised(ctx, bell);
        const int fd = etcs_ws::connect_tcp(far.at, *bell, why);
        if (fd < 0) return false;
        const auto tls = etcs_stranger::raise(fd, far.at.host, far.trust, *bell, why);
        if (!tls || !etcs_stranger::put(*tls, *bell, wire, why)) return false;
        etcs_stranger::wipe(wire);

        std::string in;
        bool        chunked = false, sized = false;
        size_t      length  = 0;
        if (!head(*tls, *bell, in, status, chunked, sized, length, why)) return false;
        if (no_body || status == 204 || status == 304) return true;

        const auto more = [&](const char* cut)
        {
            const etcs_stranger::Came came = etcs_stranger::more(*tls, *bell, in, why);
            if (came == etcs_stranger::Came::End) why = cut;
            return came == etcs_stranger::Came::Bytes;
        };
        const char* const kCut = "the connection closed inside the answer";
        const char* const kBig = "the answer is larger than a Buffer";
        if (chunked)
        {
            phr_chunked_decoder d{};
            d.consume_trailer = 1;
            for (;;)
            {
                size_t n = in.size();
                const ssize_t left = phr_decode_chunked(&d, &in[0], &n);
                if (left == -1) { why = "not an answer: its chunks"; return false; }
                if (body.size() + n > kBody) { why = kBig; return false; }
                body.append(in, 0, n);
                if (left >= 0) return true;
                in.clear();
                if (!more(kCut)) return false;
            }
        }
        if (sized && length > kBody) { why = kBig; return false; }
        while (!sized || in.size() < length)
        {
            if (in.size() > kBody) { why = kBig; return false; }
            if (more(kCut)) continue;
            if (sized || !tls->ended()) return false;
            break;
        }
        body = sized ? in.substr(0, length) : std::move(in);
        return true;
    }
    // The answer's head, those that only say "wait" passed over. What came
    // behind it is left in `in`.
    static bool head(etcs_ws::Socket& s, etcs_link::Bell& bell, std::string& in, int& status,
                     bool& chunked, bool& sized, size_t& length, std::string& why)
    {
        for (size_t seen = 0; ; )
        {
            phr_header  h[100];
            size_t      n = 100, words = 0;
            const char* word = nullptr;
            int         minor = 0;
            const int   r = phr_parse_response(in.data(), in.size(), &minor, &status, &word, &words, h, &n, seen);
            if (r == -1 || (r == -2 && in.size() > kHead) || (r > 0 && (status < 100 || status > 999))) { why = "not an answer in HTTP"; return false; }
            if (r == -2)
            {
                seen = in.size();
                const etcs_stranger::Came came = etcs_stranger::more(s, bell, in, why);
                if (came == etcs_stranger::Came::End) why = "the connection closed before the answer";
                if (came != etcs_stranger::Came::Bytes) return false;
                continue;
            }
            if (status < 200 && status != 101) { in.erase(0, static_cast<size_t>(r)); seen = 0; continue; }
            for (size_t i = 0; i < n; ++i)
            {
                const std::string name(h[i].name ? h[i].name : "", h[i].name ? h[i].name_len : 0);
                const std::string value(h[i].value, h[i].value_len);
                if (::strcasecmp(name.c_str(), "transfer-encoding") == 0)
                {
                    if (chunked || ::strcasecmp(value.c_str(), "chunked") != 0) { why = "an answer coded in " + value; return false; }
                    chunked = true;
                }
                if (::strcasecmp(name.c_str(), "content-length") == 0)
                {
                    if (value.empty() || value.size() > 18 || value.find_first_not_of("0123456789") != std::string::npos
                        || (sized && std::stoull(value) != length)) { why = "not an answer: its length"; return false; }
                    sized = true;
                    length = std::stoull(value);
                }
            }
            in.erase(0, static_cast<size_t>(r));
            return true;
        }
    }

    mutable std::mutex mu_;
    Far                far_;
    std::atomic<bool>  open_{ false };
};

#endif // NETWORKPROVIDER_HTTPSORIGIN_H__
