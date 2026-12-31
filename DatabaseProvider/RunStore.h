#ifndef DATABASEPROVIDER_RUNSTORE_H__
#define DATABASEPROVIDER_RUNSTORE_H__

#include "OS/SqliteLocalDatabase.h"
#include "../../libs.h"

#include <cstdint>
#include <optional>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

/*
 * ── RUNS, AS ROWS ─────────────────────────────────────────────────────────
 *
 * Where the messages of ontology/RecordStream.h lie in a database, a column to
 * a field:
 *
 *   runs          one started process and the ones that went on with it
 *   run_scripts   the scripts it began with, whole
 *   run_inputs    every input, at its place in the tree's order. What lies
 *                 beside one is a blob, until another input lets go of it
 *   run_records   the hashes of every Record
 *   run_values    the values of the newest whole Record. The ones before it are
 *                 dropped, and their hashes stay
 *   blobs         bytes, once each, by the hash of them. A value longer than a
 *                 frame lies here, so a layer nobody drew on is kept once
 *   blob_parts    the rest of one that came as a stream and is longer than a
 *                 part, a part to a row, from 1. It goes with its row in blobs
 *   blob_records  what a BlobRecord says of them (BlobRecord.h)
 *   blob_openers  which type opens what is labelled so, a row to a label
 *
 * WHEN A ROW WAS STORED is a column with a default: the table reads the clock,
 * once, as the row goes in, and that is the only place a clock is read. A row
 * that is copied takes its time along.
 *
 * WHAT NAMES BYTES SAYS THEIR HASH AND THE TYPE THAT STORES THEM (blob, blob_in),
 * and never where they are. A run said back finds them in its own database, or
 * in any other of that type that is open (store_find): they may have been moved,
 * or a script of a later runtime may have opened the one that has them.
 *
 * RIDs and hashes are text, in the digits every log line says them in: they run
 * past what an SQL integer holds.
 */

// One prepared statement, let go with its scope. Any step that failed is in ok.
class StoreStatement
{
public:
    StoreStatement(SqliteLocalDatabase& db, const char* sql) : m_db(db), m_at(db.Prepare(sql)), m_ok(m_at != nullptr) {}
    ~StoreStatement() { m_db.Finalize(m_at); }
    StoreStatement(const StoreStatement&) = delete;
    StoreStatement& operator=(const StoreStatement&) = delete;

    StoreStatement& number(uint64_t v)           { return bind(DatabaseValue::integer(static_cast<int64_t>(v))); }
    StoreStatement& digits(uint64_t v)           { return text(std::to_string(v)); }
    StoreStatement& text(const std::string& s)   { return bind(DatabaseValue::text(s.data(), s.size())); }
    StoreStatement& text(const ETCS::Buffer& b)  { return bind(DatabaseValue::text(b.buf, b.written)); }
    StoreStatement& bytes(const void* p, size_t n) { return bind(DatabaseValue::blob(n ? p : "", n)); }
    StoreStatement& nothing()                    { return bind(DatabaseValue()); }

    // True while there is a row to read.
    bool row()
    {
        const int got = m_ok ? m_db.Step(m_at) : -1;
        m_ok = m_ok && got >= 0;
        return got == 1;
    }
    // For one that has no rows.
    bool run() { row(); return m_ok; }
    bool ok() const { return m_ok; }

    uint64_t asNumber(int col) const { return static_cast<uint64_t>(value(col).i); }
    uint64_t asDigits(int col) const { return std::strtoull(asText(col).c_str(), nullptr, 10); }
    std::string asText(int col) const
    { const DatabaseValue v = value(col); return std::string(static_cast<const char*>(v.p ? v.p : ""), v.n); }
    std::vector<char> asBytes(int col) const
    {
        const DatabaseValue v = value(col);
        const char* p = static_cast<const char*>(v.p);
        return p ? std::vector<char>(p, p + v.n) : std::vector<char>();
    }

private:
    StoreStatement& bind(const DatabaseValue& v) { m_ok = m_ok && m_db.Bind(m_at, ++m_bound, v); return *this; }
    DatabaseValue value(int col) const { DatabaseValue v; m_db.Column(m_at, col, v); return v; }

