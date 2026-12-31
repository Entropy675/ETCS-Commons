#ifndef SQLITE_LOCALDATABASE_H__
#define SQLITE_LOCALDATABASE_H__

#include "../../../ontology.h"
#include "../sqlite/sqlite3.h"
#include "PersistDir.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <map>
#include <mutex>
#include <string>

// ONE VALUE, EITHER DIRECTION. What a caller binds into a statement and what a
// row hands back, in the five kinds SQL has. Pointers are borrowed, never
// owned: on the way in they must outlive the Bind call (the leaf copies), on
// the way out they are valid until the next Step or the Finalize -- the same
// rule every engine's column accessors already follow, stated once here.
//
// This type's own, with the bound statement it serves (Prepare/Bind/Step/
// Column/Finalize below): a bound statement is one engine's spelling of SQL,
// so it belongs to the type that wraps the engine, not to a family.
struct DatabaseValue
{
    enum Kind : uint8_t { Null = 0, Integer, Real, Text, Blob };
    Kind        kind = Null;
    int64_t     i = 0;
    double      d = 0.0;
    const void* p = nullptr;     // Text: bytes, no terminator required; Blob: bytes
    size_t      n = 0;

    static DatabaseValue integer(int64_t v)              { DatabaseValue o; o.kind = Integer; o.i = v; return o; }
    static DatabaseValue real(double v)                  { DatabaseValue o; o.kind = Real;    o.d = v; return o; }
    static DatabaseValue text(const char* s, size_t len) { DatabaseValue o; o.kind = Text;    o.p = s; o.n = len; return o; }
    static DatabaseValue blob(const void* b, size_t len) { DatabaseValue o; o.kind = Blob;    o.p = b; o.n = len; return o; }
};

/*
 * The sqlite leaf. A database is a stranger that remembers: an engine that
 * does not speak ETCS, spoken to in its own language, behind a skin. So this
 * type claims Foreign and Gate (ontology/Foreign.h, "WHAT WAS DATABASE"):
 *
 *   Gate      the connection is the skin. Open takes the connection string
 *             (here a path), Close lets it go, IsOpen says whether there is
 *             one. What CreateConnection / CloseConnection were.
 *   Foreign   a statement is an Exchange: SQL text out, its rows back.
 *             Speaks is "sql".
 *
 * Everything else here is the type's own SQL surface: the schema, the
 * transactions, and the bound statement (Prepare/Bind/Step/Column/Finalize).
 * Bulk rows leave over the stream half (RowProduce/QueryProduce).
 *
 * It says nothing about locality, because locality is not a constraint on
 * what a database owes. What makes this the LOCAL one is that it opens a
 * path on this machine's filesystem, which is a fact about this class, stated
 * by this class, and visible to a script as the tag it spawns.
 *
 * The name keeps `Sqlite` in it on purpose: this is the implementation, and
 * the implementation may name its ingredient. The contract name it reaches
 * ETCS under is `LocalDatabase`, typedef'd in Contract_DatabaseProvider.h --
 * the same split Clayout/Layout makes, for the same reason.
 *
 * THE SAME LEAF IN THE BROWSER. Under emscripten the path is a name in the
 * runtime's own filesystem, and the file under it is as local as one on a
 * disk: MEMFS answers open/read/write/fcntl the way a kernel does, and sqlite
 * neither knows nor cares what backs the descriptor. What the browser cannot
 * do is keep those bytes across a reload on its own, so one directory is kept
 * for it (PersistDir.h), and this leaf says WHEN the file is settled
 * (persist_if_settled). Not a Web/ platform header, because nothing about the
 * engine differs; a second class would be this one with an #ifdef moved.
 */
