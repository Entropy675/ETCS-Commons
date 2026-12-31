#ifndef ACCOUNTPROVIDER_ACCOUNTS_H__
#define ACCOUNTPROVIDER_ACCOUNTS_H__
#include "Account.h"
#include "Letter.h"
#include "Rows.h"

#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

/*
 * Accounts -- everyone's accounts on one site, and the host's own surface.
 *
 *     spawn DatabaseProvider::LocalDatabase rows
 *     rows.Connect(accounts.db)
 *     spawn AccountProvider::Accounts accounts
 *     accounts.Use(@rows)
 *     accounts.Open(example.org)
 *     accounts.Invite('ann@example.org')
 *
 * NEVER PUBLISHED. What a guest may ask goes to a Desk under it (Desk.h), which
 * hands each request to Ask. Everything else here is for the host's scripts.
 *
 * [Gate]: Open(<site>) makes or reads the tables in the database it was given,
 * and is refused for any site but the one they were first opened for, since the
 * site's name is in every key and signature.
 *
 * ONE REQUEST AT A TIME (turn_). A request is judged, written and shown in the
 * tree before the next is looked at. The slow work of a password is the
 * caller's (Keys.h); a request costs a signature or two and one transaction.
 *
 * NO CLOCK. A count of misses shuts a login, a count of requests picks the key
 * to give way, and a code is good until it is used or a newer one is asked for.
 *
 * EVERY REFUSAL TO A STRANGER IS THE SAME WORD, after the same work, so it does
 * not tell whether an address has an account: one that has none is charged to a
 * row of its own (nobody).
 */
class Accounts : public GateBase<Accounts>, public LifecycleBase<Accounts>
{
public:
    WIRE_TYPE_IDENTITY(Accounts);
    using Id   = etcs_account::Id;
    using Key  = etcs_account::Key;
    using Kind = etcs_account::Kind;
    using Rows = etcs_account::Rows;

    static constexpr int kMisses = 20;     // in a row, and the login is shut
    static constexpr int kKeys   = 16;     // live at once, for each account
    static constexpr int kAsked  = 3;      // times a letter is written again before it is used

    // ── The host's ──────────────────────────────────────────────────────────
    bool Use(ETCS::RID database)
    {
        std::lock_guard<std::mutex> turn(turn_);
        if (open_ || !Rows(database).speaks()) return false;
        db_ = database;
        return true;
    }
    bool OpenConcrete(const ETCS::Buffer& config)
    {
        ETCS::Buffer in = config;
        std::string  site;
        in >> site;
        std::lock_guard<std::mutex> turn(turn_);
        if (open_) return site == site_;
        if (site.empty() || site.size() > 100 || site.find_first_of("|\n\t") != std::string::npos || !Rows(db_).speaks()) return false;
        Key nobody;
        if (!etcs_account::random_bytes(nobody.data(), nobody.size())) return false;
        const Id none{};
        // The letters whose mail did not go had their code in memory only: they
        // are written again, with another. The held ones too.
        if (!rows().change(
              "CREATE TABLE IF NOT EXISTS site(one INTEGER PRIMARY KEY CHECK(one=1), name TEXT NOT NULL, requests INTEGER NOT NULL);"
              "CREATE TABLE IF NOT EXISTS accounts(id BLOB PRIMARY KEY, open INTEGER NOT NULL);"
              "CREATE TABLE IF NOT EXISTS logins(address TEXT PRIMARY KEY, hash BLOB NOT NULL UNIQUE, account BLOB NOT NULL UNIQUE,"
              " key BLOB NOT NULL, misses INTEGER NOT NULL, open INTEGER NOT NULL);"
              "CREATE TABLE IF NOT EXISTS session_keys(key BLOB PRIMARY KEY, account BLOB NOT NULL, kind INTEGER NOT NULL,"
              " epoch BLOB NOT NULL, count INTEGER NOT NULL, used INTEGER NOT NULL, ended INTEGER NOT NULL);"
              "CREATE INDEX IF NOT EXISTS session_keys_live ON session_keys(account, ended);"
              "CREATE TABLE IF NOT EXISTS letters(n INTEGER PRIMARY KEY, address TEXT NOT NULL, purpose TEXT NOT NULL,"
              " account BLOB NOT NULL, new_key BLOB NOT NULL, id BLOB UNIQUE, code BLOB, asked INTEGER NOT NULL,"
              " sent INTEGER NOT NULL, UNIQUE(address, purpose));"
              "CREATE TABLE IF NOT EXISTS epochs(id BLOB PRIMARY KEY, open INTEGER NOT NULL);"
              "CREATE TABLE IF NOT EXISTS entitlements(account BLOB NOT NULL, module TEXT NOT NULL, how TEXT NOT NULL,"
              " PRIMARY KEY(account, module));"
              "CREATE TABLE IF NOT EXISTS recoveries(old BLOB PRIMARY KEY, new BLOB NOT NULL);"
              "INSERT OR IGNORE INTO site VALUES(1," + Rows::text(site) + ",0);"
              "INSERT OR IGNORE INTO logins VALUES(''," + Rows::blob(Key{}) + "," + Rows::blob(none) + "," + Rows::blob(nobody) + ",0,0);"
              "UPDATE letters SET id=NULL, code=NULL, sent=0 WHERE sent<>1;")) return false;
        Rows::Table t;
        if (!rows().read("SELECT name FROM site;", t) || t.size() != 1) return false;
        if (t[0][0] != site) { ETCS_LOG("Accounts", "Open: these are kept for '" << t[0][0] << "'."); return false; }
        site_ = site;
        open_ = true;
        return posted();
    }
    bool CloseConcrete()
    {
        std::lock_guard<std::mutex> turn(turn_);
        for (auto& [id, rid] : here_) ETCS::DestroyEvent{ "AccountProvider:Account", rid }();
        here_.clear();
        for (ETCS::RID l : letters()) ETCS::DestroyEvent{ "AccountProvider:Letter", l }();
        open_ = false;
        return true;
    }
    bool IsOpenConcrete() const { std::lock_guard<std::mutex> turn(turn_); return open_; }

