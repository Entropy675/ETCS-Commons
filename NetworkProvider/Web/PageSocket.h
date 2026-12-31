#ifndef NETWORKPROVIDER_PAGESOCKET_H__
#define NETWORKPROVIDER_PAGESOCKET_H__
#include "../../../ontology.h"
#include "../NetworkProvider/Bodies.h"

#include <cstdlib>
#include <mutex>
#include <string>

#include <emscripten.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

/*
 * THE SOCKETS UNDER A LINK IN A PAGE. The one socket a page can open anywhere
 * is a WebSocket, and emscripten's connect() opens one: what a send() writes is
 * a message, and a recv() reads the messages as one stream of bytes. The frames
 * and the TLS are the browser's, and so are its pings.
 *
 * There is no socketpair() there and no shutdown(), and an edge needs both
 * (Edge.h). So pair() makes two of emscripten's sockets that are each other's
 * far end: a queue each way of kHeld bytes, with poll, end of file and the
 * refusal of a write as a local pair on Linux has them.
 *
 * All of it runs on the page's own thread, as every descriptor call does there.
 */
namespace etcs_ws
{

constexpr int kHeld = 256 * 1024;

inline bool pair(int sv[2])
{
    return MAIN_THREAD_EM_ASM_INT({
        const IN = 0x41;  const OUT = 0x104;  const ERR = 0x8;  const HUP = 0x10;
        const fail = (errno) => { throw new FS.ErrnoError(errno); };
        const wake = (s, what) => s.stream.node.notifyListeners(what);
        const ops = SOCKFS.etcsPair = SOCKFS.etcsPair || ({
            poll: (s) => (s.held || s.ended ? IN : 0) | (s.far.deaf ? OUT | ERR : s.far.held < s.most ? OUT : 0) | (s.far.closed ? HUP : 0),
            recvmsg: (s, most) => {
                if (!s.held) { if (s.ended) return null; fail(6); }                 // EAGAIN
                const full = s.held >= s.most;
                const out = new Uint8Array(Math.min(most, s.held));
                for (let at = 0; at < out.length;) {
                    const piece = s.got[0].subarray(0, out.length - at);
                    out.set(piece, at);
                    at += piece.length;
                    if (piece.length === s.got[0].length) s.got.shift();
                    else s.got[0] = s.got[0].subarray(piece.length);
                }
                s.held -= out.length;
                if (full) wake(s.far, OUT);
                return { buffer: out };
            },
            sendmsg: (s, from, at, length) => {
                if (s.mute || s.far.deaf) fail(64);                                 // EPIPE
                const n = Math.min(length, s.most - s.far.held);
                if (n <= 0) fail(6);
                const piece = new Uint8Array(n);
                piece.set(from.subarray(at, at + n));
                s.far.got.push(piece);
                s.far.held += n;
                wake(s.far, IN);
                return n;
            },
            shut: (s, reading, writing) => {
                if (reading) { s.deaf = s.ended = true; s.got = []; s.held = 0; }
                if (writing) { s.mute = s.far.ended = true; }
                wake(s, IN | OUT);
                wake(s.far, IN | OUT | (s.closed ? HUP : 0));
            },
            close: (s) => { s.closed = true; ops.shut(s, true, true); },
            ioctl: () => 28
        });
        const end = () => Object.assign(SOCKFS.createSocket(2, 1, 0), {
            sock_ops: ops, most: $1, got: [], held: 0, ended: false, deaf: false, mute: false, closed: false });
        const a = end();
        const b = end();
        a.far = b;
        b.far = a;
        HEAP32[$0 >> 2] = a.stream.fd;
        HEAP32[($0 >> 2) + 1] = b.stream.fd;
        return 1;
    }, sv, kHeld) != 0;
}

// No more is read from `fd`, or no more is written: what shutdown() says.
inline void shut(int fd, int how)
{
    MAIN_THREAD_EM_ASM({
        const s = SOCKFS.getSocket($0);
        if (s && s.sock_ops.shut) s.sock_ops.shut(s, $1 !== 1, $1 !== 0);
    }, fd, how);
}

// A socket to `url`, open. The address given to connect() is not used: the
// WebSocket's is read from websocketArgs as it is made, and it is made before
// connect() returns, so one dial at a time sets it. How long to wait for the
// far side is the browser's to say.
inline int connect_page(const std::string& url, etcs_link::Bell& bell, std::string& err)
{
    static std::mutex one;
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in to{};
    to.sin_family      = AF_INET;
    to.sin_port        = htons(1);
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bool made = false;
    if (fd >= 0)
    {
        std::lock_guard<std::mutex> lock(one);
        MAIN_THREAD_EM_ASM({ SOCKFS.websocketArgs = ({ url: UTF8ToString($0), subprotocol: 'binary' }); }, url.c_str());
        made = ::connect(fd, reinterpret_cast<sockaddr*>(&to), sizeof to) == 0 || errno == EINPROGRESS;
        MAIN_THREAD_EM_ASM({ SOCKFS.websocketArgs = ({}); });
    }
    if (made)
    {
        auto woke = etcs_link::Bell::Woke::Rung;
        while (woke == etcs_link::Bell::Woke::Rung) woke = bell.wait(fd, POLLOUT);
        int       failed = 0;
        socklen_t len    = sizeof failed;
        if (woke == etcs_link::Bell::Woke::Socket && ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &failed, &len) == 0 && failed == 0)
            return fd;
        err = woke == etcs_link::Bell::Woke::Stopped ? "interrupted" : "cannot connect to " + url;
    }
    else err = "the browser takes no such address: " + url;
    if (fd >= 0) ::close(fd);
    return -1;
}

// Where the page came from, as a WebSocket's address: wss://example.org
inline std::string page_origin()
{
    char* at = static_cast<char*>(MAIN_THREAD_EM_ASM_PTR({
        return stringToNewUTF8(location.origin.replace(/^http/, 'ws'));
    }));
    const std::string s = at ? at : "";
    std::free(at);
    return s;
}

} // namespace etcs_ws

#endif // NETWORKPROVIDER_PAGESOCKET_H__
