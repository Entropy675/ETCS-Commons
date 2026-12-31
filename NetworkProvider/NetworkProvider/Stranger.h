#ifndef NETWORKPROVIDER_STRANGER_H__
#define NETWORKPROVIDER_STRANGER_H__
#include "../../../ontology.h"
#include "WebSocket.h"

#include "mbedtls/platform_util.h"

#include <memory>
#include <string>

/*
 * WHAT THE STRANGERS OF THIS MODULE SHARE (MailRelay.h, HttpsOrigin.h,
 * DnsResolver.h): one conversation on a socket dialled here, and a secret
 * fetched for it at the last moment. The relation is each type's own; this is
 * the machinery beneath it.
 */
namespace etcs_stranger
{

// What a Private holds. It goes on holding it.
inline bool revealed(ETCS::RID from, ETCS::Buffer& out)
{
    ETCS::LifetimeHold h = ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), from);
    void* p = h ? h.get()->getInterfacePointer(ETCS::Buffer("Private")) : nullptr;
    return p && static_cast<Private_*>(p)->Reveal(out);
}
inline void wipe(std::string& s) { if (!s.empty()) mbedtls_platform_zeroize(&s[0], s.size()); s.clear(); }
inline void wipe(ETCS::Buffer& b) { mbedtls_platform_zeroize(b.buf, sizeof b.buf); b.clear(); }

// TLS over the connection `fd` is, from here on, with the certificate checked:
// against the system's anchors, and those in the file `trust` where it is named.
inline std::unique_ptr<etcs_ws::TlsSocket> raise(int fd, const std::string& host, const std::string& trust,
                                                 etcs_link::Bell& bell, std::string& err)
{
    auto tls  = std::make_unique<etcs_ws::TlsSocket>(fd);
    auto conf = std::make_shared<etcs_ws::ClientTls>();
    if (!conf->make(false, err)) return nullptr;
    if (!trust.empty() && mbedtls_x509_crt_parse_file(&conf->ca, trust.c_str()) != 0) { err = "cannot read " + trust; return nullptr; }
    if (!tls->tls().Init(&conf->conf, conf) || mbedtls_ssl_set_hostname(tls->tls().Session(), host.c_str()) != 0)
    { err = "TLS could not be set up"; return nullptr; }
    if (!tls->handshake(bell, err)) return nullptr;
    return tls;
}

// Asleep until `s` answers `events`. No clock: a stopped bell ends it.
inline bool wait(etcs_ws::Socket& s, etcs_link::Bell& bell, short events, std::string& why)
{
    while (true)
        switch (bell.wait(s.fd(), events))
        {
            case etcs_link::Bell::Woke::Socket: return true;
            case etcs_link::Bell::Woke::Rung:   continue;
            default:                            why = "interrupted"; return false;
        }
}
// All of `what`, onto the wire.
inline bool put(etcs_ws::Socket& s, etcs_link::Bell& bell, const std::string& what, std::string& why)
{
    for (size_t at = 0; at < what.size() || s.owes(); )
    {
        const int w = at < what.size() ? s.write(what.data() + at, what.size() - at) : s.flush() ? 0 : -1;
        if (w < 0) { why = "the connection closed"; return false; }
        at += static_cast<size_t>(w);
        if (w == 0 && (at < what.size() || s.owes()) && !wait(s, bell, POLLOUT, why)) return false;
    }
    return true;
}
enum class Came { Bytes, End, Stopped };
// The next bytes, put behind what `in` holds, once there are any.
inline Came more(etcs_ws::Socket& s, etcs_link::Bell& bell, std::string& in, std::string& why)
{
    char b[4096];
    while (true)
    {
        const int n = s.read(b, sizeof b);
        if (n > 0) { in.append(b, static_cast<size_t>(n)); return Came::Bytes; }
        if (n < 0) return Came::End;
        if (!wait(s, bell, POLLIN, why)) return Came::Stopped;
    }
}

} // namespace etcs_stranger

#endif // NETWORKPROVIDER_STRANGER_H__
