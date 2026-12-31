#ifndef NETWORKPROVIDER_DNSRESOLVER_H__
#define NETWORKPROVIDER_DNSRESOLVER_H__
#include "../../../ontology.h"
#include "Stranger.h"

#include <arpa/inet.h>

#include <atomic>
#include <cctype>
#include <cstdint>
#include <memory>
#include <mutex>
#include <set>
#include <string>

/*
 * DnsResolver -- a name server this runtime asks what a name points at: one
 * Foreign relation, spoken to in DNS.
 *
 *     spawn NetworkProvider::DnsResolver names
 *     names.Open(dns://9.9.9.9)
 *
 * ONE QUESTION IS ONE NAME (Exchange):
 *
 *     question   <name> [A | AAAA]
 *     answer     its addresses, sorted, a space between them
 *
 * True with an empty answer means the server says the name has no such address.
 * False means it is not known: the server is not there, will not say, or only
 * points at another server or another name. The two are never taken for each
 * other.
 *
 * WHICH SERVER MATTERS. One that looks names up for others answers from its
 * memory for as long as a record allows. The name's own server (`dig NS
 * example.org`) says what the record is now.
 *
 * OVER TCP, which every name server takes (RFC 7766): a question that is lost
 * is the kernel's to send again, so nothing here has a clock for it. The answer
 * is not signed: it is what that server, or someone on the way to it, says.
 *
 * [Foreign, Gate, Lifecycle]. It lands on nothing, as HttpsOrigin does. The
 * dial is bounded as a link's is (WebSocket.h), and after it a wait lasts until
 * the server answers, a signal ends it, or this is deleted.
 */
class DnsResolver : public ForeignBase<DnsResolver>, public GateBase<DnsResolver>, public LifecycleBase<DnsResolver>
{
public:
    WIRE_TYPE_IDENTITY(DnsResolver);

    // dns://<server>[:port]
    bool OpenConcrete(const ETCS::Buffer& config)
    {
        ETCS::Buffer in = config;
        std::string  url;
        in >> url;
        etcs_ws::Url at;
        if (url.compare(0, 6, "dns://") != 0 || url.find('/', 6) != std::string::npos
            || !etcs_ws::Url::parse("ws://" + url.substr(6), at))
        { ETCS_LOG("DnsResolver", "Open: a name server is dns://server[:port]."); return false; }
        const std::string host = url.substr(6);
        if (host.find(':', host[0] == '[' ? host.find(']') : 0) == std::string::npos) at.port = "53";
        { std::lock_guard<std::mutex> l(mu_); server_ = at; }
        open_ = true;
        Establish();
        return true;
    }
    bool CloseConcrete()        { open_ = false; return true; }
    bool IsOpenConcrete() const { return open_; }

    // ── Relational / Kinship: there is no surface to stand in for it ────────
    ETCS::Buffer TargetsConcrete() const { return ETCS::Buffer(""); }
    bool ApplyConcrete(ETCS::Entity&, ETCS::SignalContext) { return false; }

    ETCS::Buffer SpeaksConcrete() const { return ETCS::Buffer("dns"); }

    bool ExchangeConcrete(const ETCS::NBuffer& question, ETCS::NBuffer& answer, ETCS::SignalContext ctx)
    {
        answer.reset();
        if (!open_) return false;
        const std::string q(question.buf, question.written);
        const size_t      sp   = std::min(q.find(' '), q.size());
        const std::string name = q.substr(0, sp), kind = sp < q.size() ? q.substr(sp + 1) : "A";
        std::string       asked, why, text;
        if ((kind != "A" && kind != "AAAA") || !encode(name, kind == "A" ? kA : kAAAA, asked))
        { ETCS_LOG("DnsResolver", "not a question: <name> [A | AAAA]"); return false; }
        etcs_ws::Url server;
        { std::lock_guard<std::mutex> l(mu_); server = server_; }
        // A Delete of this raises the scope, and waits for it.
        const ETCS::ScopeTag scope(this, "Exchange", ctx);

        std::string           reply;
        std::set<std::string> found;
        if (!ask(server, asked, scope.ctx(), reply, why) || !read(reply, asked, found, why))
        { ETCS_LOG("DnsResolver", name << ": " << why); return false; }
        for (const std::string& a : found) text += (text.empty() ? "" : " ") + a;
        return answer.writeRaw(text.data(), text.size());
    }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "NetworkProvider:DnsResolver", this }(); }

