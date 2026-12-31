#ifndef ACCOUNTPROVIDER_ACCOUNT_H__
#define ACCOUNTPROVIDER_ACCOUNT_H__
#include "Keys.h"

#include <mutex>
#include <string>

/*
 * THE TREE AN ACCOUNT IS:
 *
 *   Accounts            the host's surface (Accounts.h)
 *     Desk              what a guest reaches (Desk.h)
 *     Letter            one mail with a code in it (Letter.h)
 *     Account           the identity: an id, and whether it is open
 *       Login           an address, and the public half of its password's key
 *       SessionKey      the public half of one signed-in key
 *
 * An Account stands here once something has asked for it since the start, and
 * is made from its rows. Its rows change first and these are brought in line
 * with them (Accounts::reflect), so what stands here is what is kept.
 *
 * AN ID IS KEPT, NOT DERIVED. A RID comes from the order things were made in,
 * so an account's differs from one run to the next.
 *
 * Open and Close are the host's, and go to the rows by way of Accounts.
 */
class Login : public GateBase<Login>, public LifecycleBase<Login>
{
public:
    WIRE_TYPE_IDENTITY(Login);
    Login() = default;

    // [Gate]: shut after too many misses in a row, until a new password is set
    // by mail, or the host opens it.
    bool OpenConcrete(const ETCS::Buffer&);
    bool CloseConcrete();
    bool IsOpenConcrete() const { std::lock_guard<std::mutex> l(mu_); return open_; }
    // Judges one request that needs the password: <digest> <signature>.
    bool AcceptsConcrete(ETCS::Buffer& io) const
    {
        etcs_account::Digest d;
        etcs_account::Sig    s;
        if (io.written != d.size() + s.size() || !io.readRaw(d.data(), d.size()) || !io.readRaw(s.data(), s.size())) return false;
        std::lock_guard<std::mutex> l(mu_);
        return open_ && etcs_account::signed_by(key_, d, s);
    }
    std::string Address() const { std::lock_guard<std::mutex> l(mu_); return address_; }

    void show(const std::string& address, const etcs_account::Key& key, bool open)
    { std::lock_guard<std::mutex> l(mu_); address_ = address; key_ = key; open_ = open; }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "AccountProvider:Login", this }(); }

private:
    mutable std::mutex mu_;
    std::string        address_;
    etcs_account::Key  key_{};
    bool               open_ = false;
};

class SessionKey : public GateBase<SessionKey>, public LifecycleBase<SessionKey>
{
public:
    WIRE_TYPE_IDENTITY(SessionKey);
    SessionKey() = default;
    SessionKey(const etcs_account::Key& key, etcs_account::Kind kind) : key_(key), kind_(kind)
    { addTag(ETCS::Buffer(kind == etcs_account::Kind::Loader ? "loader" : "page")); }

    // [Gate]: open while the key is good. Close ends it for good, so nothing
    // opens it again.
    bool OpenConcrete(const ETCS::Buffer&) { return false; }
    bool CloseConcrete();
    bool IsOpenConcrete() const { return true; }        // an ended one does not stand here
    // Judges one request: <count> <digest> <signature>. The count must be
    // higher than that of the last one taken, so a copy is refused.
    bool AcceptsConcrete(ETCS::Buffer& io) const
    {
        uint64_t             n = 0;
        etcs_account::Digest d;
        etcs_account::Sig    s;
        if (io.written != sizeof n + d.size() + s.size() || !io.readRaw(&n, sizeof n)
            || !io.readRaw(d.data(), d.size()) || !io.readRaw(s.data(), s.size())) return false;
        std::lock_guard<std::mutex> l(mu_);
        return n > count_ && etcs_account::signed_by(key_, d, s);
    }

    const etcs_account::Key& key() const  { return key_; }
    etcs_account::Kind       kind() const { return kind_; }
    uint64_t Count() const { std::lock_guard<std::mutex> l(mu_); return count_; }
    void     count(uint64_t n) { std::lock_guard<std::mutex> l(mu_); count_ = n; }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "AccountProvider:SessionKey", this }(); }

private:
    mutable std::mutex       mu_;
    const etcs_account::Key  key_{};
    const etcs_account::Kind kind_ = etcs_account::Kind::Page;
    uint64_t                 count_ = 0;
};

class Account : public GateBase<Account>, public LifecycleBase<Account>
{
public:
    WIRE_TYPE_IDENTITY(Account);
    Account() = default;
    explicit Account(const etcs_account::Id& id) : id_(id) {}

    // [Gate]: while it is shut nothing signs in to it and none of its keys is
    // taken.
    bool OpenConcrete(const ETCS::Buffer&);
    bool CloseConcrete();
    bool IsOpenConcrete() const { std::lock_guard<std::mutex> l(mu_); return open_; }

    const etcs_account::Id& id() const { return id_; }
    void show(bool open) { std::lock_guard<std::mutex> l(mu_); open_ = open; }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "AccountProvider:Account", this }(); }

private:
    mutable std::mutex     mu_;
    const etcs_account::Id id_{};
    bool                   open_ = false;
};

#endif // ACCOUNTPROVIDER_ACCOUNT_H__
