#ifndef NETWORKPROVIDER_MAILBOX_H__
#define NETWORKPROVIDER_MAILBOX_H__
#include "../../../ontology.h"
#include "Ledger.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

/*
 * Mailbox -- one reader's place in a Record: what has come to it, and what of
 * that it has taken.
 *
 * NOT A SECOND STORE. Mail is the lines of a Record (Ledger.h) -- a pair's
 * ledger, credited by proof, both sides appending -- and a mailbox holds no
 * line of its own: only which of them its reader has taken. So the record
 * stays the one ordered history both sides agree on by its head, and a
 * mailbox can be dropped and made again with nothing lost but the reader's
 * place.
 *
 * A CHILD OF ITS READER, as a Device is of what it lets draw: an entity with
 * a Mailbox under it is a recipient (a Session, an agent's resident store),
 * and that is the whole of being one -- `who.spawn(NetworkProvider::Mailbox
 * box)`, `box.Create(@book me)`. `me` is what the reader's own lines are
 * authored as in the record (a:<account> under Credit(proof), or a name).
 *
 * WHAT IS MAIL TO THE READER: every line another author wrote, from where the
 * mailbox was made; and a line the reader wrote itself only when it is a
 * reminder ("at <unix seconds> <text>", Remind). Either kind pegged "at <t>"
 * is due from <t> on, and not before; the rest is due when it is appended.
 * Pegged lines can come due out of order, so what is taken is a set above a
 * frontier: every line below the frontier is taken or was never mail.
 *
 * TAKING IS THE READER'S ACT (Take), and the only state: the frontier and the
 * set, the value behind "mailbox", kept by a Persistence child like a
 * ledger's lines. Due and Await only read.
 *
 * AWAIT IS THE EARLY BEAT. A reader that wakes on a rhythm (a heartbeat) can
 * also wait here: Await <seconds> returns as soon as anything is due, or when
 * the seconds are up, so a line arriving is what wakes it rather than the
 * next beat.
 */
class Mailbox : public EnvironmentalBase<Mailbox>, public DeletableBase<Mailbox>
{
public:
    WIRE_TYPE_IDENTITY(Mailbox);

    static constexpr size_t kRead = 1u << 20;   // how much of the record one look reads

    Mailbox()
    {
        bindValue(ETCS::Buffer("mailbox"), ETCS::Entity::ValueBinding{
            this,
            [](void* self, std::string& out) { static_cast<Mailbox*>(self)->writeState(out); },
            [](void* self, const std::string& in) { return static_cast<Mailbox*>(self)->readState(in); },
            [](void* self) {
                Mailbox* m = static_cast<Mailbox*>(self);
                std::string s; m->writeState(s);
                return XXH3_64bits(s.data(), s.size());
            } });
    }

    // Create <record> <me>: read `record`'s lines as `me`'s mail, from its head now on.
    bool Create(ETCS::RID record, const std::string& me)
    {
        Record_* r = resolve(record);
        if (!r) { ETCS_LOG("Mailbox", "Create: RID:" << record << " is not a Record."); return false; }
        if (me.empty()) { ETCS_LOG("Mailbox", "Create: whose mail -- the reader's author name is needed."); return false; }
        uint64_t head = 0;
        std::sscanf(r->Head().c_str(), "%llu", reinterpret_cast<unsigned long long*>(&head));
        std::lock_guard<std::mutex> lock(mu_);
        record_ = record;
        me_ = me;
        if (!made_) { frontier_ = head; taken_.clear(); made_ = true; }
        this->addTag("active");
        return true;
    }

    // Remind <when> <text...>: a line to the reader itself, due at <when> -- unix
    // seconds, or +<seconds> from now. Appended to the record as the reader.
    uint64_t Remind(const std::string& when, const std::string& text)
    {
        Record_* r = nullptr;
        std::string me;
        { std::lock_guard<std::mutex> lock(mu_); r = resolve(record_); me = me_; }
        if (!r || text.empty() || when.empty()) return UINT64_MAX;
        long long t = 0;
        if (when[0] == '+') t = static_cast<long long>(now()) + std::atoll(when.c_str() + 1);
        else t = std::atoll(when.c_str());
        if (t <= 0) return UINT64_MAX;
        return r->Append(me, "at " + std::to_string(t) + " " + text);
    }

    struct Mail { uint64_t seq; std::string author, text; long long at; };