class SqliteLocalDatabase : 
    public ForeignBase<SqliteLocalDatabase>, public GateBase<SqliteLocalDatabase>,
    public LifecycleBase<SqliteLocalDatabase>
{
    WIRE_TYPE_IDENTITY(SqliteLocalDatabase); // does public: for you :) 
    
    SqliteLocalDatabase() = default;
    ~SqliteLocalDatabase() override { CloseConcrete(); }

    // --- CRTP Concrete Implementations ---
    bool DeleteConcrete() override 
    {
        std::string conjugate_key = getSourceModule().toString() + ":" + getSourceTag().toString();
        ETCS_LOG("close: firing self-DestroyEvent for RID:"
                 << getRID() << " (" << conjugate_key << ")");
        return ETCS::DestroyEvent{conjugate_key.c_str(), this}();
    }

    // ── Gate: the connection is the skin ────────────────────────────────────
    // Open with the connection string. True when the skin is open afterwards,
    // which includes "it already was": a second Open changes nothing.
    bool OpenConcrete(const ETCS::Buffer& db_info)
    {
        if (connected) return true;

        // Use the assignment operator you defined: Buffer& operator=(const Buffer& other)
        // This copies buf, written, and read_offset correctly.
        dbPath = db_info; 
        if (!persist_dir::ready(dbPath.c_str())) return false;

        // Use the explicit operator const char*() or c_str()
        int rc = sqlite3_open(dbPath.c_str(), (sqlite3**)&db);

        if (rc == SQLITE_OK) 
        {
            connected = true;
            ETCS_LOG("Connection established to: " << dbPath.c_str());
        } 
        else 
        {
            ETCS_LOG("Failed to open DB: " << sqlite3_errmsg((sqlite3*)db));
            connected = false;
        }
        return connected;
    }

    // True if THIS call closed it, false if there was nothing open.
    bool CloseConcrete()
    {
        if (!connected || !db) return false;

        sqlite3_close((sqlite3*)db);
        db = nullptr;
        connected = false;
        persist();      // the last write may still be only in memory (see persist_if_settled)
        dbPath.clear(); // Ensure no leakage of config as per your comment
        return true;
    }

    bool IsOpenConcrete() const { return connected; }

    // ── Foreign: one statement out, its answer back ─────────────────────────
    ETCS::Buffer SpeaksConcrete() const { return ETCS::Buffer("sql"); }

    /*
     * THE QUESTION is SQL text, one statement or several separated by ';'.
     * THE ANSWER is the rows the last row-returning statement gave, in this
     * provider's record form (the one RowProduce streams, here in one buffer):
     *
     *     "#" <col> \t <col> ... \n        the column names, once
     *     <val> \t <val> ... \n            one line per row
     *
     * Values pass through sqlite's own text conversion; a tab, newline or
     * backslash inside one is escaped ("\t", "\n", "\\") so a row can never
     * gain a field. A caller that wants bytes asks for hex(col). A statement
     * that returns no rows answers empty.
     *
     * False, with the answer empty, when the skin is closed, a statement
     * fails, or the rows do not fit a network buffer: a clipped answer read
     * back as data is worse than a refusal, and anything that size belongs on
     * the stream half.
     */
    bool ExchangeConcrete(const ETCS::NBuffer& question, ETCS::NBuffer& answer,
                          ETCS::SignalContext ctx)
    {
        answer.reset();
        if (!connected || !db) return false;

        auto escape_into = [](std::string& out, const unsigned char* v)
        {
            for (const unsigned char* c = v; c && *c; ++c)
            {
                if      (*c == '\t') out += "\\t";
                else if (*c == '\\') out += "\\\\";
                else if (*c == '\n') out += "\\n";
                else                 out += static_cast<char>(*c);
            }
        };

        const std::string sql = question.toString();
        const char* at = sql.c_str();
        std::string out;
        bool ok = true;
        bool too_big = false;
        while (ok && *at)
        {
            if (ctx.isInterrupted() || ctx.isTerminated()) { ok = false; break; }
            sqlite3_stmt* stmt = nullptr;
            const char* tail = nullptr;
            if (sqlite3_prepare_v2((sqlite3*)db, at, -1, &stmt, &tail) != SQLITE_OK)
            {
                ETCS_LOG("Exchange: " << sqlite3_errmsg((sqlite3*)db) << " -- " << at);
                ok = false;
                break;
            }
            at = tail;
            if (!stmt) continue;     // whitespace or a lone ';' is no statement, and no error

            const int cols = sqlite3_column_count(stmt);
            bool header = false;
            int rc = 0;
            while ((rc = sqlite3_step(stmt)) == SQLITE_ROW)
            {
                if (!header)
                {
                    out.assign("#");
                    for (int i = 0; i < cols; ++i)
                    {
                        if (i > 0) out += '\t';
                        out += sqlite3_column_name(stmt, i);
                    }
                    out += '\n';
                    header = true;
                }
                for (int i = 0; i < cols; ++i)
                {
                    if (i > 0) out += '\t';
                    escape_into(out, sqlite3_column_text(stmt, i));
                }
                out += '\n';
                if (out.size() + 1 > ETCS::NBuffer::bufsize) { too_big = true; break; }
            }
            if (too_big) ok = false;
            else if (rc != SQLITE_DONE)
            {
                ETCS_LOG("Exchange: " << sqlite3_errmsg((sqlite3*)db));
                ok = false;
            }
            sqlite3_finalize(stmt);
        }
        persist_if_settled();        // a write may have landed, as after ExecuteRaw
        if (too_big)
            ETCS_LOG("Exchange: the answer exceeds a network buffer ("
                     << ETCS::NBuffer::bufsize << " bytes) -- refused. Use RowProduce.");
        if (!ok) return false;
        if (!out.empty()) answer.writeString(out.c_str());
        return true;
    }

    // ── Relational / Kinship: the stand-in ──────────────────────────────────
    // A stand-in is the local entity standing for what the stranger holds
    // (ontology/Kinship.h). No type declares a mirror surface for a database
    // yet, so this relation names no target and lands on nothing: BindStandIn
    // refuses and Apply answers false until there is a surface to name.
    ETCS::Buffer TargetsConcrete() const { return ETCS::Buffer(""); }
    bool ApplyConcrete(ETCS::Entity&, ETCS::SignalContext) { return false; }

    // ── the type's own SQL surface ──────────────────────────────────────────
    // What the Database family once declared and one engine actually spells:
    // the schema, raw statements, the bound statement and transactions.

    bool InitializeSchema(const ETCS::Buffer& schema)
    {
        if (!connected || !db) return false;

        // 1. Store the schema in the protected base member
        this->schemaGenerator = schema;

        // 2. Actually apply it to the SQLite handle
        char* errMsg = nullptr;
        int rc = sqlite3_exec((sqlite3*)db, this->schemaGenerator.c_str(), nullptr, nullptr, &errMsg);

        if (rc != SQLITE_OK)
        {
            if (errMsg)
            {
                ETCS_LOG("Schema Init Error: " << errMsg);
                sqlite3_free(errMsg);
            }
            return false;
        }
        persist_if_settled();
        return true;
    }

    bool ExecuteRaw(ETCS::Buffer& data)
    {
        if (!connected || !db) return false;

        char* errMsg = nullptr;

        // Execute the raw buffer content using c_str()
        int rc = sqlite3_exec((sqlite3*)db, data.c_str(), nullptr, nullptr, &errMsg);

        if (rc != SQLITE_OK)
        {
            if (errMsg)
            {
                ETCS_LOG("SQL Error: " << errMsg);
                sqlite3_free(errMsg);
            }
            return false;
        }

        persist_if_settled();
        return true;
    }

    // ── the bound statement ─────────────────────────────────────────────────
    //
    // Thin by design: each is one sqlite call plus one answer shape. The
    // handle is opaque on purpose -- an engine's statement type is the
    // engine's -- and Step answers in three states because "no more rows" and
    // "it failed" are different facts a caller acts on differently.
    // SQLITE_TRANSIENT on every bind, because the caller's bytes need only
    // outlive the Bind -- a std::string built for the call is the common case,
    // and letting sqlite keep a pointer into it would make that a
    // use-after-free the moment the caller's frame moved on.
    void* Prepare(const char* sql)                                 // nullptr on failure, logged
    {
        if (!connected || !db || !sql) return nullptr;
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2((sqlite3*)db, sql, -1, &stmt, nullptr) != SQLITE_OK)
        {
            ETCS_LOG("Prepare: " << sqlite3_errmsg((sqlite3*)db) << " -- " << sql);
            return nullptr;
        }
        return stmt;
    }

    // index is 1-based, as SQL numbers them
    bool Bind(void* stmt, int index, const DatabaseValue& v)
    {
        if (!stmt) return false;
        auto* s = (sqlite3_stmt*)stmt;
        int rc = SQLITE_MISUSE;
        switch (v.kind)
        {
        case DatabaseValue::Null:    rc = sqlite3_bind_null(s, index); break;
        case DatabaseValue::Integer: rc = sqlite3_bind_int64(s, index, v.i); break;
        case DatabaseValue::Real:    rc = sqlite3_bind_double(s, index, v.d); break;
        case DatabaseValue::Text:    rc = sqlite3_bind_text(s, index, (const char*)v.p, (int)v.n, SQLITE_TRANSIENT); break;
        case DatabaseValue::Blob:    rc = sqlite3_bind_blob(s, index, v.p, (int)v.n, SQLITE_TRANSIENT); break;
        }
        if (rc != SQLITE_OK) ETCS_LOG("Bind " << index << ": " << sqlite3_errmsg((sqlite3*)db));
        return rc == SQLITE_OK;
    }

    // 1 a row is ready, 0 done, -1 failed
    int Step(void* stmt)
    {
        if (!stmt) return -1;
        const int rc = sqlite3_step((sqlite3_stmt*)stmt);
        if (rc == SQLITE_ROW)  return 1;
        if (rc == SQLITE_DONE) return 0;
        ETCS_LOG("Step: " << sqlite3_errmsg((sqlite3*)db));
        return -1;
    }

    // col is 0-based, as results are numbered
    bool Column(void* stmt, int col, DatabaseValue& out)
    {
        if (!stmt) return false;
        auto* s = (sqlite3_stmt*)stmt;
        if (col < 0 || col >= sqlite3_column_count(s)) return false;
        out = DatabaseValue();
        switch (sqlite3_column_type(s, col))
        {
        case SQLITE_INTEGER: out = DatabaseValue::integer(sqlite3_column_int64(s, col)); break;
        case SQLITE_FLOAT:   out = DatabaseValue::real(sqlite3_column_double(s, col)); break;
        case SQLITE_TEXT:    out = DatabaseValue::text((const char*)sqlite3_column_text(s, col),
                                                       (size_t)sqlite3_column_bytes(s, col)); break;
        case SQLITE_BLOB:    out = DatabaseValue::blob(sqlite3_column_blob(s, col),
                                                       (size_t)sqlite3_column_bytes(s, col)); break;
        default:             break;   // NULL
        }
        return true;
    }

    // Finalize is where a bound WRITE lands, so it is the persist point for
    // this surface -- the counterpart of ExecuteRaw's line above.
    void Finalize(void* stmt)
    {
        if (!stmt) return;
        sqlite3_finalize((sqlite3_stmt*)stmt);
        persist_if_settled();
    }

    // Helper for the Type Factory functions to access the handle
    void* GetHandle() { return db; }

    ETCS::Buffer ClearSchema()
    {
        ETCS::Buffer proxy = schemaGenerator;
        schemaGenerator.clear();
        return proxy;
    }

    // ── transactions ────────────────────────────────────────────────────────
    bool BeginTransaction()
    {
        bool expected = false;
        if (!in_transaction.compare_exchange_strong(expected, true))
            return false; // already in transaction, atomically rejected
        ETCS::Buffer cmd("BEGIN TRANSACTION;");
        if (!ExecuteRaw(cmd))
        {
            in_transaction.store(false); // failed, release
            return false;
        }
        return true;
    }

    bool Commit()
    {
        bool expected = true;
        if (!in_transaction.compare_exchange_strong(expected, false))
            return false; // no active transaction
        ETCS::Buffer cmd("COMMIT;");
        if (!ExecuteRaw(cmd))
        {
            in_transaction.store(true); // failed, restore
            return false;
        }
        return true;
    }

    bool Rollback()
    {
        bool expected = true;
        if (!in_transaction.compare_exchange_strong(expected, false))
            return false;
        ETCS::Buffer cmd("ROLLBACK;");
        if (!ExecuteRaw(cmd))
        {
            in_transaction.store(true);
            return false;
        }
        return true;
    }

    bool IsInTransaction() const { return in_transaction; }

    // RAII transaction scope — rolls back on destruction what it began and did
    // not commit. `began` is BeginTransaction's answer: when it is false the
    // open transaction is somebody else's, and this neither commits nor ends it.
    struct TransactionGuard
    {
        SqliteLocalDatabase& db;
        const bool began;
        bool committed = false;

        TransactionGuard(SqliteLocalDatabase& db) : db(db), began(db.BeginTransaction()) {}
        ~TransactionGuard() { if (began && !committed) db.Rollback(); }
        bool commit() { return committed = began && db.Commit(); }
    };

    TransactionGuard Transaction() { return TransactionGuard(*this); }

    // The turn to write. There is one transaction to a connection, so whatever
    // in this provider makes one on its own holds this through it, and so do the
    // verbs that end one. RowConsume holds it for a whole stream: a wait for it
    // ends on a release or when the waiter is told to stop, and both cross.
    // False: told while it waited, and nothing is held.
    class Turn
    {
    public:
        Turn(SqliteLocalDatabase& db, const ETCS::SignalContext& told) : m_db(db)
        {
            if ((m_held = m_db.m_writing.try_lock())) return;
            for (;;)
            {
                const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
                if (told.isInterrupted() || told.isTerminated()) return;
                if ((m_held = m_db.m_writing.try_lock())) return;
                ETCS::WaitCrossing(seen);
            }
        }
        ~Turn()
        {
            if (!m_held) return;
            m_db.m_writing.unlock();
            ETCS::Cross();
        }
        Turn(const Turn&) = delete;
        Turn& operator=(const Turn&) = delete;
        explicit operator bool() const { return m_held; }
    private:
        SqliteLocalDatabase& m_db;
        bool m_held = false;
    };

    // The trees this is the store of by Kept, and that no Keep has taken over
    // yet, by their top. Under a Turn.
    std::map<uint64_t, ETCS::RunKept>& StoodOn() { return m_stood_on; }

protected:
    // What the Database family held for its leaves; this type's now.
    void* db = nullptr;
    ETCS::Buffer dbPath;
    ETCS::Buffer schemaGenerator;
    bool connected = false;
    std::atomic<bool> in_transaction{false};
    std::recursive_mutex m_writing;
    std::map<uint64_t, ETCS::RunKept> m_stood_on;

private:
    /*
     * WHEN THE FILE IS WORTH KEEPING, asked of sqlite rather than guessed.
     *
     * sqlite3_get_autocommit is true exactly when no transaction is open --
     * which is when the pages in the file are the committed state and not a
     * half-written one. Persisting inside a transaction would copy a file the
     * journal still has to roll back; persisting only at Commit would miss
     * every autocommit statement, which is most of what scripts run. Asking
     * the engine covers both and also a BEGIN..COMMIT that arrived in one
     * ExecuteRaw, which the base's in_transaction flag never sees.
     *
     * A burst of statements is one write to the browser's store, not one each
     * (persist_dir::written).
     */
    void persist_if_settled()
    {
        if (!connected || !db) return;
        if (sqlite3_get_autocommit((sqlite3*)db)) persist();
    }

    void persist() { if (persist_dir::holds(dbPath.c_str())) persist_dir::written(); }

};

#endif
