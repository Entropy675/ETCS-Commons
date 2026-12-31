#ifndef ACCOUNTPROVIDER_KEYS_H__
#define ACCOUNTPROVIDER_KEYS_H__
#include "../../../ontology.h"
#include "../../../libs/monocypher.h"

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#if defined(__EMSCRIPTEN__)
#include <unistd.h>
#elif defined(_WIN32)
#include <windows.h>
#include <bcrypt.h>
#else
#include <sys/random.h>
#endif

/*
 * WHAT CROSSES IS A SIGNATURE. A password, a mailed code and a session are each
 * the seed of an Ed25519 key, on the person's side. The desk is sent public
 * halves and signatures, and keeps public halves, so nothing it is sent, stores
 * or logs can sign anyone in.
 *
 * A signature is over the site's name, the verb and every field of the request
 * (digest), so one made for one of those is good for no other.
 */
namespace etcs_account
{
namespace mc = etcs_monocypher;

using Id     = std::array<uint8_t, 16>;     // an account's, and a letter's
using Key    = std::array<uint8_t, 32>;     // a public half, an address's hash, an epoch
using Sig    = std::array<uint8_t, 64>;
using Digest = std::array<uint8_t, 64>;

enum class Kind : uint8_t { Page = 0, Loader = 1 };

constexpr size_t kMinPassword = 10;
constexpr size_t kMaxAddress  = 110;        // so that every request fits one Buffer

// Fills n bytes, or says it could not.
inline bool random_bytes(uint8_t* out, size_t n)
{
#if defined(__EMSCRIPTEN__)
    return ::getentropy(out, n) == 0;
#elif defined(_WIN32)
    return BCryptGenRandom(nullptr, out, static_cast<ULONG>(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#else
    for (size_t at = 0; at < n; )
    {
        const ssize_t r = ::getrandom(out + at, n - at, 0);
        if (r < 0) { if (errno == EINTR) continue; return false; }
        at += static_cast<size_t>(r);
    }
    return true;
#endif
}

inline std::string hex(const uint8_t* p, size_t n)
{
    static const char* d = "0123456789abcdef";
    std::string s(n * 2, '0');
    for (size_t i = 0; i < n; ++i) { s[2 * i] = d[p[i] >> 4]; s[2 * i + 1] = d[p[i] & 15]; }
    return s;
}
template <size_t N> inline std::string hex(const std::array<uint8_t, N>& a) { return hex(a.data(), N); }
template <size_t N> inline bool unhex(const std::string& s, std::array<uint8_t, N>& out)
{
    if (s.size() != N * 2) return false;
    const auto v = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                                     : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    for (size_t i = 0; i < N; ++i)
    {
        const int a = v(s[2 * i]), b = v(s[2 * i + 1]);
        if (a < 0 || b < 0) return false;
        out[i] = static_cast<uint8_t>(a << 4 | b);
    }
    return true;
}

template <size_t N> inline void hash(const std::string& s, std::array<uint8_t, N>& out)
{ mc::crypto_blake2b(out.data(), N, reinterpret_cast<const uint8_t*>(s.data()), s.size()); }

// The address as it is kept: lower case, one '@', plain characters. Empty if it
// is not one.
inline std::string normal_address(std::string a)
{
    if (a.size() < 3 || a.size() > kMaxAddress) return {};
    size_t ats = 0;
    for (char& c : a)
    {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        const bool plain = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || std::strchr("._-+@", c);
        if (!plain) return {};
        ats += c == '@';
    }
    return ats == 1 && a.front() != '@' && a.back() != '@' ? a : std::string();
}
inline Key address_hash(const std::string& site, const std::string& address)
{
    Key h;
    hash("ETCS address|" + site + "|" + address, h);
    return h;
}

inline Digest digest(const std::string& site, const std::string& verb, const std::string& fields)
{
    Digest d;
    hash("ETCS account 1|" + site + "|" + verb + "|" + fields, d);
    return d;
}
inline bool signed_by(const Key& k, const Digest& d, const Sig& s)
{ return mc::crypto_ed25519_check(s.data(), k.data(), d.data(), d.size()) == 0; }

// One secret half, wiped when it goes.
class KeyPair
{
public:
    KeyPair() = default;
    ~KeyPair() { wipe(); }
    KeyPair(const KeyPair&)            = delete;
    KeyPair& operator=(const KeyPair&) = delete;

    bool held() const         { return held_; }
    const Key& pub() const    { return pub_; }
    const Key& seed() const   { return seed_; }
    void wipe()
    {
        mc::crypto_wipe(seed_.data(), seed_.size());
        mc::crypto_wipe(secret_, sizeof secret_);
        pub_  = {};
        held_ = false;
    }
    void take(const Key& seed)
    {
        seed_ = seed;
        Key once = seed;                    // key_pair wipes the seed it is given
        mc::crypto_ed25519_key_pair(secret_, pub_.data(), once.data());
        held_ = true;
    }
    bool fresh()
    {
        Key s;
        const bool ok = random_bytes(s.data(), s.size());
        if (ok) take(s);
        mc::crypto_wipe(s.data(), s.size());
        return ok;
    }
    // Argon2id, 32 MB and 3 passes. The salt is the site and the address, which
    // anyone may know: it is there so that no two people's keys are one guess.
    void from_password(const std::string& site, const std::string& address, const char* pw, size_t n)
    {
        std::array<uint8_t, 16> salt;
        hash("ETCS login|" + site + "|" + address, salt);
        std::vector<uint8_t> work(size_t(32768) * 1024);
        const mc::crypto_argon2_config how{ CRYPTO_ARGON2_ID, 32768, 3, 1 };
        const mc::crypto_argon2_inputs in{ reinterpret_cast<const uint8_t*>(pw), salt.data(),
                                           static_cast<uint32_t>(n), static_cast<uint32_t>(salt.size()) };
        Key s;
        mc::crypto_argon2(s.data(), s.size(), work.data(), how, in, mc::crypto_argon2_no_extras);
        mc::crypto_wipe(work.data(), work.size());
        take(s);
        mc::crypto_wipe(s.data(), s.size());
    }
    void from_code(const std::string& site, const Id& code)
    {
        Key s;
        std::string m = "ETCS code|" + site + "|";
        m.append(reinterpret_cast<const char*>(code.data()), code.size());
        hash(m, s);
        mc::crypto_wipe(&m[0], m.size());
        take(s);
        mc::crypto_wipe(s.data(), s.size());
    }
    Sig sign(const Digest& d) const
    {
        Sig s;
        mc::crypto_ed25519_sign(s.data(), secret_, d.data(), d.size());
        return s;
    }

private:
    Key     seed_{}, pub_{};
    uint8_t secret_[64] = {};
    bool    held_ = false;
};

// A code as a person reads it: 26 letters and digits, none easily taken for
// another. Case, spaces and dashes are ignored on the way back in.
inline std::string code_text(const Id& code)
{
    static const char* a = "abcdefghjkmnpqrstvwxyz0123456789";   // 32, without i l o u
    std::string s;
    uint32_t bits = 0; int n = 0;
    for (uint8_t b : code)
    {
        bits = bits << 8 | b; n += 8;
        while (n >= 5) { n -= 5; s += a[bits >> n & 31]; }
    }
    s += a[bits << (5 - n) & 31];
    return s;
}
inline bool code_from(const char* t, size_t len, Id& code)
{
    static const char* a = "abcdefghjkmnpqrstvwxyz0123456789";
    uint32_t bits = 0; int n = 0; size_t at = 0;
    for (size_t i = 0; i < len; ++i)
    {
        char c = t[i];
        if (c == ' ' || c == '-') continue;
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        const char* p = c ? std::strchr(a, c) : nullptr;
        if (!p) return false;
        bits = bits << 5 | static_cast<uint32_t>(p - a); n += 5;
        if (n >= 8) { n -= 8; if (at == code.size()) return false; code[at++] = static_cast<uint8_t>(bits >> n); }
    }
    return at == code.size() && n == 2 && (bits & 3) == 0;
}

// ── A request: its fields, then its signatures ──────────────────────────────
struct Fields
{
    std::string s;
    Fields& raw(const void* p, size_t n) { s.append(static_cast<const char*>(p), n); return *this; }
    template <size_t N> Fields& add(const std::array<uint8_t, N>& a) { return raw(a.data(), N); }
    Fields& add(uint64_t v) { for (int i = 0; i < 8; ++i) s += static_cast<char>(v >> 8 * i & 0xff); return *this; }
    Fields& add(Kind k)     { s += static_cast<char>(k); return *this; }
};
// Read from the front, with the signatures taken off the back first.
struct Request
{
    std::string fields;
    std::vector<Sig> sigs;
    size_t at = 0;
    bool   ok = true;
    Request(const ETCS::Buffer& in, size_t signatures) : fields(in.buf, in.written)
    {
        if (fields.size() < signatures * sizeof(Sig)) { ok = false; return; }
        const size_t end = fields.size() - signatures * sizeof(Sig);
        sigs.resize(signatures);
        for (size_t i = 0; i < signatures; ++i) std::memcpy(sigs[i].data(), fields.data() + end + i * sizeof(Sig), sizeof(Sig));
        fields.resize(end);
    }
    template <size_t N> std::array<uint8_t, N> take()
    {
        std::array<uint8_t, N> a{};
        if (fields.size() - at < N) { ok = false; at = fields.size(); return a; }
        std::memcpy(a.data(), fields.data() + at, N);
        at += N;
        return a;
    }
    uint64_t number() { const auto a = take<8>(); uint64_t v = 0; for (int i = 0; i < 8; ++i) v |= uint64_t(a[size_t(i)]) << 8 * i; return v; }
    Kind     kind()   { const uint8_t k = take<1>()[0]; if (k > 1) ok = false; return static_cast<Kind>(k); }
    std::string rest() { std::string r = fields.substr(at); at = fields.size(); return r; }
    bool whole() const { return ok && at == fields.size(); }
};

} // namespace etcs_account

#endif // ACCOUNTPROVIDER_KEYS_H__