    // A letter with the code that makes an account for that address. Again is
    // another code, and the one before is no good.
    bool Invite(const std::string& address_in)
    {
        const std::string address = etcs_account::normal_address(address_in);
        std::lock_guard<std::mutex> turn(turn_);
        Rows::Table t;
        if (!open_ || address.empty() || !rows().read("SELECT 1 FROM logins WHERE address=" + Rows::text(address) + ";", t) || !t.empty()) return false;
        return rows().change("DELETE FROM letters WHERE purpose='invite' AND address=" + Rows::text(address) + ";"
                             + letter(address, "invite", Id{}, Key{})) && posted();
    }
    // An epoch loaders' keys may be made in, and its end, which ends them.
    bool Epoch(const std::string& id)
    {
        Key e;
        std::lock_guard<std::mutex> turn(turn_);
        return open_ && etcs_account::unhex(id, e)
            && rows().change("INSERT INTO epochs VALUES(" + Rows::blob(e) + ",1) ON CONFLICT(id) DO NOTHING;") && epoch(e);
    }
    bool EndEpoch(const std::string& id)
    {
        Key e;
        std::lock_guard<std::mutex> turn(turn_);
        if (!open_ || !etcs_account::unhex(id, e)
            || !rows().change("UPDATE epochs SET open=0 WHERE id=" + Rows::blob(e) + ";"
                              "UPDATE session_keys SET ended=1 WHERE kind=1 AND epoch=" + Rows::blob(e) + ";")) return false;
        std::vector<Id> all;
        for (auto& [i, rid] : here_) all.push_back(i);
        for (const Id& i : all) reflect(i);
        return true;
    }
    // The account a live key is signed in to, or nothing.
    std::string Whose(const std::string& key)
    {
        Key k; Id id;
        std::lock_guard<std::mutex> turn(turn_);
        return open_ && etcs_account::unhex(key, k) && signed_in(k, id) ? etcs_account::hex(id) : std::string();
    }
    // How many accounts there are.
    int64_t Count() const
    {
        std::lock_guard<std::mutex> turn(turn_);
        Rows::Table t;
        return open_ && rows().read("SELECT count(*) FROM accounts;", t) && t.size() == 1 ? std::atoll(t[0][0].c_str()) : 0;
    }

    // ── Ownership ───────────────────────────────────────────────────────────
    // An entitlement is a module's NAME against an account: it is the module
    // that is owned, and no one build of it, so a new epoch moves nothing. It
    // is the host's to give; no request a guest can make writes one.
    bool Grant(const std::string& address, const std::string& module, const std::string& how)
    {
        std::lock_guard<std::mutex> turn(turn_);
        Id account;
        if (!open_ || !module_word(module) || (how != "bought" && how != "made") || !account_at(address, account)) return false;
        return rows().change("INSERT INTO entitlements VALUES(" + Rows::blob(account) + "," + Rows::text(module) + ",'" + how + "')"
                             " ON CONFLICT(account, module) DO NOTHING;");
    }
    // What the account at that address owns: "name (how)" for each, or nothing.
    std::string Owns(const std::string& address)
    {
        std::lock_guard<std::mutex> turn(turn_);
        Id account;
        Table t;
        std::string all;
        if (open_ && account_at(address, account)
            && rows().read("SELECT module, how FROM entitlements WHERE account=" + Rows::blob(account) + " ORDER BY module;", t))
            for (auto& row : t)
            {
                ETCS_LOG("Accounts", "  " << row[0] << " (" << row[1] << ")");
                all += (all.empty() ? "" : ", ") + row[0] + " (" + row[1] + ")";
            }
        return all;
    }