    SqliteLocalDatabase& m_db;
    void*                m_at;
    int                  m_bound = 0;
    bool                 m_ok;
};

inline bool store_tables(SqliteLocalDatabase& db)
{
    static const char* const tables[] = {
        // What is deleted is overwritten, not only unlinked: it may be deleted
        // because it must not be readable any more.
        "PRAGMA secure_delete = ON",
        "CREATE TABLE IF NOT EXISTS runs (id INTEGER PRIMARY KEY AUTOINCREMENT, top TEXT NOT NULL, type TEXT NOT NULL,"
        " stored_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%d %H:%M:%SZ', 'now')))",
        "CREATE TABLE IF NOT EXISTS run_scripts (run INTEGER NOT NULL, ord INTEGER NOT NULL, path TEXT NOT NULL,"
        " body TEXT NOT NULL, PRIMARY KEY (run, ord))",
        "CREATE TABLE IF NOT EXISTS run_inputs (run INTEGER NOT NULL, place INTEGER NOT NULL, rid TEXT NOT NULL,"
        " input BLOB NOT NULL, blob TEXT, blob_in TEXT, action TEXT, chain TEXT NOT NULL,"
        " stored_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%d %H:%M:%SZ', 'now')),"
        " PRIMARY KEY (run, place))",
        "CREATE TABLE IF NOT EXISTS run_records (run INTEGER NOT NULL, place INTEGER NOT NULL, chain TEXT NOT NULL,"
        " state TEXT NOT NULL, data TEXT NOT NULL, whole INTEGER NOT NULL,"
        " stored_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%d %H:%M:%SZ', 'now')), PRIMARY KEY (run, place))",
        "CREATE TABLE IF NOT EXISTS run_values (run INTEGER NOT NULL, place INTEGER NOT NULL, ord INTEGER NOT NULL,"
        " rid TEXT NOT NULL, type TEXT NOT NULL, type_hash TEXT NOT NULL, name TEXT NOT NULL,"
        " value BLOB, blob TEXT, blob_in TEXT, PRIMARY KEY (run, place, ord))",
        "CREATE TABLE IF NOT EXISTS blobs (hash TEXT PRIMARY KEY, bytes BLOB NOT NULL)",
        "CREATE TABLE IF NOT EXISTS blob_parts (hash TEXT NOT NULL, n INTEGER NOT NULL, bytes BLOB NOT NULL, PRIMARY KEY (hash, n))",
        "CREATE TRIGGER IF NOT EXISTS blob_parts_go AFTER DELETE ON blobs BEGIN DELETE FROM blob_parts WHERE hash = OLD.hash; END",
        "CREATE TABLE IF NOT EXISTS blob_records (hash TEXT NOT NULL, size INTEGER NOT NULL, type TEXT NOT NULL,"
        " stored_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%d %H:%M:%SZ', 'now')), PRIMARY KEY (hash, type))",
        "CREATE TABLE IF NOT EXISTS blob_openers (type TEXT PRIMARY KEY, opens TEXT NOT NULL,"
        " stored_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%d %H:%M:%SZ', 'now')))",
    };
    for (const char* sql : tables) if (!StoreStatement(db, sql).run()) return false;
    return true;
}

// What bytes lie under: their SHA-256, taken as they come.
class StoreHash
{
public:
    StoreHash() { picohash_init_sha256(&m_c); }
    void add(const char* p, size_t n) { picohash_update(&m_c, p, n); }
    std::string said()
    {
        unsigned char digest[PICOHASH_SHA256_DIGEST_LENGTH];
        picohash_final(&m_c, digest);
        static const char digits[] = "0123456789abcdef";
        std::string out;
        for (unsigned char d : digest) { out += digits[d >> 4]; out += digits[d & 15]; }
        return out;
    }

private:
    picohash_ctx_t m_c;
};
inline std::string store_hash(const std::vector<char>& bytes)
{ StoreHash h; h.add(bytes.data(), bytes.size()); return h.said(); }

