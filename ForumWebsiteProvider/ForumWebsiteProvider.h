#ifndef FORUMWEBSITEPROVIDER_H__
#define FORUMWEBSITEPROVIDER_H__

#define ETCS_DLL_EXPORTS
#include "../../core_defs.h"
#include "../../ontology.h"
#include "Contract_ForumWebsiteProvider.h"

// Contract_ForumWebsiteProvider.h pulls in ForumWebsiteProvider/ForumNode.h,
// which pulls in the other three in turn. Four types, four roles:
//
//   ForumThread -- a conversation. Knows verbs, not URLs.
//   ForumBoard  -- what was said: the threads, and each entry that changed one,
//                  kept as an input.
//   ForumSelf   -- a SELF. My edges, my record. Reached through my node.
//   ForumNode   -- the host. Owns the selves and the board, parses paths and
//                  routes.
//
// The node is the centralization artifact: many selves makes it a server, one
// self makes it a peer, and nothing else about the arrangement differs.
//
// ── Two things a reader of ChessProvider should know before reading this ─────
//
// 1. EVERY READ IS A WINDOW. A route handler's reply is one ETCS::Buffer, so no
//    request can return more than bufsize bytes. Chess never noticed. Here,
//    every read verb takes an optional cursor and returns a bounded byte window
//    over a deterministic rendering, ending in "+N" (resume at a line boundary)
//    or "~N" (resumed mid-line, concatenate). One mechanism for thread lists,
//    thread bodies and post text alike.
//
// 2. EVERY CHANGE IS AN ENTRY. A post, a new thread, a title, a lock, a removal
//    and a reset enter the board as inputs (ForumBoard.h), whoever asks: a
//    route, a script or the REPL. A script stores them and hands them over
//    again on the board, with what does that for any other tree
//    (scripts/forum_lobby.etcs). Nothing here names a store.
//
// Buffer API note: ETCS::Buffer reads with restAsString() and writes with
// writeString(const char*), so every write below goes through .c_str().

// ── ForumThread ───────────────────────────────────────────────────────────────
// The scripted/REPL surface. Every one of these serializes on the forum
// ordering stream, so they are safe to call from a pool thread and cannot
// interleave with an HTTP-driven post.

// No token, so this is the TRUSTED caller (script, REPL). Unlike chess, where
// an empty token bypasses seat ownership by design, a post with no identity is
// REFUSED here: a chess move is attributable to the position it produces, while
// a post is attributable only to whoever signed it, and an unsigned row in a
// durable hash chain is a permanent hole nobody can account for.
//
// A script that wants to post therefore has to say as whom. That is a real
// difference from ChessGame::Act and it is the correct one.
DEFINE_WORK_FUNC(ForumThread, Post)
{
    (void)ctx;
    std::string tok, body;
    data >> tok;
    body = data.restAsString();
    data.writeString(self.PostBody(body, tok).c_str());
}

// Read <cursor> -- omit the cursor for the top of the thread.
DEFINE_WORK_FUNC(ForumThread, Read)
{
    (void)ctx;
    data.writeString(self.Read(data.restAsString()).c_str());
}

DEFINE_WORK_FUNC(ForumThread, Title)
{
    (void)ctx;
    std::string tok;
    data >> tok;
    data.writeString(self.SetTitle(data.restAsString(), tok).c_str());
}

DEFINE_WORK_FUNC(ForumThread, Lock)
{
    (void)ctx;
    data.writeString(self.LockThread(data.restAsString()).c_str());
}

// Tomb <token> <seq>. A removal, recorded rather than hidden: the sequence is
// not renumbered and the chain is not recomputed, so the head still verifies
// and a reader can still see that content of a known hash was here.
DEFINE_WORK_FUNC(ForumThread, Tomb)
{
    (void)ctx;
    std::string tok, seq;
    data >> tok;
    data >> seq;
    data.writeString(self.Tombstone(seq, tok).c_str());
}

DEFINE_WORK_FUNC(ForumThread, Status)
{
    (void)ctx;
    data.writeString(self.StatusLine().c_str());
}

// The whole visible history in sixteen hex digits. THE verb of this module: a
// client that saw head H, and later sees a head that is not H with no new posts
// to explain it, has caught a rewrite -- without holding the thread, without a
// signature, and without trusting anyone to report it.
DEFINE_WORK_FUNC(ForumThread, Head)
{
    (void)ctx;
    data.writeString(self.HeadHash().c_str());
}