    // ── Recovery: password and mailbox both lost ────────────────────────────
    // The person makes a new account and proves to the host that the old one
    // was theirs. Recover shuts the old one and writes to its address; Settle
    // moves what it owns to the new one. Between the two, Cancel (or Open on the
    // account) calls it off. How long that wait is, is the host's to say: there
    // is no clock here. Only ownership moves.
    bool Recover(const std::string& old_address, const std::string& new_address)
    {
        std::lock_guard<std::mutex> turn(turn_);
        Id old, next;
        if (!open_ || !account_at(old_address, old) || !account_at(new_address, next) || old == next) return false;
        if (!rows().change("INSERT INTO recoveries VALUES(" + Rows::blob(old) + "," + Rows::blob(next) + ")"
                           " ON CONFLICT(old) DO UPDATE SET new=excluded.new;"
                           "UPDATE accounts SET open=0 WHERE id=" + Rows::blob(old) + ";"
                           + letter(etcs_account::normal_address(old_address), "recovery", old, Key{}))) return false;
        reflect(old);
        posted();
        return true;
    }
    bool Settle(const std::string& old_address, const std::string& new_address)
    {
        std::lock_guard<std::mutex> turn(turn_);
        Id old, next;
        Table t;
        if (!open_ || !account_at(old_address, old) || !account_at(new_address, next)
            || !rows().read("SELECT 1 FROM recoveries WHERE old=" + Rows::blob(old) + " AND new=" + Rows::blob(next) + ";", t) || t.empty()) return false;
        return rows().change("UPDATE OR IGNORE entitlements SET account=" + Rows::blob(next) + ", how='moved' WHERE account=" + Rows::blob(old) + ";"
                             "DELETE FROM entitlements WHERE account=" + Rows::blob(old) + ";"
                             "DELETE FROM recoveries WHERE old=" + Rows::blob(old) + ";");
    }
    bool Cancel(const std::string& old_address)
    {
        std::lock_guard<std::mutex> turn(turn_);
        Id old;
        Table t;
        return open_ && account_at(old_address, old)
            && rows().read("SELECT 1 FROM recoveries WHERE old=" + Rows::blob(old) + ";", t) && !t.empty()
            && rows().change(opened_again(old)) && reflect(old);
    }

    // The next letter that waits to be sent, made now with its code, or 0. The
    // code is made here and not when it was asked for, so that asking does the
    // same work whether or not anyone is there.
    ETCS::RID NextLetter()
    {
        std::lock_guard<std::mutex> turn(turn_);
        Rows::Table t;
        if (!open_ || !rows().read("SELECT n, address, purpose FROM letters WHERE sent=0 AND id IS NULL AND address<>'' ORDER BY n LIMIT 1;", t)
            || t.empty()) return 0;
        const int64_t     n = std::atoll(t[0][0].c_str());
        const std::string address = t[0][1], purpose = t[0][2];
        std::string subject, body;
        words(purpose, subject, body);
        body += " This is for your account at " + site_ + ".";
        const bool notice = body.find("{code}") == std::string::npos;
        Id code{}, id;
        etcs_account::KeyPair k;
        if (!etcs_account::random_bytes(code.data(), code.size())) return 0;
        k.from_code(site_, code);
        std::memcpy(id.data(), k.pub().data(), id.size());
        ETCS::RID made = 0;
        if (rows().change("UPDATE letters SET id=" + Rows::blob(id) + ", code=" + (notice ? std::string("NULL") : Rows::blob(k.pub()))
                          + " WHERE n=" + std::to_string(n) + ";"))
        {
            // One written earlier for the same row holds a code that is no good.
            for (ETCS::RID old : letters(n)) ETCS::DestroyEvent{ "AccountProvider:Letter", old }();
            Letter* l = addTag<Letter>(n, address, subject, body, notice ? nullptr : &code);
            made = l ? l->getRID() : 0;
        }
        etcs_account::mc::crypto_wipe(code.data(), code.size());
        return made;
    }
    // A letter was taken by the relay, or was not. One that was not is HELD
    // (sent=2): handed out again at once it would be tried as fast as a dead
    // relay refuses it. The held ones are tried again when the relay has taken
    // one, and at the next Open.
    bool sent(const Letter& l, bool taken)
    {
        std::lock_guard<std::mutex> turn(turn_);
        const std::string n = std::to_string(l.row());
        if (!open_) return false;
        if (!taken) return rows().change("UPDATE letters SET id=NULL, code=NULL, sent=2 WHERE sent=0 AND n=" + n + ";");
        return rows().change("DELETE FROM letters WHERE code IS NULL AND id IS NOT NULL AND n=" + n + ";"
                             "UPDATE letters SET sent=1 WHERE id IS NOT NULL AND n=" + n + ";"
                             "UPDATE letters SET sent=0 WHERE sent=2;") && posted();
    }

    // The held letters wait to be sent again: a sender has started.
    bool Retry()
    {
        std::lock_guard<std::mutex> turn(turn_);
        return open_ && rows().change("UPDATE letters SET sent=0 WHERE sent=2;") && posted();
    }

