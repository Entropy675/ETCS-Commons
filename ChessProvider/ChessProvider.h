#ifndef CHESSPROVIDER_H__
#define CHESSPROVIDER_H__


#define ETCS_DLL_EXPORTS
// A host's game keeps an Inputs open for every guest, and each holds a worker
// (core/ETCS_API.h, HOW MANY WORKERS A POOL HAS): seven guests, and four spare.
#define DEFAULT_THREAD_POOL_THREADS 11
#include "../../core_defs.h"
#include "../../ontology.h"
#include "Contract_ChessProvider.h"

// ── ChessGame ─────────────────────────────────────────────────────────────────
// What an act is, and who may do it: ChessProvider/ChessGame.h.

// Practice -- a board of one's own, as made.
DEFINE_WORK_FUNC(ChessGame, Practice) { (void)ctx; (void)data; self.Practice(); data.reset(); }
// Host <name> -- this runtime's game as it stands, for others (chess_host.etcs).
DEFINE_WORK_FUNC(ChessGame, Host)
{
    (void)ctx;
    std::string name;
    data >> name;
    data.reset(); data.writeString(self.Host(name) ? "ok" : "refused");
}
// Join <name> <host> -- a copy of the host's game, a place at it as <name> (chess_join.etcs).
DEFINE_WORK_FUNC(ChessGame, Join)
{
    (void)ctx;
    std::string name, owner;
    data >> name >> owner;
    data.reset(); data.writeString(self.Join(name, owner) ? "ok" : "refused");
}
DEFINE_WORK_FUNC(ChessGame, Leave) { (void)ctx; (void)data; self.Leave(); }
// Here -- who is linked to this copy, one a line.
DEFINE_WORK_FUNC(ChessGame, Here)  { (void)ctx; data.reset(); data.writeString(self.Here().c_str()); }
// Act <what> -- this runtime's own seat does it: "ok", "sent" (the host judges), or why not.
DEFINE_WORK_FUNC(ChessGame, Act)   { (void)ctx; const std::string what = data.restAsString(); data.reset(); data.writeString(self.Act(what).c_str()); }

DEFINE_WORK_FUNC(ChessGame, Fen)   { (void)ctx; data.reset(); data.writeString(self.Fen().c_str()); }
// Status [<seat>] -- as that seat sees it, this runtime's own when none is said.
DEFINE_WORK_FUNC(ChessGame, Status) { (void)ctx; std::string seat; if (data.written) data >> seat; data.reset(); data.writeString(self.Status(seat).c_str()); }
// History [<from>] -- "<uci|-> <fen>" a ply; Chat [<from>] -- what happened ("* ...") and was said.
DEFINE_WORK_FUNC(ChessGame, History) { (void)ctx; const std::string from = data.restAsString(); data.reset(); data.writeString(self.History(std::strtoul(from.c_str(), nullptr, 10)).c_str()); }
DEFINE_WORK_FUNC(ChessGame, Chat)    { (void)ctx; const std::string from = data.restAsString(); data.reset(); data.writeString(self.Chat(std::strtoul(from.c_str(), nullptr, 10)).c_str()); }
// Hash -- "<number> <inputs>": the same two on every copy.
DEFINE_WORK_FUNC(ChessGame, Hash)  { (void)ctx; data.reset(); data.writeString(self.Hash().c_str()); }

DEFINE_WORK_FUNC(ChessGame, Reset) { (void)ctx; data.reset(); data.writeString(self.Reset() ? "ok" : "refused"); }
// Whether the game is decided, not the trait's IsActive: a new one has not moved
// and answers "active".
DEFINE_WORK_FUNC(ChessGame, IsActive) { (void)ctx; data.reset(); data.writeString(self.Over() ? "finished" : "active"); }
DEFINE_WORK_FUNC(ChessGame, Delete)   { (void)ctx; data.reset(); data.writeString(self.Delete() ? "deleted" : "FAILED"); }

// ── a game's streams (ChessProvider/ChessSession.h) ──────────────────────────
//
// Each belongs to the session it was opened in and ends with it. One with nothing
// to say sleeps on the crossing word.

// host.Inputs() -> game.Follow() -- what entered the host's game.
DEFINE_STREAM_FUNC_PRODUCE(ChessGame, Inputs, ChessWord)
{
    (void)data;
    const uint64_t gen = self.Generation();
    ChessGame::Said said;
    std::vector<std::string> inputs;
    while (stream.isOpen() && !chess_told(ctx))
    {
        const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
        inputs.clear();
        if (!self.Says(gen, said, inputs)) { chess_say(stream, "end"); return; }
        if (inputs.empty()) { ETCS::WaitCrossing(seen); continue; }
        for (const std::string& i : inputs) if (!chess_say(stream, "i " + i)) return;
    }
}
// host.Inputs() -> game.Follow() -- this copy of the host's game.
DEFINE_STREAM_FUNC_CONSUME(ChessGame, Follow, ChessWord)
{
    (void)data;
    const uint64_t gen = self.Generation();
    self.FollowOpened();
    bool over = false;
    std::string word;
    while (!chess_told(ctx) && chess_hear(stream, word))
        if ((over = word == "end") || word.compare(0, 2, "i ") != 0 || !self.Hear(gen, word.substr(2))) break;
    self.FollowEnded(gen, over);
}
// game.Emit() -> host.Take() -- a guest's words to the host, its seat first.
DEFINE_STREAM_FUNC_PRODUCE(ChessGame, Emit, ChessWord)
{
    (void)data;
    const uint64_t gen = self.Generation();
    std::string words;
    while (stream.isOpen() && !chess_told(ctx))
    {
        const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
        if (!self.NextWords(gen, words)) return;
        if (words.empty()) { ETCS::WaitCrossing(seen); continue; }
        if (!chess_say(stream, words)) return;
    }
}
// game.Emit() -> host.Take() -- a guest's seat: from its first words until its stream ends.
DEFINE_STREAM_FUNC_CONSUME(ChessGame, Take, ChessWord)
{
    (void)data;
    const uint64_t gen = self.Generation();
    std::string words;
    if (!chess_hear(stream, words)) return;
    const std::string seat = self.Sit(gen, words);
    if (seat.empty()) return;
    while (!chess_told(ctx) && chess_hear(stream, words))
        if (!self.Heard(gen, seat, words)) break;
    self.Rise(gen, seat);
}

