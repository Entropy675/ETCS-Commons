#ifndef NETWORKPROVIDER_MAILRELAY_H__
#define NETWORKPROVIDER_MAILRELAY_H__
#include "../../../ontology.h"
#include "Stranger.h"

#include "mbedtls/base64.h"

#include <atomic>
#include <ctime>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

/*
 * MailRelay -- the mail server this runtime hands its mail to: one Foreign
 * relation, spoken to in SMTP.
 *
 *     spawn ShellProvider::SecretPrompt mail_password
 *     mail_password.Ask(mail password)
 *     spawn NetworkProvider::MailRelay mail
 *     mail.SetSender('no-reply@example.org' Example)
 *     mail.Open(smtps://smtp.example.org 'no-reply@example.org' @mail_password)
 *     accounts.Letters() -> mail.Post()
 *
 * ALWAYS UNDER TLS, with the relay's certificate checked: smtps:// (465 unless
 * said) is TLS from the first byte, smtp:// (587) is raised to it by STARTTLS
 * and given up if the relay will not.
 *
 * THE PASSWORD IS NOT KEPT HERE. Open names a Private that holds it, and each
 * mail asks it again, at the socket. So nothing about who signs in is written
 * in this module or in its state.
 *
 * ONE QUESTION IS ONE MAIL (Exchange):
 *
 *     <to> \n <subject> \n <RID of a Private, or 0> \n <body>
 *
 * The answer is the relay's last word, and true means it took the mail. Where
 * the body says {code}, what that Private reveals is put in as it is written to
 * the wire, so no code is in a question.
 *
 * Post takes the RIDs that Accounts.Letters produces, asks each Letter what to
 * send, and tells it how that went.
 *
 * [Foreign, Gate, Lifecycle]. A mail server has no surface to mirror, so the
 * relation lands on nothing. Nothing here has a clock of its own: the dial and
 * the handshake are bounded as a link's are (WebSocket.h), and after them a
 * signal ends a wait for the relay.
 */
class MailRelay : public ForeignBase<MailRelay>, public GateBase<MailRelay>, public LifecycleBase<MailRelay>
{
public:
    WIRE_TYPE_IDENTITY(MailRelay);

    bool SetSender(const std::string& address, const std::string& name)
    {
        if (!address_like(address) || name.size() > 100 || !printable(name) || name.find_first_of("\"\\") != std::string::npos) return false;
        std::lock_guard<std::mutex> l(mu_);
        from_ = address;
        name_ = name;
        return true;
    }
    // A certificate to trust besides the system's: a relay of one's own.
    bool Trust(const std::string& pem)
    {
        std::lock_guard<std::mutex> l(mu_);
        trust_ = pem;
        return !pem.empty();
    }

