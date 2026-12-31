// This module is the one unit of its binary that holds libs/monocypher.h.
#define ETCS_MONOCYPHER_IMPLEMENTATION
#include "NetworkProvider.h"
ETCS_WEB_TAKES("kb=4000")
#if defined(__EMSCRIPTEN__)
#define NETWORK_SERVERS ""
#else
#define NETWORK_SERVERS \
    "HttpServer ConnectionManager HTTPParser TLSContext SocketConnectionState StaticHtmlPage FileHtmlPage TarpitNode " \
    "KernelWitness LinkHub Route Splice MailRelay HttpsOrigin DnsResolver "
#endif
ETCS_MODULE_EXPORT_MAIN(NetworkProvider, NETWORK_SERVERS
    "Room Peer Link Export Door Proposal Remote Seal Lobby Name Session Site")

#if !defined(__EMSCRIPTEN__)

// HttpServer — root-level. A bag of config with Start/Stop; owns its gate and
// its pages as typed children.
ETCS_TAG_BLOCK_BASIC(HttpServer,
    SetPort, AddHandler, ClearHandlers, AddRoute, ClearRoutes,
    EnableTLS, ReloadCerts, AddHeader, ToHttps,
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

// HTTPParser — a parse state machine (Ephemeral). No server actions remain.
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
    LoadFromDisk, MountFile, MountTree, SetMountPrefix, SetDefaultExtension, MountExternal,
    EnsureFallback, Resolve, ListPaths, Delete
)

// TarpitNode — a self-registering filter (Gate_::Accepts) + gate-level consumer. See
// TarpitNode.h's own top comment for why this is a standalone type rather
// than special-cased logic in HttpServer/ConnectionManager.
ETCS_TAG_BLOCK_BASIC(TarpitNode,
    Filter, Request, AddTarpitPattern, ClearTarpitPatterns,
    LoadDefaultTarpitPatterns, SetTarpitDelayMs, Delete
)

#endif

// Links between runtimes. Link, Export, Door, Route, Splice, Name and Site are
// made by the types they are children of, and are seen and deleted as any
// entity is.
ETCS_TAG_BLOCK_HYBRID(Room,
    (SetName, Publish, Unpublish, Host, HostVia, ListenLocal, Accept, Reject, Standing, Drop, Whose, Info, Delete),
    (Propose, Script)
)
ETCS_TAG_BLOCK_HYBRID(Proposal,
    (Add, Name, By, Open, Close, IsOpen, Delete),
    (Script, Show)
)
ETCS_TAG_BLOCK_BASIC(Peer,
    SetName, As, Open, Close, IsOpen, Publish, Unpublish, Info, Delete
)
ETCS_TAG_BLOCK_BASIC(Link,          Delete)
ETCS_TAG_BLOCK_BASIC(Export,        Delete)
ETCS_TAG_BLOCK_BASIC(Door,          Delete)
ETCS_TAG_BLOCK_BASIC(Remote,        Bind, Unbind, IsBound, Delete)
ETCS_TAG_BLOCK_BASIC(Seal,          Open, Close, IsOpen, Delete)
#if !defined(__EMSCRIPTEN__)
ETCS_TAG_BLOCK_BASIC(KernelWitness, Open, Close, IsOpen, Delete)

ETCS_TAG_BLOCK_BASIC(LinkHub,       SetPrefix, Require, Info, Delete)
ETCS_TAG_BLOCK_BASIC(Route,         Delete)
ETCS_TAG_BLOCK_BASIC(Splice,        Delete)

ETCS_TAG_BLOCK_HYBRID(MailRelay,
    (SetSender, Trust, Open, Close, IsOpen, Delete),
    (Post)
)
ETCS_TAG_BLOCK_BASIC(HttpsOrigin,   Trust, Secret, Header, Open, Close, IsOpen, Delete)
ETCS_TAG_BLOCK_BASIC(DnsResolver,   Open, Close, IsOpen, Delete)
#endif

ETCS_TAG_BLOCK_BASIC(Lobby,
    Advertise, Withdraw, Seats, Resolve, Find, Delete
)
ETCS_TAG_BLOCK_BASIC(Name,          Delete)
ETCS_TAG_BLOCK_BASIC(Session,
    SetName, Name, Seek, AddSite, Hall, Host, Listed, Join, Reach, Delete
)
ETCS_TAG_BLOCK_BASIC(Site,          Delete)
