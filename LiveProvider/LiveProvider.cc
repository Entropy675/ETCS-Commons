#include "LiveProvider.h"

// One type: the board the front page, its server and the /life/ page hold
// (LiveBoard.h). What is drawn for it is RenderProvider's, reached by its verbs.
ETCS_MODULE_EXPORT_MAIN(LiveProvider, "LiveBoard")

// HYBRID for the edges: the host's board and presses out (Inputs) and in
// (Follow), a tab's presses out (Emit) and in (Take), and the canvas's pointer.
ETCS_TAG_BLOCK_HYBRID(LiveBoard,
    (Create, Open, Guest, Host, Join, Press, Stamp, Tool, Wipe, Scatter, Step, Pace, Beat,
     Grid, Bind, BindCount, BindMatch, BindServer, Frame, Hash, Here, Delete),
    (Inputs, Follow, Emit, Take, ProducePixels, ConsumePointer))
