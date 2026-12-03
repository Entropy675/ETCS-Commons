#ifndef NETWORKPROVIDER_BLOBSTORE_H__
#define NETWORKPROVIDER_BLOBSTORE_H__
#include "../../../core_defs.h"
#include "../../../ontology.h"
#include "RouteRequest.h"
#include "mbedtls/psa_util.h"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <vector>

/*
 * BlobStore -- bytes kept by their SHA-256, for a page that shares a file [2026-12-02: the chat's
 * attachments]. A request route (HttpServer.AddRequestRoute <rid> Request <rid> Filter), as the
 * registrar is:
 *
 *   POST <mount>/put/<sha256>/<i>/<n>/<type>/<subtype>   body: piece i of n, at most PieceMax bytes
 *        -> "part <i>/<n>"      when pieces are still missing
 *        -> "stored <sha256>"   when all n are here and their concatenation hashes to <sha256>
 *        -> "refused: ..."      anything else, and nothing of it is kept
 *   GET  <mount>/<sha256>       the bytes, with the type they were stored under
 *
 * WHY PIECES: a request is bounded by the connection's accumulator (ETCS_NETWORK_MAX_HEADER_SIZE,
 * 64 KB with its headers), so a photo arrives as many small POSTs and is put together here.
 *
 * WHY A HASH: the address IS the content. A name is only ever 64 hex digits, so no path is built
 * from what a client sent; a file is kept only if its bytes hash to the name it claimed, so nothing
 * is stored under a name it does not earn; the same file twice is stored once.
 *
 * WHAT IS SERVED, AND AS WHAT: only types on an allow-list -- images, PDF, plain text. Never HTML or
 * SVG: a page served from this site under its own origin could run script there, inside the chat.
 * Anything else is refused at put, not downgraded at get.
 *
 * NOT YET: who may put. On the home network before the ceremony the room is open, and so is this,
 * bounded by size; with identity, a put requires the uploader's standing [the room's Allow].
 */
class BlobStore : public DeletableBase<BlobStore>
{
public:
    WIRE_TYPE_IDENTITY(BlobStore);

    static constexpr size_t PieceMax = 60 * 1024;

    bool Root(const std::string& dir)
    {
        if (dir.empty()) return false;
        ::mkdir(dir.c_str(), 0700);
        ::mkdir((dir + "/.part").c_str(), 0700);
        struct stat st {};
        if (::stat((dir + "/.part").c_str(), &st) != 0 || !S_ISDIR(st.st_mode))
        { ETCS_LOG("BlobStore", "Root: cannot use " << dir); return false; }
        std::lock_guard<std::mutex> l(mu_);
        root_ = dir;
        return true;
    }
    bool Mount(const std::string& segment)
    {
        if (segment.empty() || segment.find('/') != std::string::npos) return false;
        std::lock_guard<std::mutex> l(mu_);
        mount_ = segment;
        return true;
    }
    bool MaxBytes(uint64_t n)
    {
        if (n < PieceMax) return false;
        std::lock_guard<std::mutex> l(mu_);
        max_ = n;
        return true;
    }

    // Filter: the path's first segment is this store's mount.
    void Accepts(ETCS::Buffer& io) const
    {
        const std::string path = io.restAsString();
        std::string mount;
        { std::lock_guard<std::mutex> l(mu_); mount = mount_; }
        size_t i = 0;
        while (i < path.size() && path[i] == '/') ++i;
        size_t j = path.find('/', i);
        if (j == std::string::npos) j = path.size();
        io.reset();
        if (!mount.empty() && path.compare(i, j - i, mount) == 0) io.writeString(mount.c_str());
    }

