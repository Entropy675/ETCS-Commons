#pragma once
#include "../../../core_defs.h"
#include "../../../ontology.h"
#include "RouteRequest.h"
#include <cstdio>
#include <cstring>
#include <mutex>
#include <sstream>
#include <string>

/*
 * LedgerFeed -- a Record's lines of one kind, read over plain HTTP [2026-12-03, the Android app's v0: a phone
 * service polls for the room's alerts with its screen off, before it runs the ETCS runtime itself].
 *
 *   spawn NetworkProvider::LedgerFeed alerts
 *   alerts.Ledger(@pair)          the Record read [never written: this route has no write]
 *   alerts.Mount(alerts)          the path's first segment
 *   alerts.Prefix(‼ )             only lines whose text starts so [empty: every line]
 *   web.AddRequestRoute(@alerts Request @alerts Filter)
 *
 *   GET <mount>/since/<n>   "<next>\n" then "<seq> <author> <text>\n" per matching line after n
 *
 * READ-ONLY and narrow by design: one Record, one prefix, GET only. Whoever can reach the port can read those
 * lines, so a deployment serves it where only its own devices reach [the LAN, later the VPN].
 */
class LedgerFeed : public DeletableBase<LedgerFeed>
{
public:
    WIRE_TYPE_IDENTITY(LedgerFeed);

    static constexpr size_t kRead = 1u << 20, kMaxReply = 64 * 1024;

    bool Ledger(ETCS::RID record)
    {
        if (!resolve(record)) { ETCS_LOG("LedgerFeed", "Ledger: RID:" << record << " is not a Record."); return false; }
        std::lock_guard<std::mutex> l(mu_);
        record_ = record;
        return true;
    }
    bool Mount(const std::string& segment)
    {
        if (segment.empty() || segment.find('/') != std::string::npos) return false;
        std::lock_guard<std::mutex> l(mu_);
        mount_ = segment;
        return true;
    }
    bool Prefix(const std::string& p) { std::lock_guard<std::mutex> l(mu_); prefix_ = p; return true; }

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
        if (io.written != sizeof p) return text(io, "refused: a feed is added with HttpServer.AddRequestRoute\n");
        std::memcpy(&p, io.buf, sizeof p);
        const RouteRequest& req = *reinterpret_cast<const RouteRequest*>(static_cast<uintptr_t>(p));
        ETCS::RID record = 0; std::string mount, prefix;
        { std::lock_guard<std::mutex> l(mu_); record = record_; mount = mount_; prefix = prefix_; }
        if (req.seg.empty() || req.seg[0] != mount) return text(io, "no such path\n");
        if (req.posted() || req.seg.size() != 3 || req.seg[1] != "since") return text(io, "refused: GET " + mount + "/since/<n>\n");
        unsigned long long from = 0;
        if (std::sscanf(req.seg[2].c_str(), "%llu", &from) != 1) return text(io, "refused: not a number\n");
        Record_* r = resolve(record);
        if (!r) return text(io, "refused: the feed has no record\n");

        std::string out;
        uint64_t at = from;
        for (int pass = 0; pass < 64; ++pass)
        {
            std::istringstream in(r->Since(at, kRead));
            std::string line;
            uint64_t to = at;
            bool header = false;
            while (std::getline(in, line))
            {
                if (line.compare(0, 2, "~ ") == 0) continue;
                if (!header)
                {
                    unsigned long long f = 0, t = 0;
                    if (std::sscanf(line.c_str(), "%llu %llu", &f, &t) == 2) { to = t; header = true; }
                    continue;
                }
                const size_t a = line.find(' '), b = a == std::string::npos ? a : line.find(' ', a + 1);
                if (b == std::string::npos) continue;
                if (line.compare(b + 1, prefix.size(), prefix) != 0) continue;
                if (out.size() + line.size() + 1 > kMaxReply) break;
                out += line + "\n";
            }
            if (to <= at) break;
            at = to;
        }
        req.reply = std::to_string(at) + "\n" + out;
        RouteRef::Emit(io, req.reply.data(), req.reply.size(), "text/plain; charset=utf-8");
    }

    bool DeleteConcrete() override
    {
        std::string key = getSourceModule().toString() + ":" + getSourceTag().toString();
        return ETCS::DestroyEvent{ key.c_str(), this }();
    }

private:
    static void text(ETCS::Buffer& io, const std::string& s) { io.reset(); io.writeString(s.c_str()); }
    static Record_* resolve(ETCS::RID rid)
    {
        ETCS::Entity* e = rid ? ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), rid) : nullptr;
        void* rec = e ? e->getInterfacePointer(ETCS::Buffer("Record")) : nullptr;
        return static_cast<Record_*>(rec);
    }
    mutable std::mutex mu_;
    ETCS::RID record_ = 0;
    std::string mount_, prefix_;
};