    // What has come and is due, not yet taken: "<seq> <author> <text>" per line.
    std::vector<Mail> Due() const
    {
        std::vector<Mail> out;
        Record_* r = nullptr;
        uint64_t from = 0;
        std::string me;
        std::set<uint64_t> taken;
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (!made_) return out;
            r = resolve(record_); from = frontier_; me = me_; taken = taken_;
        }
        if (!r) return out;
        const long long t = static_cast<long long>(now());
        for (const Mail& m : read(r, from, me))
            if (!taken.count(m.seq) && m.at <= t) out.push_back(m);
        return out;
    }

    // Take <seq>: the reader has it. Refused for a line that is not its mail.
    bool Take(uint64_t seq)
    {
        Record_* r = nullptr;
        uint64_t from = 0;
        std::string me;
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (!made_ || seq < frontier_ || taken_.count(seq)) return false;
            r = resolve(record_); from = frontier_; me = me_;
        }
        if (!r) return false;
        const std::vector<Mail> mail = read(r, from, me);
        bool found = false;
        for (const Mail& m : mail) if (m.seq == seq) { found = true; break; }
        if (!found) return false;
        std::lock_guard<std::mutex> lock(mu_);
        taken_.insert(seq);
        // The frontier passes every line that is taken or was never mail.
        std::set<uint64_t> is_mail;
        for (const Mail& m : mail) is_mail.insert(m.seq);
        unsigned long long head = from;
        std::sscanf(r->Head().c_str(), "%llu", &head);
        while (frontier_ < head && (taken_.count(frontier_) || !is_mail.count(frontier_)))
        {
            taken_.erase(frontier_);
            ++frontier_;
        }
        return true;
    }

    // "<frontier> <taken above it> <due now>".
    std::string Frontier() const
    {
        const size_t due = Due().size();
        std::lock_guard<std::mutex> lock(mu_);
        return std::to_string(frontier_) + " " + std::to_string(taken_.size()) + " " + std::to_string(due);
    }

    // Await <seconds>: how many are due, as soon as any are, or 0 when the
    // seconds are up (or the asker is interrupted).
    size_t Await(uint32_t seconds, const ETCS::SignalContext& ctx) const
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
        for (;;)
        {
            const size_t n = Due().size();
            if (n) return n;
            if (std::chrono::steady_clock::now() >= until || ctx.isInterrupted() || ctx.isTerminated()) return 0;
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
    }

    bool DeleteConcrete() override
    {
        std::string key = getSourceModule().toString() + ":" + getSourceTag().toString();
        return ETCS::DestroyEvent{ key.c_str(), this }();
    }
    // The place is back on the surface already (the "mailbox" binding read it).
    bool RebuildLocalConcrete(const ETCS::EnvironmentState&) override  { return true; }
    bool ReflectRemoteConcrete(const ETCS::EnvironmentState&) override { return true; }

private:
    static uint64_t now() { return static_cast<uint64_t>(std::time(nullptr)); }
    static Record_* resolve(ETCS::RID rid)
    {
        ETCS::Entity* e = rid ? ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), rid) : nullptr;
        void* rec = e ? e->getInterfacePointer(ETCS::Buffer("Record")) : nullptr;
        return static_cast<Record_*>(rec);
    }
    // The reader's mail from `from` on, due or not: "at" pegs read off.
    static std::vector<Mail> read(Record_* r, uint64_t from, const std::string& me)
    {
        std::vector<Mail> out;
        uint64_t at = from;
        for (int pass = 0; pass < 64; ++pass)
        {
            const std::string s = r->Since(at, kRead);
            std::istringstream in(s);
            std::string line;
            uint64_t to = at;
            bool header = false;
            while (std::getline(in, line))
            {
                if (line.compare(0, 2, "~ ") == 0) continue;          // a checkpoint: the lines follow from it
                if (!header)
                {
                    unsigned long long f = 0, t = 0;
                    if (std::sscanf(line.c_str(), "%llu %llu", &f, &t) == 2) { to = t; header = true; }
                    continue;
                }
                const size_t a = line.find(' '), b = a == std::string::npos ? a : line.find(' ', a + 1);
                if (b == std::string::npos) continue;
                Mail m{ std::strtoull(line.c_str(), nullptr, 10), line.substr(a + 1, b - a - 1), line.substr(b + 1), 0 };
                if (m.text.compare(0, 3, "at ") == 0)
                {
                    const size_t e = m.text.find(' ', 3);
                    m.at = std::atoll(m.text.c_str() + 3);
                    if (e != std::string::npos) m.text = m.text.substr(e + 1);
                }
                else if (m.author == me) continue;                  // the reader's own word is not its mail
                out.push_back(std::move(m));
            }
            if (!header || to <= at) break;                          // nothing more
            at = to;
        }
        return out;
    }
    // The "mailbox" value: "<made> <frontier> <taken...>".
    void writeState(std::string& out) const
    {
        std::lock_guard<std::mutex> lock(mu_);
        out = std::string(made_ ? "1 " : "0 ") + std::to_string(frontier_);
        for (uint64_t s : taken_) out += " " + std::to_string(s);
    }
    bool readState(const std::string& in)
    {
        std::istringstream s(in);
        int made = 0;
        unsigned long long f = 0, t = 0;
        if (!(s >> made >> f)) return false;
        std::lock_guard<std::mutex> lock(mu_);
        made_ = made != 0;
        frontier_ = f;
        taken_.clear();
        while (s >> t) taken_.insert(t);
        return true;
    }

    mutable std::mutex  mu_;
    ETCS::RID           record_   = 0;
    std::string         me_;
    bool                made_     = false;
    uint64_t            frontier_ = 0;
    std::set<uint64_t>  taken_;
};

#endif // NETWORKPROVIDER_MAILBOX_H__
