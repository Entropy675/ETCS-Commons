#ifndef NETWORKPROVIDER_HALLQUERY_H__
#define NETWORKPROVIDER_HALLQUERY_H__

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

/*
 * HallQuery -- what a Directory's listing is searched with (Lobby.Find).
 *
 * AN ENTRY IS A LINE, "<name> <kind> <info...>", and the info is the
 * advertiser's own words: a game says "<id> <players> <places> map=bowl
 * loc=Europe/Paris #casual" (ontology/Present.h, the hall's line). A QUERY IS
 * WORDS TOO, and an entry matches when every one of them is true of it:
 *
 *   field=value  field!=value  field<value  field<=value  field>value  field>=value
 *   field~text   the field holds the text       field^text   it starts with it
 *   a|b|c        any of them, in any value (for !=, none of them)
 *   #tag         the entry says #tag (#a|b: either)
 *   word         the line holds the word, anywhere
 *   -term        not that
 *   sort:f,-g    by f, then by g down -- every sort: adds keys; ties by name
 *   show:f,g     answer with those fields, "-" for one it lacks, not the line
 *   limit:n      no more than n
 *
 * A FIELD is name, kind, id ($2), line, $n (the n-th word, from 0), tags (the
 * #tags, joined by commas), tag (any one of them), any key a word gives as
 * key=value, and players, places and free when the two words after the id are
 * counts -- every game's hall line has them there -- unless the entry says
 * that key itself. The name, kind and id are the entry's place in the line,
 * whatever its words claim.
 *
 * A FIELD AN ENTRY DOES NOT HAVE is false for every test (and so true for
 * every negated one), and sorts after every entry that has it, whichever way.
 * Numbers compare as numbers when both sides are one; everything else as
 * text, case folded. Nothing here is the hall's: a listing in, rows out, the
 * same rows for the same listing and query on every runtime.
 */