// Setup only, and unserialized for the same reason ChessGame::SetMatchKey is:
// AcceptsConcrete reads this field on a pool thread for every request, so it
// must be treated as set-once. If it ever needs to change at runtime, this
// becomes an event.
DEFINE_WORK_FUNC(ForumThread, Key)
{
    (void)ctx;
    std::string k = data.restAsString();
    if (!k.empty()) self.SetThreadKey(k);
    data.writeString(self.ThreadKey().c_str());
}

// Trait-provided verbs, exported. Inheriting a trait supplies the C++ method;
// the dispatch surface is built from work functions, so each still needs a thin
// forwarder. These call the base's PROVIDED method, never the *Concrete impl.
DEFINE_WORK_FUNC(ForumThread, Reset)
{
    (void)ctx;
    data.writeString(self.Reset() ? "reset" : "FAILED");
}

// This verb asks whether the thread is locked, not the trait's IsActive: a
// fresh thread has not moved and answers "open" here.
DEFINE_WORK_FUNC(ForumThread, IsActive)
{
    (void)ctx;
    data.writeString(self.Locked() ? "locked" : "open");
}

DEFINE_WORK_FUNC(ForumThread, Delete)
{
    (void)ctx;
    data.writeString(self.Delete() ? "deleted" : "FAILED");
}

DEFINE_WORK_FUNC(ForumThread, Filter)
{
    (void)ctx;
    self.Accepts(data);   // empty result == declined (see ForumThread::AcceptsConcrete)
}

// ── ForumSelf ─────────────────────────────────────────────────────────────────
// A SELF exports no verbs of its own. It is reached through its node, which is
// also the P2P shape: your self is the one your own node hosts, and there is
// nobody else to address it from. Adding Request/List here would make a self
// addressable two ways, parsing two different URL shapes for the same thing.
DEFINE_WORK_FUNC(ForumSelf, Filter)
{
    (void)ctx;
    self.Accepts(data);
}

DEFINE_WORK_FUNC(ForumSelf, Delete)
{
    (void)ctx;
    data.writeString(self.Delete() ? "deleted" : "FAILED");
}

// ── ForumBoard ────────────────────────────────────────────────────────────────
// What it takes and what it holds are asked through the traits it claims, so a
// board has one verb of its own.
DEFINE_WORK_FUNC(ForumBoard, Delete)
{
    (void)ctx;
    data.writeString(self.Delete() ? "deleted" : "FAILED");
}

// ── ForumNode ─────────────────────────────────────────────────────────────────
// THE http entry point. One route registers against this pair (Request +
// Filter) and everything else is resolved behind it by path.
DEFINE_WORK_FUNC(ForumNode, Request)
{
    (void)ctx;
    data.writeString(self.Request(data.restAsString()).c_str());
}

// Every thread on this node, windowed. The operator view and the front page,
// same call.
DEFINE_WORK_FUNC(ForumNode, Index)
{
    (void)ctx;
    data.writeString(self.Index(data.restAsString()).c_str());
}

// Every self, windowed. A self exists only once somebody has been here, so this
// is the only enumeration of participants that exists.
DEFINE_WORK_FUNC(ForumNode, Selves)
{
    (void)ctx;
    data.writeString(self.Selves(data.restAsString()).c_str());
}

// Recompute every content hash and every chain link from scratch and report
// disagreements. Cheap enough to run from the shell.
DEFINE_WORK_FUNC(ForumNode, Verify)
{
    (void)ctx;
    data.writeString(self.Verify(data.restAsString()).c_str());
}

DEFINE_WORK_FUNC(ForumNode, Mount)
{
    (void)ctx;
    std::string m = data.restAsString();
    if (!m.empty()) self.SetMount(m);
    data.writeString(self.MountPath().c_str());
}

// The subscriber ConnectionManager calls per accepted connection. Takes only
// Buffer data, never a NetworkProvider type: this module does not link against
// another module's types, which is what keeps ForumWebsiteProvider loadable
// with no NetworkProvider present at all.
//
// Nothing durable happens here. A connection is per-request under
// Connection: close, so arriving means nothing -- a self is created on the
// first request that names one, and locked on the first post.
DEFINE_WORK_FUNC(ForumNode, Accept)
{
    (void)ctx;
    ETCS_LOG("ForumNode", "Accept: connection joined, mount '" << self.MountPath() << "'");
    data.writeString(self.Index("").c_str());
}

DEFINE_WORK_FUNC(ForumNode, Filter)
{
    (void)ctx;
    self.Accepts(data);
}

DEFINE_WORK_FUNC(ForumNode, Delete)
{
    (void)ctx;
    data.writeString(self.Delete() ? "deleted" : "FAILED");
}

#endif // FORUMWEBSITEPROVIDER_H__
