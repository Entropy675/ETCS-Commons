#ifndef DATABASEPROVIDER_BLOBRECORD_H__
#define DATABASEPROVIDER_BLOBRECORD_H__

#include "RunStore.h"

#include <algorithm>
#include <string>
#include <vector>

// How much of a blob is in memory at a time, and in one row.
inline constexpr size_t BLOB_PART = 1 << 20;

/*
 * The bytes of one stream, from the first that comes until all of them are
 * stored under their hash.
 *
 * UNTIL THEN THEY ARE NOT IN THE DATABASE. What is longer than a part waits in a
 * file that has no name, which goes when it is closed, also when that is because
 * the process ended. So a stream that stops halfway, or that brought something
 * else than was asked for, leaves nothing, and a slow one holds nobody up.
 */
class BlobIntake
{
public:
    BlobIntake() = default;
    ~BlobIntake() { sqlite3_close(m_file); }
    BlobIntake(const BlobIntake&) = delete;
    BlobIntake& operator=(const BlobIntake&) = delete;

    bool Take(const char* p, size_t n)
    {
        m_hash.add(p, n);
        m_size += n;
        while (n)
        {
            if (m_part.size() == BLOB_PART && !put()) return false;
            const size_t k = std::min(n, BLOB_PART - m_part.size());
            m_part.insert(m_part.end(), p, p + k);
            p += k;
            n -= k;
        }
        return true;
    }

    uint64_t    Size() const { return m_size; }
    std::string Hash() { return m_hash.said(); }

    // Into the caller's transaction, under `hash`, once however often it is given.
    bool Store(SqliteLocalDatabase& db, const std::string& hash)
    {
        if (!m_file) return store_blob(db, hash, m_part);
        if (StoreStatement(db, "SELECT 1 FROM blobs WHERE hash = ?").text(hash).row()) return true;
        if (!put()) return false;
        sqlite3_stmt* s  = nullptr;
        bool          ok = sqlite3_prepare_v2(m_file, "SELECT n, bytes FROM parts ORDER BY n", -1, &s, nullptr) == SQLITE_OK;
        int64_t       n  = 0;
        for (; ok && sqlite3_step(s) == SQLITE_ROW; ++n)
        {
            StoreStatement in(db, n ? "INSERT INTO blob_parts (hash, n, bytes) VALUES (?, ?, ?)" : "INSERT INTO blobs (hash, bytes) VALUES (?, ?)");
            in.text(hash);
            if (n) in.number(static_cast<uint64_t>(n));
            ok = sqlite3_column_int64(s, 0) == n && in.bytes(sqlite3_column_blob(s, 1), static_cast<size_t>(sqlite3_column_bytes(s, 1))).run();
        }
        sqlite3_finalize(s);
        return ok && n == m_parts;
    }

private:
    bool put()
    {
        if (!m_file && (sqlite3_open("", &m_file) != SQLITE_OK
                        || sqlite3_exec(m_file, "PRAGMA journal_mode = OFF; CREATE TABLE parts (n INTEGER PRIMARY KEY, bytes BLOB NOT NULL)",
                                        nullptr, nullptr, nullptr) != SQLITE_OK)) return false;
        sqlite3_stmt* s  = nullptr;
        const bool    ok = sqlite3_prepare_v2(m_file, "INSERT INTO parts (n, bytes) VALUES (?, ?)", -1, &s, nullptr) == SQLITE_OK
                           && sqlite3_bind_int64(s, 1, m_parts) == SQLITE_OK
                           && sqlite3_bind_blob64(s, 2, m_part.data(), m_part.size(), SQLITE_STATIC) == SQLITE_OK
                           && sqlite3_step(s) == SQLITE_DONE;
        sqlite3_finalize(s);
        if (!ok) ETCS_LOG("BlobRecord", "no room for the bytes while they come: " << sqlite3_errmsg(m_file));
        ++m_parts;
        m_part.clear();
        return ok;
    }

    sqlite3*          m_file  = nullptr;
    int64_t           m_parts = 0;
    uint64_t          m_size  = 0;
    std::vector<char> m_part;
    StoreHash         m_hash;
};

