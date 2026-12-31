#ifndef ACCOUNTPROVIDER_MEMBER_H__
#define ACCOUNTPROVIDER_MEMBER_H__
#include "Signer.h"

#include <mutex>
#include <string>
#if defined(__EMSCRIPTEN__)
#include <cstdio>
#include <cstdlib>
#include <emscripten.h>
#endif

/*
 * Member -- a person, on their own side: signs up, in and out at a Desk.
 *
 *     spawn ShellProvider::SecretPrompt typed
 *     spawn AccountProvider::Member me
 *     me.At(@desk example.org)
 *     typed.Ask(password)
 *     me.SignIn('ann@example.org' @typed)
 *
 * A password or a code is named, never written: the argument is a Private that
 * holds it, which gives it up here and is reset. What goes to the desk is what
 * its key signed (Keys.h).
 *
 * THE SITE IS SAID HERE and not asked of the desk, because it is in the salt
 * and in every signature: a desk that lies about where it is gets signatures
 * that are good nowhere.
 *
 * [Gate]: open while signed in. Close signs out. Nothing opens it but SignIn,
 * SignUp, NewPassword and, in a page, Resume.
 *
 * IN A PAGE THE SESSION OUTLIVES A RELOAD: its key and count are kept in the
 * tab's sessionStorage, written before each request goes, and Resume takes them
 * back. The password is kept nowhere. What can read the page can read the key,
 * and the key ends by the same events as any other (Accounts.h).
 *
 * Its child, a Signer, holds the session's key.
 */
class Member : public GateBase<Member>, public LifecycleBase<Member>
{
public:
    WIRE_TYPE_IDENTITY(Member);
    using Key    = etcs_account::Key;
    using Id     = etcs_account::Id;
    using Kind   = etcs_account::Kind;
    using Fields = etcs_account::Fields;

    bool At(ETCS::RID desk, const std::string& site)
    {
        std::lock_guard<std::mutex> l(mu_);
        if (open_ || !desk || site.empty()) return false;
        desk_ = desk; site_ = site;
        return true;
    }
    // From here on it signs in as a loader of that epoch, and not as a page.
    bool Loader(const std::string& epoch)
    {
        std::lock_guard<std::mutex> l(mu_);
        if (open_ || !etcs_account::unhex(epoch, epoch_)) return false;
        kind_ = Kind::Loader;
        return true;
    }

    bool SignIn(const std::string& address_in, ETCS::RID password)
    {
        std::lock_guard<std::mutex> l(mu_);
        const std::string address = etcs_account::normal_address(address_in);
        etcs_account::KeyPair p;
        Signer* s = nullptr;
        if (open_ || address.empty() || !key_of(p, address, password) || !(s = fresh())) return false;
        Fields f;
        f.add(etcs_account::address_hash(site_, address)).add(s->Public()).add(kind_).add(epoch_);
        return entered(ask("SignIn", f, { &p }, s), address);
    }
    bool SignUp(const std::string& address, ETCS::RID code, ETCS::RID password)      { return byCode("SignUp", address, code, password); }
    bool NewPassword(const std::string& address, ETCS::RID code, ETCS::RID password) { return byCode("NewPassword", address, code, password); }
    // True says the desk heard it, and nothing of whether anyone is there.
    bool Forgot(const std::string& address)
    {
        std::lock_guard<std::mutex> l(mu_);
        return send("Forgot", etcs_account::normal_address(address)) == "ok";
    }