    // <url> [<user> <Private holding the password>]
    bool OpenConcrete(const ETCS::Buffer& config)
    {
        ETCS::Buffer in = config;
        std::string  url, user;
        ETCS::RID    secret = 0;
        in >> url >> user >> secret;
        const bool tls = url.compare(0, 8, "smtps://") == 0;
        if (!tls && url.compare(0, 7, "smtp://") != 0) { ETCS_LOG("MailRelay", "Open: an address is smtps://host[:port] or smtp://host[:port]."); return false; }
        const std::string at = url.substr(tls ? 8 : 7);
        etcs_ws::Url u;
        if (at.find('/') != std::string::npos || !etcs_ws::Url::parse("ws://" + at, u)) { ETCS_LOG("MailRelay", "Open: not a host: " << at); return false; }
        const size_t close = at[0] == '[' ? at.find(']') : 0;
        if (at.find(':', close == std::string::npos ? 0 : close) == std::string::npos) u.port = tls ? "465" : "587";
        if (!user.empty() && (!secret || !printable(user))) { ETCS_LOG("MailRelay", "Open: a user needs the Private that holds its password."); return false; }
        {
            std::lock_guard<std::mutex> l(mu_);
            if (from_.empty()) { ETCS_LOG("MailRelay", "Open: SetSender first."); return false; }
            relay_ = u; tls_ = tls; user_ = user; secret_ = secret;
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

    ETCS::Buffer SpeaksConcrete() const { return ETCS::Buffer("smtp"); }

    bool ExchangeConcrete(const ETCS::NBuffer& question, ETCS::NBuffer& answer, ETCS::SignalContext ctx)
    {
        const std::string q(question.buf, question.written);
        const size_t a = q.find('\n'), b = a == std::string::npos ? a : q.find('\n', a + 1),
                     c = b == std::string::npos ? b : q.find('\n', b + 1);
        if (c == std::string::npos || !open_) return false;
        const std::string to = q.substr(0, a), subject = q.substr(a + 1, b - a - 1);
        const ETCS::RID   fill = std::strtoull(q.c_str() + b + 1, nullptr, 10);
        std::string body = q.substr(c + 1);
        if (!address_like(to) || !printable(subject)) { ETCS_LOG("MailRelay", "not a mail: its address or its subject."); return false; }

        Said said;
        const bool taken = post(to, subject, body, fill, ctx, said);
        if (!said.line.empty()) answer.writeString(said.line.c_str());
        if (!taken) ETCS_LOG("MailRelay", "not sent: " << said.why << (said.line.empty() ? std::string() : " (" + said.line + ")"));
        return taken;
    }

    // One letter of Accounts: read it, send it, and tell it how that went.
    void Post(ETCS::RID letter, const ETCS::SignalContext& ctx)
    {
        std::string to, subject, body;
        {
            ETCS::LifetimeHold h = ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), letter);
            if (!h || !is_letter(*h.get())) return;            // written again since, or not a letter
            to      = asked(*h.get(), "Letter.To");
            subject = asked(*h.get(), "Letter.Subject");
            body    = asked(*h.get(), "Letter.Body");
        }
        std::unique_ptr<ETCS::NBuffer> q(new ETCS::NBuffer()), a(new ETCS::NBuffer());
        const std::string text = to + "\n" + subject + "\n"
                               + std::to_string(body.find("{code}") == std::string::npos ? 0 : letter) + "\n" + body;
        const bool taken = text.size() < ETCS::NBuffer::bufsize && q->writeString(text.c_str()) && Exchange(*q, *a, ctx);
        ETCS::Entity* l = ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), letter);
        if (!l || !is_letter(*l)) return;
        ETCS::Buffer how;
        how.writeString(taken ? "1" : "0");
        // Told even while this stream is being ended: a letter not heard of
        // again would wait for the next start.
        l->call(ETCS::Buffer("Letter.Sent"), how, ETCS::SignalContext{});
    }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "NetworkProvider:MailRelay", this }(); }

