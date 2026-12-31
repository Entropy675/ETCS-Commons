#ifndef NETWORKPROVIDER_WEBSOCKET_H__
#define NETWORKPROVIDER_WEBSOCKET_H__
#include "../../../ontology.h"
#include "Bodies.h"
#if defined(__EMSCRIPTEN__)
#include "../Web/PageSocket.h"
#else
#include "TLSServerContext.h"
#endif

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#if !defined(__EMSCRIPTEN__)
#include "mbedtls/base64.h"
#include "mbedtls/error.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"
#endif

/*
 * THE WIRE UNDER A LINK: bytes both ways between two runtimes, over
 *
 *   ws:// wss://   a WebSocket, dialled here or upgraded on this server --
 *                  the one kind of socket a browser and a proxy also carry.
 *                  In a page the browser does the frames (Web/PageSocket.h)
 *   unix:<path>    a socket file on this machine
 *
 * What rides on it is a byte stream: where one WebSocket message ends and the
 * next begins means nothing above this file.
 *
 * A Wire is not a Wrapper_ chain. A stage of one transforms one frame, and a
 * TLS record or a WebSocket frame does not line up with one: a read can hold
 * half of either, and pings arrive between them. So a Wire owns its whole
 * connection, and belongs to the one thread that speaks on it. Nothing in it
 * blocks; that thread waits on its Bell (Bodies.h).
 */
namespace etcs_ws
{

// The operating system's randomness, whole or not at all.
inline bool random_bytes(void* out, size_t n)
{
    auto* p = static_cast<uint8_t*>(out);
#if defined(__EMSCRIPTEN__)
    for (; n > 256; p += 256, n -= 256) if (::getentropy(p, 256) != 0) return false;
    return ::getentropy(p, n) == 0;
#else
    while (n)
    {
        const ssize_t r = ::getrandom(p, n, 0);
        if (r < 0) { if (errno == EINTR) continue; return false; }
        p += r; n -= static_cast<size_t>(r);
    }
    return true;
#endif
}

#if !defined(__EMSCRIPTEN__)
// Two connected descriptors, and the end of one direction of either.
inline bool pair(int sv[2]) { return ::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) == 0; }
inline void shut(int fd, int how) { ::shutdown(fd, how); }
#endif

