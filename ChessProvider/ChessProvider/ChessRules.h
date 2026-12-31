#ifndef CHESSPROVIDER_CHESSRULES_H__
#define CHESSPROVIDER_CHESSRULES_H__

// The CChess engine: plain C++, no ETCS types.
#include "CChess/src/Board.h"

#include <cstdlib>
#include <string>
#include <vector>

/*
 * THE RULES, FROM ONE POSITION TO THE NEXT. A position is its FEN and nothing
 * else. The engine is set up from it, asked, and let go, so what it keeps between
 * two moves (whom it last saw move, a refused move half taken back) is never part
 * of a game: two copies with the same FEN are the same game, and a refused move
 * leaves nothing.
 *
 * The en passant field names the pushed pawn's own square, as the engine reads it,
 * and only while an enemy pawn stands beside it. It is written here: the engine
 * misses it when black has more pieces than white, and goes on naming it past a
 * castling.
 */
struct ChessPosition
{
    std::string fen  = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
    bool        check = false, mate = false, stale = false;   // of the side to move

    bool white() const { return fen.find(" w ") != std::string::npos; }

    // The 64 squares, a8 first: a piece's letter, or 0.
    std::vector<char> cells() const
    {
        std::vector<char> out;
        for (char c : fen)
        {
            if (c == ' ') break;
            if (c == '/') continue;
            if (c >= '1' && c <= '8') out.insert(out.end(), static_cast<size_t>(c - '0'), 0);
            else out.push_back(c);
        }
        out.resize(64, 0);
        return out;
    }
    // A square's place among them, -1 for what is no square.
    static int square(const std::string& s, size_t at = 0)
    {
        if (s.size() < at + 2 || s[at] < 'a' || s[at] > 'h' || s[at + 1] < '1' || s[at + 1] > '8') return -1;
        return ('8' - s[at + 1]) * 8 + (s[at] - 'a');
    }

    // "e2e4", or "e7e8q" for a pawn that reaches the end. Why it is refused, or
    // nothing, and then this is the position after it.
    std::string Move(const std::string& mv)
    {
        const int from = square(mv), to = square(mv, 2);
        if (from < 0 || to < 0 || from == to || mv.size() > 5) return "ILLEGAL";
        const char piece = cells()[from];
        const bool pawn = piece == 'P' || piece == 'p';
        const bool ends = pawn && (to / 8 == 0 || to / 8 == 7);
        if (!ends && mv.size() != 4) return "ILLEGAL";
        if (ends && (mv.size() != 5 || std::string("qrbn").find(mv[4]) == std::string::npos)) return "WHICH PIECE";

        ::Board on;
        on.loadFEN(fen);
        const ChessStatus st = on.movePiece(Pos(from % 8, from / 8), Pos(to % 8, to / 8));
        if (st == ChessStatus::FAIL) return "ILLEGAL";
        if (st == ChessStatus::PROMOTE) { std::string to_be(1, mv[4]); on.registerPromotion(to_be); }
        fen = on.toFENString();
        pushed(pawn && std::abs(to / 8 - from / 8) == 2 ? mv.substr(2, 2) : "-");
        look(on);
        return "";
    }

    // A position to go on from, if it is one a game can be in.
    bool Load(const std::string& text)
    {
        std::vector<std::string> f(1);
        for (char c : text) { if (c != ' ') f.back() += c; else if (!f.back().empty()) f.emplace_back(); }
        if (f.back().empty()) f.pop_back();
        if (f.size() < 2 || f.size() > 6 || (f[1] != "w" && f[1] != "b")) return false;
        if (f.size() < 3) f.push_back("-");
        if (f.size() < 4) f.push_back("-");
        if (f.size() < 5) f.push_back("0");
        if (f.size() < 6) f.push_back("1");
        if (!placed(f[0])) return false;
        if (f[2] != "-" && (f[2].size() > 4 || f[2].find_first_not_of("KQkq") != std::string::npos)) return false;
        if (f[3] != "-" && (f[3].size() != 2 || square(f[3]) < 0)) return false;
        for (int i : { 4, 5 }) if (f[i].size() > 4 || f[i].find_first_not_of("0123456789") != std::string::npos) return false;

        // The side that has just moved is not in check.
        const auto said = [&](const std::string& side) { return f[0] + " " + side + " " + f[2] + " " + f[3] + " " + f[4] + " " + f[5]; };
        ::Board on;
        on.loadFEN(said(f[1] == "w" ? "b" : "w"));
        if (on.sideToMoveInCheck()) return false;
        // Others name the square the pawn passed.
        if (f[3][1] == '3' || f[3][1] == '6') f[3][1] = f[3][1] == '3' ? '4' : '5';
        on.loadFEN(said(f[1]));
        fen = on.toFENString();
        pushed(f[3]);
        look(on);
        return true;
    }

    // "the move's number", as the position before it states it.
    std::string number() const { return fen.substr(fen.rfind(' ') + 1); }

private:
    void look(::Board& on)
    {
        check = on.sideToMoveInCheck();
        const bool moves = on.sideToMoveHasLegalMove();
        mate  = check && !moves;
        stale = !check && !moves;
    }
    // The pawn that was just pushed two squares, if there is one that could take it.
    void pushed(std::string name)
    {
        const int  sq = square(name);
        const char mine = white() ? 'p' : 'P', enemy = white() ? 'P' : 'p';
        const std::vector<char> at_now = cells();
        const bool beside = sq >= 0 && sq / 8 == (white() ? 3 : 4) && at_now[sq] == mine
            && ((sq % 8 > 0 && at_now[sq - 1] == enemy) || (sq % 8 < 7 && at_now[sq + 1] == enemy));
        if (!beside) name = "-";
        size_t at = 0;
        for (int i = 0; i < 3; ++i) at = fen.find(' ', at) + 1;
        fen.replace(at, fen.find(' ', at) - at, name);
    }
    // Eight rows of eight, one king a side, no pawn on either end.
    static bool placed(const std::string& rows)
    {
        int row = 0, file = 0, kings = 0, black_kings = 0;
        for (char c : rows)
        {
            if (c == '/') { if (file != 8 || ++row > 7) return false; file = 0; continue; }
            if (c >= '1' && c <= '8') file += c - '0';
            else if (std::string("KQRBNPkqrbnp").find(c) == std::string::npos) return false;
            else { if ((c == 'P' || c == 'p') && (row == 0 || row == 7)) return false; kings += c == 'K'; black_kings += c == 'k'; ++file; }
            if (file > 8) return false;
        }
        return row == 7 && file == 8 && kings == 1 && black_kings == 1;
    }
};

#endif // CHESSPROVIDER_CHESSRULES_H__