    void Request(ETCS::Buffer& io)
    {
        uint64_t p = 0;
        if (io.written != sizeof p) return text(io, "refused: a store is added with HttpServer.AddRequestRoute\n");
        std::memcpy(&p, io.buf, sizeof p);
        const RouteRequest& req = *reinterpret_cast<const RouteRequest*>(static_cast<uintptr_t>(p));
        std::string root, mount; uint64_t max = 0;
        { std::lock_guard<std::mutex> l(mu_); root = root_; mount = mount_; max = max_; }
        if (root.empty() || req.seg.empty() || req.seg[0] != mount) return text(io, "no such path\n");

        if (!req.posted() && req.seg.size() == 2)                       // GET <mount>/<sha>
        {
            const std::string& h = req.seg[1];
            if (!is_sha(h)) return text(io, "no such file\n");
            std::string type;
            if (!read_file(root + "/" + h + ".type", type) || !allowed(type)) return text(io, "no such file\n");
            if (!read_file(root + "/" + h, req.reply)) return text(io, "no such file\n");
            RouteRef::Emit(io, req.reply.data(), req.reply.size(), type.c_str());
            return;
        }
        if (!(req.posted() && req.seg.size() == 7 && req.seg[1] == "put"))
            return text(io, "no such path\n");

        const std::string& h = req.seg[2];
        const std::string type = req.seg[5] + "/" + req.seg[6];
        unsigned long i = 0, n = 0;
        try { i = std::stoul(req.seg[3]); n = std::stoul(req.seg[4]); } catch (...) { return text(io, "refused: piece numbers\n"); }
        if (!is_sha(h))                                return text(io, "refused: the name is a sha256 in hex\n");
        if (!allowed(type))                            return text(io, "refused: type " + type + " is not served here\n");
        if (n == 0 || i >= n || n * PieceMax > max)    return text(io, "refused: piece " + std::to_string(i) + " of " + std::to_string(n) + " [at most " + std::to_string(max / 1024) + " KB in all]\n");
        if (req.body_len == 0 || req.body_len > PieceMax) return text(io, "refused: a piece is 1 to " + std::to_string(PieceMax) + " bytes\n");

        std::lock_guard<std::mutex> l(put_);
        struct stat st {};
        if (::stat((root + "/" + h).c_str(), &st) == 0) return text(io, "stored " + h + "\n");   // already here
        const std::string part = root + "/.part/" + h + "." + std::to_string(i);
        { std::ofstream o(part, std::ios::binary | std::ios::trunc); o.write(req.body, static_cast<std::streamsize>(req.body_len)); if (!o) return text(io, "refused: cannot write\n"); }

        std::string all;
        for (unsigned long k = 0; k < n; ++k)
        {
            std::string piece;
            if (!read_file(root + "/.part/" + h + "." + std::to_string(k), piece)) return text(io, "part " + std::to_string(i) + "/" + std::to_string(n) + "\n");
            all += piece;
        }
        if (sha256_hex(all) != h)
        {
            for (unsigned long k = 0; k < n; ++k) std::remove((root + "/.part/" + h + "." + std::to_string(k)).c_str());
            return text(io, "refused: the pieces do not hash to " + h + " [discarded]\n");
        }
        { std::ofstream o(root + "/" + h + ".type", std::ios::trunc); o << type; }
        { std::ofstream o(root + "/" + h, std::ios::binary | std::ios::trunc); o.write(all.data(), static_cast<std::streamsize>(all.size())); }
        for (unsigned long k = 0; k < n; ++k) std::remove((root + "/.part/" + h + "." + std::to_string(k)).c_str());
        ETCS_LOG("BlobStore", "stored " << h.substr(0, 16) << " [" << all.size() << " bytes, " << type << "]");
        return text(io, "stored " + h + "\n");
    }

    bool DeleteConcrete() override
    {
        const std::string key = getSourceModule().toString() + ":" + getSourceTag().toString();
        return ETCS::DestroyEvent{key.c_str(), this}();
    }

private:
    static void text(ETCS::Buffer& io, const std::string& s) { io.reset(); io.writeString(s.c_str()); }
    static bool is_sha(const std::string& h)
    {
        if (h.size() != 64) return false;
        for (char c : h) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
        return true;
    }
    static bool allowed(const std::string& t)
    {
        static const char* ok[] = { "image/jpeg", "image/png", "image/webp", "image/gif", "application/pdf", "text/plain" };
        for (const char* a : ok) if (t == a) return true;
        return false;
    }
    static bool read_file(const std::string& path, std::string& out)
    {
        std::ifstream f(path, std::ios::binary);
        if (!f) return false;
        std::ostringstream ss; ss << f.rdbuf();
        out = ss.str();
        return true;
    }
    static std::string sha256_hex(const std::string& data)
    {
        if (psa_crypto_init() != PSA_SUCCESS) return std::string();
        uint8_t d[32]; size_t n = 0;
        if (psa_hash_compute(PSA_ALG_SHA_256, reinterpret_cast<const uint8_t*>(data.data()), data.size(), d, sizeof d, &n) != PSA_SUCCESS || n != 32)
            return std::string();
        static const char* hx = "0123456789abcdef";
        std::string s(64, '0');
        for (int k = 0; k < 32; ++k) { s[2 * k] = hx[d[k] >> 4]; s[2 * k + 1] = hx[d[k] & 15]; }
        return s;
    }

    mutable std::mutex mu_;
    std::mutex         put_;
    std::string        root_, mount_;
    uint64_t           max_ = 10ull * 1024 * 1024;
};
#endif