inline void set_nonblocking(int fd)
{
    const int fl = ::fcntl(fd, F_GETFL, 0);
    if (fl != -1) ::fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

// The largest frame written here, and the largest one taken.
constexpr size_t kFrameOut = 64 * 1024;
constexpr size_t kFrameIn  = 1024 * 1024;

// ── A connected socket, plain or under TLS ──────────────────────────────────
class Socket
{
public:
    virtual ~Socket() = default;
    int fd() const { return fd_; }
    // Bytes read or taken for writing; 0 when it would block; -1 when gone.
    virtual int  read(char* out, size_t cap) = 0;
    virtual int  write(const char* p, size_t n) = 0;
    // Pushes on what write() took and the socket has not: false when gone.
    virtual bool flush() { return true; }
    virtual bool owes() const { return false; }

protected:
    explicit Socket(int fd) : fd_(fd) { set_nonblocking(fd_); }
    static bool again() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
    int fd_;
};

class PlainSocket : public Socket
{
public:
    explicit PlainSocket(int fd) : Socket(fd) {}
    ~PlainSocket() override { ::close(fd_); }
    int read(char* out, size_t cap) override
    {
        const ssize_t r = ::recv(fd_, out, cap, 0);
        return r > 0 ? static_cast<int>(r) : r < 0 && again() ? 0 : -1;
    }
    int write(const char* p, size_t n) override
    {
#if defined(__EMSCRIPTEN__)
        n = std::min(n, kFrameOut);          // one message for each write
#endif
        const ssize_t w = ::send(fd_, p, n, MSG_NOSIGNAL);
        return w >= 0 ? static_cast<int>(w) : again() ? 0 : -1;
    }
};

#if !defined(__EMSCRIPTEN__)
// Either end of a TLS session, through TLSServerContext's staged ciphertext.
class TlsSocket : public Socket
{
public:
    explicit TlsSocket(int fd) : Socket(fd), in_(kStage), out_(kStage)
    {
        tls_.BindCipherBuffers(in_.data(), in_.size(), out_.data(), out_.size());
    }
    ~TlsSocket() override
    {
        if (tls_.IsEstablished() && flush() && !owes())
        {
            mbedtls_ssl_close_notify(tls_.Session());
            flush();
        }
        tls_.Free();
        ::close(fd_);
    }
    TLSServerContext& tls() { return tls_; }
    // After a read that said gone: did the far side say so under TLS? A
    // connection that only went may have been cut by anyone on the way.
    bool ended() const { return ended_; }

    int read(char* out, size_t cap) override
    {
        while (true)
        {
            const size_t staged = tls_.CipherIn().unread();
            const int n = tls_.ReadPlain(reinterpret_cast<unsigned char*>(out), cap);
            if (!flush()) return -1;
            if (n > 0) return n;
            if (n == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) continue;
            if (n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) ended_ = true;
            if (!TLSServerContext::IsWouldBlock(n)) return -1;
            // A record that carries no data, a session ticket, is taken and
            // answered "would block" with what came behind it still staged.
            // The socket has no more to say about that, so it is read now.
            const size_t left = tls_.CipherIn().unread();
            if (left > 0 && left < staged) continue;
            const int got = feed();
            if (got <= 0) return got;
        }
    }
    int write(const char* p, size_t n) override
    {
        // One record at a time, each only once the last has left: the stage
        // holds more than a record, so mbedtls is never stopped inside one.
        if (!flush()) return -1;
        if (owes()) return 0;
        const int w = tls_.WritePlain(reinterpret_cast<const unsigned char*>(p), n);
        if (!flush()) return -1;
        return w > 0 ? w : TLSServerContext::IsWouldBlock(w) ? 0 : -1;
    }
    bool flush() override
    {
        TLSServerContext::CipherSpan& o = tls_.CipherOut();
        while (o.unread())
        {
            const ssize_t w = ::send(fd_, o.ptr + o.off, o.unread(), MSG_NOSIGNAL);
            if (w < 0) return again();
            o.off += static_cast<size_t>(w);
        }
        o.reset();
        return true;
    }
    bool owes() const override { return const_cast<TLSServerContext&>(tls_).CipherOut().unread() > 0; }

    // The dialling side's handshake, `bell` ending it.
    bool handshake(etcs_link::Bell& bell, std::string& err)
    {
        while (true)
        {
            const int r = tls_.DriveHandshake();
            if (!flush()) { err = "the connection went during the TLS handshake"; return false; }
            if (r == 0 && !owes()) return true;
            if (r != 0 && !TLSServerContext::IsWouldBlock(r))
            {
                char b[160];
                mbedtls_strerror(r, b, sizeof b);
                err = std::string("TLS handshake: ") + b;
                return false;
            }
            const auto woke = bell.wait(fd_, owes() ? POLLOUT : POLLIN, kHandshakeMs);
            if (woke == etcs_link::Bell::Woke::Stopped) { err = "interrupted"; return false; }
            if (woke == etcs_link::Bell::Woke::Quiet)   { err = "nothing more came during the TLS handshake"; return false; }
            if (!owes() && r != 0 && feed() < 0) { err = "the connection closed during the TLS handshake"; return false; }
        }
    }
    static constexpr int kHandshakeMs = 10000;

private:
    static constexpr size_t kStage = 40 * 1024;   // two TLS records and room
    int feed()
    {
        TLSServerContext::CipherSpan& in = tls_.CipherIn();
        in.compact();
        const ssize_t r = ::recv(fd_, in.ptr + in.len, in.writable(), 0);
        if (r < 0) return again() ? 0 : -1;
        if (r == 0) return -1;
        in.len += static_cast<size_t>(r);
        return static_cast<int>(r);
    }
    std::vector<char> in_, out_;
    TLSServerContext  tls_;
    bool              ended_ = false;
};
#endif

// ── WebSocket frames (RFC 6455) ─────────────────────────────────────────────
enum Op : uint8_t { Cont = 0x0, Text = 0x1, Binary = 0x2, Close = 0x8, Ping = 0x9, Pong = 0xA };

inline void encode(std::string& out, uint8_t op, const char* p, size_t n, bool mask)
{
    const uint8_t m = mask ? 0x80 : 0;
    out += static_cast<char>(0x80 | op);
    if (n < 126) out += static_cast<char>(m | n);
    else
    {
        const int width = n < 65536 ? 2 : 8;
        out += static_cast<char>(m | (width == 2 ? 126 : 127));
        for (int i = width - 1; i >= 0; --i) out += static_cast<char>((static_cast<uint64_t>(n) >> (8 * i)) & 0xFF);
    }
    // What a client sends is masked, and what a server sends is not (5.1).
    char key[4] = { 0, 0, 0, 0 };
    if (mask) { random_bytes(key, 4); out.append(key, 4); }
    const size_t base = out.size();
    out.append(p, n);
    if (mask) for (size_t i = 0; i < n; ++i) out[base + i] = static_cast<char>(out[base + i] ^ key[i & 3]);
}

// Bytes in, whole frames out.
class Decoder
{
public:
    void feed(const char* p, size_t n) { in_.append(p, n); }
    enum class Got { Frame, More, Bad };
    Got next(uint8_t& op, std::string& payload)
    {
        const size_t have = in_.size() - at_;
        const auto*  b    = reinterpret_cast<const uint8_t*>(in_.data() + at_);
        if (have < 2) return more();
        if (b[0] & 0x70) return Got::Bad;
        uint64_t n    = b[1] & 0x7F;
        size_t   head = 2;
        if (n >= 126)
        {
            const int width = n == 126 ? 2 : 8;
            if (have < head + width) return more();
            n = 0;
            for (int i = 0; i < width; ++i) n = (n << 8) | b[head + i];
            head += width;
        }
        if (n > kFrameIn) return Got::Bad;
        const bool masked = b[1] & 0x80;
        const uint8_t* key = b + head;
        if (masked) head += 4;
        if (have < head + n) return more();
        op = b[0] & 0x0F;
        payload.assign(in_, at_ + head, static_cast<size_t>(n));
        if (masked) for (size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<char>(payload[i] ^ key[i & 3]);
        at_ += head + static_cast<size_t>(n);
        return Got::Frame;
    }
private:
    Got more() { in_.erase(0, at_); at_ = 0; return Got::More; }
    std::string in_;
    size_t      at_ = 0;
};

#if !defined(__EMSCRIPTEN__)
// Sec-WebSocket-Accept: what a server answers a client's key with.
inline std::string accept_key(std::string_view key)
{
    const std::string s = std::string(key) + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    uint8_t d[20]; size_t n = 0;
    if (psa_crypto_init() != PSA_SUCCESS
        || psa_hash_compute(PSA_ALG_SHA_1, reinterpret_cast<const uint8_t*>(s.data()), s.size(), d, sizeof d, &n) != PSA_SUCCESS)
        return {};
    unsigned char b64[32]; size_t len = 0;
    mbedtls_base64_encode(b64, sizeof b64, &len, d, n);
    return std::string(reinterpret_cast<char*>(b64), len);
}
#endif

// ── The wire ────────────────────────────────────────────────────────────────
class Wire
{
public:
    enum class Speaks { Bytes, Client, Server };   // raw on a socket file, or an end of a WebSocket
    Wire(std::unique_ptr<Socket> s, Speaks as) : socket_(std::move(s)), as_(as) {}

    int    fd() const { return socket_->fd(); }
    size_t backlog() const { return out_.size() - sent_; }
    bool   owes() const { return backlog() > 0 || socket_->owes(); }

    // Queues `n` bytes to go out; flush() sends what the socket takes.
    void put(const char* p, size_t n)
    {
        if (as_ == Speaks::Bytes) { out_.append(p, n); return; }
        for (size_t at = 0; at < n; at += kFrameOut)
            encode(out_, Binary, p + at, std::min(kFrameOut, n - at), as_ == Speaks::Client);
    }
    // The handshake's own text, before any frame.
    void raw(const std::string& s) { out_ += s; }
    bool flush()
    {
        while (backlog())
        {
            const int w = socket_->write(out_.data() + sent_, backlog());
            if (w < 0) return false;
            if (w == 0) break;
            sent_ += static_cast<size_t>(w);
        }
        if (!backlog()) { out_.clear(); sent_ = 0; }
        else if (sent_ > kFrameIn) { out_.erase(0, sent_); sent_ = 0; }
        return socket_->flush();
    }
    // Appends what has arrived. False once nothing more will: what came
    // before the end is in `in` all the same.
    bool take(std::string& in)
    {
        char buf[16384];
        bool open = true;
        more_ = false;
        while (open)
        {
            const int n = socket_->read(buf, sizeof buf);
            if (n == 0) break;
            if (n < 0) { open = false; break; }
            if (as_ == Speaks::Bytes) in.append(buf, static_cast<size_t>(n));
            else if (!frames(buf, static_cast<size_t>(n), in)) open = false;
            // One helping at a time from a side that never stops sending. The
            // rest may be read already and off the socket: more() says so.
            if (in.size() > kFrameIn) { more_ = true; break; }
        }
        return open;
    }
    bool more() const { return more_; }
    // Whether silence says anything here: only where the far side can be asked
    // for a word. Of a socket file the kernel says when it is over, and of a
    // page's WebSocket the browser does.
    bool probes() const { return as_ != Speaks::Bytes; }
    // Asks the far side to say something: nothing has come for a while.
    void probe() { if (as_ != Speaks::Bytes) encode(out_, Ping, "", 0, as_ == Speaks::Client); }
    void bye()   { if (as_ != Speaks::Bytes) { encode(out_, Close, "\x03\xe8", 2, as_ == Speaks::Client); flush(); } }

    Socket& socket() { return *socket_; }

private:
    bool frames(const char* p, size_t n, std::string& in)
    {
        dec_.feed(p, n);
        uint8_t     op = 0;
        std::string payload;
        while (true)
        {
            const Decoder::Got g = dec_.next(op, payload);
            if (g == Decoder::Got::More) return true;
            if (g == Decoder::Got::Bad)  { ETCS_LOG("WebSocket", "a frame that is not one -- closing."); return false; }
            switch (op)
            {
                case Cont: case Text: case Binary: in += payload; break;
                case Ping:  encode(out_, Pong, payload.data(), payload.size(), as_ == Speaks::Client); break;
                case Pong:  break;
                default:    return false;   // Close, or an opcode there is none of
            }
        }
    }
    std::unique_ptr<Socket> socket_;
    Speaks                  as_;
    Decoder                 dec_;
    std::string             out_;
    size_t                  sent_ = 0;
    bool                    more_ = false;
};

// How long the network is given to answer each step of a dial. A step, not
// the whole: a far side that keeps answering is never cut off.
constexpr int kStepMs = 10000;

// ── ws[s]://host[:port]/path ────────────────────────────────────────────────
struct Url
{
    bool        tls = false;
    std::string host;
    std::string port;
    std::string path = "/";

    static bool parse(const std::string& s, Url& u)
    {
        size_t at = 0;
        if      (s.compare(0, 6, "wss://") == 0) { u.tls = true; at = 6; }
        else if (s.compare(0, 5, "ws://") == 0)  { at = 5; }
        else return false;
        const size_t slash = s.find('/', at);
        std::string  hp    = s.substr(at, slash == std::string::npos ? std::string::npos : slash - at);
        if (slash != std::string::npos) u.path = s.substr(slash);
        const size_t close = hp.empty() || hp[0] != '[' ? std::string::npos : hp.find(']');   // [v6]:port
        const size_t colon = hp.find(':', close == std::string::npos ? 0 : close);
        u.host = close == std::string::npos ? hp.substr(0, colon) : hp.substr(1, close - 1);
        u.port = colon == std::string::npos ? (u.tls ? "443" : "80") : hp.substr(colon + 1);
        // Neither may carry what would end the request line or a header.
        const auto clean = [](const std::string& t)
        { return std::none_of(t.begin(), t.end(), [](unsigned char c) { return c <= ' ' || c == 0x7F; }); };
        return !u.host.empty() && !u.port.empty() && clean(u.host) && clean(u.port) && clean(u.path);
    }
};

#if defined(__EMSCRIPTEN__)
// A wire to `url`. The certificate is the browser's business.
// The browser sends its own cookies; `cookie` is for the native dial.
inline std::unique_ptr<Wire> dial(const std::string& url, bool, etcs_link::Bell& bell, std::string& err,
                                  const std::string& = std::string())
{
    Url u;
    if (!Url::parse(url, u)) { err = "not a ws:// or wss:// address: " + url; return nullptr; }
    const int fd = connect_page(url, bell, err);
    return fd < 0 ? nullptr : std::make_unique<Wire>(std::make_unique<PlainSocket>(fd), Wire::Speaks::Bytes);
}
#else
// A client's TLS config: the system's trust anchors, or none for `insecure`,
// which is for a development server's own certificate.
struct ClientTls
{
    mbedtls_ssl_config conf;
    mbedtls_x509_crt   ca;
    ClientTls()  { mbedtls_ssl_config_init(&conf); mbedtls_x509_crt_init(&ca); }
    ~ClientTls() { mbedtls_ssl_config_free(&conf); mbedtls_x509_crt_free(&ca); }
    bool make(bool insecure, std::string& err)
    {
        static constexpr const char* kAnchors = "/etc/ssl/certs/ca-certificates.crt";
        if (psa_crypto_init() != PSA_SUCCESS
            || mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                           MBEDTLS_SSL_PRESET_DEFAULT) != 0)
        { err = "TLS could not be set up"; return false; }
        if (insecure) { mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE); return true; }
        if (mbedtls_x509_crt_parse_file(&ca, kAnchors) < 0) { err = std::string("no trust anchors at ") + kAnchors; return false; }
        mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);
        mbedtls_ssl_conf_ca_chain(&conf, &ca, nullptr);
        return true;
    }
};

