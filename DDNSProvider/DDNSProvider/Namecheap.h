#ifndef DDNSPROVIDER_NAMECHEAP_H__
#define DDNSPROVIDER_NAMECHEAP_H__
#include "../../../ontology.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <memory>
#include <mutex>
#include <string>

#include <arpa/inet.h>

/*
 * Namecheap -- one address record at Namecheap, kept pointed at this machine
 * (their dynamic DNS; IPv4, which is all it takes).
 *
 *     home.Open(www example.org @registrar @names)
 *     home.Update()
 *
 * Open takes the host as Namecheap shows it (`@` for the domain itself), the
 * domain, and the two strangers this asks (ontology/Foreign.h): their service,
 * in HTTPS, and a name server, in DNS. They are wired by the script, and this
 * has no socket of its own (scripts/ddns.etcs).
 *
 * UPDATE is the whole of it: ask the service which address we come from, ask the
 * name server what the record says, and if ours is not in it, send ours. True:
 * the record had it, or the service took it. When either will not say, nothing
 * is sent, so a name server that cannot be reached is never taken for a record
 * that is wrong. A record that is not there is sent too, and Namecheap, which
 * changes only one that is, refuses it.
 *
 * IT RUNS WHEN IT IS CALLED. There is no thread, no interval and no clock here:
 * a timer of the host's calls it (scripts/ddns_update.etcs). Ask the domain's
 * own name server, since any other goes on saying the old address for a while,
 * and each Update until then sends ours again.
 *
 * THE PASSWORD NEVER COMES HERE. The question says {secret:password}, and the
 * HTTPS relation fills that in at the wire from the Private wired to it.
 */
class Namecheap : public GateBase<Namecheap>, public LifecycleBase<Namecheap>
{
public:
    WIRE_TYPE_IDENTITY(Namecheap);

    // <host> <domain> <their service, a Foreign in https> <a name server, one in dns>
    bool OpenConcrete(const ETCS::Buffer& config)
    {
        ETCS::Buffer in = config;
        Record r;
        in >> r.host >> r.domain >> r.service >> r.names;
        if ((r.host != "@" && !name_like(r.host)) || !name_like(r.domain)) { ETCS_LOG("Namecheap", "Open: <host, or @> <domain>"); return false; }
        if (!speaks(r.service, "https") || !speaks(r.names, "dns")) { ETCS_LOG("Namecheap", "Open: it asks two strangers, one in https and one in dns."); return false; }
        { std::lock_guard<std::mutex> l(mu_); record_ = r; }
        open_ = true;
        Establish();
        return true;
    }
    bool CloseConcrete()        { open_ = false; return true; }
    bool IsOpenConcrete() const { return open_; }

    bool Update(const ETCS::SignalContext& ctx)
    {
        if (!open_) return false;
        Record r;
        { std::lock_guard<std::mutex> l(mu_); r = record_; }
        // A Delete of this raises the scope, and waits for it.
        const ETCS::ScopeTag scope(this, "Update", ctx);
        const std::string    name = r.host == "@" ? r.domain : r.host + "." + r.domain;

        std::string ours, listed, said;
        in_addr     v4;
        if (!ask(r.service, "GET /getip", ours, scope.ctx()) || ours.compare(0, 4, "200 ") != 0
            || ::inet_pton(AF_INET, (ours = trimmed(ours.substr(4))).c_str(), &v4) != 1)
        { ETCS_LOG("Namecheap", name << ": our address is not known, nothing is changed."); return false; }
        if (!ask(r.names, name + " A", listed, scope.ctx()))
        { ETCS_LOG("Namecheap", name << ": what the record says is not known, nothing is changed."); return false; }
        if ((" " + listed + " ").find(" " + ours + " ") != std::string::npos) return true;

        if (!ask(r.service, "GET /update?host=" + r.host + "&domain=" + r.domain + "&password={secret:password}&ip=" + ours, said, scope.ctx()))
        { ETCS_LOG("Namecheap", name << ": no answer to sending " << ours << "."); return false; }
        if (said.compare(0, 4, "200 ") != 0 || said.find("<ErrCount>0</ErrCount>") == std::string::npos)
        { ETCS_LOG("Namecheap", name << ": refused " << ours << ": " << reason(said)); return false; }
        ETCS_LOG("Namecheap", name << ": " << (listed.empty() ? "nothing" : listed) << " -> " << ours);
        return true;
    }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "DDNSProvider:Namecheap", this }(); }

private:
    struct Record { std::string host, domain; ETCS::RID service = 0, names = 0; };

    static bool name_like(const std::string& s)
    {
        return !s.empty() && s.size() <= 253
            && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isalnum(c) || c == '-' || c == '.' || c == '_'; });
    }
    static std::string trimmed(const std::string& s)
    {
        const size_t a = s.find_first_not_of(" \r\n\t"), b = s.find_last_not_of(" \r\n\t");
        return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    }
    // Why the service would not: its first error, or the status it gave.
    static std::string reason(const std::string& said)
    {
        const size_t a = said.find("<Err1>"), b = a == std::string::npos ? a : said.find("</Err1>", a);
        std::string  why = b == std::string::npos ? said.substr(0, 3) : said.substr(a + 6, std::min<size_t>(b - a - 6, 120));
        for (char& c : why) if (c < ' ' || c > '~') c = ' ';
        return why;
    }

    static Foreign_* foreign(ETCS::Entity* e)
    { return e ? static_cast<Foreign_*>(e->getInterfacePointer(ETCS::Buffer("Foreign"))) : nullptr; }
    static bool speaks(ETCS::RID rid, const char* language)
    {
        ETCS::LifetimeHold h = ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), rid);
        Foreign_* f = foreign(h.get());
        return f && f->Speaks() == ETCS::Buffer(language);
    }
    // Not under a hold: an answer can be long in coming, and a stranger that is
    // deleted meanwhile ends its own waits.
    static bool ask(ETCS::RID rid, const std::string& question, std::string& answer, const ETCS::SignalContext& ctx)
    {
        std::unique_ptr<ETCS::NBuffer> q(new ETCS::NBuffer()), a(new ETCS::NBuffer());
        q->writeString(question.c_str());
        Foreign_* f = foreign(ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), rid));
        if (!f || !f->Exchange(*q, *a, ctx)) return false;
        answer = a->toString();
        return true;
    }

    std::mutex        mu_;
    Record            record_;
    std::atomic<bool> open_{ false };
};

#endif // DDNSPROVIDER_NAMECHEAP_H__