// The bytes under their hash, once however often they are given.
inline bool store_blob(SqliteLocalDatabase& db, const std::string& hash, const std::vector<char>& bytes)
{ return StoreStatement(db, "INSERT OR IGNORE INTO blobs (hash, bytes) VALUES (?, ?)").text(hash).bytes(bytes.data(), bytes.size()).run(); }

// Part `n` of what lies under a hash. False past the last.
inline bool store_blob_part(SqliteLocalDatabase& db, const std::string& hash, uint64_t n, std::vector<char>& out)
{
    StoreStatement s(db, n ? "SELECT bytes FROM blob_parts WHERE hash = ? AND n = ?" : "SELECT bytes FROM blobs WHERE hash = ?");
    s.text(hash);
    if (n) s.number(n);
    if (!s.row()) return false;
    out = s.asBytes(0);
    return true;
}

// All of it, for what is whole in memory wherever it is used. False when it isn't
// there, or is not what the hash says any more.
inline bool store_blob_whole(SqliteLocalDatabase& db, const std::string& hash, std::vector<char>& all)
{
    std::vector<char> part;
    all.clear();
    for (uint64_t n = 0; store_blob_part(db, hash, n, part); ++n) all.insert(all.end(), part.begin(), part.end());
    return store_hash(all) == hash;
}

// This type, as what stores the bytes that a run names.
inline const std::string STORE_TYPE = "DatabaseProvider:LocalDatabase";

// The bytes of that name, from `db` or from another database that is open.
inline bool store_find(SqliteLocalDatabase& db, const std::string& hash, const std::string& in, std::vector<char>& all)
{
    if (store_blob_whole(db, hash, all)) return true;
    auto&      lists = ETCS::EventNode::getInstance().ridMap;
    const auto open  = lists.find(ETCS::Buffer("LocalDatabase"));
    std::vector<ETCS::RID> rids;
    if (in == STORE_TYPE && open != lists.end()) open->second.invoke_collect_rids(rids);
    for (ETCS::RID rid : rids)
    {
        ETCS::LifetimeHold held = ETCS::LifetimeHold::adopt(open->second.invoke_hold(rid));
        SqliteLocalDatabase* at = held ? static_cast<SqliteLocalDatabase*>(held.get()->getTrueType()) : nullptr;
        if (!at || at == &db || !at->IsOpenConcrete()) continue;
        if (StoreStatement(*at, "SELECT 1 FROM sqlite_master WHERE name = 'blobs'").row() && store_blob_whole(*at, hash, all)) return true;
    }
    all.clear();
    return false;
}

// Bytes nothing names any more.
inline bool store_drop_loose_blobs(SqliteLocalDatabase& db)
{
    return StoreStatement(db, "DELETE FROM blobs WHERE NOT EXISTS (SELECT 1 FROM blob_records r WHERE r.hash = blobs.hash)"
                              " AND hash NOT IN (SELECT blob FROM run_values WHERE blob IS NOT NULL)"
                              " AND hash NOT IN (SELECT blob FROM run_inputs WHERE blob IS NOT NULL)").run();
}

// What lies beside the input at `place` goes, in that run and in every one that
// was copied from it or that it was copied from: there it is the same row but
// for the run. The values of their Records can hold it as well, so those go,
// and their hashes stay.
inline bool store_let_go(SqliteLocalDatabase& db, uint64_t run, uint64_t place)
{
    static const char* const same = "(SELECT o.run FROM run_inputs o JOIN run_inputs i ON i.place = o.place AND i.rid = o.rid"
                                    " AND i.input = o.input AND i.stored_at = o.stored_at WHERE i.run = ? AND i.place = ?)";
    return StoreStatement(db, (std::string("DELETE FROM run_values WHERE run IN ") + same).c_str()).number(run).number(place).run()
        && StoreStatement(db, (std::string("UPDATE run_inputs SET blob = NULL WHERE place = ? AND run IN ") + same).c_str())
               .number(place).number(run).number(place).run()
        && store_drop_loose_blobs(db);
}