// Waits for one thing on a dial's socket, saying why when it does not come.
inline bool awaited(etcs_link::Bell& bell, int fd, short ev, const char* what, std::string& err)
{
    while (true)
        switch (bell.wait(fd, ev, kStepMs))
        {
            case etcs_link::Bell::Woke::Socket:  return true;
            case etcs_link::Bell::Woke::Rung:    continue;
            case etcs_link::Bell::Woke::Stopped: err = "interrupted"; return false;
            case etcs_link::Bell::Woke::Quiet:   err = std::string("no answer to the ") + what; return false;
        }
}

inline int connect_tcp(const Url& u, etcs_link::Bell& bell, std::string& err)
{
    addrinfo hints{}, *res = nullptr;
    hints.ai_socktype = SOCK_STREAM;
    if (::getaddrinfo(u.host.c_str(), u.port.c_str(), &hints, &res) != 0 || !res)
    { err = "cannot resolve " + u.host; return -1; }
    std::unique_ptr<addrinfo, void (*)(addrinfo*)> held(res, &::freeaddrinfo);
    err = "cannot connect to " + u.host + ":" + u.port;
    for (addrinfo* a = res; a && !bell.stopped(); a = a->ai_next)
    {
        const int fd = ::socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK, a->ai_protocol);
        if (fd < 0) continue;
        int       failed = 0;
        socklen_t len    = sizeof failed;
        std::string why;
        if (::connect(fd, a->ai_addr, a->ai_addrlen) == 0
            || (errno == EINPROGRESS && awaited(bell, fd, POLLOUT, "connect", why)
                && ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &failed, &len) == 0 && failed == 0))
        {
            // The kernel's own word on a peer that stops acknowledging.
            const int one = 1; const unsigned gone_ms = 60000;
            ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
            ::setsockopt(fd, IPPROTO_TCP, TCP_USER_TIMEOUT, &gone_ms, sizeof gone_ms);
            err.clear();
            return fd;
        }
        ::close(fd);
    }
    return -1;
}