    // The host's Open and Close of what stands under it.
    bool gate(Account& a, bool open)
    {
        std::lock_guard<std::mutex> turn(turn_);
        const Id id = a.id();
        return open_ && rows().change(open ? opened_again(id) : "UPDATE accounts SET open=0 WHERE id=" + Rows::blob(id) + ";") && reflect(id);
    }
    bool gate(const Id& account, bool open)
    {
        std::lock_guard<std::mutex> turn(turn_);
        return open_ && rows().change("UPDATE logins SET misses=0, open=" + std::string(open ? "1" : "0") + " WHERE account=" + Rows::blob(account) + ";")
            && reflect(account);
    }
    bool end(const Id& account, const Key& key)
    {
        std::lock_guard<std::mutex> turn(turn_);
        return open_ && rows().change("UPDATE session_keys SET ended=1 WHERE key=" + Rows::blob(key) + ";") && reflect(account);
    }

    // Moves whenever there may be a letter to send that was not there before.
    uint64_t asked() const { return asked_.load(std::memory_order_acquire); }

    // ── A guest's, by way of a Desk ─────────────────────────────────────────
    // Judges and does one request, and says what came of it: "ok ..." or
    // "refused". Its fields are in Keys.h's form, and are listed at each.
    std::string Ask(const std::string& verb, const ETCS::Buffer& in)
    {
        std::lock_guard<std::mutex> turn(turn_);
        if (!open_) return "refused";
        if (verb == "SignIn")         return signIn(in);
        if (verb == "SignUp")         return byLetter(in, false);
        if (verb == "NewPassword")    return byLetter(in, true);
        if (verb == "Forgot")         return forgot(in);
        if (verb == "ConfirmAddress") return confirmAddress(in);
        if (verb == "SignOut")        return endKeys(in, verb);
        if (verb == "EndKey")         return endKeys(in, verb);
        if (verb == "Renew")          return renew(in);
        if (verb == "ChangePassword") return changePassword(in);
        if (verb == "NewAddress")     return newAddress(in);
        if (verb == "Enter")          return enter(in);
        if (verb == "Owned")          return owned(in);
        return "refused";
    }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "AccountProvider:Accounts", this }(); }