// A type of another module, which this one knows by name alone: the empty mask
// says so where a stream's two ends are ordered (streamPairMask, core/Entity.h).
struct OpenedType
{
    inline static const ETCS::TagMask TAG_MASK{};
    static ETCS::TagMask readTagClosure() { return ETCS::TagMask::all(); }
};

/*
 * One stored thing: what its bytes hash to, how many they are, what they are,
 * and when they were stored. Four columns of one row (blob_records), and the
 * same four fields here.
 *
 * THE BYTES ARE NOT HERE. They lie in the database, once, under their hash, and
 * come in and go out on a stream, a part in memory at a time.
 *
 * ITS HASH CAN BE KNOWN BEFORE ITS BYTES. A record that was told a hash nothing
 * lies under yet (Find) stands for that hash, and takes only what hashes to it,
 * from wherever it comes.
 *
 * WHEN IS DATA; THAT IT HAS A WHEN IS STATE. The tag "stored" is on it from the
 * moment it has a time, and the time is one of its values. It is written once,
 * by the table, as the row goes in: the same bytes given again under the same
 * type are the same row and keep the first time, and so does a copy. It is no
 * part of what the bytes hash to, so the same bytes stored on two days are the
 * same bytes.
 *
 * WHAT OPENS IT IS A TYPE THAT CLAIMS GATE. Which one is a row of its database,
 * by the label, and a label that is a type already (Provider::Type) needs none.
 * Opening makes one of that type, a child of this record, opens its gate, and
 * wires Read into the stream function of its that takes Bytes, if it has one.
 * What it makes of them is its own to say: a gate that is open is no promise
 * that the blob could be shown. A Shell takes lines of a script and not Bytes,
 * so a blob that holds a script is not run by opening it.
 *
 * Its database is the one it is a child of:
 *
 *     db.spawn(DatabaseProvider::BlobRecord page)
 *     page.Label(text/html)
 *     somewhere.Read(...) -> page.Fill()
 *     page.Opens(Some::Reader)
 *     page.Open()
 */
class BlobRecord : public LifecycleBase<BlobRecord>, public ObservableBase<BlobRecord>, public RecordBase<BlobRecord>
{
    WIRE_TYPE_IDENTITY(BlobRecord);

    void ValuesConcrete(ETCS::Values& v)
    { v("hash", m_hash)("size", m_size)("type", m_type)("stored_at", m_stored_at); }

    bool DeleteConcrete() override
    {
        const std::string key = getSourceModule().toString() + ":" + getSourceTag().toString();
        return ETCS::DestroyEvent{ key.c_str(), this }();
    }

    bool IsStored() const { return !m_stored_at.empty(); }

    // What the bytes are. Said before they are stored, because it is on the row.
    bool Label(const std::string& type)
    {
        if (IsStored()) return false;
        m_type = type;
        return true;
    }

    bool Store(BlobIntake& in, const ETCS::SignalContext& told)
    {
        SqliteLocalDatabase* db = database();
        if (!db || IsStored()) return false;
        const std::string hash = in.Hash();
        if (!m_hash.empty() && m_hash != hash) return false;
        SqliteLocalDatabase::Turn turn(*db, told);
        if (!turn || !store_tables(*db)) return false;
        {
            auto guard = db->Transaction();
            if (!guard.began) return false;
            if (!in.Store(*db, hash)) return false;
            if (!StoreStatement(*db, "INSERT OR IGNORE INTO blob_records (hash, size, type) VALUES (?, ?, ?)")
                     .text(hash).number(in.Size()).text(m_type).run()) return false;
            if (!guard.commit()) return false;
        }
        return take(*db, hash);
    }

    // Stand for a hash. True when there is a row of it already.
    bool Find(const std::string& hash)
    {
        SqliteLocalDatabase* db = database();
        if (!db || IsStored() || !store_tables(*db)) return false;
        m_hash = hash;
        return take(*db, hash);
    }

    uint64_t           Size() const { return m_size; }
    const std::string& Type() const { return m_type; }