private:
    struct Said { std::string why, line; };
    using Came = etcs_stranger::Came;

    static bool is_letter(ETCS::Entity& e) { return e.getSourceTag() == ETCS::Buffer("Letter"); }
    static std::string asked(ETCS::Entity& e, const char* verb)
    {
        ETCS::Buffer io;
        e.call(ETCS::Buffer(verb), io, ETCS::SignalContext{});
        return io.toString();
    }

    static bool printable(const std::string& s)
    { for (unsigned char c : s) if (c < ' ' || c > '~') return false; return true; }
    // Plain characters and one '@': nothing that could end a line of SMTP.
    static bool address_like(const std::string& a)
    {
        size_t ats = 0;
        for (unsigned char c : a)
        {
            if (!(std::isalnum(c) || std::strchr("._-+@", c)) || !c) return false;
            ats += c == '@';
        }
        return a.size() >= 3 && a.size() <= 254 && ats == 1 && a.front() != '@' && a.back() != '@';
    }
    static std::string base64(const std::string& s)
    {
        std::string out((s.size() + 2) / 3 * 4 + 1, '\0');
        size_t n = 0;
        if (mbedtls_base64_encode(reinterpret_cast<unsigned char*>(&out[0]), out.size(), &n,
                                  reinterpret_cast<const unsigned char*>(s.data()), s.size()) != 0) return {};
        out.resize(n);
        return out;
    }

    // One conversation's wire: plain until raise(), TLS after.
    struct Talk
    {
        etcs_link::Bell&                 bell;
        std::unique_ptr<etcs_ws::Socket> wire;
        std::string                      ahead;     // read, not yet taken

        // One reply, every line of it: its code, or 0.
        int reply(std::vector<std::string>& lines, std::string& why)
        {
            lines.clear();
            while (lines.size() < 64)
            {
                const size_t end = ahead.find("\r\n");
                if (end != std::string::npos)
                {
                    const std::string line = ahead.substr(0, end);
                    ahead.erase(0, end + 2);
                    if (line.size() < 3 || !std::isdigit(static_cast<unsigned char>(line[0]))) break;
                    lines.push_back(line);
                    if (line.size() > 3 && line[3] == '-') continue;
                    return std::atoi(line.substr(0, 3).c_str());
                }
                if (ahead.size() > 4096) break;
                const Came came = etcs_stranger::more(*wire, bell, ahead, why);
                if (came == Came::End) why = "the connection closed";
                if (came != Came::Bytes) return 0;
            }
            why = "not a mail server's answer";
            return 0;
        }
        // Says `line` (nothing, for the greeting) and wants a `want`xx back.
        bool step(const std::string& line, int want, const char* what, Said& said, std::vector<std::string>* lines = nullptr)
        {
            std::vector<std::string> got;
            std::string why;
            if (!line.empty() && !etcs_stranger::put(*wire, bell, line + "\r\n", why)) { said.why = std::string(what) + ": " + why; return false; }
            const int code = reply(got, why);
            if (code) said.line = got.back();
            if (code / 100 != want) { said.why = std::string(what) + (why.empty() ? " was refused" : ": " + why); return false; }
            if (lines) *lines = got;
            return true;
        }
    };

    bool post(const std::string& to, const std::string& subject, std::string& body, ETCS::RID fill,
              const ETCS::SignalContext& ctx, Said& said)
    {
        etcs_ws::Url relay;
        std::string  from, name, user, trust;
        ETCS::RID    secret = 0;
        bool         tls = true;
        {
            std::lock_guard<std::mutex> l(mu_);
            relay = relay_; tls = tls_; from = from_; name = name_; user = user_; secret = secret_; trust = trust_;
        }
        auto bell = std::make_shared<etcs_link::Bell>();
        etcs_link::Watch raised(ctx, bell);

        const int fd = etcs_ws::connect_tcp(relay, *bell, said.why);
        if (fd < 0) return false;
        Talk talk{ *bell, nullptr, {} };
        const std::string hello = "EHLO " + from.substr(from.find('@') + 1);
        std::vector<std::string> offers;

        if (tls)
        {
            if (!(talk.wire = etcs_stranger::raise(fd, relay.host, trust, *bell, said.why))) return false;
            if (!talk.step("", 2, "the greeting", said)) return false;
        }
        else
        {
            talk.wire = std::make_unique<etcs_ws::PlainSocket>(fd);
            if (!talk.step("", 2, "the greeting", said) || !talk.step(hello, 2, "EHLO", said)
                || !talk.step("STARTTLS", 2, "STARTTLS", said)) return false;
            // Anything that came behind the answer was not under TLS, and is
            // not taken for what comes after it.
            if (!talk.ahead.empty()) { said.why = "STARTTLS: more came than its answer"; return false; }
            const int same = ::fcntl(fd, F_DUPFD_CLOEXEC, 0);       // the plain wire closes its own
            if (same < 0) { said.why = "no descriptor"; return false; }
            auto under = etcs_stranger::raise(same, relay.host, trust, *bell, said.why);
            if (!under) return false;
            talk.wire = std::move(under);
        }
        if (!talk.step(hello, 2, "EHLO", said, &offers)) return false;

        if (!user.empty())
        {
            ETCS::Buffer pw;
            if (!etcs_stranger::revealed(secret, pw)) { said.why = "the Private holds no password"; return false; }
            bool plain = false, login = false;
            for (const std::string& o : offers)
                if (o.compare(4, 5, "AUTH ") == 0)
                { plain = o.find("PLAIN") != std::string::npos; login = o.find("LOGIN") != std::string::npos; }
            std::string word(pw.buf, pw.written), all, coded;
            etcs_stranger::wipe(pw);
            bool in = false;
            if (plain)
            {
                all = std::string(1, '\0') + user + std::string(1, '\0') + word;
                coded = "AUTH PLAIN " + base64(all);
                in = talk.step(coded, 2, "signing in", said);
            }
            else if (login)
            {
                all = base64(user);
                coded = base64(word);
                in = talk.step("AUTH LOGIN", 3, "signing in", said) && talk.step(all, 3, "signing in", said)
                  && talk.step(coded, 2, "signing in", said);
            }
            else said.why = "the relay offers no AUTH PLAIN or LOGIN";
            etcs_stranger::wipe(word); etcs_stranger::wipe(all); etcs_stranger::wipe(coded);
            if (!in) return false;
        }

        if (!talk.step("MAIL FROM:<" + from + ">", 2, "the sender", said)
            || !talk.step("RCPT TO:<" + to + ">", 2, "the recipient", said)
            || !talk.step("DATA", 3, "DATA", said)) return false;

        if (body.find("{code}") != std::string::npos)
        {
            ETCS::Buffer code;
            if (!fill || !etcs_stranger::revealed(fill, code)) { said.why = "there is no code to put in it"; return false; }
            body.replace(body.find("{code}"), 6, code.buf, code.written);
            etcs_stranger::wipe(code);
        }
        std::string mail = message(from, name, to, subject, body);
        std::string why;
        const bool put = etcs_stranger::put(*talk.wire, *bell, mail, why);
        etcs_stranger::wipe(mail); etcs_stranger::wipe(body);
        if (!put) { said.why = "the mail: " + why; return false; }
        if (!talk.step(".", 2, "the mail", said)) return false;
        Said bye;
        talk.step("QUIT", 2, "QUIT", bye);      // it has the mail, whatever it says now
        return true;
    }

    // Headers and text, every line ended CRLF and a leading dot doubled.
    static std::string message(const std::string& from, const std::string& name, const std::string& to,
                               const std::string& subject, const std::string& body)
    {
        // The stranger requires a date. It is the wall clock's, written to the
        // wire and read nowhere here.
        char when[64] = "";
        const std::time_t now = std::time(nullptr);
        std::tm utc{};
        if (::gmtime_r(&now, &utc)) std::strftime(when, sizeof when, "%a, %d %b %Y %H:%M:%S +0000", &utc);
        uint8_t id[16] = {};
        etcs_ws::random_bytes(id, sizeof id);
        std::string hex;
        for (uint8_t b : id) { hex += "0123456789abcdef"[b >> 4]; hex += "0123456789abcdef"[b & 15]; }

        std::string m = "Date: " + std::string(when) + "\r\n"
                        "From: " + (name.empty() ? from : "\"" + name + "\" <" + from + ">") + "\r\n"
                        "To: " + to + "\r\n"
                        "Subject: " + subject + "\r\n"
                        "Message-ID: <" + hex + "@" + from.substr(from.find('@') + 1) + ">\r\n"
                        "MIME-Version: 1.0\r\n"
                        "Content-Type: text/plain; charset=utf-8\r\n"
                        "Content-Transfer-Encoding: 8bit\r\n"
                        "Auto-Submitted: auto-generated\r\n\r\n";
        bool start = true;
        for (char c : body)
        {
            if (c == '\r') continue;
            if (start && c == '.') m += '.';
            start = c == '\n';
            if (start) m += '\r';
            m += c;
        }
        if (!start) m += "\r\n";
        return m;
    }

    mutable std::mutex mu_;
    etcs_ws::Url       relay_;
    bool               tls_ = true;
    std::string        from_, name_, user_, trust_;
    ETCS::RID          secret_ = 0;
    std::atomic<bool>  open_{ false };
};

#endif // NETWORKPROVIDER_MAILRELAY_H__
