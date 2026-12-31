#ifndef ACCOUNTPROVIDER_ROWS_H__
#define ACCOUNTPROVIDER_ROWS_H__
#include "Keys.h"

#include <memory>
#include <string>
#include <vector>

/*
 * The rows, kept by a stranger that remembers (ontology/Foreign.h) and speaks
 * SQL. One change is one exchange holding one transaction, and its answer comes
 * after the commit.
 *
 * NO TEXT FROM OUTSIDE IS EVER SQL. A value is written as an integer or as the
 * hex of its bytes (blob, text).
 */
namespace etcs_account
{

class Rows
{
public:
    using Row   = std::vector<std::string>;
    using Table = std::vector<Row>;

    explicit Rows(ETCS::RID db) : db_(db) {}

    static std::string blob(const uint8_t* p, size_t n) { return "X'" + hex(p, n) + "'"; }
    template <size_t N> static std::string blob(const std::array<uint8_t, N>& a) { return blob(a.data(), N); }
    static std::string text(const std::string& s)
    { return "CAST(" + blob(reinterpret_cast<const uint8_t*>(s.data()), s.size()) + " AS TEXT)"; }

    bool speaks() const
    {
        ETCS::LifetimeHold h = ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), db_);
        Foreign_* f = foreign(h);
        return f && f->Speaks() == ETCS::Buffer("sql");
    }
    // The rows of a SELECT, their columns as text. False when it was refused.
    bool read(const std::string& sql, Table& rows) const { rows.clear(); return ask(sql, &rows); }
    // All of it or none of it.
    bool change(const std::string& statements) const
    {
        if (ask("BEGIN IMMEDIATE;" + statements + "COMMIT;", nullptr)) return true;
        ask("ROLLBACK;", nullptr);
        return false;
    }

private:
    static Foreign_* foreign(ETCS::LifetimeHold& h)
    {
        void* f = h ? h.get()->getInterfacePointer(ETCS::Buffer("Foreign")) : nullptr;
        return static_cast<Foreign_*>(f);
    }
    bool ask(const std::string& sql, Table* rows) const
    {
        if (sql.size() + 1 > ETCS::NBuffer::bufsize) return false;
        std::unique_ptr<ETCS::NBuffer> q(new ETCS::NBuffer()), a(new ETCS::NBuffer());
        q->writeString(sql.c_str());
        ETCS::LifetimeHold h = ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), db_);
        Foreign_* f = foreign(h);
        if (!f || !f->Exchange(*q, *a, ETCS::SignalContext{})) return false;
        if (rows) parse(a->toString(), *rows);
        return true;
    }
    // One line a row, tabs between columns, under a line of names. No value
    // read here holds a tab or a line break: each is hex, a number or an
    // address (normal_address).
    static void parse(const std::string& t, Table& rows)
    {
        for (size_t at = 0; at < t.size(); )
        {
            size_t end = t.find('\n', at);
            if (end == std::string::npos) end = t.size();
            if (end > at && t[at] != '#')
            {
                Row row(1);
                for (size_t k = at; k < end; ++k) if (t[k] == '\t') row.emplace_back(); else row.back() += t[k];
                rows.push_back(std::move(row));
            }
            at = end + 1;
        }
    }
    ETCS::RID db_ = 0;
};

} // namespace etcs_account

#endif // ACCOUNTPROVIDER_ROWS_H__