private:
    using Request = etcs_account::Request;
    using Table   = Rows::Table;
    Rows rows() const { return Rows(db_); }
    etcs_account::Digest over(const char* verb, const Request& r) const { return etcs_account::digest(site_, verb, r.fields); }

    // <address hash> <session key> <kind> <epoch>, signed by the password's key
    // and the session's.
    std::string signIn(const ETCS::Buffer& in)
    {
        Request r(in, 2);
        const Key  who = r.take<32>(), key = r.take<32>();
        const Kind kind = r.kind();
        const Key  e = r.take<32>();
        if (!r.whole()) return "refused";
        Table t;
        if (!rows().read("SELECT hex(l.key), hex(l.account), l.open AND a.open, l.misses FROM logins l JOIN accounts a ON a.id=l.account WHERE l.hash="
                         + Rows::blob(who) + ";", t)) return "refused";
        Key password{};
        Id  account{};
        const bool known = t.size() == 1 && etcs_account::unhex(t[0][0], password) && etcs_account::unhex(t[0][1], account);
        if (!known) password = key;       // checked all the same, and refused below
        const auto d = over("SignIn", r);
        const bool right = etcs_account::signed_by(password, d, r.sigs[0]), holds = etcs_account::signed_by(key, d, r.sigs[1]);
        if (known && right && holds && t[0][2] == "1" && usable(key, kind, e))
        {
            if (!rows().change("UPDATE logins SET misses=0 WHERE account=" + Rows::blob(account) + ";"
                               "DELETE FROM letters WHERE purpose='reset' AND account=" + Rows::blob(account) + ";"
                               + add(account, key, kind, e))) return "refused";
            reflect(account);
            return "ok " + etcs_account::hex(account);
        }
        // Charged to the login, or to nobody's. The one that shuts it asks for
        // a letter as well.
        const std::string at = "hash=" + Rows::blob(known ? who : Key{});
        rows().change("UPDATE logins SET misses=misses+1 WHERE " + at + ";"
                      "UPDATE logins SET open=0 WHERE misses>=" + std::to_string(kMisses) + " AND " + at + ";"
                      "INSERT OR IGNORE INTO letters(address, purpose, account, new_key, asked, sent)"
                      " SELECT address, 'reset', account, X'', 1, 0 FROM logins WHERE misses=" + std::to_string(kMisses) + " AND " + at + ";");
        if (known && std::atoi(t[0][3].c_str()) + 1 == kMisses && here_.count(account)) reflect(account);
        posted();
        return "refused";
    }

    // <letter id> <password key> <session key> <kind> <epoch>, signed by the
    // code's key and the session's.
    std::string byLetter(const ETCS::Buffer& in, bool reset)
    {
        Request r(in, 2);
        const Id   id = r.take<16>();
        const Key  password = r.take<32>(), key = r.take<32>();
        const Kind kind = r.kind();
        const Key  e = r.take<32>();
        Table t;
        Key   code;
        if (!r.whole() || !opened(id, reset ? "reset" : "invite", t, code)) return "refused";
        const auto d = over(reset ? "NewPassword" : "SignUp", r);
        if (!etcs_account::signed_by(code, d, r.sigs[0]) || !etcs_account::signed_by(key, d, r.sigs[1]) || !usable(key, kind, e)) return "refused";
        Id account;
        std::string change;
        if (reset)
        {
            if (!etcs_account::unhex(t[0][1], account)) return "refused";
            change = password_is(account, password, nullptr);
        }
        else
        {
            if (!etcs_account::random_bytes(account.data(), account.size())) return "refused";
            const std::string& address = t[0][0];
            change = "INSERT INTO accounts VALUES(" + Rows::blob(account) + ",1);"
                     "INSERT INTO logins VALUES(" + Rows::text(address) + "," + Rows::blob(etcs_account::address_hash(site_, address)) + ","
                     + Rows::blob(account) + "," + Rows::blob(password) + ",0,1);";
        }
        if (!rows().change(change + add(account, key, kind, e) + "DELETE FROM letters WHERE id=" + Rows::blob(id) + ";")) return "refused";
        reflect(account);
        return "ok " + etcs_account::hex(account);
    }

    // <address>. The answer is the same whether or not anyone is there.
    std::string forgot(const ETCS::Buffer& in)
    {
        const std::string address = etcs_account::normal_address(in.toString());
        if (address.empty()) return "refused";
        const std::string h = Rows::blob(etcs_account::address_hash(site_, address));
        // The count is written each time, so there is a change to keep whether
        // or not a letter is.
        rows().change("UPDATE site SET requests=requests+1;"
                      "INSERT INTO letters(address, purpose, account, new_key, asked, sent) SELECT address, 'reset', account, X'', 1, 0"
                      " FROM logins WHERE hash=(SELECT coalesce((SELECT hash FROM logins WHERE hash=" + h + ")," + Rows::blob(Key{}) + "))"
                      + again());
        posted();
        return "ok";
    }

    // <session key> <count> [<key to end>], signed by the session's. No key, or
    // all zeros, is every other one.
    std::string endKeys(const ETCS::Buffer& in, const std::string& verb)
    {
        Request r(in, 1);
        const Key      key = r.take<32>();
        const uint64_t n = r.number();
        const Key      which = verb == "EndKey" ? r.take<32>() : key;
        Id account;
        if (!r.whole() || !judged(key, n, over(verb.c_str(), r), r.sigs[0], account)) return "refused";
        const std::string mine = "UPDATE session_keys SET ended=1 WHERE account=" + Rows::blob(account);
        if (!rows().change(counted(key, n) + mine + (which == Key{} ? " AND key<>" + Rows::blob(key) : " AND key=" + Rows::blob(which)) + ";")) return "refused";
        reflect(account);
        return "ok";
    }

    // <session key> <count> <new key> <epoch>, signed by both: a loader's key
    // signs in the one that takes its place.
    std::string renew(const ETCS::Buffer& in)
    {
        Request r(in, 2);
        const Key      key = r.take<32>();
        const uint64_t n = r.number();
        const Key      next = r.take<32>(), e = r.take<32>();
        const auto     d = over("Renew", r);
        Id account;
        if (!r.whole() || !judged(key, n, d, r.sigs[0], account) || !etcs_account::signed_by(next, d, r.sigs[1])
            || !usable(next, Kind::Loader, e)) return "refused";
        Table t;
        if (!rows().read("SELECT kind FROM session_keys WHERE key=" + Rows::blob(key) + ";", t) || t.empty() || t[0][0] != "1") return "refused";
        if (!rows().change("UPDATE session_keys SET ended=1 WHERE key=" + Rows::blob(key) + ";" + add(account, next, Kind::Loader, e))) return "refused";
        reflect(account);
        return "ok " + etcs_account::hex(account);
    }

    // <session key> <count> <new password key>, signed by the password's key:
    // being signed in is not enough. Every other key ends.
    std::string changePassword(const ETCS::Buffer& in)
    {
        Request r(in, 1);
        const Key      key = r.take<32>();
        const uint64_t n = r.number();
        const Key      password = r.take<32>();
        Id account;
        if (!r.whole() || !knows(key, n, over("ChangePassword", r), r.sigs[0], account)) return "refused";
        if (!rows().change(counted(key, n) + password_is(account, password, &key))) return "refused";
        reflect(account);
        return "ok";
    }

    // <session key> <count> <password key at the new address> <address>, signed
    // by the password's key. The new address is sent a code and the old one a
    // notice; nothing changes until the code is used.
    std::string newAddress(const ETCS::Buffer& in)
    {
        Request r(in, 1);
        const Key         key = r.take<32>();
        const uint64_t    n = r.number();
        const Key         password = r.take<32>();
        const std::string asked = r.rest(), address = etcs_account::normal_address(asked);
        Id account;
        if (!r.whole() || address.empty() || address != asked || !knows(key, n, over("NewAddress", r), r.sigs[0], account)) return "refused";
        Table taken;
        if (!rows().read("SELECT 1 FROM logins WHERE address=" + Rows::text(address) + ";", taken)) return "refused";
        std::string change = counted(key, n);
        // One that has an account is sent nothing, and the asker is not told.
        if (taken.empty())
            change += "DELETE FROM letters WHERE purpose='address' AND address<>" + Rows::text(address) + " AND account=" + Rows::blob(account) + ";"
                    + letter(address, "address", account, password)
                    + "INSERT INTO letters(address, purpose, account, new_key, asked, sent) SELECT address, 'moving', account, X'', 1, 0"
                      " FROM logins WHERE account=" + Rows::blob(account) + again();
        if (!rows().change(change)) return "refused";
        reflect(account);
        posted();
        return "ok";
    }
    // <letter id>, signed by the code's key.
    std::string confirmAddress(const ETCS::Buffer& in)
    {
        Request r(in, 1);
        const Id id = r.take<16>();
        Table t;
        Key   code, password;
        Id    account;
        if (!r.whole() || !opened(id, "address", t, code) || !etcs_account::signed_by(code, over("ConfirmAddress", r), r.sigs[0])
            || !etcs_account::unhex(t[0][1], account) || !etcs_account::unhex(t[0][2], password)) return "refused";
        const std::string& address = t[0][0];
        // A code sent to the old address is no good any more.
        if (!rows().change("UPDATE logins SET address=" + Rows::text(address) + ", hash=" + Rows::blob(etcs_account::address_hash(site_, address))
                           + ", key=" + Rows::blob(password) + ", misses=0, open=1 WHERE account=" + Rows::blob(account) + ";" + unposted(account))) return "refused";
        reflect(account);
        return "ok";
    }

    // <session key>, signed by it: that the key is live, and whose. This is what
    // a link into a room is let in by (NetworkProvider/LinkHub.h). No count: one
    // signature serves as long as its key does, on every link the person opens,
    // so whoever holds it can open links as them until the key ends.
    std::string enter(const ETCS::Buffer& in)
    {
        Request r(in, 1);
        const Key key = r.take<32>();
        Id account;
        if (!r.whole() || !etcs_account::signed_by(key, over("Enter", r), r.sigs[0]) || !signed_in(key, account)) return "refused";
        return "ok " + etcs_account::hex(account);
    }

    // <session key> <count> <from>, signed by the session's: the modules owned,
    // by name, starting at the from'th. "ok <next> <name> <name> ...", as many
    // as one answer holds; next is where to ask from again, or 0 for no more.
    std::string owned(const ETCS::Buffer& in)
    {
        Request r(in, 1);
        const Key      key = r.take<32>();
        const uint64_t n = r.number(), from = r.number();
        Id account;
        Table t;
        if (!r.whole() || from > 100000 || !judged(key, n, over("Owned", r), r.sigs[0], account) || !rows().change(counted(key, n))
            || !rows().read("SELECT module FROM entitlements WHERE account=" + Rows::blob(account) + " ORDER BY module LIMIT -1 OFFSET "
                            + std::to_string(from) + ";", t)) return "refused";
        reflect(account);
        std::string names;
        size_t taken = 0;
        while (taken < t.size() && names.size() + t[taken][0].size() < 200) names += " " + t[taken++][0];
        return "ok " + std::to_string(taken < t.size() ? from + taken : 0) + names;
    }

    // ── What the requests share ─────────────────────────────────────────────
    // The letter of that id and purpose: its address, account and new key.
    bool opened(const Id& id, const char* purpose, Table& t, Key& code) const
    {
        return rows().read("SELECT address, hex(account), hex(new_key), hex(code) FROM letters WHERE code IS NOT NULL AND purpose='"
                           + std::string(purpose) + "' AND id=" + Rows::blob(id) + ";", t)
            && t.size() == 1 && etcs_account::unhex(t[0][3], code);
    }
    bool account_at(const std::string& address_in, Id& account) const
    {
        const std::string address = etcs_account::normal_address(address_in);
        Table t;
        return !address.empty() && rows().read("SELECT hex(account) FROM logins WHERE address=" + Rows::text(address) + ";", t)
            && t.size() == 1 && etcs_account::unhex(t[0][0], account);
    }
    static std::string opened_again(const Id& account)
    { return "DELETE FROM recoveries WHERE old=" + Rows::blob(account) + ";UPDATE accounts SET open=1 WHERE id=" + Rows::blob(account) + ";"; }
    static bool module_word(const std::string& m)
    {
        return !m.empty() && m.size() <= 64
            && m.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.") == std::string::npos;
    }
    bool epoch(const Key& e) const
    {
        Table t;
        return rows().read("SELECT 1 FROM epochs WHERE open=1 AND id=" + Rows::blob(e) + ";", t) && !t.empty();
    }
    // A key is signed in once: one that has ended keeps its row.
    bool usable(const Key& key, Kind kind, const Key& e) const
    {
        Table t;
        return rows().read("SELECT 1 FROM session_keys WHERE key=" + Rows::blob(key) + ";", t) && t.empty()
            && (kind == Kind::Page || epoch(e));
    }
    // One more key. With kKeys live already, the one unused for the most
    // requests ends.
    std::string add(const Id& account, const Key& key, Kind kind, const Key& e) const
    {
        const std::string live = " FROM session_keys WHERE ended=0 AND account=" + Rows::blob(account);
        return "UPDATE site SET requests=requests+1;"
               "UPDATE session_keys SET ended=1 WHERE key IN (SELECT key" + live + " ORDER BY used DESC LIMIT -1 OFFSET " + std::to_string(kKeys - 1) + ");"
               "INSERT INTO session_keys SELECT " + Rows::blob(key) + "," + Rows::blob(account) + "," + std::to_string(int(kind)) + ","
               + Rows::blob(e) + ",0,requests,0 FROM site;";
    }
    static std::string counted(const Key& key, uint64_t n)
    {
        return "UPDATE site SET requests=requests+1;UPDATE session_keys SET count=" + std::to_string(n)
             + ", used=(SELECT requests FROM site) WHERE key=" + Rows::blob(key) + ";";
    }
    // A new password ends every key but `keep`, and any code that was asked for
    // under the old one.
    static std::string password_is(const Id& account, const Key& password, const Key* keep)
    {
        return "UPDATE logins SET misses=0, open=1, key=" + Rows::blob(password) + " WHERE account=" + Rows::blob(account) + ";"
               "UPDATE session_keys SET ended=1 WHERE account=" + Rows::blob(account) + (keep ? " AND key<>" + Rows::blob(*keep) : std::string()) + ";"
               + unposted(account);
    }
    static std::string unposted(const Id& account)
    { return "DELETE FROM letters WHERE purpose IN('reset','address') AND account=" + Rows::blob(account) + ";"; }
    static std::string letter(const std::string& address, const char* purpose, const Id& account, const Key& new_key)
    {
        return "INSERT INTO letters(address, purpose, account, new_key, asked, sent) VALUES(" + Rows::text(address) + ",'" + purpose + "',"
             + Rows::blob(account) + "," + Rows::blob(new_key) + ",1,0)" + again();
    }
    // Asked for again: another code, until it has been asked for kAsked times.
    static std::string again()
    {
        return " ON CONFLICT(address, purpose) DO UPDATE SET asked=asked+1, sent=0, id=NULL, code=NULL, account=excluded.account,"
               " new_key=excluded.new_key WHERE asked<" + std::to_string(kAsked) + ";";
    }
    // Whoever waits for a letter looks again (Accounts.Letters).
    bool posted() { asked_.fetch_add(1, std::memory_order_release); ETCS::Cross(); return true; }

    static void words(const std::string& purpose, std::string& subject, std::string& body)
    {
        const std::string leave = " If you didn't ask, leave this mail alone.";
        if (purpose == "invite")       { subject = "Your invitation";      body = "You're invited to make an account. Your code is {code}. It works once, for this address."; }
        else if (purpose == "reset")   { subject = "Set a new password";   body = "Your code for a new password is {code}. It works once." + leave; }
        else if (purpose == "address") { subject = "Confirm your address"; body = "Your code to move your account to this address is {code}." + leave; }
        else if (purpose == "recovery"){ subject = "Your account is being recovered";
                                         body = "A recovery of this account was asked for: it is shut, and what it owns is to move to another account. If that wasn't you, say so to whoever runs the site."; }
        else                           { subject = "Your address is about to change";
                                         body = "Someone who knows your password asked to move your account to another address. If that wasn't you, set a new password now, which stops it."; }
    }

    // ── The tree ────────────────────────────────────────────────────────────
    template <typename T> static T* as(ETCS::RID rid)
    {
        ETCS::Entity* e = ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), rid);
        return e && e->getSourceTag() == ETCS::Buffer(T::TAG) ? static_cast<T*>(e->getTrueType()) : nullptr;
    }
    template <typename T> static std::vector<T*> under(ETCS::Entity& e)
    {
        std::vector<std::pair<ETCS::Buffer, ETCS::RID>> all;
        std::vector<T*> found;
        e.getTypedChildren(all);
        for (auto& [tag, rid] : all) if (tag == ETCS::Buffer(T::TAG)) if (T* x = as<T>(rid)) found.push_back(x);
        return found;
    }
    std::vector<ETCS::RID> letters(int64_t row = 0)
    {
        std::vector<ETCS::RID> r;
        for (Letter* l : under<Letter>(*this)) if (!row || l->row() == row) r.push_back(l->getRID());
        return r;
    }
    Account* here(const Id& id)
    {
        auto it = here_.find(id);
        Account* a = it == here_.end() ? nullptr : as<Account>(it->second);
        if (!a && reflect(id)) a = as<Account>(here_[id]);
        return a;
    }
    // Makes what stands here for that account what its rows say.
    bool reflect(const Id& id)
    {
        const std::string mine = Rows::blob(id);
        Table a, l, k;
        if (!rows().read("SELECT open FROM accounts WHERE id=" + mine + ";", a) || a.empty()
            || !rows().read("SELECT address, hex(key), open FROM logins WHERE account=" + mine + ";", l)
            || !rows().read("SELECT hex(key), kind, count FROM session_keys WHERE ended=0 AND account=" + mine + ";", k)) return false;
        auto     it  = here_.find(id);
        Account* acc = it == here_.end() ? nullptr : as<Account>(it->second);
        if (!acc)
        {
            if (!(acc = addTag<Account>(id))) return false;
            here_[id] = acc->getRID();
        }
        acc->show(a[0][0] == "1");
        if (!l.empty())
        {
            Key key;
            std::vector<Login*> have = under<Login>(*acc);
            Login* login = have.empty() ? acc->addTag<Login>() : have[0];
            if (login && etcs_account::unhex(l[0][1], key)) login->show(l[0][0], key, l[0][2] == "1");
        }
        std::map<Key, std::pair<Kind, uint64_t>> live;
        for (auto& row : k)
        {
            Key key;
            if (etcs_account::unhex(row[0], key)) live[key] = { row[1] == "1" ? Kind::Loader : Kind::Page, std::strtoull(row[2].c_str(), nullptr, 10) };
        }
        std::vector<ETCS::RID> gone;
        for (SessionKey* s : under<SessionKey>(*acc))
        {
            auto at = live.find(s->key());
            if (at == live.end()) { gone.push_back(s->getRID()); continue; }
            s->count(at->second.second);
            live.erase(at);
        }
        for (ETCS::RID g : gone) ETCS::DestroyEvent{ "AccountProvider:SessionKey", g }();
        for (auto& [key, what] : live)
            if (SessionKey* s = acc->addTag<SessionKey>(key, what.first)) s->count(what.second);
        return true;
    }
    // The account that key is live in, if it is open; and the key where it stands.
    SessionKey* signed_in(const Key& key, Id& account)
    {
        Table t;
        if (!rows().read("SELECT hex(account) FROM session_keys WHERE ended=0 AND key=" + Rows::blob(key) + ";", t)
            || t.size() != 1 || !etcs_account::unhex(t[0][0], account)) return nullptr;
        Account* a = here(account);
        if (!a || !a->IsOpen()) return nullptr;
        for (SessionKey* s : under<SessionKey>(*a)) if (s->key() == key) return s;
        return nullptr;
    }
    // Is this a request of that session's? Its own skin says.
    bool judged(const Key& key, uint64_t n, const etcs_account::Digest& d, const etcs_account::Sig& s, Id& account)
    {
        SessionKey* k = signed_in(key, account);
        ETCS::Buffer io;
        return k && io.writeRaw(&n, sizeof n) && io.writeRaw(d.data(), d.size()) && io.writeRaw(s.data(), s.size()) && k->Accepts(io);
    }
    // Is this a request from that session by someone who knows the password?
    bool knows(const Key& key, uint64_t n, const etcs_account::Digest& d, const etcs_account::Sig& s, Id& account)
    {
        SessionKey* k = signed_in(key, account);
        if (!k || n <= k->Count()) return false;
        for (Login* l : under<Login>(*here(account)))
        {
            ETCS::Buffer io;
            if (io.writeRaw(d.data(), d.size()) && io.writeRaw(s.data(), s.size()) && l->Accepts(io)) return true;
        }
        return false;
    }

    mutable std::mutex       turn_;
    ETCS::RID                db_ = 0;
    std::string              site_;
    bool                     open_ = false;
    std::map<Id, ETCS::RID>  here_;      // the Accounts standing here, by id: an index beside the child list
    std::atomic<uint64_t>    asked_{ 1 };   // times a letter may have come to wait
};