// The values of a run's Records, all runs' when it is 0. What they hashed to,
// and every input, stay.
inline bool store_drop_values(SqliteLocalDatabase& db, uint64_t run, const ETCS::SignalContext& told)
{
    SqliteLocalDatabase::Turn turn(db, told);
    if (!turn || !store_tables(db)) return false;
    auto guard = db.Transaction();
    if (!guard.began) return false;
    const bool ok = (run ? StoreStatement(db, "DELETE FROM run_values WHERE run = ?").number(run).run()
                         : StoreStatement(db, "DELETE FROM run_values").run())
                    && store_drop_loose_blobs(db);
    return ok && guard.commit();
}

/*
 * The writing end: one message after another, as they come.
 *
 * WHAT BELONGS TOGETHER IS ONE TRANSACTION. A kill leaves whole groups: every
 * input up to some place, and Records with all of their values or not there.
 *
 * A RUN IS A ROW ONCE SOMETHING ENTERED IT, so starting and leaving a program
 * is not one. Going on with a run whose newest inputs were not taken makes a
 * run of its own, with what was taken copied, and leaves the other as it is.
 */
class RunKeeper
{
public:
    RunKeeper(SqliteLocalDatabase& db, const ETCS::SignalContext& told) : m_db(db), m_told(told) {}
    ~RunKeeper() { if (m_open) close(false); }

    // False when it could not be kept; nothing of its group is then.
    bool Take(ETCS::RunSays what, ETCS::RunWords& w, bool more)
    {
        // How it began is no row yet (begun), so it takes no turn on the database.
        const bool row = what != ETCS::RunSays::Start && what != ETCS::RunSays::Script;
        const bool ok  = (!row || m_open || open()) && take(what, w);
        if (!ok) return false;
        return more || !m_open || close(true);
    }

    // The stream is over. Inputs that came are kept though more of their group
    // did not; a Record is not.
    bool End()
    {
        return !m_open || close(!m_values_due);
    }

    uint64_t Run() const { return m_run; }
    // The ones in the store: a group that is not has none.
    uint64_t Inputs() const { return m_inputs; }
    uint64_t Records() const { return m_records; }

private:
    bool open()
    {
        m_turn.emplace(m_db, m_told);
        m_open = *m_turn && m_db.BeginTransaction();
        if (!m_open)
        {
            const bool had = static_cast<bool>(*m_turn);
            m_turn.reset();
            if (!had) return false;     // told while it waited
            ETCS_LOG("RunKeeper", "a script has a transaction open on this database: keep a run on one of its own.");
        }
        return m_open;
    }
    // The group is over, and is in the store or nothing of it is.
    bool close(bool keep)
    {
        const bool kept = keep ? m_db.Commit() : (m_db.Rollback(), false);
        m_open = false;
        m_turn.reset();
        if (!kept) return false;
        m_inputs += std::exchange(m_new_inputs, 0);
        m_records += std::exchange(m_new_records, 0);
        m_kept.mapped().Stored(m_through);
        return true;
    }

