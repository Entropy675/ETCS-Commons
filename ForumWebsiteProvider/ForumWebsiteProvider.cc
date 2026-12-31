#include "ForumWebsiteProvider.h"

// A host that routes, a self that holds edges and a record, and the thing the
// edges point at. A thread outlives every self that touched it, so the threads
// stand on a board of their own, whose inputs can be kept.
ETCS_MODULE_EXPORT_MAIN(ForumWebsiteProvider, "ForumThread ForumBoard ForumSelf ForumNode")

// BASIC: no stream functions on a thread yet. When post exchange becomes a
// Stream (produce-to-send, consume-to-verify -- the consume side being the same
// chain recomputation renderVerifyLocked already performs), this becomes
// HYBRID. That is also the point at which two peers stop sharing one thread and
// each replay into their own, checking heads against each other.
ETCS_TAG_BLOCK_BASIC(ForumThread,
    Read, Post, Title, Lock, Tomb, Status, Head, Key,
    Reset, IsActive, Delete, Filter)

// A self is reached through its node, so it carries only the two verbs every
// entity needs: a predicate for routing and a way to be destroyed.
ETCS_TAG_BLOCK_BASIC(ForumSelf,
    Filter, Delete)

ETCS_TAG_BLOCK_BASIC(ForumBoard,
    Delete)

ETCS_TAG_BLOCK_BASIC(ForumNode,
    Request, Index, Selves, Verify, Mount, Accept, Filter, Delete)
