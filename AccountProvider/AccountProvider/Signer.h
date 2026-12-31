#ifndef ACCOUNTPROVIDER_SIGNER_H__
#define ACCOUNTPROVIDER_SIGNER_H__
#include "Keys.h"

#include <mutex>

/*
 * Signer -- one secret key on the person's side. It signs for whoever holds it
 * here, and says its public half.
 *
 * [Private]: Reveal gives the 32 bytes the key is made from, to an edge that
 * keeps them between runs, and Receive takes them back.
 */
class Signer : public PrivateBase<Signer>, public LifecycleBase<Signer>
{
public:
    WIRE_TYPE_IDENTITY(Signer);

    bool Fresh()                                 { std::lock_guard<std::mutex> l(mu_); return key_.fresh(); }
    etcs_account::Key Public() const             { std::lock_guard<std::mutex> l(mu_); return key_.pub(); }
    etcs_account::Sig sign(const etcs_account::Digest& d) const { std::lock_guard<std::mutex> l(mu_); return key_.sign(d); }

    bool IsActiveConcrete() const { std::lock_guard<std::mutex> l(mu_); return key_.held(); }
    bool ResetConcrete()          { std::lock_guard<std::mutex> l(mu_); key_.wipe(); return true; }
    bool RevealConcrete(ETCS::Buffer& out) const
    {
        std::lock_guard<std::mutex> l(mu_);
        return key_.held() && out.writeRaw(key_.seed().data(), key_.seed().size());
    }
    bool ReceiveConcrete(const ETCS::Buffer& in)
    {
        etcs_account::Key s;
        if (in.written != s.size()) return false;
        std::memcpy(s.data(), in.buf, s.size());
        { std::lock_guard<std::mutex> l(mu_); key_.take(s); }
        etcs_account::mc::crypto_wipe(s.data(), s.size());
        return true;
    }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "AccountProvider:Signer", this }(); }

private:
    mutable std::mutex    mu_;
    etcs_account::KeyPair key_;
};

#endif // ACCOUNTPROVIDER_SIGNER_H__