    bool take(ETCS::RunSays what, ETCS::RunWords& w)
    {
        switch (what)
        {
        case ETCS::RunSays::Start:
        {
            std::string when;
            w >> m_from >> m_places >> m_own >> m_top >> m_type >> when;
            if (!w.ok()) return false;
            {
                SqliteLocalDatabase::Turn turn(m_db, m_told);
                if (!turn) return false;
                m_db.StoodOn()[m_top];
                m_kept = m_db.StoodOn().extract(m_top);
            }
            m_kept.mapped().Stand(m_top, m_places);
            m_kept.mapped().Stored(m_places);
            return true;
        }
        case ETCS::RunSays::Script:
        {
            std::pair<std::string, std::string> s;
            w >> s.first >> s.second;
            m_scripts.push_back(std::move(s));
            return w.ok();
        }
        case ETCS::RunSays::Input:
        {
            uint64_t          place = 0, rid = 0, let_go = 0, chain = 0;
            ETCS::Buffer      input;
            std::string       hash, in, action;
            std::vector<char> loose;
            w >> place >> rid >> input >> hash >> in >> loose >> let_go >> chain >> action;
            if (!w.ok() || !begun()) return false;
            ++m_new_inputs;
            m_through = place + 1;
            if (!loose.empty() && !store_blob(m_db, hash, loose)) return false;
            {
                StoreStatement s(m_db, "INSERT INTO run_inputs (run, place, rid, input, blob, blob_in, action, chain) VALUES (?, ?, ?, ?, ?, ?, ?, ?)");
                s.number(m_run).number(place).digits(rid).bytes(input.buf, input.written);
                if (hash.empty()) s.nothing().nothing(); else s.text(hash).text(STORE_TYPE);
                if (action.empty()) s.nothing(); else s.text(action);
                if (!s.digits(chain).run()) return false;
            }
            if (!let_go) return true;
            // The next Record says every value again (Shell::Record), so none of
            // the ones that go is asked for by its number.
            m_before.clear();
            return store_let_go(m_db, m_run, let_go - 1);
        }
        case ETCS::RunSays::Record:
        {
            ETCS::RunRecord r;
            if (!r.heard(w) || !begun()) return false;
            m_place      = r.place;
            m_values_due = r.values;
            m_now.clear();
            ++m_new_records;
            return StoreStatement(m_db, "INSERT OR REPLACE INTO run_records (run, place, chain, state, data, whole) VALUES (?, ?, ?, ?, ?, ?)")
                .number(m_run).number(r.place).digits(r.chain).digits(r.state_hash).digits(r.data_hash).number(r.whole).run();
        }
        case ETCS::RunSays::Value:
        case ETCS::RunSays::Again:   return value(what == ETCS::RunSays::Again, w);
        case ETCS::RunSays::End:     return true;
        }
        return false;
    }