// ── What goes to the rows by way of the Accounts above ──────────────────────
namespace etcs_account
{
template <typename T> inline T* above(ETCS::Entity* e)
{
    for (e = e ? e->getParent() : nullptr; e; e = e->getParent())
        if (e->getSourceModule() == ETCS::Buffer("AccountProvider") && e->getSourceTag() == ETCS::Buffer(T::TAG)) return static_cast<T*>(e->getTrueType());
    return nullptr;
}
} // namespace etcs_account

inline bool Letter::Sent(bool taken)
{
    Accounts* all = etcs_account::above<Accounts>(this);
    if (!all || !all->sent(*this, taken)) return false;
    ResetConcrete();
    return true;
}
inline bool Account::OpenConcrete(const ETCS::Buffer&) { Accounts* all = etcs_account::above<Accounts>(this); return all && all->gate(*this, true); }
inline bool Account::CloseConcrete()                   { Accounts* all = etcs_account::above<Accounts>(this); return all && all->gate(*this, false); }
inline bool Login::OpenConcrete(const ETCS::Buffer&)
{
    Accounts* all = etcs_account::above<Accounts>(this);
    Account*  mine = etcs_account::above<Account>(this);
    return all && mine && all->gate(mine->id(), true);
}
inline bool Login::CloseConcrete()
{
    Accounts* all = etcs_account::above<Accounts>(this);
    Account*  mine = etcs_account::above<Account>(this);
    return all && mine && all->gate(mine->id(), false);
}
inline bool SessionKey::CloseConcrete()
{
    Accounts* all = etcs_account::above<Accounts>(this);
    Account*  mine = etcs_account::above<Account>(this);
    return all && mine && all->end(mine->id(), key_);
}

#endif // ACCOUNTPROVIDER_ACCOUNTS_H__