inline int connect_file(const std::string& path, std::string& err)
{
    sockaddr_un sa{};
    sa.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof sa.sun_path) { err = "not a socket path: " + path; return -1; }
    std::memcpy(sa.sun_path, path.data(), path.size());
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd >= 0 && ::connect(fd, reinterpret_cast<sockaddr*>(&sa), sizeof sa) == 0) return fd;
    err = "nothing takes guests at " + path + ": " + std::strerror(errno);
    if (fd >= 0) ::close(fd);
    return -1;
}

// A socket file at `path` that only its owner may open. Replaces one left by
// a runtime that is gone, never one something still answers on.
inline int listen_file(const std::string& path, std::string& err)
{
    std::string none;
    if (const int there = connect_file(path, none); there >= 0)
    { ::close(there); err = path + " is taken by a runtime that answers on it"; return -1; }
    struct stat st{};
    if (::lstat(path.c_str(), &st) == 0)
    {
        if (!S_ISSOCK(st.st_mode)) { err = path + " is there, and is not a socket"; return -1; }
        ::unlink(path.c_str());
    }
    sockaddr_un sa{};
    sa.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof sa.sun_path) { err = "not a socket path: " + path; return -1; }
    std::memcpy(sa.sun_path, path.data(), path.size());
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    // The mode is on the socket before the name is: bind gives the file the
    // descriptor's, so there is no moment when another user could open it.
    if (fd >= 0 && ::fchmod(fd, 0600) == 0 && ::bind(fd, reinterpret_cast<sockaddr*>(&sa), sizeof sa) == 0
        && ::chmod(path.c_str(), 0600) == 0 && ::listen(fd, 16) == 0) return fd;
    err = path + ": " + std::strerror(errno);
    if (fd >= 0) ::close(fd);
    return -1;
}