namespace hall_query
{

inline std::string lower(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
// A number as a person writes one: digits, a sign, one point. Not "inf",
// "0x10" or " 3" -- strtod's extras would make words of a name numbers.
inline bool number(const std::string& s, double& v)
{
    size_t i = (!s.empty() && (s[0] == '-' || s[0] == '+')) ? 1 : 0;
    bool digit = false, point = false;
    for (size_t k = i; k < s.size(); ++k)
    {
        if (std::isdigit(static_cast<unsigned char>(s[k]))) digit = true;
        else if (s[k] == '.' && !point) point = true;
        else return false;
    }
    if (!digit) return false;
    v = std::strtod(s.c_str(), nullptr);
    return std::isfinite(v);
}
inline std::vector<std::string> split(const std::string& s, char by)
{
    std::vector<std::string> out;
    size_t at = 0;
    while (at <= s.size())
    {
        const size_t n = s.find(by, at);
        const std::string w = s.substr(at, n == std::string::npos ? std::string::npos : n - at);
        if (!w.empty()) out.push_back(w);
        if (n == std::string::npos) break;
        at = n + 1;
    }
    return out;
}
inline std::vector<std::string> words(const std::string& s)
{
    std::vector<std::string> out;
    std::istringstream in(s);
    std::string w;
    while (in >> w) out.push_back(w);
    return out;
}

// ── an entry ────────────────────────────────────────────────────────────────

struct Entry
{
    std::string line, folded;
    std::vector<std::string> words;
    std::vector<std::pair<std::string, std::string>> keys;   // key (folded) = value, from the info's words
    std::vector<std::string> tags;                           // folded, without the '#'
};
inline Entry entry(const std::string& line)
{
    Entry e;
    e.line = line;
    e.folded = lower(line);
    e.words = words(line);
    for (size_t i = 2; i < e.words.size(); ++i)
    {
        const std::string& w = e.words[i];
        if (w.size() > 1 && w[0] == '#') { e.tags.push_back(lower(w.substr(1))); continue; }
        const size_t eq = w.find('=');
        if (eq != std::string::npos && eq > 0 && eq + 1 < w.size()) e.keys.emplace_back(lower(w.substr(0, eq)), w.substr(eq + 1));
    }
    return e;
}
inline bool count(const std::string& s, long long& n)
{
    if (s.empty() || s.size() > 9) return false;
    for (char c : s) if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    n = std::atoll(s.c_str());
    return true;
}
// The field's value, or false if the entry has none. `f` is folded.
inline bool field(const Entry& e, const std::string& f, std::string& out)
{
    auto at = [&](size_t i) { if (i >= e.words.size()) return false; out = e.words[i]; return true; };
    if (f == "line") { out = e.line; return true; }
    if (f == "name") return at(0);
    if (f == "kind") return at(1);
    if (f == "id")   return at(2);
    if (f.size() > 1 && f[0] == '$')
    {
        long long n = 0;
        return count(f.substr(1), n) && at(static_cast<size_t>(n));
    }
    if (f == "tags" || f == "tag")
    {
        if (e.tags.empty()) return false;
        out.clear();
        for (const std::string& t : e.tags) out += (out.empty() ? "" : ",") + t;
        return true;
    }
    for (const auto& kv : e.keys) if (kv.first == f) { out = kv.second; return true; }
    if (f == "players" || f == "places" || f == "free")
    {
        long long players = 0, places = 0;
        if (e.words.size() < 5 || !count(e.words[3], players) || !count(e.words[4], places)) return false;
        out = std::to_string(f == "players" ? players : f == "places" ? places : places - players);
        return true;
    }
    return false;
}
// <0, 0, >0: as numbers when both are, else as folded text.
inline int compare(const std::string& a, const std::string& b)
{
    double x = 0, y = 0;
    if (number(a, x) && number(b, y)) return x < y ? -1 : x > y ? 1 : 0;
    const std::string p = lower(a), q = lower(b);
    return p < q ? -1 : p > q ? 1 : 0;
}

// ── a query ─────────────────────────────────────────────────────────────────

struct Clause
{
    enum Kind { Word, Tag, Test } kind = Word;
    bool neg = false;
    std::string field, op;                 // a Test's
    std::vector<std::string> values;       // a Test's alternatives, a Tag's (folded), a Word's one (folded)
};
struct Query
{
    std::vector<Clause> clauses;
    std::vector<std::pair<std::string, bool>> sort;   // field (folded), down
    std::vector<std::string> show;                    // fields (folded); empty: the line
    long long limit = -1;
    std::string bad;                                  // why the query is not one; empty if it is
};
inline bool fieldName(const std::string& t, size_t& end)
{
    end = 0;
    if (t.empty()) return false;
    if (t[0] == '$')
    {
        end = 1;
        while (end < t.size() && std::isdigit(static_cast<unsigned char>(t[end]))) ++end;
        return end > 1;
    }
    if (!(std::isalpha(static_cast<unsigned char>(t[0])) || t[0] == '_')) return false;
    while (end < t.size() && (std::isalnum(static_cast<unsigned char>(t[end])) || t[end] == '_')) ++end;
    return true;
}
inline Query parse(const std::string& text)
{
    Query q;
    for (std::string t : words(text))
    {
        Clause c;
        if (t.size() > 1 && t[0] == '-' && t.compare(0, 6, "-sort:") != 0) { c.neg = true; t.erase(0, 1); }
        if (!c.neg && (t.compare(0, 5, "sort:") == 0 || t.compare(0, 5, "show:") == 0))
        {
            const bool sorting = t[1] == 'o' && t[2] == 'r';
            for (std::string f : split(t.substr(5), ','))
            {
                const bool down = f[0] == '-';
                if (down) f.erase(0, 1);
                size_t end = 0;
                if (!fieldName(f, end) || end != f.size()) { q.bad = "not a field: " + f; return q; }
                if (sorting) q.sort.emplace_back(lower(f), down);
                else         q.show.push_back(lower(f));
            }
            continue;
        }
        if (!c.neg && t.compare(0, 6, "limit:") == 0)
        {
            long long n = 0;
            if (!count(t.substr(6), n)) { q.bad = "not a limit: " + t.substr(6); return q; }
            q.limit = n;
            continue;
        }
        if (t.size() > 1 && t[0] == '#')
        {
            c.kind = Clause::Tag;
            for (std::string v : split(t.substr(1), '|'))
            {
                if (v[0] == '#') v.erase(0, 1);
                if (!v.empty()) c.values.push_back(lower(v));
            }
            if (!c.values.empty()) { q.clauses.push_back(c); continue; }
        }
        size_t end = 0;
        if (fieldName(t, end) && end < t.size())
        {
            static const char* const ops[] = { "!=", "<=", ">=", "=", "<", ">", "~", "^" };
            for (const char* op : ops)
            {
                const size_t n = std::char_traits<char>::length(op);
                if (t.compare(end, n, op) != 0) continue;
                c.kind = Clause::Test;
                c.field = lower(t.substr(0, end));
                c.op = op;
                c.values = split(t.substr(end + n), '|');
                break;
            }
            if (c.kind == Clause::Test && !c.values.empty()) { q.clauses.push_back(c); continue; }
        }
        // Anything else is a word the line holds.
        c.kind = Clause::Word;
        c.field.clear(); c.op.clear();
        c.values = { lower(t) };
        q.clauses.push_back(c);
    }
    return q;
}
inline bool test(const std::string& have, const std::string& op, const std::string& want)
{
    if (op == "~") return lower(have).find(lower(want)) != std::string::npos;
    if (op == "^") return lower(have).compare(0, want.size(), lower(want)) == 0;
    const int c = compare(have, want);
    if (op == "=" || op == "!=") return c == 0;   // != is the negation, outside
    if (op == "<")  return c < 0;
    if (op == "<=") return c <= 0;
    if (op == ">")  return c > 0;
    return c >= 0;   // ">="
}
inline bool holds(const Entry& e, const Clause& c)
{
    bool yes = false;
    if (c.kind == Clause::Word) yes = e.folded.find(c.values[0]) != std::string::npos;
    else if (c.kind == Clause::Tag)
    {
        for (const std::string& v : c.values)
            yes = yes || std::find(e.tags.begin(), e.tags.end(), v) != e.tags.end();
    }
    else
    {
        std::string have;
        if (c.field == "tag")
        {
            // Any one of its tags, each tested on its own.
            for (const std::string& t : e.tags)
                for (const std::string& v : c.values) yes = yes || test(t, c.op == "!=" ? "=" : c.op, v);
            if (c.op == "!=" && !e.tags.empty()) yes = !yes;
        }
        else if (field(e, c.field, have))
        {
            for (const std::string& v : c.values) yes = yes || test(have, c.op, v);
            if (c.op == "!=") yes = !yes;
        }
    }
    return c.neg ? !yes : yes;
}

// ── the answer ──────────────────────────────────────────────────────────────

struct Result
{
    std::vector<std::string> rows;   // in the query's order, as it asked them shown
    std::string bad;                 // why there are none: the query is not one
};
// The entries of `listing` ("<name> <kind> <info...>" a line) the query
// picks, in its order and to its limit, as they are; false (and why) for a
// query that is not one.
inline bool select(const std::string& listing, const Query& q, std::vector<Entry>& picked)
{
    picked.clear();
    if (!q.bad.empty()) return false;
    std::istringstream in(listing);
    std::string line;
    while (std::getline(in, line))
    {
        if (words(line).size() < 2) continue;
        Entry e = entry(line);
        bool all = true;
        for (const Clause& c : q.clauses) if (!(all = holds(e, c))) break;
        if (all) picked.push_back(std::move(e));
    }
    // Stable from the name order the listing is in, so a tie is by name.
    std::stable_sort(picked.begin(), picked.end(), [&](const Entry& a, const Entry& b) {
        for (const auto& key : q.sort)
        {
            std::string x, y;
            const bool hx = field(a, key.first, x), hy = field(b, key.first, y);
            if (hx != hy) return hx;          // what has it, first, either way
            if (!hx) continue;
            const int c = compare(x, y);
            if (c != 0) return key.second ? c > 0 : c < 0;
        }
        return false;
    });
    if (q.limit >= 0 && picked.size() > static_cast<size_t>(q.limit)) picked.resize(static_cast<size_t>(q.limit));
    return true;
}
// ...and as rows: each the line, or the fields the query shows.
inline Result run(const std::string& listing, const std::string& text)
{
    Result r;
    const Query q = parse(text);
    std::vector<Entry> picked;
    if (!select(listing, q, picked)) { r.bad = q.bad; return r; }
    for (const Entry& e : picked)
    {
        if (q.show.empty()) { r.rows.push_back(e.line); continue; }
        std::string row;
        for (const std::string& f : q.show)
        {
            std::string v;
            if (!field(e, f, v) || v.empty()) v = "-";
            row += (row.empty() ? "" : " ") + v;
        }
        r.rows.push_back(row);
    }
    return r;
}
/*
 * ONE ANSWER'S WORTH, from `from`: "<total> <next> <version>\n" and as many
 * rows as fit in `cap` bytes, a newline after each. <next> is where the next
 * answer starts, <total> when there is no more. A row that alone is longer
 * than an answer is cut to fit and ends "..." -- every answer moves on by one
 * at least.
 */
inline std::string page(const std::vector<std::string>& rows, size_t from, uint64_t version, size_t cap)
{
    const size_t total = rows.size();
    const std::string t = std::to_string(total), v = std::to_string(version);
    const size_t head = 2 * t.size() + v.size() + 3;   // the widest <next> is <total>'s width
    std::string body;
    size_t next = std::min(from, total);
    while (next < total)
    {
        const std::string& row = rows[next];
        if (head + body.size() + row.size() + 1 <= cap) { body += row + "\n"; ++next; continue; }
        if (body.empty() && cap > head + 4)
        {
            body = row.substr(0, cap - head - 4) + "...\n";
            ++next;
        }
        break;
    }
    return t + " " + std::to_string(next) + " " + v + "\n" + body;
}

} // namespace hall_query

#endif // NETWORKPROVIDER_HALLQUERY_H__