private:
    static constexpr uint16_t kA = 1, kCNAME = 5, kAAAA = 28, kIN = 1;
    static constexpr size_t   kHead = 12;

    static void     add16(std::string& s, uint16_t v) { s += static_cast<char>(v >> 8); s += static_cast<char>(v & 0xFF); }
    static uint8_t  at8(const std::string& s, size_t i)  { return static_cast<uint8_t>(s[i]); }
    static uint16_t at16(const std::string& s, size_t i) { return static_cast<uint16_t>(at8(s, i) << 8 | at8(s, i + 1)); }

    // One question under a number no one can guess: the message, without its
    // length.
    static bool encode(std::string name, uint16_t kind, std::string& m)
    {
        if (!name.empty() && name.back() == '.') name.pop_back();
        uint16_t id = 0;
        if (name.empty() || name.size() > 253 || !etcs_ws::random_bytes(&id, sizeof id)) return false;
        add16(m, id);
        add16(m, 0x0100);                                 // look it up for us, if you do that
        add16(m, 1); add16(m, 0); add16(m, 0); add16(m, 0);
        for (size_t at = 0; at <= name.size(); )
        {
            const size_t dot = std::min(name.find('.', at), name.size()), n = dot - at;
            if (n == 0 || n > 63) return false;
            m += static_cast<char>(n);
            for (; at < dot; ++at)
            {
                if (!std::isalnum(static_cast<unsigned char>(name[at])) && name[at] != '-' && name[at] != '_') return false;
                m += name[at];
            }
            ++at;
        }
        m += '\0';
        add16(m, kind); add16(m, kIN);
        return true;
    }

    static bool ask(const etcs_ws::Url& server, const std::string& asked, const ETCS::SignalContext& ctx,
                    std::string& reply, std::string& why)
    {
        auto bell = std::make_shared<etcs_link::Bell>();
        etcs_link::Watch raised(ctx, bell);
        const int fd = etcs_ws::connect_tcp(server, *bell, why);
        if (fd < 0) return false;
        etcs_ws::PlainSocket wire(fd);
        std::string framed;
        add16(framed, static_cast<uint16_t>(asked.size()));
        if (!etcs_stranger::put(wire, *bell, framed + asked, why)) return false;
        while (reply.size() < 2 || reply.size() < 2u + at16(reply, 0))
        {
            const etcs_stranger::Came came = etcs_stranger::more(wire, *bell, reply, why);
            if (came == etcs_stranger::Came::End) why = "the server closed before its answer was whole";
            if (came != etcs_stranger::Came::Bytes) return false;
        }
        reply = reply.substr(2, at16(reply, 0));
        return true;
    }

    // Past a name, as written or pointing at one before it. 0: it does not end.
    static size_t past_name(const std::string& m, size_t at)
    {
        while (at < m.size())
        {
            const uint8_t n = at8(m, at);
            if (n == 0) return at + 1;
            if ((n & 0xC0) == 0xC0) return at + 2;
            if (n & 0xC0) return 0;
            at += 1u + n;
        }
        return 0;
    }
    static bool read(const std::string& m, const std::string& asked, std::set<std::string>& found, std::string& why)
    {
        why = "not an answer to what was asked";
        if (m.size() < kHead || at16(m, 0) != at16(asked, 0) || (at16(m, 2) & 0xFA00) != 0x8000) return false;
        const uint16_t flags = at16(m, 2);
        const bool     own = flags & 0x0400, looks_up = flags & 0x0080;
        const unsigned code = flags & 0xF;
        if (code != 0 && code != 3) { why = "the server will not say (" + std::to_string(code) + ")"; return false; }
        if (m.size() < asked.size() || at16(m, 4) != 1) return false;
        for (size_t i = kHead; i < asked.size(); ++i)
            if (std::tolower(at8(m, i)) != std::tolower(at8(asked, i))) return false;

        const uint16_t kind  = at16(asked, asked.size() - 4);
        bool           alias = false;
        size_t         at    = asked.size();
        for (unsigned left = at16(m, 6); left; --left)
        {
            at = past_name(m, at);
            if (!at || at + 10 > m.size()) return false;
            const uint16_t is = at16(m, at), cls = at16(m, at + 2), n = at16(m, at + 8);
            at += 10;
            if (at + n > m.size()) return false;
            alias = alias || is == kCNAME;
            if (is == kind && cls == kIN)
            {
                char text[INET6_ADDRSTRLEN];
                if (n != (kind == kA ? 4 : 16) || !::inet_ntop(kind == kA ? AF_INET : AF_INET6, m.data() + at, text, sizeof text)) return false;
                found.insert(text);
            }
            at += n;
        }
        // No address: only from the name's own server, or one that has looked
        // it up to the end, does that say there is none.
        if (found.empty() && !looks_up && (!own || alias))
        { why = alias ? "an alias, and the server does not say for what" : "not that server's to say"; return false; }
        why.clear();
        return true;
    }

    mutable std::mutex mu_;
    etcs_ws::Url       server_;
    std::atomic<bool>  open_{ false };
};

#endif // NETWORKPROVIDER_DNSRESOLVER_H__
