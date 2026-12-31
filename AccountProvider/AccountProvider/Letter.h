#ifndef ACCOUNTPROVIDER_LETTER_H__
#define ACCOUNTPROVIDER_LETTER_H__
#include "Keys.h"

#include <mutex>
#include <string>

/*
 * Letter -- one mail to be sent, and the code in it.
 *
 * To, Subject and Body are what anyone here may read. The body says {code}
 * where the code goes, and the code is Private: whatever writes the mail to the
 * wire asks for it there (Reveal) and puts it in. Sent(1) says the relay took
 * it, and the code is wiped; what is kept is the public half of its key
 * (Keys.h). A notice has no code.
 */
class Letter : public PrivateBase<Letter>, public LifecycleBase<Letter>
{
public:
    WIRE_TYPE_IDENTITY(Letter);
    Letter() = default;
    Letter(int64_t row, std::string to, std::string subject, std::string body, const etcs_account::Id* code)
        : row_(row), to_(std::move(to)), subject_(std::move(subject)), body_(std::move(body))
    { if (code) { code_ = *code; held_ = true; } }
    ~Letter() { ResetConcrete(); }

    const std::string& To() const      { return to_; }
    const std::string& Subject() const { return subject_; }
    const std::string& Body() const    { return body_; }
    int64_t            row() const     { return row_; }
    bool               Sent(bool taken);       // Accounts.h

    bool IsActiveConcrete() const { std::lock_guard<std::mutex> l(mu_); return held_; }
    bool ResetConcrete()
    {
        std::lock_guard<std::mutex> l(mu_);
        etcs_account::mc::crypto_wipe(code_.data(), code_.size());
        held_ = false;
        return true;
    }
    bool RevealConcrete(ETCS::Buffer& out) const
    {
        std::lock_guard<std::mutex> l(mu_);
        if (!held_) return false;
        std::string t = etcs_account::code_text(code_);
        const bool ok = out.writeString(t.c_str());
        etcs_account::mc::crypto_wipe(&t[0], t.size());
        return ok;
    }
    bool ReceiveConcrete(const ETCS::Buffer&) { return false; }     // its code is made here

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "AccountProvider:Letter", this }(); }

private:
    mutable std::mutex mu_;
    const int64_t      row_ = 0;
    const std::string  to_, subject_, body_;
    etcs_account::Id   code_{};
    bool               held_ = false;
};

#endif // ACCOUNTPROVIDER_LETTER_H__