    // Part `n` of the bytes, from 0. False past the last, and when nothing is stored.
    bool Part(uint64_t n, std::vector<char>& out)
    {
        SqliteLocalDatabase* db = database();
        return db && IsStored() && store_blob_part(*db, m_hash, n, out);
    }

    // From now on `opens` (Provider::Type) opens what is labelled as this is.
    bool Opens(const std::string& opens, const ETCS::SignalContext& told)
    {
        SqliteLocalDatabase* db = database();
        if (!db || m_type.empty()) return false;
        SqliteLocalDatabase::Turn turn(*db, told);
        return turn && store_tables(*db)
            && StoreStatement(*db, "INSERT INTO blob_openers (type, opens) VALUES (?, ?) ON CONFLICT (type) DO UPDATE SET opens = excluded.opens,"
                                   " stored_at = excluded.stored_at WHERE opens <> excluded.opens").text(m_type).text(opens).run();
    }

    // What opens this, as Provider::Type. Empty when nothing does.
    std::string Opener()
    {
        SqliteLocalDatabase* db = database();
        if (m_type.find("::") != std::string::npos) return m_type;
        if (!db || !store_tables(*db)) return {};
        StoreStatement s(*db, "SELECT opens FROM blob_openers WHERE type = ?");
        return s.text(m_type).row() ? s.asText(0) : std::string();
    }

    // Open it. The RID of the child that did, 0 when nothing opens it. The type
    // is resolved, loaded and refused as a script's spawn of it would be.
    ETCS::RID Open(const ETCS::SignalContext& ctx)
    {
        const std::string opens = Opener();
        const size_t      at    = opens.find("::");
        if (at == std::string::npos) return 0;
        const std::string module = opens.substr(0, at), tag = opens.substr(at + 2);
        // Holds the module until the child does.
        ETCS::Root host(ctx);
        if (!ETCS::ResolveEvent{ module.c_str(), &host }()) return 0;
        auto&         catalog = host.module_.catalog();
        const auto    type    = catalog.find(tag);
        ETCS::Entity* made    = type != catalog.end() && type->second.makeChildFunc ? type->second.makeChildFunc(this) : nullptr;
        if (!made) return 0;
        const ETCS::RID rid  = made->getRID();
        void*           gate = made->getInterfacePointer(ETCS::Buffer("Gate"));
        if (!gate || !static_cast<Gate_*>(gate)->Open(ETCS::Buffer("")))
        {
            ETCS::DestroyEvent{ (module + ":" + tag).c_str(), made }();
            return 0;
        }
        const ETCS::WorkBundle read("BlobRecord", "Read", nullptr, 0, true, true, "Bytes");
        for (const auto& action : type->second.actions)
            if (IsStored() && ETCS::etcs_pair_refusal(read, action.second).empty())
            {
                made->call<BlobRecord, OpenedType>(this, "BlobRecord.Read", ETCS::Buffer((tag + "." + action.first.toString()).c_str()), "", ctx);
                break;
            }
        return rid;
    }

    std::string Said() const
    {
        return IsStored() ? m_hash + ", " + std::to_string(m_size) + " bytes, " + (m_type.empty() ? "no type" : m_type)
                            + ", stored " + m_stored_at
                          : "nothing stored yet" + (m_hash.empty() ? m_hash : " of " + m_hash);
    }

private:
    SqliteLocalDatabase* database() { return dynamic_cast<SqliteLocalDatabase*>(this->getParent()); }

    bool take(SqliteLocalDatabase& db, const std::string& hash)
    {
        StoreStatement s(db, "SELECT hash, size, type, stored_at FROM blob_records WHERE hash = ? AND (? = '' OR type = ?)"
                             " ORDER BY stored_at LIMIT 1");
        if (!s.text(hash).text(m_type).text(m_type).row()) return false;
        m_hash      = s.asText(0);
        m_size      = s.asNumber(1);
        m_type      = s.asText(2);
        m_stored_at = s.asText(3);
        this->addTag(ETCS::Buffer("stored"));
        return true;
    }

    std::string m_hash, m_type, m_stored_at;
    uint64_t    m_size = 0;
};

#endif // DATABASEPROVIDER_BLOBRECORD_H__