    bool value(bool again, ETCS::RunWords& w)
    {
        uint64_t     rid = 0, type_hash = 0;
        ETCS::Buffer type, name;
        Said         said;
        w >> rid >> type >> type_hash >> name;
        if (again)
        {
            uint64_t n = 0;
            w >> n;
            if (!w.ok() || n >= m_before.size()) return false;
            said = m_before[n];
        }
        else
        {
            w >> said.bytes;
            if (!w.ok()) return false;
            if (said.bytes.size() > ETCS::Buffer::bufsize)
            {
                said.hash = store_hash(said.bytes);
                if (!store_blob(m_db, said.hash, said.bytes)) return false;
                said.bytes.clear();
                said.bytes.shrink_to_fit();
            }
        }
        if (!m_values_due) return false;
        StoreStatement s(m_db, "INSERT INTO run_values (run, place, ord, rid, type, type_hash, name, value, blob, blob_in) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
        s.number(m_run).number(m_place).number(m_now.size()).digits(rid).text(type).digits(type_hash).text(name);
        if (said.hash.empty()) s.bytes(said.bytes.data(), said.bytes.size()).nothing().nothing();
        else                   s.nothing().text(said.hash).text(STORE_TYPE);
        m_now.push_back(std::move(said));
        if (!s.run()) return false;
        if (--m_values_due) return true;
        // That was the last of it: it is whole, and the one before it goes.
        m_before.swap(m_now);
        return StoreStatement(m_db, "DELETE FROM run_values WHERE run = ? AND place < ?").number(m_run).number(m_place).run()
            && store_drop_loose_blobs(m_db);
    }

    bool begun()
    {
        if (m_run) return true;
        if (m_from && !m_own)
        {
            StoreStatement s(m_db, "SELECT COALESCE(MAX(place) + 1, 0) FROM run_inputs WHERE run = ?");
            s.number(m_from);
            if (!s.row()) return false;
            if (s.asNumber(0) == m_places) { m_run = m_from; return true; }
        }
        if (!StoreStatement(m_db, "INSERT INTO runs (top, type) VALUES (?, ?)").digits(m_top).text(m_type).run()) return false;
        {
            StoreStatement s(m_db, "SELECT last_insert_rowid()");
            if (!s.row()) return false;
            m_run = s.asNumber(0);
        }
        for (size_t i = 0; i < m_scripts.size(); ++i)
            if (!StoreStatement(m_db, "INSERT INTO run_scripts (run, ord, path, body) VALUES (?, ?, ?, ?)")
                     .number(m_run).number(i).text(m_scripts[i].first).text(m_scripts[i].second).run()) return false;
        if (!m_from) return true;
        static const char* const copies[] = {
            "INSERT INTO run_inputs SELECT ?, place, rid, input, blob, blob_in, action, chain, stored_at FROM run_inputs WHERE run = ? AND place < ?",
            "INSERT INTO run_records SELECT ?, place, chain, state, data, whole, stored_at FROM run_records WHERE run = ? AND place < ?",
            "INSERT INTO run_values SELECT ?, place, ord, rid, type, type_hash, name, value, blob, blob_in FROM run_values WHERE run = ? AND place < ?",
        };
        for (const char* sql : copies)
            if (!StoreStatement(m_db, sql).number(m_run).number(m_from).number(m_places).run()) return false;
        return true;
    }

    // A value as it was said: its bytes, or the hash they lie under.
    struct Said { std::vector<char> bytes; std::string hash; };

    SqliteLocalDatabase& m_db;
    const ETCS::SignalContext& m_told;
    std::optional<SqliteLocalDatabase::Turn> m_turn;
    bool        m_open = false;
    uint64_t    m_run = 0, m_from = 0, m_places = 0, m_own = 0, m_top = 0;
    std::string m_type;
    std::vector<std::pair<std::string, std::string>> m_scripts;
    uint64_t    m_place = 0, m_values_due = 0, m_inputs = 0, m_records = 0, m_through = 0;
    uint64_t    m_new_inputs = 0, m_new_records = 0;   // of the group that is open
    std::map<uint64_t, ETCS::RunKept>::node_type m_kept;
    std::vector<Said> m_now, m_before;
};

// The newest run of the tree under `top` that anything entered, or run `asked`
// when it is not 0. False when there is none.
//
// A tree's top is said by its RID, which is of the runtime it was in. When none
// is kept of that RID, others of the type may have been made before it here or
// there. Then it is the one tree of the type whose top is nobody in this
// runtime; with two of those only a script can say which, by naming the run.
struct StoredRun { uint64_t id = 0; std::string type, when; };
inline bool store_find_run(SqliteLocalDatabase& db, uint64_t top, const std::string& type, uint64_t asked, StoredRun& out)
{
    uint64_t was = top;
    if (!asked && !StoreStatement(db, "SELECT 1 FROM runs WHERE top = ?").digits(top).row())
    {
        std::vector<uint64_t> others;
        StoreStatement t(db, "SELECT DISTINCT top FROM runs WHERE type = ?");
        for (t.text(type); t.row(); )
            if (!ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), t.asDigits(0))) others.push_back(t.asDigits(0));
        if (others.size() == 1) was = others[0];
        if (others.size() > 1) ETCS_LOG("Kept", others.size() << " trees of " << type << " are kept, and none is of RID:" << top
                                         << ". Name the run: Kept(<rid>, <run>).");
    }
    StoreStatement s(db, "SELECT id, type, stored_at FROM runs WHERE type = ? AND ((? = 0 AND top = ?) OR id = ?) ORDER BY id DESC LIMIT 1");
    s.text(type).number(asked).digits(was).number(asked);
    if (!s.row()) return false;
    out.id   = s.asNumber(0);
    out.type = s.asText(1);
    out.when = s.asText(2);
    return true;
}