    bool SignOut()
    {
        std::lock_guard<std::mutex> l(mu_);
        Signer* s = session();
        if (!open_ || !s) return false;
        Fields f = counted(*s);
        const bool told = ask("SignOut", f, {}, s) == "ok";
        s->Reset();                     // signed out here whether or not the desk heard
        open_ = false;
        forget();
        return told;
    }
    // Ends every other key of the account: for one that was lost.
    bool EndOthers()
    {
        std::lock_guard<std::mutex> l(mu_);
        Signer* s = session();
        if (!open_ || !s) return false;
        Fields f = counted(*s);
        f.add(Key{});
        return ask("EndKey", f, {}, s) == "ok";
    }
    // A loader's key signs in the next epoch's, and ends.
    bool Renew(const std::string& epoch)
    {
        std::lock_guard<std::mutex> l(mu_);
        Signer* s = session();
        Key e;
        etcs_account::KeyPair next;
        if (!open_ || !s || kind_ != Kind::Loader || !etcs_account::unhex(epoch, e) || !next.fresh()) return false;
        Fields f = counted(*s);
        f.add(next.pub()).add(e);
        const auto d = etcs_account::digest(site_, "Renew", f.s);
        f.add(s->sign(d)).add(next.sign(d));
        if (send("Renew", f.s).compare(0, 3, "ok ") != 0) return false;
        ETCS::Buffer seed;
        seed.writeRaw(next.seed().data(), next.seed().size());
        s->Receive(seed);
        etcs_account::mc::crypto_wipe(seed.buf, sizeof seed.buf);
        epoch_ = e;
        count_ = 0;
        return true;
    }
    bool ChangePassword(const std::string& address_in, ETCS::RID now, ETCS::RID next)
    {
        std::lock_guard<std::mutex> l(mu_);
        const std::string address = etcs_account::normal_address(address_in);
        etcs_account::KeyPair p, q;
        Signer* s = session();
        if (!open_ || !s || address.empty() || !key_of(p, address, now) || !key_of(q, address, next)) return false;
        Fields f = counted(*s);
        f.add(q.pub());
        return ask("ChangePassword", f, { &p }, nullptr) == "ok";
    }
    // True says that a code is on its way, if that address can take the account.
    bool NewAddress(const std::string& address_in, ETCS::RID password, const std::string& next_in)
    {
        std::lock_guard<std::mutex> l(mu_);
        const std::string address = etcs_account::normal_address(address_in), next = etcs_account::normal_address(next_in);
        Signer* s = session();
        ETCS::Buffer typed;
        if (!open_ || !s || address.empty() || next.empty() || !typed_in(password, typed)) return false;
        etcs_account::KeyPair p, q;
        p.from_password(site_, address, typed.buf, typed.written);
        q.from_password(site_, next, typed.buf, typed.written);
        etcs_account::mc::crypto_wipe(typed.buf, sizeof typed.buf);
        Fields f = counted(*s);
        f.add(q.pub()).raw(next.data(), next.size());
        const bool asked = ask("NewAddress", f, { &p }, nullptr) == "ok";
        if (asked) { next_ = next; keep(); }
        return asked;
    }
    bool ConfirmAddress(ETCS::RID code)
    {
        std::lock_guard<std::mutex> l(mu_);
        etcs_account::KeyPair c;
        if (!code_of(c, code)) return false;
        Fields f;
        f.raw(c.pub().data(), sizeof(Id));
        const bool moved = ask("ConfirmAddress", f, { &c }, nullptr) == "ok";
        if (moved && !next_.empty()) { address_ = next_; next_.clear(); keep(); }
        return moved;
    }
    // The account's id while signed in, or nothing.
    std::string Who() const { std::lock_guard<std::mutex> l(mu_); return open_ ? who_ : std::string(); }
    // The address signed in with, or nothing.
    std::string Address() const { std::lock_guard<std::mutex> l(mu_); return open_ ? address_ : std::string(); }

    // What lets a link into a room as this account (NetworkProvider/LinkHub.h):
    // the session key and its signature over the site, in hex. Only for an
    // address at this site, so that a script can't hand it to another server.
    std::string Token(const std::string& url) const
    {
        std::lock_guard<std::mutex> l(mu_);
        return host_is_site(url, site_) ? token() : std::string();
    }
    // The same for the page's own cookie, which the browser sends nowhere else.
    std::string PageToken() const { std::lock_guard<std::mutex> l(mu_); return token(); }

    // The names of the modules this account owns, with a space between.
    std::string Owned()
    {
        std::lock_guard<std::mutex> l(mu_);
        std::string all;
        owned(all);
        return all;
    }

    // In a page: the session this tab kept, if the desk still takes it. One it
    // refuses is forgotten; one it can't be asked about is kept, unproven.
    bool Resume()
    {
        std::lock_guard<std::mutex> l(mu_);
#if defined(__EMSCRIPTEN__)
        if (open_ || site_.empty() || !load()) return false;
        std::string all;
        if (owned(all) != "refused") return true;
        if (Signer* s = session()) s->Reset();
        open_ = false;
        who_.clear();
        address_.clear();
        forget();
        return false;
#else
        return false;
#endif
    }

    bool OpenConcrete(const ETCS::Buffer&) { return IsOpenConcrete(); }
    bool CloseConcrete()                   { SignOut(); return true; }
    bool IsOpenConcrete() const            { std::lock_guard<std::mutex> l(mu_); return open_; }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "AccountProvider:Member", this }(); }

