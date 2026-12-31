#include "ChessProvider.h"

// Two types: the game (ChessGame.h; its rules in ChessRules.h, a game shared
// between runtimes in ChessSession.h) and the board it is seen and played on
// (ChessBoard.h).
ETCS_MODULE_EXPORT_MAIN(ChessProvider, "ChessGame ChessBoard")

// HYBRID for the edges: what entered the game out (Inputs) and a host's in
// (Follow), a guest's words out (Emit) and in (Take); the board's picture out, the
// window's pointer and keys in.
ETCS_TAG_BLOCK_HYBRID(ChessGame,
    (Practice, Host, Join, Leave, Here, Act, Fen, Status, History, Chat, Hash, Reset, IsActive, Delete),
    (Inputs, Follow, Emit, Take))

ETCS_TAG_BLOCK_HYBRID(ChessBoard,
    (Create, BindGame, BindPanel, AddRow, Press, Control, Key, Back, Frame, Report, Delete),
    (ProducePixels, ConsumePointer, ConsumeKeys))