// ── ChessBoard ────────────────────────────────────────────────────────────────
// A game as somebody sees it and touches it: see ChessProvider/ChessBoard.h.

DEFINE_WORK_FUNC_TYPED(ChessBoard, Create, (ETCS::RID, node))
{
    (void)ctx;
    if (!self.Create(node)) ETCS_LOG("ChessBoard::Create", "no node to draw on.");
}

DEFINE_WORK_FUNC_TYPED(ChessBoard, BindGame, (ETCS::RID, game))
{
    (void)ctx;
    if (!self.BindGame(game)) ETCS_LOG("ChessBoard::BindGame", "RID:" << game << " is no ChessGame.");
}
DEFINE_WORK_FUNC_TYPED(ChessBoard, BindPanel, (ETCS::RID, menu)) { (void)ctx; self.BindPanel(menu); }
DEFINE_WORK_FUNC_TYPED(ChessBoard, AddRow, (ETCS::RID, label))   { (void)ctx; self.AddRow(label); }
// Press <x> <y> -- as the pointer does it, in the window's pixels.
DEFINE_WORK_FUNC_TYPED(ChessBoard, Press, (int32_t, x), (int32_t, y)) { (void)ctx; self.Press(x, y); }
// Control <name> [<part>] -- a control of the panel's, by name.
DEFINE_WORK_FUNC(ChessBoard, Control)
{
    (void)ctx;
    std::string id, part;
    if (data.written) data >> id;
    part = data.restAsString();
    while (!part.empty() && part[0] == ' ') part.erase(0, 1);
    const bool ok = self.Control(id, part);
    data.reset(); data.writeString(ok ? "ok" : "refused");
}
DEFINE_WORK_FUNC_TYPED(ChessBoard, Key, (uint32_t, code))     { (void)ctx; self.Key(static_cast<uint16_t>(code)); }
// Back <ply> -- the position after that many plies; -1 is the game as it stands.
DEFINE_WORK_FUNC_TYPED(ChessBoard, Back, (int32_t, ply))      { (void)ctx; self.Back(ply); }
DEFINE_WORK_FUNC_TYPED(ChessBoard, Frame, (float, ms))        { (void)ctx; self.Frame(ms); }
DEFINE_WORK_FUNC(ChessBoard, Report) { (void)ctx; data.reset(); data.writeString(self.Report().c_str()); }

DEFINE_WORK_FUNC(ChessBoard, Delete)
{
    (void)ctx;
    data.writeString(self.Delete() ? "deleted" : "FAILED");
}

// ProducePixels [once] -- what the board looks like, and again each time that
// changes. "once" says it as it stands and closes the stream.
//     board.ProducePixels() -> <compositor>.ConsumePixels()
DEFINE_STREAM_FUNC_PRODUCE(ChessBoard, ProducePixels, PIC1)
{
    const bool once = (data.restAsString() == "once");
    ChessBoard::Shown sent;
    std::vector<ChessBoard::Message> messages;
    while (true)
    {
        // Read before the board is: what lands after moves the word past `seen`.
        const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
        if (ctx.isInterrupted() || ctx.isTerminated() || !stream.isOpen()) return;

        self.Refresh();
        const ChessBoard::Shown now = self.Read();
        if (now.node && now.version != sent.version)
        {
            self.Say(now, sent, messages);
            ETCS::Buffer slot;
            for (const ChessBoard::Message& m : messages)
            {
                ChessPictureHead head = m.head;
                head.bytes = static_cast<uint32_t>(m.bytes.size());
                slot.reset();
                slot.writeRaw(&head, sizeof(head));
                if (!stream.writeRaw(slot)) return;
                for (size_t at = 0; at < m.bytes.size(); at += 240)
                {
                    slot.reset();
                    slot.writeRaw(m.bytes.data() + at, std::min<size_t>(240, m.bytes.size() - at));
                    if (!stream.writeRaw(slot)) return;
                }
            }
            sent = now;
            continue;
        }
        if (once) return;
#if defined(__EMSCRIPTEN__)
        if (emscripten_is_main_browser_thread()) return;   // it cannot wait
#endif
        ETCS::etcs_wait_word(ETCS::Crossings(), seen, ctx);
    }
}

// main.ProducePointer() -> board.ConsumePointer(), main.ProduceEvents() -> board.ConsumeKeys()
DEFINE_STREAM_FUNC_CONSUME(ChessBoard, ConsumePointer, InputEvent)
{
    (void)data;
    ETCS::Buffer slot;
    InputEvent ev{};
    while (!chess_told(ctx) && stream.readRaw(slot)) { slot.readRaw(&ev, sizeof ev); self.Pointer(ev); }
}
DEFINE_STREAM_FUNC_CONSUME(ChessBoard, ConsumeKeys, InputEvent)
{
    (void)data;
    ETCS::Buffer slot;
    InputEvent ev{};
    while (!chess_told(ctx) && stream.readRaw(slot)) { slot.readRaw(&ev, sizeof ev); if (ev.action == INPUT_DOWN) self.Key(ev.key); }
}

#endif // CHESSPROVIDER_H__