private:
    // The Private's material, which is reset once it has been taken.
    static bool taken(ETCS::RID secret, ETCS::Buffer& out)
    {
        ETCS::LifetimeHold h = ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), secret);
        void* p = h ? h.get()->getInterfacePointer(ETCS::Buffer("Private")) : nullptr;
        void* e = h ? h.get()->getInterfacePointer(ETCS::Buffer("Ephemeral")) : nullptr;
        if (!p || !e) { ETCS_LOG("Member", "RID:" << secret << " is not a Private."); return false; }
        const bool ok = static_cast<Private_*>(p)->Reveal(out);
        static_cast<Ephemeral_*>(e)->Reset();
        return ok;
    }
    static bool host_is_site(const std::string& url, const std::string& site)
    {
        const size_t at = url.find("://");
        if (at == std::string::npos) return false;
        std::string host = url.substr(at + 3, url.find('/', at + 3) - (at + 3));
        const size_t colon = host.rfind(':');
        if (colon != std::string::npos && host.find(']', colon) == std::string::npos) host.erase(colon);
        const auto loop = [](const std::string& h) { return h == "localhost" || h == "127.0.0.1" || h == "[::1]"; };
        return host == site || (loop(host) && loop(site));
    }
    std::string token() const
    {
        const Signer* s = const_cast<Member*>(this)->session();
        if (!open_ || !s) return {};
        const Key key = s->Public();
        Fields f;
        f.add(key);
        const auto sig = s->sign(etcs_account::digest(site_, "Enter", f.s));
        return etcs_account::hex(key) + etcs_account::hex(sig.data(), sig.size());
    }
    // Asks the desk for what is owned, a part at a time. The desk's last word:
    // "ok", "refused", or what it said instead.
    std::string owned(std::string& all)
    {
        uint64_t from = 0;
        for (int part = 0; part < 64; ++part)
        {
            Signer* s = session();
            if (!open_ || !s) return "refused";
            Fields f = counted(*s);
            f.add(from);
            const std::string said = ask("Owned", f, {}, s);
            if (said.compare(0, 3, "ok ") != 0) return said;
            const size_t space = said.find(' ', 3);
            if (space != std::string::npos) all += (all.empty() ? "" : " ") + said.substr(space + 1);
            from = std::strtoull(said.c_str() + 3, nullptr, 10);
            if (!from) break;
        }
        return "ok";
    }

    // The tab's own store: <seed> <count> <account> <address> [<next address>].
    void keep() const
    {
#if defined(__EMSCRIPTEN__)
        const Signer* s = const_cast<Member*>(this)->session();
        ETCS::Buffer seed;
        if (!open_ || !s || !s->Reveal(seed)) return;
        std::string row = etcs_account::hex(reinterpret_cast<const uint8_t*>(seed.buf), seed.written) + " "
                        + std::to_string(count_) + " " + who_ + " " + address_ + (next_.empty() ? "" : " " + next_);
        etcs_account::mc::crypto_wipe(seed.buf, sizeof seed.buf);
        MAIN_THREAD_EM_ASM({ sessionStorage.setItem('etcs-account', UTF8ToString($0)); }, row.c_str());
        etcs_account::mc::crypto_wipe(&row[0], row.size());
#endif
    }
    static void forget()
    {
#if defined(__EMSCRIPTEN__)
        MAIN_THREAD_EM_ASM({ sessionStorage.removeItem('etcs-account'); });
#endif
    }
#if defined(__EMSCRIPTEN__)
    bool load()
    {
        char* at = static_cast<char*>(MAIN_THREAD_EM_ASM_PTR({ return stringToNewUTF8(sessionStorage.getItem('etcs-account') || ""); }));
        std::string row = at ? at : "";
        if (at) { etcs_account::mc::crypto_wipe(at, row.size()); std::free(at); }
        char seed_hex[65] = {}, who[33] = {}, address[128] = {}, next[128] = {};
        unsigned long long count = 0;
        const int got = std::sscanf(row.c_str(), "%64s %llu %32s %127s %127s", seed_hex, &count, who, address, next);
        Key seed;
        Signer* s = nullptr;
        const bool ok = got >= 4 && etcs_account::unhex(seed_hex, seed) && (s = session() ? session() : addTag<Signer>());
        if (ok)
        {
            ETCS::Buffer b;
            b.writeRaw(seed.data(), seed.size());
            s->Receive(b);
            etcs_account::mc::crypto_wipe(b.buf, sizeof b.buf);
            count_ = count; who_ = who; address_ = address; next_ = next; open_ = true;
        }
        etcs_account::mc::crypto_wipe(seed.data(), seed.size());
        etcs_account::mc::crypto_wipe(seed_hex, sizeof seed_hex);
        if (!row.empty()) etcs_account::mc::crypto_wipe(&row[0], row.size());
        return ok;
    }
