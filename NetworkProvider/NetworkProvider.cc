// Monocypher's bodies, once in this module: the link's exchange and seal (Edge.h).
#define ETCS_MONOCYPHER_IMPLEMENTATION
#include "NetworkProvider.h"
ETCS_MODULE_EXPORT_MAIN(NetworkProvider,
    "HttpServer ConnectionManager HTTPParser TLSContext SocketConnectionState StaticHtmlPage FileHtmlPage TarpitNode "
    "LinkHub Room Peer Remote Seal Lobby Ledger Mailbox BlobStore LedgerFeed Session Embassy HttpsRelation DnsRelation FileRelation")

// HttpServer — root-level. A bag of config with Start/Stop; owns its gate and
// its pages as typed children.
ETCS_TAG_BLOCK_BASIC(HttpServer,
    SetPort, AddHandler, ClearHandlers, AddRoute, AddRequestRoute, ClearRoutes,
    EnableTLS, ReloadCerts, AddHeader,
    Start, Stop, IsStarted,
    Serve, ListPaths, Delete
)

// ConnectionManager — the Gate_. The accept chain is internal; these are the
// controls around it.
ETCS_TAG_BLOCK_BASIC(ConnectionManager,
    Open, Close, IsOpen,
    RegisterConsumer, UnregisterConsumer, Delete,
    EnableTLS, ReloadCerts
)

// HTTPParser — a Parser_ leaf. No server actions remain.
ETCS_TAG_BLOCK_HYBRID(HTTPParser,
    (Delete, ParseRequest, ParseResponse),
    (ConsumeRequest, ProduceResponse)
)

ETCS_TAG_BLOCK_HYBRID(TLSContext,
    (Handshake, Close, SetupCerts, TestConnection),
    (SendData, ReceiveData)
)

// Reset, not Delete: a connection is Ephemeral_ only now -- the pool owns its
// lifetime, and destroying one out from under the pool would leave a dangling
// entry.
ETCS_TAG_BLOCK_BASIC(SocketConnectionState,
    Reset, Close, IsOpen, SetPage, GetPage
)

ETCS_TAG_BLOCK_BASIC(StaticHtmlPage,
    SetHtmlFromFile, SetHtmlRaw,
    SetCssFromFile, SetCssRaw,
    SetJsFromFile, SetJsRaw,
    LogContent, Delete
)

ETCS_TAG_BLOCK_BASIC(FileHtmlPage,
    LoadFromDisk, MountFile, MountTree, SetDefaultExtension, SetMountPrefix, MountExternal,
    EnsureFallback, Resolve, ListPaths, Delete
)

// TarpitNode — a self-registering Filter_ + gate-level consumer. See
// TarpitNode.h's own top comment for why this is a standalone type rather
// than special-cased logic in HttpServer/ConnectionManager.
ETCS_TAG_BLOCK_BASIC(TarpitNode,
    Filter, Request, AddTarpitPattern, ClearTarpitPatterns,
    LoadDefaultTarpitPatterns, SetTarpitDelayMs, Delete
)

// Links between runtimes (NetworkProvider.h, and each type's own header).
// LinkHub is spawned under an HttpServer; Remote and Seal under the entity
// they belong to -- the surface, the node they guard.
ETCS_TAG_BLOCK_BASIC(LinkHub, SetPrefix, Info, Delete)
ETCS_TAG_BLOCK_BASIC(Room,    Publish, Unpublish, SetName, Host, HostVia, Drop, Who, Admit, Allow, Info, Delete)
ETCS_TAG_BLOCK_BASIC(Peer,    Connect, SetName, Publish, Unpublish, Close, Who, Info, Delete)
ETCS_TAG_BLOCK_BASIC(Remote,  Bind, Unbind, Info, Delete)
ETCS_TAG_BLOCK_BASIC(Seal,    Key, Delete)
ETCS_TAG_BLOCK_HYBRID(Lobby,  (Advertise, Withdraw, List, Find, Delete), (Entries, Watch, Mirror))
ETCS_TAG_BLOCK_HYBRID(Ledger, (Append, Head, Since, Compare, Checkpoint, Author, Credit, Feed, Delete), (Follow, Mirror, Take))
// A reader's place in a Record (Mailbox.h): spawned under the reader.
ETCS_TAG_BLOCK_BASIC(Mailbox, Create, Remind, Due, Take, Frontier, Await, Delete)
ETCS_TAG_BLOCK_BASIC(BlobStore, Root, Mount, MaxBytes, Request, Filter, Delete)
// One Record's lines of one kind, read over plain HTTP [LedgerFeed.h: the Android app's v0 alert poll].
ETCS_TAG_BLOCK_BASIC(LedgerFeed, Ledger, Mount, Prefix, Request, Filter, Delete)
// A page's session words, for a runtime with no page (Session.h).
ETCS_TAG_BLOCK_BASIC(Session, SetHub, AddHub, Hubs, SetName, Name, Hall, Host, Pick, Join, Invite, Info, Delete)

// The foreign boundary: the Embassy routes, one relation per stranger speaks.
ETCS_TAG_BLOCK_BASIC(Embassy,       Advertise, Withdraw, List, Request, Open, Close, IsOpen, Delete)
ETCS_TAG_BLOCK_BASIC(HttpsRelation, Origin, Target, SetCaFile, Secret, Activate, Ask, Delete)
ETCS_TAG_BLOCK_BASIC(DnsRelation,   Target, Activate, Ask, Delete)
ETCS_TAG_BLOCK_BASIC(FileRelation,  Root, Target, Activate, Ask, Delete)
