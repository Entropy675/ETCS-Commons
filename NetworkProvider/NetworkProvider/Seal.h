#ifndef NETWORKPROVIDER_SEAL_H__
#define NETWORKPROVIDER_SEAL_H__
#include "../../../ontology.h"
#include "../../../libs/monocypher.h"

#include <cstring>
#include <mutex>
#include <string>

/*
 * Seal -- the smallest authority a Wrapper can be: a frame that leaves carries
 * a mark only a holder of the same key makes, and one that arrives without it
 * is refused, which ends the stream or refuses the call.
 *
 * A child of what it guards. On a published entity it is what a guest must
 * fulfil to reach it: the guest's surface carries a Seal too, or it is not
 * bound, and one keyed the same, or nothing passes. The key is given out of
 * band.
 *
 * NOT ENCRYPTION, and no more than what it says: a key holder wrote this
 * frame and it was not altered. A frame seen once passes again.
 *
 * [Gate]: Open(<key>) keys it, and it is closed until then, so an unkeyed
 * Seal lets nothing through.
 */
class Seal : public WrapperBase<Seal>, public LifecycleBase<Seal>
{
public:
    WIRE_TYPE_IDENTITY(Seal);
    ~Seal() { CloseConcrete(); }

    bool OpenConcrete(const ETCS::Buffer& key) override
    {
        std::string_view k(key.buf, key.written);
        while (!k.empty() && k.back() == ' ')  k.remove_suffix(1);
        while (!k.empty() && k.front() == ' ') k.remove_prefix(1);
        if (k.empty()) return false;
        std::lock_guard<std::mutex> lock(mu_);
        etcs_monocypher::crypto_blake2b(key_, sizeof key_, reinterpret_cast<const uint8_t*>(k.data()), k.size());
        open_ = true;
        return true;
    }
    bool CloseConcrete() override
    {
        std::lock_guard<std::mutex> lock(mu_);
        etcs_monocypher::crypto_wipe(key_, sizeof key_);
        open_ = false;
        return true;
    }
    bool IsOpenConcrete() const override { std::lock_guard<std::mutex> lock(mu_); return open_; }

    bool WrapConcrete(ETCS::MBuffer& io, ETCS::SignalContext) override
    {
        uint8_t mark[kMark];
        return io.written + kMark <= ETCS::MBuffer::bufsize && of(io, io.written, mark) && io.writeRaw(mark, kMark);
    }
    bool UnwrapConcrete(ETCS::MBuffer& io, ETCS::SignalContext) override
    {
        uint8_t mark[kMark];
        if (io.written < kMark) return false;
        const size_t n = io.written - kMark;
        if (!of(io, n, mark)
            || etcs_monocypher::crypto_verify16(mark, reinterpret_cast<const uint8_t*>(io.buf) + n) != 0) return false;
        io.written = n;
        io.buf[n]  = '\0';
        return true;
    }
    void CloseConcrete(ETCS::MBuffer&, ETCS::SignalContext) override {}
    ETCS::WireScope ScopeConcrete() const override { return ETCS::WireScope::Socket; }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "NetworkProvider:Seal", this }(); }

private:
    static constexpr size_t kMark = 16;
    bool of(const ETCS::MBuffer& io, size_t n, uint8_t mark[kMark]) const
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!open_) return false;
        etcs_monocypher::crypto_blake2b_keyed(mark, kMark, key_, sizeof key_, reinterpret_cast<const uint8_t*>(io.buf), n);
        return true;
    }
    mutable std::mutex mu_;
    uint8_t            key_[32] = {};
    bool               open_ = false;
};

#endif // NETWORKPROVIDER_SEAL_H__
