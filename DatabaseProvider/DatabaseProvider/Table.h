#ifndef DATABASEPROVIDER_TABLE_H__
#define DATABASEPROVIDER_TABLE_H__

#include "../../../core_defs.h"
#include "../../../ontology.h"

#include <fstream>
#include <string>

/*
 * ── Table ───────────────────────────────────────────────────
 *
 * ROWS FROM A FILE, as LocalDatabase.RowProduce gives them from a query: a
 * tab-separated file, its first line the column names and every line after it
 * a row -- so typed data that repeats (a map's shells, a vehicle's parts, its
 * tunings) is kept as rows, and the causal shape it feeds is said once, in the
 * fragment a data_matrix edge runs per row:
 *
 *     spawn DatabaseProvider::Table shells
 *     shells.RowProduce(ACE_ROOT/modules/KartProvider/data/desert_shells.tsv) -> run kart_shell.etcs battle=battle
 *
 * A text file, not a database file: it reads and diffs as what it is.
 *
 * THE SAME FRAMES as RowProduce's, so every consumer of one takes the other:
 * "#" and the names tab-separated, once, then one frame per row, a value's
 * tab, backslash or newline escaped. A line starting with "#" is a comment and
 * not a row (the header is the first line that is neither a comment nor
 * empty); empty lines are skipped. A row wider than one frame is dropped and
 * counted, never clipped, as RowProduce's are; one with the wrong number of
 * fields is the consumer's to skip and count (`-> run` does).
 *
 * The path is the stream's config, read as the edge opens: a Table holds no
 * state of its own, so one Table can be read from any number of files. Not
 * there, a path below modules/ is tried where a page stages it: from the
 * modules folder's own place (the page's working directory).
 */
class Table : public DeletableBase<Table>
{
public:
    WIRE_TYPE_IDENTITY(Table);

    Table() = default;
    bool DeleteConcrete() override { return true; }

    // The rows of `path` as frames, through `emit` (false: stop). Returns the
    // rows sent; `dropped` the rows wider than `most` bytes; "" or why not.
    template <typename Emit>
    static std::string Rows(const std::string& path, size_t most, Emit&& emit, long& sent, long& dropped)
    {
        sent = 0; dropped = 0;
        std::ifstream in(path);
        // As a script name is found: a page stages a module's files under their
        // place below modules/ (www/modules.json), and that is where it runs --
        // so ACE_ROOT/modules/<Module>/data/x.tsv, the build machine's path, is
        // <Module>/data/x.tsv there.
        const size_t mods = path.rfind("/modules/");
        if (!in && mods != std::string::npos) in.open(path.substr(mods + 9));
        if (!in) return "cannot open '" + path + "'";
        std::string line;
        bool header = false;
        while (std::getline(in, line))
        {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty() || line[0] == '#') continue;
            std::string frame = header ? std::string() : std::string("#");
            for (char c : line)
            {
                if      (c == '\\') frame += "\\\\";
                else               frame += c;   // a tab in the file is a field's end, as it is in a frame
            }
            if (frame.size() + 1 > most)
            {
                if (!header) return "the header is wider than one frame";
                ++dropped; continue;
            }
            if (!emit(frame)) return "";
            if (header) ++sent;
            header = true;
        }
        return header ? "" : "no header line in '" + path + "'";
    }
};

#endif // DATABASEPROVIDER_TABLE_H__