// A wire to `url`, dialled on this thread. Null with `err` saying why.
// `cookie` goes as the upgrade's Cookie header.
inline std::unique_ptr<Wire> dial(const std::string& url, bool insecure, etcs_link::Bell& bell, std::string& err,
                                  const std::string& cookie = std::string())
{
    if (url.compare(0, 5, "unix:") == 0)
    {
        const int fd = connect_file(url.substr(5), err);
        return fd < 0 ? nullptr : std::make_unique<Wire>(std::make_unique<PlainSocket>(fd), Wire::Speaks::Bytes);
    }
    Url u;
    if (!Url::parse(url, u)) { err = "not a ws://, wss:// or unix: address: " + url; return nullptr; }
    const int fd = connect_tcp(u, bell, err);
    if (fd < 0) return nullptr;
    std::unique_ptr<Socket> s;
    if (u.tls)
    {
        auto t    = std::make_unique<TlsSocket>(fd);
        auto conf = std::make_shared<ClientTls>();
        if (!conf->make(insecure, err)) return nullptr;
        if (!t->tls().Init(&conf->conf, conf) || mbedtls_ssl_set_hostname(t->tls().Session(), u.host.c_str()) != 0)
        { err = "TLS could not be set up"; return nullptr; }
        if (insecure) ETCS_LOG("WebSocket", "dialling " << u.host << ":" << u.port << " WITHOUT checking its certificate (insecure).");
        if (!t->handshake(bell, err)) return nullptr;
        s = std::move(t);
    }
    else s = std::make_unique<PlainSocket>(fd);

    unsigned char nonce[16], key[32];
    size_t keylen = 0;
    if (!random_bytes(nonce, sizeof nonce)) { err = "no randomness"; return nullptr; }
    mbedtls_base64_encode(key, sizeof key, &keylen, nonce, sizeof nonce);
    const std::string k(reinterpret_cast<char*>(key), keylen);
    const std::string host = u.host.find(':') == std::string::npos ? u.host : "[" + u.host + "]";
    std::string req = "GET " + u.path + " HTTP/1.1\r\nHost: " + host + ":" + u.port
        + "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " + k
        + (cookie.empty() || cookie.find_first_of("\r\n") != std::string::npos ? std::string() : "\r\nCookie: " + cookie)
        + "\r\nSec-WebSocket-Version: 13\r\n\r\n";
    for (size_t at = 0; at < req.size() || s->owes(); )
    {
        const int w = at < req.size() ? s->write(req.data() + at, req.size() - at) : s->flush() ? 0 : -1;
        if (w < 0) { err = "the connection closed during the upgrade"; return nullptr; }
        at += static_cast<size_t>(w);
        if (w == 0 && (at < req.size() || s->owes()) && !awaited(bell, fd, POLLOUT, "upgrade", err)) return nullptr;
    }
    // The answer's head, a byte at a time: frames may come right behind it,
    // and those are the wire's.
    std::string head;
    while (head.size() < 8192 && (head.size() < 4 || head.compare(head.size() - 4, 4, "\r\n\r\n") != 0))
    {
        char c;
        const int n = s->read(&c, 1);
        if (n < 0) { err = "the connection closed during the upgrade"; return nullptr; }
        if (n == 1) { head += c; continue; }
        if (!awaited(bell, fd, POLLIN, "upgrade", err)) return nullptr;
    }
    if (head.compare(0, 12, "HTTP/1.1 101") != 0)
    { err = "the server does not take links there: " + head.substr(0, head.find("\r\n")); return nullptr; }
    const std::string accept = accept_key(k);
    if (accept.empty() || head.find(accept) == std::string::npos) { err = "the server's upgrade answer is not one"; return nullptr; }
    return std::make_unique<Wire>(std::move(s), Wire::Speaks::Client);
}
#endif

} // namespace etcs_ws

#endif // NETWORKPROVIDER_WEBSOCKET_H__