#endif
    static bool typed_in(ETCS::RID secret, ETCS::Buffer& out)
    {
        if (!taken(secret, out)) return false;
        if (out.written >= etcs_account::kMinPassword) return true;
        ETCS_LOG("Member", "a password has " << etcs_account::kMinPassword << " characters or more.");
        etcs_account::mc::crypto_wipe(out.buf, sizeof out.buf);
        return false;
    }
    bool key_of(etcs_account::KeyPair& k, const std::string& address, ETCS::RID password) const
    {
        ETCS::Buffer typed;
        if (!typed_in(password, typed)) return false;
        k.from_password(site_, address, typed.buf, typed.written);
        etcs_account::mc::crypto_wipe(typed.buf, sizeof typed.buf);
        return true;
    }
    bool code_of(etcs_account::KeyPair& k, ETCS::RID code) const
    {
        ETCS::Buffer typed;
        Id c{};
        const bool ok = taken(code, typed) && etcs_account::code_from(typed.buf, typed.written, c);
        if (ok) k.from_code(site_, c);
        etcs_account::mc::crypto_wipe(typed.buf, sizeof typed.buf);
        etcs_account::mc::crypto_wipe(c.data(), c.size());
        return ok;
    }
    bool byCode(const char* verb, const std::string& address_in, ETCS::RID code, ETCS::RID password)
    {
        std::lock_guard<std::mutex> l(mu_);
        const std::string address = etcs_account::normal_address(address_in);
        etcs_account::KeyPair c, p;
        Signer* s = nullptr;
        if (open_ || address.empty() || !code_of(c, code) || !key_of(p, address, password) || !(s = fresh())) return false;
        Fields f;
        f.raw(c.pub().data(), sizeof(Id)).add(p.pub()).add(s->Public()).add(kind_).add(epoch_);
        return entered(ask(verb, f, { &c }, s), address);
    }

    Signer* session()
    {
        std::vector<std::pair<ETCS::Buffer, ETCS::RID>> all;
        getTypedChildren(all);
        for (auto& [tag, rid] : all)
            if (tag == ETCS::Buffer("Signer"))
                if (ETCS::Entity* e = ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), rid)) return static_cast<Signer*>(e->getTrueType());
        return nullptr;
    }
    Signer* fresh()
    {
        Signer* s = session();
        if (!s) s = addTag<Signer>();
        return s && s->Fresh() ? s : nullptr;
    }
    Fields counted(const Signer& s) { Fields f; f.add(s.Public()).add(++count_); keep(); return f; }

    // Signs what `f` holds, with each key in turn and the session's last, and
    // asks the desk.
    std::string ask(const char* verb, Fields& f, std::initializer_list<const etcs_account::KeyPair*> keys, const Signer* s)
    {
        const auto d = etcs_account::digest(site_, verb, f.s);
        for (const auto* k : keys) f.add(k->sign(d));
        if (s) f.add(s->sign(d));
        return send(verb, f.s);
    }
    std::string send(const std::string& verb, const std::string& bytes)
    {
        ETCS::Buffer io;
        ETCS::Entity* desk = ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), desk_);
        if (!desk || bytes.empty() || !io.writeRaw(bytes.data(), bytes.size())) return "refused";
        desk->call(ETCS::Buffer(("Desk." + verb).c_str()), io, ETCS::SignalContext{});
        return io.toString();
    }
    bool entered(const std::string& said, const std::string& address)
    {
        open_  = said.compare(0, 3, "ok ") == 0;
        who_   = open_ ? said.substr(3) : std::string();
        address_ = open_ ? address : std::string();
        next_.clear();
        count_ = 0;
        if (!open_) if (Signer* s = session()) s->Reset();
        keep();
        return open_;
    }

    mutable std::mutex mu_;
    ETCS::RID          desk_ = 0;
    std::string        site_, who_, address_, next_;
    Kind               kind_ = Kind::Page;
    Key                epoch_{};
    uint64_t           count_ = 0;
    bool               open_ = false;
};

#endif // ACCOUNTPROVIDER_MEMBER_H__