// The same run said back, in the order RecordStream.h gives.
template <typename Stream, typename Stop>
inline bool store_say_run(SqliteLocalDatabase& db, Stream& stream, uint64_t top, const StoredRun& run, Stop&& stop)
{
    using ETCS::RunSays;
    {
        StoreStatement s(db, "SELECT COALESCE(MAX(place) + 1, 0) FROM run_inputs WHERE run = ?");
        s.number(run.id);
        ETCS::RunWords w;
        w << run.id << (s.row() ? s.asNumber(0) : 0) << uint64_t(0) << top << run.type << run.when;
        if (!etcs_run_say(stream, RunSays::Start, w, true)) return false;
    }
    StoreStatement script(db, "SELECT path, body FROM run_scripts WHERE run = ? ORDER BY ord");
    script.number(run.id);
    while (script.row())
    {
        ETCS::RunWords w;
        w << script.asText(0) << script.asText(1);
        if (!etcs_run_say(stream, RunSays::Script, w, true)) return false;
    }

    static const char* const hashes = "SELECT place, chain, state, data, whole FROM run_records WHERE run = ?";
    auto record = [](const StoreStatement& s, uint64_t values)
    { return ETCS::RunRecord{ s.asNumber(0), s.asDigits(1), s.asDigits(2), s.asDigits(3), s.asNumber(4), values }.said(); };

    // The newest one that has its values, first: what stands for the inputs
    // before it.
    StoreStatement newest(db, (std::string(hashes) + " AND place = (SELECT MAX(place) FROM run_values WHERE run = ?)").c_str());
    if (newest.number(run.id).number(run.id).row())
    {
        StoreStatement count(db, "SELECT COUNT(*) FROM run_values WHERE run = ? AND place = ?");
        count.number(run.id).number(newest.asNumber(0));
        const uint64_t n = count.row() ? count.asNumber(0) : 0;
        if (!etcs_run_say(stream, RunSays::Record, record(newest, n), true)) return false;
        StoreStatement v(db, "SELECT v.rid, v.type, v.type_hash, v.name, v.value, v.blob, v.blob_in FROM run_values v"
                             " WHERE v.run = ? AND v.place = ? ORDER BY v.ord");
        v.number(run.id).number(newest.asNumber(0));
        for (uint64_t i = 0; i < n && v.row(); ++i)
        {
            ETCS::RunWords w;
            w << v.asDigits(0) << v.asText(1) << v.asDigits(2) << v.asText(3);
            const std::string blob = v.asText(5), in = v.asText(6);
            std::vector<char> bytes;
            const bool        lost = !blob.empty() && !store_find(db, blob, in, bytes);
            w << (blob.empty() ? v.asBytes(4) : bytes) << (lost ? "bytes " + blob + " of " + in : std::string());
            if (!etcs_run_say(stream, RunSays::Value, w, i + 1 < n)) return false;
        }
        if (!v.ok()) return false;
    }

    // Every input in its order, and between them the hashes of each Record.
    StoreStatement at(db, (std::string(hashes) + " ORDER BY place").c_str());
    bool due = at.number(run.id).row();
    StoreStatement in(db, "SELECT place, rid, input, blob, chain, blob_in, action FROM run_inputs WHERE run = ? ORDER BY place");
    in.number(run.id);
    while (in.row())
    {
        if (stop()) return false;
        for (; due && at.asNumber(0) <= in.asNumber(0); due = at.row())
            if (!etcs_run_say(stream, RunSays::Record, record(at, 0), true)) return false;
        const std::vector<char> bytes = in.asBytes(2);
        ETCS::Buffer input;
        input.writeRaw(bytes.data(), bytes.size());
        ETCS::RunWords w;
        const std::string blob = in.asText(3), store = in.asText(5);
        std::vector<char> beside;
        if (!blob.empty()) store_find(db, blob, store, beside);
        w << in.asNumber(0) << in.asDigits(1) << input << blob << store << beside << uint64_t(0) << in.asDigits(4) << in.asText(6);
        if (!etcs_run_say(stream, RunSays::Input, w, true)) return false;
    }
    for (; due; due = at.row())
        if (!etcs_run_say(stream, RunSays::Record, record(at, 0), true)) return false;
    return script.ok() && newest.ok() && at.ok() && in.ok() && etcs_run_say(stream, RunSays::End, ETCS::RunWords(), false);
}

#endif // DATABASEPROVIDER_RUNSTORE_H__
