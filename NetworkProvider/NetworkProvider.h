#ifndef NETWORKPROVIDER_H__
#define NETWORKPROVIDER_H__
#define ETCS_DLL_EXPORTS
#include "../../core_defs.h"
#include "../../ontology.h"
#include "Contract_NetworkProvider.h"
#include <algorithm>
#include <set>
#include <string>
#include <vector>

// ===========================================================================
// HttpServer — the root-level type. Config plus Start/Stop, per its own
// class comment (HttpServer.h).
// ===========================================================================

DEFINE_WORK_FUNC(HttpServer, SetPort)
{
    (void)ctx;
    int port = 8080;
    data >> port;
    bool ok = self.SetPort(port);
    if (ok)
        ETCS_LOG("HttpServer::SetPort", "port=" << port << " on RID:" << self.getRID());
    // Refusal is logged by SetPort itself, with the reason -- not repeated
    // here. The result goes back through data so a trace can see it.
    data.reset();
    data << ok;
}

DEFINE_WORK_FUNC(HttpServer, AddHeader)
{
    (void)ctx;

    // Expected buffer layout: [String: Key][sep][String: Value]
    std::string key;
    std::string value;
    data >> key >> value;
    self.AddHeader(key, value);
}

// AddHandler <rid> <Action> — registers an out-of-tree recipient for
// connections. This is the ONE place a RID crosses into this structure from
// outside, and it is explicit for exactly that reason: everything downstream
// (server -> manager -> connections -> pages) is parent/child.
//
// Persists across Stop/Start: a handler is configuration, not generated state.
// AddHandler <rid> <Action> [<filter_rid> <FilterAction>] — registers a
// gate-level recipient: something that owns a whole connection, as opposed
// to AddRoute's per-path recipients. The optional filter is the same
// convention AddRoute already uses one layer up, forwarded straight through
// to ConnectionManager::RegisterConsumer -- this is what lets a script give
// a filtered gate-level consumer (a tarpit matching scan-shaped paths, say)
// to a server without ever needing to name the ConnectionManager the
// server mints internally on Start.
DEFINE_WORK_FUNC(HttpServer, AddHandler)
{
    (void)ctx;
    ETCS::RID   rid = 0;
    std::string action;
    data >> rid;
    data >> action;

    if (rid == 0 || action.empty())
    {
        ETCS_LOG("HttpServer::AddHandler",
                 "expected '<rid> <Action> [<filter_rid> <FilterAction>]' -- got: "
                 << data.buf);
        return;
    }

    // Both extractions are no-ops on an exhausted buffer, so the two-argument
    // form parses as unfiltered with no sentinel needed -- same shape
    // AddRoute's own parse uses.
    ETCS::RID   filter_rid = 0;
    std::string filter_action;
    data >> filter_rid;
    data >> filter_action;
    if ((filter_rid == 0) != filter_action.empty())
    {
        ETCS_LOG("HttpServer::AddHandler", "half a filter given -- registering unfiltered.");
        filter_rid = 0; filter_action.clear();
    }

    self.AddHandler(rid, action, filter_rid, filter_action);
    ETCS_LOG("HttpServer::AddHandler", "RID:" << rid << " ." << action
             << (filter_rid ? " filtered by RID:" + std::to_string(filter_rid)
                               + " ." + filter_action
                             : std::string(" (unfiltered)"))
             << " on RID:" << self.getRID());
}

// AddRoute <rid> <Action> [<filter_rid> <FilterAction>] — registers a
// request-level recipient. Unlike AddHandler (which decides who owns a
// connection), this decides who answers a PATH, which is the only layer where
// a key carried in the request can be seen at all.
DEFINE_WORK_FUNC(HttpServer, AddRoute)
{
    (void)ctx;
    ETCS::RID   rid = 0;
    std::string action;
    data >> rid;
    data >> action;

    if (rid == 0 || action.empty())
    {
        ETCS_LOG("HttpServer::AddRoute",
                 "expected '<rid> <Action> [<filter_rid> <FilterAction>]' -- got: "
                 << data.buf);
        return;
    }

    // Both extractions are no-ops on an exhausted buffer, so the two-argument
    // form parses as catch-all with no sentinel needed.
    ETCS::RID   filter_rid = 0;
    std::string filter_action;
    data >> filter_rid;
    data >> filter_action;
    if ((filter_rid == 0) != filter_action.empty())
    {
        ETCS_LOG("HttpServer::AddRoute", "half a filter given -- registering catch-all.");
        filter_rid = 0; filter_action.clear();
    }
    self.AddRoute(rid, action, filter_rid, filter_action);
}

// AddRequestRoute <rid> <Action> [<filter_rid> <FilterAction>] — the same
// registration, for a target that expects a RouteRequest rather than a path.
//
// A SECOND VERB RATHER THAN A FLAG, because the difference is not a setting on
// a route, it is which of two function signatures the target actually has. Both
// arrive as an ETCS::Buffer, so a target handed the wrong one does not fail --
// it reads a pointer as a string or a string as a pointer and carries on. There
// is no runtime check that could catch that, and a trailing boolean on AddRoute
// would put the one fact that prevents it at the end of a line whose earlier
// optional arguments are already positional. Naming it in the verb means a
// script cannot half-say it.
//
// The route may still answer either way -- inline or by RouteRef. That is a
// per-request choice and not part of the registration.
DEFINE_WORK_FUNC(HttpServer, AddRequestRoute)
{
    (void)ctx;
    ETCS::RID   rid = 0;
    std::string action;
    data >> rid;
    data >> action;

    if (rid == 0 || action.empty())
    {
        ETCS_LOG("HttpServer::AddRequestRoute",
                 "expected '<rid> <Action> [<filter_rid> <FilterAction>]' -- got: "
                 << data.buf);
        return;
    }

    ETCS::RID   filter_rid = 0;
    std::string filter_action;
    data >> filter_rid;
    data >> filter_action;
    if ((filter_rid == 0) != filter_action.empty())
    {
        ETCS_LOG("HttpServer::AddRequestRoute", "half a filter given -- registering catch-all.");
        filter_rid = 0; filter_action.clear();
    }
    self.AddRoute(rid, action, filter_rid, filter_action, true);
}

DEFINE_WORK_FUNC(HttpServer, ClearRoutes)
{
    (void)data; (void)ctx;
    self.ClearRoutes();
}

DEFINE_WORK_FUNC(HttpServer, ClearHandlers)
{
    (void)data; (void)ctx;
    self.ClearHandlers();
}

// EnableTLS <cert_path> <key_path> — configures TLS termination for this
// server's gate. Deferred: this only stores the paths, and Start is what
// forwards them (see HttpServer::EnableTLS and StartConcrete for why that
// is the only point at which it can be done without racing the first
// client). Call it BEFORE Start; calling it after affects the next Start.
//
// If the cert or key cannot be loaded, Start REFUSES rather than falling
// back to plaintext -- so a typo in a path is a server that does not come
// up, not a server quietly serving HTTPS traffic in the clear.
DEFINE_WORK_FUNC(HttpServer, EnableTLS)
{
    (void)ctx;
    std::string cert_path;
    std::string key_path;
    data >> cert_path;
    data >> key_path;

    if (cert_path.empty() || key_path.empty())
    {
        ETCS_LOG("HttpServer::EnableTLS",
                 "expected '<cert_path> <key_path>' -- got: " << data.buf);
        data.reset();
        data << false;
        return;
    }

    bool ok = self.EnableTLS(cert_path, key_path);
    if (ok)
        ETCS_LOG("HttpServer::EnableTLS", "TLS configured on RID:" << self.getRID()
                 << " (cert='" << cert_path << "' key='" << key_path
                 << "') -- applied at Start.");
    // Refusal is logged by EnableTLS itself, with the reason.
    data.reset();
    data << ok;
}

// ReloadCerts — rotates the certificate on a running server, in place, with
// no dropped connections and no process restart. Takes no arguments: it
// re-reads the paths EnableTLS already stored, which is what a renewal
// rewrites in place.
//
// Nothing changes unless the new certificate loads cleanly, so a failed
// renewal leaves the server serving its existing one rather than taking the
// site down. Connections already established finish against the certificate
// they handshook with; only new ones see the new chain.
DEFINE_WORK_FUNC(HttpServer, ReloadCerts)
{
    (void)data; (void)ctx;
    bool ok = self.ReloadCerts();
    if (ok)
        ETCS_LOG("HttpServer::ReloadCerts", "certificate reloaded on RID:"
                 << self.getRID() << " -- live, no connections dropped.");
    // Failures are logged in full by the layer that knows why.
    data.reset();
    data << ok;
}

DEFINE_WORK_FUNC(HttpServer, Start)
{
    (void)data;
    // The context this server runs under, threaded down to the gate and from
    // there into every IOSubmission and every subscriber dispatch. Captured at
    // Start rather than construction: a server started from a detached script
    // should answer to that script's own signal scope, not to whatever
    // happened to be in scope when the entity was first created.
    self.SetRunContext(ctx);
    self.Start();
}

DEFINE_WORK_FUNC(HttpServer, Stop)
{
    (void)data; (void)ctx;
    self.Stop();
}

DEFINE_WORK_FUNC(HttpServer, IsStarted)
{
    (void)ctx;
    bool started = self.IsStarted();
    data.reset();
    data << started;
}

DEFINE_WORK_FUNC(HttpServer, ListPaths)
{
    // Logged, not returned through data -- a real tree's path list exceeds a
    // fixed-capacity Buffer long before it would be useful to a caller. Walks
    // every page child, so this reports what the SERVER would actually serve,
    // not what any one page holds.
    (void)ctx; (void)data;
    ETCS_LOG("HttpServer::ListPaths", "Paths served by RID:" << self.getRID() << ":");

    std::vector<ETCS::Entity::ChildRef> children;
    self.getTypedChildRefs(children);
    static const ETCS::Buffer kHtmlPage("HtmlPage"), kFileHtmlPage("FileHtmlPage");
    for (auto& [tag, rid] : children)
    {
        ETCS::Entity* child = self.getTypedChild(*tag, rid);
        if (!child) continue;
        if (!child->getInterfacePointer(kHtmlPage)) continue;

        ETCS_LOG("HttpServer::ListPaths", "  [" << tag->toString() << " RID:" << rid << "]");
        // FileHtmlPage is the only page type that enumerates; a static page
        // answers three fixed paths and has nothing to walk.
        //
        // Tag comparison, not dynamic_cast: getTypedChildRefs already handed
        // back the tag alongside the RID, and in this runtime the tag IS the
        // type -- so the concrete type is established before the pointer is,
        // and asking RTTI to re-derive it would be re-deciding something the
        // ontology already decided. getTrueType() then yields the
        // most-derived address, which is what makes the static_cast correct
        // under this family's virtual Entity inheritance where a plain
        // downcast would not be.
        if (*tag == kFileHtmlPage)
        {
            FileHtmlPage* tree = static_cast<FileHtmlPage*>(child->getTrueType());
            for (const std::string& path : tree->ListAllPaths())
                ETCS_LOG("HttpServer::ListPaths", "    " << path);
        }
    }
}

DEFINE_WORK_FUNC(HttpServer, Delete)
{
    (void)data; (void)ctx;
    self.Delete();
}

// ---------------------------------------------------------------------------
// Serve — THE connection handler, and the default one. Invoked by the
// ConnectionManager once per accepted connection, with (manager_rid,
// connection_rid) in the payload.
//
// This single function replaces TestPageOld, TestPage, StartWebserver and
// ServeTree, which were four near-identical recv/parse/route/send loops
// differing only in how they resolved a path -- a hardcoded string, an
// if/else over three fixed names, and a tree walk. Routing now dispatches
// through HtmlPage_::Resolve, so this body is transport and protocol only,
// and a new page type needs no change here at all.
//
// Both RIDs are weak references crossing into this server from the manager's
// domain; resolving them is the boundary check, and everything afterward is
// strong (getTypedChild on a manager we hold a real pointer to).
// ---------------------------------------------------------------------------
DEFINE_WORK_FUNC(HttpServer, Serve)
{
    ETCS::RID manager_rid = 0;
    ETCS::RID conn_rid    = 0;
    data >> manager_rid;
    data >> conn_rid;

    ConnectionManager* mgr = self.GetManager();
    if (!mgr || mgr->getRID() != manager_rid)
    {
        ETCS_LOG("HttpServer::Serve", "manager RID:" << manager_rid
                 << " is not this server's gate -- refusing.");
        return;
    }

    ETCS_LOG("HttpServer::Serve", "invoked with manager RID:" << manager_rid
         << " conn RID:" << conn_rid);

    ETCS::Entity* found = mgr->getTypedChild(ETCS::Buffer("SocketConnectionState"), conn_rid);
    if (!found) return; // client gone between accept and dispatch

    SocketConnectionState* conn = static_cast<SocketConnectionState*>(found->getTrueType());
    if (!conn) return;

    // on_request -- what to do once ReadUntilParsed (ConnectionRecvLoop.h,
    // now shared with ConnectionManager's own gate-level pre-parse; see its
    // own top comment for why the recv/parse loop moved out of this
    // function entirely) hands back a connection whose one request is fully
    // parsed: build the response and send it.
    //
    // Self-referencing shared_ptr for the same reason the pre-shared-loop
    // do_recv needed one: do_send's own keep-alive re-arm calls back into
    // this closure by name, and a std::function cannot capture itself at
    // the point it is still being assigned.
    auto on_request = std::make_shared<std::function<void(SocketConnectionState*)>>();
    *on_request = [ctx, &self, on_request](SocketConnectionState* c) mutable
    {
        // This function is entered holding one io_inflight_ reference --
        // handed off, disarmed, by ReadUntilParsed's own on_complete
        // contract (ConnectionRecvLoop.h). Disarmed further down once
        // do_send takes it over.
        ConnRef entry = ConnRef::Wrap(c);

        // ONE PARSE OF THE REQUEST, shared by everything below it.
        //
        // A query string is part of the request TARGET, not the path.
        // picohttpparser hands back the target verbatim, so "/?as=alice"
        // arrives as the path and matches neither a route nor a page -- the
        // landing page 404s the moment anyone appends a parameter. That
        // split, the leading-slash strip and the segment split now all
        // happen inside RouteRequest::Parse (RouteRequest.h), so route
        // filters, routes, ResolvePath and the page tree see one answer
        // rather than each deriving their own.
        //
        // The query is no longer DISCARDED, only unused here: it is carried
        // on the request for a route that wants it. The identity-in-the-path
        // shape (/<mount>/<key>/<token>/<verb>) is still the one to reach
        // for, because it is what a peer with no server can also use -- a
        // parameter is a convenience of having a server in front of you.
        const RouteRequest req = RouteRequest::Parse(
            std::string(c->GetParser().GetPath(), c->GetParser().GetPathLen()),
            std::string(c->GetParser().GetMethod(), c->GetParser().GetMethodLen()),
            c->GetParser().GetBody(), c->GetParser().GetBodyLen());

        // The tree wants the address as asked (slash intact); everything else
        // here only names the request in a log line or takes a filename off
        // the end, for which either spelling reads the same.
        const std::string& path = req.target;

        // A WebSocket for a LinkHub leaves the request/response cycle here:
        // the hub's pump owns this connection -- and the entry reference --
        // until the socket ends (LinkHub::Upgrade). Anything it declines is
        // answered below as an ordinary request, which for an upgrade under
        // the hub's prefix is the 404 of a room nobody hosts.
        if (LinkHub* hub = self.FindLinkHub(req))
            if (hub->Upgrade(c, self.GetManager(), req)) { entry.disarm(); return; }

        // Routes first, pages second. A route is a live entity answering a
        // path; a page is stored content. route_body must outlive the send
        // below, since an INLINE route answer has asset.data pointing into it
        // rather than copying. A RouteRef answer points at the route's own
        // storage instead and this buffer holds only the frame -- see
        // DispatchRoute.
        ETCS::Buffer route_body;
        HtmlPage_::ResolvedAsset asset;
        if (!self.DispatchRoute(req, route_body, ctx, asset))
            asset = self.ResolvePath(path);

        // Build custom headers string from connection/state object
        std::string custom_headers_str;
        for (const auto& header : self.GetCustomHeaders())
        {
            custom_headers_str += header.first + ": " + header.second + "\r\n";
        }

        // HTTP/1.1 is persistent by default; only close when the client
        // asked, or when this connection has served its budget. Closing
        // per request is what filled the client's ephemeral port range
        // with TIME-WAIT and stalled connect() -- the visible symptom was
        // a hung page against an idle server with an empty backlog.
        const bool keep = c->GetParser().isPersistentConnection() && c->CanKeepAlive();
        const char* conn_hdr = keep ? "keep-alive" : "close";
        ETCS_LOG("HttpServer::Serve", "keepalive: minor_ver=" << c->GetParser().GetMinorVer()
             << " num_headers=" << c->GetParser().GetNumHeaders()
             << " persistent=" << c->GetParser().isPersistentConnection()
             << " served=" << c->Served()
             << " can_keep=" << c->CanKeepAlive()
             << " keep=" << keep);

        int send_len = 0;
        if (asset.matched && !asset.redirect.empty())
        {
            // A directory asked for without its slash (FileHtmlPage,
            // ResolveConcrete). 301 rather than 302 because the slashed
            // spelling IS the page's address: browsers cache it and stop
            // asking. No body -- there is nothing to say that the Location
            // does not. The redirect is a path FileHtmlPage built from the
            // request, and CR/LF cannot reach it: picohttpparser rejects a
            // target containing either before this closure runs.
            const int n = snprintf(c->SendBuffer().data(), c->SendBuffer().size(),
                "HTTP/1.1 301 Moved Permanently\r\nLocation: %s\r\n"
                "Content-Length: 0\r\nConnection: %s\r\n%s\r\n",
                asset.redirect.c_str(), conn_hdr, custom_headers_str.c_str());
            send_len = (n < 0) ? 0 : (int)std::min((size_t)n, c->SendBuffer().size() - 1);
        }
        else if (asset.matched)
        {
            // Only the true fallback -- an extension MimeForExtension has
            // no explicit case for -- downloads instead of opening in-tab.
            // Every filtered type (html, css, js, images, fonts, wasm,
            // json, text/plain -- see MimeForExtension) is inline, so a
            // type only ever needs one line added there to be viewable
            // rather than downloaded; nothing here has to change. This
            // also means style.css/app.js still work when pulled in by
            // index.html regardless -- browsers only consult
            // Content-Disposition on a top-level navigation or explicit
            // fetch-and-save, never on a <link>/<script>/<img> subresource
            // load. Filename comes from the last path segment; '"' and
            // any stray CR/LF are stripped since `path` is
            // attacker-controlled input landing straight in a header.
            std::string disposition_hdr;
            if (asset.mime_type == "application/octet-stream")
            {
                size_t slash = path.find_last_of('/');
                std::string filename = (slash == std::string::npos)
                    ? path : path.substr(slash + 1);
                filename.erase(std::remove_if(filename.begin(), filename.end(),
                    [](unsigned char ch) { return ch == '"' || ch == '\\' || ch == '\r' || ch == '\n'; }),
                    filename.end());
                if (filename.empty()) filename = "download";
                disposition_hdr = "Content-Disposition: attachment; filename=\"" + filename + "\"\r\n";
            }

            // HEADERS ONLY through snprintf; the body is memcpy'd after.
            // %.*s stops at the first NUL, and a wasm module STARTS with
            // one -- the magic is literally '\0' 'a' 's' 'm' -- so a
            // single format call wrote Content-Length: N with a body of
            // zero bytes for every wasm file, whatever the buffer sizes.
            // The bytes were dropped at FORMAT time, not storage time,
            // which is why enlarging NBuffer could not touch this.
            // memcpy is NUL-safe; this is the binary-body path.
            //
            // snprintf's return is the length it WANTED to write, not
            // what fit -- passing it straight to SetSendLen meant an
            // oversized response had do_send reading PAST the buffer.
            // Everything below is clamped to what SendBuffer holds.
            //
            // SendBuffer() is ETCS_NETWORK_MAX_ASSET_SIZE (8 MiB): THAT macro
            // is the knob for large assets -- not NBuffer, and not
            // ETCS_NETWORK_MAX_HEADER_SIZE, which is 32x smaller and governs
            // the request side only. The real fix for UNBOUNDED assets is a
            // chunked send loop feeding several IOSubmission::Send calls, not
            // yet wired here; until then the macro is a preallocation as well
            // as a ceiling, which is why it is not simply enormous.
            const size_t cap = c->SendBuffer().size();
            const int hdr_fmt = snprintf(c->SendBuffer().data(), cap,
                "HTTP/1.1 200 OK\r\n"
                "Content-Type: %s\r\n"
                "Content-Length: %zu\r\n"
                "Connection: %s\r\n"
                "Keep-Alive: timeout=%d\r\n"
                "%s%s\r\n",
                asset.mime_type.c_str(), asset.length, conn_hdr,
                SocketConnectionState::TIMEOUT_SECONDS,
                disposition_hdr.c_str(), custom_headers_str.c_str());

            const size_t hdr_len =
                (hdr_fmt < 0) ? 0 : std::min((size_t)hdr_fmt, cap - 1);

            if (hdr_fmt < 0 || asset.length > cap - hdr_len)
            {
                // Refuse honestly rather than emit Content-Length: N and
                // deliver fewer bytes -- that lie IS the client's
                // partial-transfer / connection-reset symptom. Same
                // refuse-rather-than-misreport contract as Start
                // refusing to come up in plaintext.
                ETCS_LOG("HttpServer::Serve", "REFUSING '" << path << "' ("
                         << asset.length << " bytes): SendBuffer holds " << cap
                         << " (" << (cap - hdr_len) << " free after headers)"
                         << " -- raise ETCS_NETWORK_MAX_ASSET_SIZE.");
                const char* err = "asset exceeds send buffer";
                const int e = snprintf(c->SendBuffer().data(), cap,
                    "HTTP/1.1 500 Internal Server Error\r\nConnection: %s\r\n"
                    "Content-Length: %zu\r\n%s\r\n%s",
                    conn_hdr, std::strlen(err), custom_headers_str.c_str(), err);
                send_len = (e < 0) ? 0 : (int)std::min((size_t)e, cap - 1);
            }
            else
            {
                // Deliberately overwrites snprintf's NUL terminator: the
                // header block ends with its own CRLF, and the body is
                // raw bytes, not a C string.
                std::memcpy(c->SendBuffer().data() + hdr_len, asset.data, asset.length);
                send_len = (int)(hdr_len + asset.length);
            }
        }
        else
        {
            const char* err = "404 Not Found";
            const int n = snprintf(c->SendBuffer().data(), c->SendBuffer().size(),
                "HTTP/1.1 404 Not Found\r\nConnection: %s\r\n"
                "Content-Length: %zu\r\n%s\r\n%s",
                conn_hdr, std::strlen(err), custom_headers_str.c_str(), err);
            send_len = (n < 0) ? 0 : (int)std::min((size_t)n, c->SendBuffer().size() - 1);
        }
        c->SetSendLen(send_len);

        ETCS_LOG("HttpServer::Serve", "Serving: "
                 << std::string(c->GetParser().GetMethod(), c->GetParser().GetMethodLen())
                 << " " << path << " ("
                 << (!asset.matched ? "404" : asset.redirect.empty() ? "200" : "301 -> " + asset.redirect)
                 << ")");

        // SEND UNTIL IT IS ALL GONE. A TCP send returns how many bytes the
        // socket ACCEPTED, not how many were asked for -- for a large
        // response that is whatever fits the send buffer, which varies with
        // window and memory pressure. One submission therefore delivers a
        // prefix, and the previous code treated the completion as the whole
        // thing: a page larger than the socket buffer arrived truncated at
        // a different point on every reload.
        //
        // do_send re-enters ITSELF (via its own captured shared_ptr, same
        // self-reference shape as on_request) once the response is fully
        // sent, rather than special-casing "just finished" separately at
        // every completion site -- its own top guard (`offset >= total`)
        // is the ONE place keep-alive re-arm vs close is decided, instead
        // of that logic being repeated once per completion path (raw
        // success, raw refused-submission never reaches it, TLS success).
        // Only the raw (non-TLS) branch below submits its own Send;
        // the TLS branch calls TLSIO::SubmitTLSSend directly, which already
        // loops internally over mbedtls's own partial-write semantics (see
        // TLSConnectionIO.h's own comment on why that is a separate loop
        // from this offset loop).
        auto do_send = std::make_shared<std::function<void(SocketConnectionState*, size_t)>>();
        *do_send = [ctx, keep, on_request, &self, do_send](SocketConnectionState* c, size_t offset) mutable
        {
            // Same reference-ownership contract as ReadUntilParsed and
            // every TarpitNode function: entered holding one reference,
            // released on every path out unless handed to new async work.
            ConnRef entry = ConnRef::Wrap(c);

            const size_t total = static_cast<size_t>(c->GetSendLen());
            if (total == 0 || offset >= total)
            {
                // Only a connection whose response fully landed can be
                // reused -- otherwise the next request would parse our own
                // leftover bytes as its request line.
                if (keep && c->IsConnectionOpen())
                {
                    c->RecycleForNextRequest();
                    entry.disarm();
                    ReadUntilParsed(c, &self, ctx,
                        [on_request](SocketConnectionState* cc) { (*on_request)(cc); });
                }
                else c->Reset();
                return;
            }

            if (c->GetTLS().IsEstablished())
            {
                // TLSIO::SubmitTLSSend owns the WHOLE plaintext offset loop
                // internally (its own ciphertext flush after every chunk
                // mbedtls_ssl_write actually consumes -- see its own
                // comment), so this call site is entered once, at the
                // current offset, and on_progress fires exactly once more:
                // with the final byte count on success, or a value <= 0 on
                // error (conn already Reset() by SubmitTLSSend in that case
                // -- see its own comment). Same Acquire-then-branch-on-
                // return-value shape as every other TLSIO call site.
                ConnRef work = ConnRef::Acquire(c);
                bool settled = TLSIO::SubmitTLSSend(c, &self, ctx, offset, total,
                    [c, keep, ctx, on_request, &self](long long progress)
                    {
                        ConnRef ref = ConnRef::Wrap(c);
                        if (progress > 0)
                        {
                            if (keep && c->IsConnectionOpen())
                            {
                                c->RecycleForNextRequest();
                                ref.disarm();
                                ReadUntilParsed(c, &self, ctx,
                                    [on_request](SocketConnectionState* cc) { (*on_request)(cc); });
                                return;
                            }
                            c->Reset();
                        }
                        // progress <= 0: SubmitTLSSend has ALREADY Reset()
                        // conn itself on that path -- nothing left to do but
                        // let `ref` release on the way out.
                    });
                if (settled) work.disarm();
                return;
            }

            ETCS::IOSubmission send_sub;
            send_sub.op         = ETCS::IOOp::Send;
            send_sub.fd         = c->GetClientFd();
            send_sub.buffer     = c->SendBuffer().data() + offset;
            send_sub.buffer_len = total - offset;
            send_sub.priority   = static_cast<int>(ETCS::Priority::Medium);
            send_sub.ctx        = ctx;

            auto send_scope = std::make_shared<ETCS::ScopeTag>(&self, "conn_io", ctx);
            send_sub.callback = [c, offset, do_send, send_scope = std::move(send_scope)]
                                (ETCS::IOCompletion comp) mutable
            {
                ConnRef ref = ConnRef::Wrap(c);
                // <= 0 covers both error and a zero-byte accept; treating 0
                // as progress would spin this loop forever on a dead peer.
                if (comp.result <= 0) { c->Reset(); return; }

                // Re-enter do_send at the new offset either way -- when
                // `now == total` this immediately hits its own top guard
                // and handles keep-alive/close from the one place that
                // decides it, rather than repeating that decision here.
                const size_t now = offset + static_cast<size_t>(comp.result);
                ref.disarm();
                (*do_send)(c, now);
            };

            ConnRef work = ConnRef::Acquire(c);
            if (c->getThreadPool().submit(std::move(send_sub))) { work.disarm(); }
            else
            {
                ETCS_LOG("HttpServer::Serve", "send refused (SQ full) at offset "
                         << offset << "/" << total << " -- dropping fd="
                         << c->GetClientFd());
                c->Reset();
            }
        };

        entry.disarm();
        (*do_send)(c, 0);
    };

    // A reference of Serve's OWN, acquired here and handed straight to
    // ReadUntilParsed -- which wraps it on entry and releases it on every
    // path out (its contract, ConnectionRecvLoop.h). Deliberately NOT
    // dispatchToSubscribers's dispatch reference: that one is owned by
    // dispatch's own `entry` ConnRef and released once this call returns,
    // whatever async work it started. Spending it here instead was a double
    // release on every dispatched connection -- io_inflight_ going negative,
    // and, because finalizeIfDraining only fires at exactly 0, a pool slot
    // that could never drain again.
    ConnRef work = ConnRef::Acquire(conn);
    work.disarm();          // ReadUntilParsed owns it from here
    ReadUntilParsed(conn, &self, ctx,
        [on_request](SocketConnectionState* c) { (*on_request)(c); });
}
// ===========================================================================
// Links between runtimes -- LinkHub (server), Room (host), Peer (guest),
// Remote (the child that makes its parent a surface of a far node). Each
// verb answers ok/!ok in `data`; the reasons are logged where they arise.
// ===========================================================================

DEFINE_WORK_FUNC(LinkHub, SetPrefix)
{
    (void)ctx;
    std::string prefix;
    data >> prefix;
    self.SetPrefix(prefix);
}
DEFINE_WORK_FUNC(LinkHub, Info)   { (void)ctx; (void)data; self.Info(); }
DEFINE_WORK_FUNC(LinkHub, Delete) { (void)ctx; (void)data; self.Delete(); }

// Publish <name> <rid> -- what a guest may bind a surface to, by name.
// Publish <name> <rid> -- what a guest may bind a surface to, by name.
// Publish <name> <rid> [<verb>...] -- reachable by that name; only those verbs, if listed.
DEFINE_WORK_FUNC(Room, Publish)
{
    (void)ctx;
    std::string name, verb;
    ETCS::RID rid = 0;
    data >> name >> rid;
    std::set<std::string> verbs;
    while (data.read_offset < data.written) { data >> verb; if (!verb.empty()) verbs.insert(verb); }
    const bool ok = self.Publish(name, rid, std::move(verbs));
    data.reset(); data << ok;
}
DEFINE_WORK_FUNC(Room, Unpublish)
{
    (void)ctx;
    std::string name;
    data >> name;
    const bool ok = self.Unpublish(name);
    data.reset(); data << ok;
}
// SetName <name> -- what guests see this room as.
DEFINE_WORK_FUNC(Room, SetName) { (void)ctx; std::string n; data >> n; self.SetName(n); }
// Host <hub rid> <room name> -- guests of <room name> on that hub come here.
DEFINE_WORK_FUNC(Room, Host)
{
    (void)ctx;
    ETCS::RID hub_rid = 0;
    std::string name;
    data >> hub_rid >> name;
    ETCS::Entity* e = ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), hub_rid);
    const bool ok = e && e->getSourceTag().toString() == "LinkHub"
                 && static_cast<LinkHub*>(e->getTrueType())->HostLocal(name, self.getRID());
    if (!ok) ETCS_LOG("Room::Host", "RID:" << hub_rid << " is not a LinkHub that can host '" << name << "'.");
    data.reset(); data << ok;
}
// HostVia <wss://site/link/room> [insecure] -- host through a hub elsewhere.
DEFINE_WORK_FUNC(Room, HostVia)
{
    (void)ctx;
    std::string url, flag;
    data >> url >> flag;
    const bool ok = self.HostVia(url, flag == "insecure");
    data.reset(); data << ok;
}
// Drop <guest> -- ends that guest's link.
DEFINE_WORK_FUNC(Room, Drop)
{
    (void)ctx;
    std::string guest;
    data >> guest;
    const bool ok = self.Drop(guest);
    data.reset(); data << ok;
}
// Admit <anyone|registered|guild> -- who may link here, by what its hello proved.
DEFINE_WORK_FUNC(Room, Admit)
{
    (void)ctx;
    std::string bar;
    data >> bar;
    const bool ok = self.Admit(bar);
    data.reset(); data << ok;
}
// Allow <ace> -- admit keys this ACE identity certified (64 hex: a Who's last word); once
// any is allowed, only the allowed link here, whatever Admit says.
DEFINE_WORK_FUNC(Room, Allow)
{
    (void)ctx;
    std::string ace;
    data >> ace;
    const bool ok = self.Allow(ace);
    data.reset(); data << ok;
}
// Who <guest> -- what that guest's link proved: "<key> <identity> <registered> <guild> <ace> <lent>",
// or "-" if it is not linked here.
DEFINE_WORK_FUNC(Room, Who)
{
    (void)ctx;
    std::string guest;
    data >> guest;
    auto e = self.edgeOf(guest);
    data.reset();
    data.writeString((e ? etcs_link::who(e->far()) : std::string("-")).c_str());
}
DEFINE_WORK_FUNC(Room, Info)   { (void)ctx; (void)data; self.Info(); }
DEFINE_WORK_FUNC(Room, Delete) { (void)ctx; (void)data; self.Delete(); }

// Connect <ws[s]://site/link/room> [insecure]
DEFINE_WORK_FUNC(Peer, Connect)
{
    (void)ctx;
    std::string url, flag;
    data >> url >> flag;
    const bool ok = self.Connect(url, flag == "insecure");
    data.reset(); data << ok;
}
// SetName <name> -- what the far side's Record authors and Directory lists this link as.
DEFINE_WORK_FUNC(Peer, SetName) { (void)ctx; std::string n; data >> n; self.SetName(n); }
DEFINE_WORK_FUNC(Peer, Publish)
{
    (void)ctx;
    std::string name;
    ETCS::RID rid = 0;
    data >> name >> rid;
    const bool ok = self.Publish(name, rid);
    data.reset(); data << ok;
}
DEFINE_WORK_FUNC(Peer, Unpublish)
{
    (void)ctx;
    std::string name;
    data >> name;
    const bool ok = self.Unpublish(name);
    data.reset(); data << ok;
}
DEFINE_WORK_FUNC(Peer, Close)  { (void)ctx; (void)data; self.Close(); }
// Who -- what the far side of this link proved: "<key> <identity> <registered> <guild> <ace> <lent>", or "-".
DEFINE_WORK_FUNC(Peer, Who)
{
    (void)ctx;
    auto e = self.edge();
    data.reset();
    data.writeString((e && e->isOpen() ? etcs_link::who(e->far()) : std::string("-")).c_str());
}
DEFINE_WORK_FUNC(Peer, Info)   { (void)ctx; (void)data; self.Info(); }
DEFINE_WORK_FUNC(Peer, Delete) { (void)ctx; (void)data; self.Delete(); }

// Bind <export name> [<peer rid> | <room rid> <guest>]
DEFINE_WORK_FUNC(Remote, Bind)
{
    std::string name, guest;
    ETCS::RID peer = 0;
    data >> name >> peer >> guest;
    const bool ok = self.Bind(name, peer, guest, &ctx);
    data.reset(); data << ok;
}
DEFINE_WORK_FUNC(Remote, Unbind) { (void)ctx; (void)data; self.Unbind(); }
DEFINE_WORK_FUNC(Remote, Info)   { (void)ctx; (void)data; self.Info(); }
DEFINE_WORK_FUNC(Remote, Delete) { (void)ctx; (void)data; self.Delete(); }

// Key <secret> -- what this seal marks frames with and demands of them.
DEFINE_WORK_FUNC(Seal, Key)    { (void)ctx; std::string k; data >> k; self.Key(k); data.reset(); }
DEFINE_WORK_FUNC(Seal, Delete) { (void)ctx; (void)data; self.Delete(); }

// Advertise <name> <kind> <info...> -- answered ok/!ok.
DEFINE_WORK_FUNC(Lobby, Advertise)
{
    (void)ctx;
    std::string name, kind;
    data >> name >> kind;
    std::string info = data.restAsString();
    while (!info.empty() && info.front() == ' ') info.erase(0, 1);
    const bool ok = self.Advertise(name, kind, info);
    data.reset(); data << ok;
}
DEFINE_WORK_FUNC(Lobby, Withdraw)
{
    (void)ctx;
    std::string name;
    data >> name;
    const bool ok = self.Withdraw(name);
    data.reset(); data << ok;
}
// List [<kind>] -- as much of the listing as one answer holds; Entries
// streams all of it.
DEFINE_WORK_FUNC(Lobby, List)
{
    (void)ctx;
    std::string kind;
    data >> kind;
    std::string all = self.Listing(kind);
    if (all.size() >= ETCS::Buffer::bufsize) all.resize(ETCS::Buffer::bufsize - 4), all += "...";
    data.reset();
    data.write(all.c_str());
}
// Find [<from>] <query...> -- the entries the query picks (HallQuery.h), in its
// order, as many from the <from>-th (0 if not said) as one answer holds:
// "<total> <next> <version>\n<row>\n...", <next> == <total> once there is no
// more; "refused: <why>" for a query that is not one. E.g.
//     hall0.Find(0 kind=kart free>0 -#ranked sort:players,-secs show:name,id,players,map)
DEFINE_WORK_FUNC(Lobby, Find)
{
    (void)ctx;
    std::string text = data.toString();
    size_t from = 0;
    {
        // A script's `Find(0, kind=kart)` and a page's "0 kind=kart" alike.
        const size_t sp = text.find_first_of(" \t,");
        long long n = 0;
        if (hall_query::count(text.substr(0, sp), n))
        {
            from = static_cast<size_t>(n);
            const size_t rest = sp == std::string::npos ? std::string::npos : text.find_first_not_of(" \t,", sp);
            text = rest == std::string::npos ? std::string() : text.substr(rest);
        }
    }
    const std::string answer = self.Find(from, text, ETCS::Buffer::bufsize - 1);
    data.reset();
    data.writeString(answer.substr(0, ETCS::Buffer::bufsize - 1).c_str());
}
DEFINE_WORK_FUNC(Lobby, Delete) { (void)ctx; (void)data; self.Delete(); }
// Watch() -> x.Consume -- the whole listing as one message, now and on every change.
DEFINE_STREAM_FUNC_PRODUCE_STANDING(Lobby, Watch)
{
    (void)data;
    uint64_t seen = 0;
    std::string listing;
    const auto gone = [&stream]() { return stream.readerGone(); };
    while (self.waitListing(seen, listing, ctx, gone))
        if (!stream.writeMessage(listing)) break;
}
// x.Watch() -> here.Mirror() -- this lobby is a copy of that listing.
DEFINE_STREAM_FUNC_CONSUME(Lobby, Mirror)
{
    (void)data;
    std::string listing;
    size_t n = 0;
    while (!ctx.isInterrupted() && stream.readMessage(listing)) { self.adopt(listing); ++n; }
    ETCS_LOG("Lobby", "Mirror: " << n << " listing(s)");
}
// Entries(<kind>) -> x.Consume -- one frame per entry.
DEFINE_STREAM_FUNC_PRODUCE(Lobby, Entries)
{
    (void)data;
    const std::string all = self.Listing(stream.getConfig().restAsString());
    size_t at = 0;
    while (at < all.size() && !ctx.isInterrupted())
    {
        const size_t nl = all.find('\n', at);
        const std::string line = all.substr(at, nl - at);
        at = (nl == std::string::npos) ? all.size() : nl + 1;
        ETCS::Buffer f;
        f.writeString(line.substr(0, ETCS::Buffer::bufsize - 1).c_str());
        if (!stream.writeRaw(f)) break;
    }
}

// ── Session: a page's template words, kept by the runtime (Session.h) ───────
// SetHub <ws[s]://site/link> [insecure] -- the one scope (Session.h: as made,
// this machine's local sites, then the site's own).
DEFINE_WORK_FUNC(Session, SetHub)
{
    (void)ctx;
    std::string url, flag;
    data >> url >> flag;
    const std::string r = self.SetHub(url, flag == "insecure");
    data.reset(); data.writeString(r.c_str());
}
// AddHub <ws[s]://site/link> [insecure] -- another scope, tried after the rest
// (a hub on the local network). Hubs -- the scopes, "* " the one in use.
DEFINE_WORK_FUNC(Session, AddHub)
{
    (void)ctx;
    std::string url, flag;
    data >> url >> flag;
    const std::string r = self.AddHub(url, flag == "insecure");
    data.reset(); data.writeString(r.c_str());
}
DEFINE_WORK_FUNC(Session, Hubs) { (void)ctx; const std::string h = self.Hubs(); data.reset(); data.writeString(h.substr(0, ETCS::Buffer::bufsize - 1).c_str()); }
// SetName <name|auto> -- this runtime's name in the hall and in a session.
DEFINE_WORK_FUNC(Session, SetName)
{
    (void)ctx;
    std::string n;
    data >> n;
    const std::string r = self.SetName(n);
    data.reset(); data.writeString(r.c_str());
}
DEFINE_WORK_FUNC(Session, Name) { (void)ctx; const std::string n = self.Name(); data.reset(); data.writeString(n.c_str()); }
// Hall <peer> -- that peer named and linked to <hub>/hall.
DEFINE_WORK_FUNC(Session, Hall)
{
    (void)ctx;
    ETCS::RID peer = 0;
    data >> peer;
    const std::string r = self.Hall(peer);
    data.reset(); data.writeString(r.c_str());
}
// Host <game> <room> <hall> -- "ok <id>": hosting through <hub>/<id>, listed in the hall.
DEFINE_WORK_FUNC(Session, Host)
{
    ETCS::RID game = 0, room = 0, hall = 0;
    data >> game >> room >> hall;
    const std::string r = self.Host(game, room, hall, ctx);
    data.reset(); data.writeString(r.c_str());
}
// Pick <lobby> <query...> -- "ok <owner> <id>": the session Join goes to.
DEFINE_WORK_FUNC(Session, Pick)
{
    (void)ctx;
    ETCS::RID lobby = 0;
    data >> lobby;
    std::string q = data.restAsString();
    while (!q.empty() && (q.front() == ' ' || q.front() == ',')) q.erase(0, 1);
    const std::string r = self.Pick(lobby, q);
    data.reset(); data.writeString(r.c_str());
}
// Join <game> <peer> <rfar> -- "ok <owner> <id>": in the picked session.
DEFINE_WORK_FUNC(Session, Join)
{
    ETCS::RID game = 0, peer = 0, rfar = 0;
    data >> game >> peer >> rfar;
    const std::string r = self.Join(game, peer, rfar, ctx);
    data.reset(); data.writeString(r.c_str());
}
// Invite <page> -- where a browser joins the session hosted here.
DEFINE_WORK_FUNC(Session, Invite)
{
    (void)ctx;
    std::string page;
    data >> page;
    const std::string r = self.Invite(page);
    data.reset(); data.writeString(r.c_str());
}
DEFINE_WORK_FUNC(Session, Info)   { (void)ctx; const std::string i = self.Info(); data.reset(); data.writeString(i.c_str()); }
DEFINE_WORK_FUNC(Session, Delete) { (void)ctx; (void)data; self.Delete(); }

// Append <line...> -- answered with the line's number, or nothing if refused.
DEFINE_WORK_FUNC(Ledger, Append)
{
    (void)ctx;
    const std::string line = data.restAsString();
    const uint64_t seq = self.Append("", line);
    data.reset();
    if (seq != UINT64_MAX) data << seq;
}
DEFINE_WORK_FUNC(Ledger, Head)   { (void)ctx; const std::string h = self.Head(); data.reset(); data.write(h.c_str()); }
DEFINE_WORK_FUNC(Ledger, Since)
{
    (void)ctx;
    uint64_t seq = 0;
    data >> seq;
    // Room left in the answer for its header and a restart line.
    const std::string s = self.Since(seq, ETCS::Buffer::bufsize - 1 - 96);
    data.reset(); data.write(s.c_str());
}
// Compare <seq> <chain hex> -- another copy's Head against this one: same, ahead <n>,
// behind <n>, forked, or unknown (Ledger::Compare).
DEFINE_WORK_FUNC(Ledger, Compare)
{
    (void)ctx;
    std::string seq, chain;
    data >> seq >> chain;
    const std::string r = self.Compare(std::strtoull(seq.c_str(), nullptr, 10), std::strtoull(chain.c_str(), nullptr, 16));
    data.reset(); data.write(r.c_str());
}
// Checkpoint <seq> -- the lines before <seq> are dropped (ontology/Record.h).
DEFINE_WORK_FUNC(Ledger, Checkpoint)
{
    (void)ctx;
    uint64_t seq = 0;
    data >> seq;
    const bool ok = self.Checkpoint(seq);
    data.reset();
    data << ok;
}
// Author <name> -- what local appends are authored as (a link's are the link's).
DEFINE_WORK_FUNC(Ledger, Author) { (void)ctx; std::string n; data >> n; self.Author(n); data.reset(); }
// ── BlobStore (BlobStore.h) ────────────────────────────────────────────────
DEFINE_WORK_FUNC(BlobStore, Root)     { (void)ctx; const bool ok = self.Root(data.restAsString()); data.reset(); data << ok; }
DEFINE_WORK_FUNC(BlobStore, Mount)    { (void)ctx; std::string s; data >> s; const bool ok = self.Mount(s); data.reset(); data << ok; }
DEFINE_WORK_FUNC(BlobStore, MaxBytes) { (void)ctx; uint64_t n = 0; data >> n; const bool ok = self.MaxBytes(n); data.reset(); data << ok; }
// The route's two halves (HttpServer.AddRequestRoute <rid> Request <rid> Filter), as the registrar's.
DEFINE_WORK_FUNC(BlobStore, Request)  { (void)ctx; self.Request(data); }
DEFINE_WORK_FUNC(BlobStore, Filter)   { (void)ctx; self.Accepts(data); }
DEFINE_WORK_FUNC(BlobStore, Delete)   { (void)ctx; (void)data; self.Delete(); }
// ── LedgerFeed (LedgerFeed.h) ──────────────────────────────────────────────
DEFINE_WORK_FUNC(LedgerFeed, Ledger)  { (void)ctx; ETCS::RID r = 0; data >> r; const bool ok = self.Ledger(r); data.reset(); data << ok; }
DEFINE_WORK_FUNC(LedgerFeed, Mount)   { (void)ctx; std::string s; data >> s; const bool ok = self.Mount(s); data.reset(); data << ok; }
// Prefix <the rest of the line>: spaces kept [an alert's prefix is '‼ ']
DEFINE_WORK_FUNC(LedgerFeed, Prefix)  { (void)ctx; std::string v = data.restAsString(); if (!v.empty() && v[0] == ' ') v.erase(0, 1); const bool ok = self.Prefix(v); data.reset(); data << ok; }
DEFINE_WORK_FUNC(LedgerFeed, Request) { (void)ctx; self.Request(data); }
DEFINE_WORK_FUNC(LedgerFeed, Filter)  { (void)ctx; self.Accepts(data); }
DEFINE_WORK_FUNC(LedgerFeed, Delete)  { (void)ctx; (void)data; self.Delete(); }

// ── Mailbox (Mailbox.h) ────────────────────────────────────────────────────
// Create <record> <me> -- read that Record's lines as me's mail, from its head now on.
DEFINE_WORK_FUNC(Mailbox, Create)
{
    (void)ctx;
    ETCS::RID record = 0;
    std::string me;
    data >> record >> me;
    const bool ok = self.Create(record, me);
    data.reset(); data << ok;
}
// Remind <when> <text...> -- a line to the reader itself, due at <when> (unix seconds, or +<seconds>).
DEFINE_WORK_FUNC(Mailbox, Remind)
{
    (void)ctx;
    std::string when;
    data >> when;
    std::string text = data.restAsString();
    while (!text.empty() && text[0] == ' ') text.erase(0, 1);
    const uint64_t seq = self.Remind(when, text);
    data.reset();
    if (seq != UINT64_MAX) data << seq;
}
// Due -- "<seq> <author> <text>" per line: what has come and is due, not yet taken.
DEFINE_WORK_FUNC(Mailbox, Due)
{
    (void)ctx;
    std::string out;
    for (const Mailbox::Mail& m : self.Due())
    {
        std::string l = std::to_string(m.seq) + " " + m.author + " " + m.text + "\n";
        if (out.size() + l.size() >= ETCS::Buffer::bufsize - 1) break;
        out += l;
    }
    data.reset(); data.write(out.c_str());
}
// Take <seq> -- the reader has that line.
DEFINE_WORK_FUNC(Mailbox, Take)
{
    (void)ctx;
    std::string seq;
    data >> seq;
    const bool ok = !seq.empty() && self.Take(std::strtoull(seq.c_str(), nullptr, 10));
    data.reset(); data << ok;
}
// Frontier -- "<frontier> <taken above it> <due now>".
DEFINE_WORK_FUNC(Mailbox, Frontier) { (void)ctx; const std::string f = self.Frontier(); data.reset(); data.write(f.c_str()); }
// Await <seconds> -- how many are due as soon as any are, or 0 when the seconds are up.
DEFINE_WORK_FUNC(Mailbox, Await)
{
    std::string secs;
    data >> secs;
    const size_t n = self.Await(static_cast<uint32_t>(std::strtoul(secs.c_str(), nullptr, 10)), ctx);
    data.reset(); data.writeString(std::to_string(n).c_str());
}
DEFINE_WORK_FUNC(Mailbox, Delete) { (void)ctx; (void)data; self.Delete(); }

// Credit <name|proof> -- what a linked line is authored as: the name its link said, or what it proved.
DEFINE_WORK_FUNC(Ledger, Credit) { (void)ctx; std::string b; data >> b; const bool ok = self.Credit(b); data.reset(); data << ok; }
// Feed <rid> -- appends to this ledger go to that record instead.
DEFINE_WORK_FUNC(Ledger, Feed)
{
    (void)ctx;
    ETCS::RID rid = 0;
    data >> rid;
    const bool ok = self.Feed(rid);
    data.reset(); data << ok;
}
DEFINE_WORK_FUNC(Ledger, Delete) { (void)ctx; (void)data; self.Delete(); }
// Follow(<seq>) -> x.Consume -- every line from <seq>, then each as it is
// appended, for as long as the consumer reads. One message per line, led by
// a restart whenever the follower is behind a checkpoint (Ledger::waitLine).
DEFINE_STREAM_FUNC_PRODUCE_STANDING(Ledger, Follow)
{
    (void)data;
    uint64_t seq = 0;
    { ETCS::Buffer cfg = stream.getConfig(); cfg >> seq; }
    // A follower that left is noticed while waiting (readerGone), not only
    // at the next line, which may never come.
    std::string line;
    const auto gone = [&stream]() { return stream.readerGone(); };
    while (self.waitLine(seq, line, ctx, gone))
        if (!stream.writeMessage(line)) break;
}
// x.Produce -> copy.Mirror() -- appends another ledger's lines as they were.
DEFINE_STREAM_FUNC_CONSUME(Ledger, Mirror)
{
    (void)data;
    std::string m;
    size_t n = 0, refused = 0;
    while (!ctx.isInterrupted() && stream.readMessage(m, Ledger::kLine + 64))
        if (self.appendExact(m)) ++n; else ++refused;
    ETCS_LOG("Ledger", "Mirror: " << n << " line(s)" << (refused ? ", " + std::to_string(refused) + " out of order" : std::string()));
}
// x.Produce -> book.Take() -- each message appended as a line, authored as
// Append authors it: by the link it came over, if it came over one.
DEFINE_STREAM_FUNC_CONSUME(Ledger, Take)
{
    (void)data;
    std::string m;
    size_t n = 0, refused = 0;
    while (!ctx.isInterrupted() && stream.readMessage(m, Ledger::kLine))
        if (self.Append("", m) != UINT64_MAX) ++n; else ++refused;
    if (refused) ETCS_LOG("Ledger", "Take: " << n << " line(s), " << refused << " refused");
}

// ===========================================================================
// ConnectionManager — the Gate_. All four actions forward to the concrete
// surface; the accept chain itself is internal (ConnectionManager.h).
// ===========================================================================

DEFINE_WORK_FUNC(ConnectionManager, Open)
{
    // The context this gate runs under -- see HttpServer::Start's own comment.
    // Set here too so a manager opened directly from a script (rather than by
    // a server's Start) still inherits that script's signal authority.
    self.SetOpenContext(ctx);
    bool ok = self.Open(data);
    data.reset();
    data << ok;
}

DEFINE_WORK_FUNC(ConnectionManager, Close)
{
    (void)ctx;
    bool ok = self.Close();
    data.reset();
    data << ok;
}

DEFINE_WORK_FUNC(ConnectionManager, IsOpen)
{
    (void)ctx;
    bool open = self.IsOpen();
    data.reset();
    data << open;
}

DEFINE_WORK_FUNC(ConnectionManager, RegisterConsumer)
{
    (void)ctx;
    ETCS::RID   rid = 0;
    std::string action;
    data >> rid;
    data >> action;
    ETCS_LOG("ConnectionManager", "RegisterConsumer for '" << action
         << "' on RID:" << rid);
         
    if (rid == 0 || action.empty())
    {
        ETCS_LOG("ConnectionManager::RegisterConsumer",
                 "expected '<rid> <Action> [<filter_rid> <FilterAction>]' -- got: "
                 << data.buf);
        return;
    }

    // Optional trailing pair. Both extractions are no-ops on an exhausted
    // buffer (numeric operator>> returns with val untouched, the std::string
    // one clears it), so the two-argument form parses as "unfiltered" without
    // needing a sentinel.
    ETCS::RID   filter_rid = 0;
    std::string filter_action;
    data >> filter_rid;
    data >> filter_action;
    if ((filter_rid == 0) != filter_action.empty())
    {
        ETCS_LOG("ConnectionManager::RegisterConsumer",
                 "half a filter given (rid=" << filter_rid << " action='"
                 << filter_action << "') -- registering UNFILTERED.");
        filter_rid = 0; filter_action.clear();
    }
    self.RegisterConsumer(rid, action, filter_rid, filter_action);
}

DEFINE_WORK_FUNC(ConnectionManager, UnregisterConsumer)
{
    (void)ctx;
    ETCS::RID rid = 0;
    data >> rid;
    self.UnregisterConsumer(rid);
}

DEFINE_WORK_FUNC(ConnectionManager, Delete)
{
    (void)data; (void)ctx;
    self.Delete();
}

// EnableTLS <cert_path> <key_path> — turns on server-side TLS termination
// for this gate (ConnectionManager::EnableTLS, ConnectionManager.h). A
// script calls this once, before Open, on any gate meant to speak TLS;
// every connection accepted afterward goes through the handshake phase
// (TLSConnectionIO.h's DriveTLSHandshake) before reaching a subscriber --
// HttpServer::Serve and everything else registered on this gate keeps
// seeing plaintext, unaware TLS ever happened.
DEFINE_WORK_FUNC(ConnectionManager, EnableTLS)
{
    (void)ctx;
    std::string cert_path;
    std::string key_path;
    data >> cert_path;
    data >> key_path;

    if (cert_path.empty() || key_path.empty())
    {
        ETCS_LOG("ConnectionManager::EnableTLS",
                 "expected '<cert_path> <key_path>' -- got: " << data.buf);
        data.reset();
        data << false;
        return;
    }

    bool ok = self.EnableTLS(cert_path, key_path);
    data.reset();
    data << ok;
}

// ReloadCerts [<cert_path> <key_path>] — gate-level certificate rotation,
// for a script-created bare ConnectionManager. HttpServer.ReloadCerts is
// the one to use for a server.
//
// With NO arguments it reloads the paths this gate already has, which is
// what a renewal wants: the files change, their location does not. Give
// paths only to point the gate somewhere genuinely different.
//
// Half a pair is refused rather than guessed at. Silently pairing a
// supplied cert with a remembered key would be a plausible reading and a
// terrible one -- a mismatched pair fails at handshake time, on real
// clients, rather than here.
DEFINE_WORK_FUNC(ConnectionManager, ReloadCerts)
{
    (void)ctx;
    std::string cert_path;
    std::string key_path;
    data >> cert_path;
    data >> key_path;

    bool ok;
    if (cert_path.empty() && key_path.empty())
    {
        ok = self.ReloadCerts();
    }
    else if (cert_path.empty() || key_path.empty())
    {
        ETCS_LOG("ConnectionManager::ReloadCerts",
                 "expected no arguments (reload the configured paths) or "
                 "'<cert_path> <key_path>' -- got: " << data.buf);
        ok = false;
    }
    else
    {
        ok = self.ReloadCerts(cert_path, key_path);
    }

    data.reset();
    data << ok;
}

// ===========================================================================
// HTTPParser — a Parser_ leaf and nothing else now. Every server action it
// used to carry (Listen, TestPage, TestPageOld, StartWebserver, StartREPL,
// ServeTree) is gone: accepting belongs to ConnectionManager, serving to
// HttpServer. What remains is what this type actually is -- an HTTP parse
// state machine.
// ===========================================================================

DEFINE_WORK_FUNC(HTTPParser, ParseRequest)
{
    self.SetMode(PicoHTTPParser::Mode::Request);
    LocalPipePair lpp(ctx);
    ETCS::Buffer frame;
    while (data.written > 0)
    {
        size_t chunk = std::min(data.written - data.read_offset, (size_t)ETCS::Buffer::bufsize);
        if (chunk == 0) break;
        std::memcpy(frame.buf, data.buf + data.read_offset, chunk);
        frame.written = chunk;
        lpp.producer.writeRaw(frame);
        data.read_offset += chunk;
    }
    lpp.producer.closeWrite();
    self.ParseConcrete(lpp.consumer, ctx);
}

DEFINE_WORK_FUNC(HTTPParser, ParseResponse)
{
    self.SetMode(PicoHTTPParser::Mode::Response);
    LocalPipePair lpp(ctx);
    ETCS::Buffer frame;
    while (data.written > 0)
    {
        size_t chunk = std::min(data.written - data.read_offset, (size_t)ETCS::Buffer::bufsize);
        if (chunk == 0) break;
        std::memcpy(frame.buf, data.buf + data.read_offset, chunk);
        frame.written = chunk;
        lpp.producer.writeRaw(frame);
        data.read_offset += chunk;
    }
    lpp.producer.closeWrite();
    self.ParseConcrete(lpp.consumer, ctx);
}

DEFINE_WORK_FUNC(HTTPParser, Delete)
{
    (void)data; (void)ctx;
    std::string conjugate_key = self.getSourceModule().toString() + ":"
                              + self.getSourceTag().toString();
    ETCS_LOG("HTTPParser::Delete", "firing self-DestroyEvent for RID:"
             << self.getRID() << " (" << conjugate_key << ")");
    // No stopping-flag dance and no scope wait anymore. Both existed because
    // this type used to host a server whose accept loop and per-connection I/O
    // had to be drained before it could safely die. It hosts nothing now, and
    // DestroyEvent's own drainEntityScopes already covers whatever parse work
    // might be in flight.
    ETCS::DestroyEvent{conjugate_key.c_str(), &self}();
}

DEFINE_STREAM_FUNC_CONSUME(HTTPParser, ConsumeRequest)
{
    (void)data;
    LocalPipePair lpp(ctx);
    self.SetMode(PicoHTTPParser::Mode::Request);

    ETCS::Buffer frame;
    while (stream.readRaw(frame))
    {
        if (ctx.isInterrupted() || ctx.isTerminated()) break;

        lpp.producer.writeRaw(frame);
        self.ParseConcrete(lpp.consumer, ctx);

        if (self.GetState() == PicoHTTPParser::State::Complete)
        {
            ETCS_LOG("HTTPParser::ConsumeRequest",
                     std::string(self.GetMethod(), self.GetMethodLen()) << " "
                     << std::string(self.GetPath(), self.GetPathLen()));
            break;
        }
        if (self.GetState() == PicoHTTPParser::State::Error)
        {
            ETCS_LOG("HTTPParser::ConsumeRequest", "Parse error");
            break;
        }
    }

    lpp.producer.closeWrite();
}

DEFINE_STREAM_FUNC_PRODUCE(HTTPParser, ProduceResponse)
{
    (void)self;
    const char* body     = data.buf;
    size_t      body_len = data.written;

    /*
 * HEADERS WITH snprintf, BODY WITH memcpy -- the same split the 200 path in
 * ServeAsset already makes, and for the same reason: %.*s stops at the first
 * NUL, and a .wasm module's FIRST BYTE is one ("\0asm"). A binary body went out
 * with a correct Content-Length and zero bytes after the blank line, so the
 * client blocked forever waiting for a body that was never sent. Fixed there
 * and left live here; a streamed response with a NUL anywhere in it hit the
 * identical stall.
 *
 * snprintf returns what it WANTED to write, not what it wrote, so the header
 * length is clamped before it is used as an offset.
 */
    char response[ETCS::Buffer::bufsize * 4];
    int hdr = snprintf(response, sizeof(response),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/html\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n"
        "\r\n",
        body_len);
    if (hdr < 0) return;
    size_t hdr_len = static_cast<size_t>(hdr);
    if (hdr_len >= sizeof(response)) hdr_len = sizeof(response) - 1;

    if (body_len > sizeof(response) - hdr_len)
    {
        ETCS_LOG("HTTPParser::ProduceResponse", "body of " << body_len
                 << " bytes does not fit one response buffer (" << sizeof(response)
                 << " total, " << hdr_len << " of headers) -- refused rather than "
                 "truncated. This is the case chunking exists for.");
        return;
    }
    if (body_len && body) ::std::memcpy(response + hdr_len, body, body_len);
    const int response_len = static_cast<int>(hdr_len + body_len);

    size_t offset = 0;
    while (offset < static_cast<size_t>(response_len))
    {
        if (ctx.isInterrupted() || ctx.isTerminated()) return;

        ETCS::Buffer frame;
        size_t chunk = std::min(
            static_cast<size_t>(response_len) - offset, (size_t)ETCS::Buffer::bufsize);
        std::memcpy(frame.buf, response + offset, chunk);
        frame.written = chunk;
        stream.writeRaw(frame);
        offset += chunk;
    }

    stream.closeWrite();
}

// ===========================================================================
// TLSContext — untouched by this restructure. Its handshake/send/receive path
// never went through the connection lifecycle, and folding TLS in properly
// means making it a Wrapper_ on the connection (the wrap-chain machinery),
// which is separate work.
// ===========================================================================

DEFINE_WORK_FUNC(TLSContext, SetupCerts)
{
    (void)ctx;
    if (!self.SetupSystemCerts()) { data.writeString("FAIL"); return; }
    data.writeString("OK");
}

DEFINE_WORK_FUNC(TLSContext, TestConnection)
{
    const char* hostname = data.buf;
    size_t hostname_len  = std::strlen(hostname) + 1;
    const char* port     = data.buf + hostname_len;

    self.SetHostname(hostname);

    mbedtls_net_context net_ctx;
    mbedtls_net_init(&net_ctx);

    int ret = mbedtls_net_connect(&net_ctx, hostname, port, MBEDTLS_NET_PROTO_TCP);
    if (ret != 0)
    {
        ETCS_LOG("TLSContext::TestConnection", "Connect failed");
        mbedtls_net_free(&net_ctx);
        data.writeString("FAIL: connect");
        return;
    }

    ETCS::SharedPage* page = ETCS::SharedPage::allocate(ETCS::MemoryArena::getInstance(), 0);
    ETCS::MirrorBuffer producer, consumer;
    ETCS::MirrorBuffer::makePair<ETCS::StrategySocket, ETCS::SharedPage>(
        producer, consumer, page,
        static_cast<uint64_t>(net_ctx.fd),
        static_cast<uint64_t>(net_ctx.fd));

    self.ParseConcrete(consumer, ctx);

    if (self.GetState() == MbedTLSContext::State::Complete ||
        self.GetState() == MbedTLSContext::State::Ready)
        data.writeString("OK: handshake complete");
    else
        data.writeString("FAIL: handshake");

    mbedtls_net_free(&net_ctx);
    ETCS::MirrorBuffer::teardownPair<ETCS::StrategySocket, ETCS::SharedPage>(
        producer, consumer, page);
}

DEFINE_WORK_FUNC(TLSContext, Handshake)
{
    const char* hostname = reinterpret_cast<const char*>(data.buf);
    self.SetHostname(hostname);

    size_t hostname_len      = std::strlen(hostname) + 1;
    const unsigned char* pem = reinterpret_cast<const unsigned char*>(data.buf + hostname_len);
    size_t pem_len           = data.written - hostname_len;

    if (!self.LoadCACert(pem, pem_len))
    {
        ETCS_LOG("TLSContext::Handshake", "Failed to load CA cert");
        return;
    }

    ETCS::MirrorBuffer net;
    net.bindContext(ctx);
    ETCS::MBuffer remainder;
    remainder.read_offset = 0;
    std::memcpy(remainder.buf, data.buf + hostname_len + pem_len,
                data.written - hostname_len - pem_len);
    remainder.written = data.written - hostname_len - pem_len;
    net.unpack(remainder);

    self.ParseConcrete(net, ctx);
}

DEFINE_WORK_FUNC(TLSContext, Close)
{
    (void)data; (void)ctx;
    self.ResetConcrete();
}

DEFINE_STREAM_FUNC_PRODUCE(TLSContext, SendData)
{
    if (self.GetState() != MbedTLSContext::State::Ready &&
        self.GetState() != MbedTLSContext::State::Decrypting)
    {
        ETCS_LOG("TLSContext::SendData", "TLS not ready");
        return;
    }

    ETCS::Buffer frame;
    size_t offset = 0;
    while (offset < data.written)
    {
        size_t chunk = std::min(data.written - offset, (size_t)ETCS::Buffer::bufsize);
        std::memcpy(frame.buf, data.buf + offset, chunk);
        frame.written = chunk;
        stream.writeRaw(frame);
        offset += chunk;

        if (ctx.isInterrupted() || ctx.isTerminated()) return;
    }
    stream.closeWrite();
}

DEFINE_STREAM_FUNC_CONSUME(TLSContext, ReceiveData)
{
    (void)data; (void)self;
    LocalPipePair lpp(ctx);
    HTTPParser http;
    http.SetMode(PicoHTTPParser::Mode::Response);

    ETCS::Buffer frame;
    while (stream.readRaw(frame))
    {
        if (ctx.isInterrupted() || ctx.isTerminated()) break;

        lpp.producer.writeRaw(frame);
        http.ParseConcrete(lpp.consumer, ctx);

        if (http.GetState() == PicoHTTPParser::State::Error)
        {
            ETCS_LOG("TLSContext::ReceiveData", "HTTP parse error");
            break;
        }
        if (http.GetState() == PicoHTTPParser::State::Complete)
        {
            ETCS_LOG("TLSContext::ReceiveData", "HTTP " << http.GetStatus() << " received");
            break;
        }
    }

    lpp.producer.closeWrite();
}

// ===========================================================================
// SocketConnectionState — pooled and recycled by its ConnectionManager, not
// created and destroyed per request. Still independently addressable for
// inspection from the shell, e.g.
//   list NetworkProvider::SocketConnectionState
//   NetworkProvider::SocketConnectionState.Close <rid>
// Delete is deliberately gone: the pool owns the lifetime.
// ===========================================================================

DEFINE_WORK_FUNC(SocketConnectionState, Close)
{
    (void)data; (void)ctx;
    self.CloseConnection();
}

// Asynchronous: this returns once the drain has STARTED. IsActive() stays
// true until the last outstanding submission retires, and only then does the
// pool see it as reusable.
DEFINE_WORK_FUNC(SocketConnectionState, Reset)
{
    (void)ctx;
    bool started = self.Reset();
    data.reset();
    data << started;
}

DEFINE_WORK_FUNC(SocketConnectionState, IsOpen)
{
    (void)ctx;
    bool open = self.IsConnectionOpen();
    data.reset();
    data << open;
}

DEFINE_WORK_FUNC(SocketConnectionState, SetPage)
{
    (void)ctx;
    ETCS::RID rid = 0;
    data >> rid;
    self.SetPageRID(rid);
}

DEFINE_WORK_FUNC(SocketConnectionState, GetPage)
{
    (void)ctx;
    ETCS::RID rid = self.GetPageRID();
    data.reset();
    data << rid;
}

// ===========================================================================
// StaticHtmlPage
// ===========================================================================

DEFINE_WORK_FUNC(StaticHtmlPage, SetHtmlFromFile) { (void)ctx; self.SetHtmlFromFile(data); }
DEFINE_WORK_FUNC(StaticHtmlPage, SetHtmlRaw)      { (void)ctx; self.SetHtmlRaw(ETCS::NBuffer(data)); }
DEFINE_WORK_FUNC(StaticHtmlPage, SetCssFromFile)  { (void)ctx; self.SetCssFromFile(data); }
DEFINE_WORK_FUNC(StaticHtmlPage, SetCssRaw)       { (void)ctx; self.SetCssRaw(ETCS::NBuffer(data)); }
DEFINE_WORK_FUNC(StaticHtmlPage, SetJsFromFile)   { (void)ctx; self.SetJsFromFile(data); }
DEFINE_WORK_FUNC(StaticHtmlPage, SetJsRaw)        { (void)ctx; self.SetJsRaw(ETCS::NBuffer(data)); }

DEFINE_WORK_FUNC(StaticHtmlPage, LogContent)
{
    (void)data; (void)ctx;
    ETCS_LOG("StaticHtmlPage::LogContent", "html: " << self.GetHtmlContent());
    ETCS_LOG("StaticHtmlPage::LogContent", "css:  " << self.GetCssContent());
    ETCS_LOG("StaticHtmlPage::LogContent", "js:   " << self.GetJsContent());
}

DEFINE_WORK_FUNC(StaticHtmlPage, Delete)
{
    (void)data; (void)ctx;
    self.Delete();
}

// ===========================================================================
// FileHtmlPage
// ===========================================================================

// Reports WHAT IT TOOK rather than that it ran. "Loaded 'x'" is true of a path
// that does not exist, and that sentence is the reason a served tree with
// nothing in it looked like a working one -- see FileHtmlPage::LoadFromDisk on
// why the failure was silent. A count can be compared against what the caller
// expected; a verb in the past tense cannot.
DEFINE_WORK_FUNC(FileHtmlPage, LoadFromDisk)
{
    (void)ctx;
    const size_t taken = self.LoadFromDisk(data.toString());
    ETCS_LOG("FileHtmlPage::LoadFromDisk", "Loaded " << taken << " entr"
             << (taken == 1 ? "y" : "ies") << " from '" << data.toString()
             << "' into RID:" << self.getRID());
}

DEFINE_WORK_FUNC(FileHtmlPage, SetDefaultExtension)
{
    // Optional path-extension fallback for this tree: when a request path
    // segment is not found as written, try it once with this suffix. Empty
    // string clears the fallback (exact-name only). Leading '.' is optional.
    (void)ctx;
    ETCS::Buffer ext;
    data >> ext;
    self.SetDefaultExtension(ext.toString());
    ETCS_LOG("FileHtmlPage::SetDefaultExtension", "RID:" << self.getRID()
             << " default_extension='" << self.GetDefaultExtension() << "'");
}

DEFINE_WORK_FUNC(FileHtmlPage, MountExternal)
{
    (void)ctx;
    std::string segment;
    ETCS::RID   target_rid = 0;
    data >> segment;
    data >> target_rid;
    self.MountChild(segment, target_rid);
    ETCS_LOG("FileHtmlPage::MountExternal", "Mounted RID:" << target_rid
             << " at '" << segment << "' under RID:" << self.getRID());
}

// SetMountPrefix <segment[/segment...]> -- where MountFile paths go from now
// on; no argument clears it. See FileHtmlPage::SetMountPrefix.
DEFINE_WORK_FUNC(FileHtmlPage, SetMountPrefix)
{
    (void)ctx;
    std::string prefix;
    data >> prefix;
    self.SetMountPrefix(prefix);
}

DEFINE_WORK_FUNC(FileHtmlPage, MountFile)
{
    (void)ctx;
    std::string url_path;
    std::string disk_path;
    data >> url_path;
    data >> disk_path;
    // No log here: MountFile logs the mount it made, or the exact reason it made
    // none. A second line saying it was asked for would only ever agree.
    self.MountFile(url_path, disk_path);
}

// Reports the count because 0 is the one answer a script can act on, and it is
// the same reason LoadFromDisk's own work function reports one: an unreadable
// path loads nothing and then 404s every request under the prefix, with the
// tree still insisting it mounted.
DEFINE_WORK_FUNC(FileHtmlPage, MountTree)
{
    (void)ctx;
    std::string url_segment;
    std::string disk_path;
    data >> url_segment;
    data >> disk_path;
    const size_t taken = self.MountTree(url_segment, disk_path);
    data.reset();
    data << taken;
}

DEFINE_WORK_FUNC(FileHtmlPage, EnsureFallback)
{
    (void)ctx;
    StaticHtmlPage* page = self.EnsureFallbackPage();
    data.reset();
    data << page->getRID();
}

DEFINE_WORK_FUNC(FileHtmlPage, ListPaths)
{
    (void)ctx; (void)data;
    ETCS_LOG("FileHtmlPage::ListPaths", "Paths under RID:" << self.getRID() << ":");
    for (const std::string& path : self.ListAllPaths())
        ETCS_LOG("FileHtmlPage::ListPaths", "  " << path);
}

DEFINE_WORK_FUNC(FileHtmlPage, Resolve)
{
    (void)ctx;
    std::string path = data.toString();
    HtmlPage_::ResolvedAsset asset = self.Resolve(path);
    data.reset();
    if (!asset.matched)
        data.writeString("NOT FOUND");
    else if (!asset.redirect.empty())
        data.writeString(("REDIRECT " + asset.redirect).c_str());
    else
        data.writeString(("MATCH " + asset.mime_type + " "
                          + std::to_string(asset.length) + " bytes").c_str());
}

DEFINE_WORK_FUNC(FileHtmlPage, Delete)
{
    (void)data; (void)ctx;
    self.Delete();
}

// ===========================================================================
// TarpitNode — a self-registering Filter_ + gate-level consumer, the same
// two-action shape ChessNode/ChessGame already use for route-level
// filtering (ChessProvider.h's own Filter/Request pair). Registered via
// HttpServer::AddHandler's optional filter arguments (forwarded straight to
// ConnectionManager::RegisterConsumer), never wired specially into
// HttpServer or ConnectionManager themselves -- see TarpitNode.h's own top
// comment for the full reasoning.
// ===========================================================================

DEFINE_WORK_FUNC(TarpitNode, Filter)
{
    (void)ctx;
    self.Accepts(data);
}

// Payload is (manager_rid, conn_rid) -- ConnectionManager::dispatchToSubscribers'
// own frame, unpacked here exactly as HttpServer::Serve unpacks the same
// shape one type over.
DEFINE_WORK_FUNC(TarpitNode, Request)
{
    ETCS::RID manager_rid = 0;
    ETCS::RID conn_rid    = 0;
    data >> manager_rid;
    data >> conn_rid;
    self.ClaimAndDelay(manager_rid, conn_rid, ctx);
}

DEFINE_WORK_FUNC(TarpitNode, AddTarpitPattern)
{
    (void)ctx;
    self.AddTarpitPattern(data.toString());
}

DEFINE_WORK_FUNC(TarpitNode, ClearTarpitPatterns)
{
    (void)data; (void)ctx;
    self.ClearTarpitPatterns();
}

DEFINE_WORK_FUNC(TarpitNode, LoadDefaultTarpitPatterns)
{
    (void)data; (void)ctx;
    self.LoadDefaultTarpitPatterns();
    ETCS_LOG("TarpitNode::LoadDefaultTarpitPatterns", "RID:" << self.getRID()
             << " -- " << self.TarpitPatternCount() << " pattern(s) loaded.");
}

DEFINE_WORK_FUNC(TarpitNode, SetTarpitDelayMs)
{
    (void)ctx;
    int ms = 0;
    data >> ms;
    self.SetTarpitDelayMs(ms);
    data.reset();
    data << self.GetTarpitDelayMs();
}

DEFINE_WORK_FUNC(TarpitNode, Delete)
{
    (void)data; (void)ctx;
    self.Delete();
}


// ===========================================================================
// The foreign boundary (Embassy.h, HttpsRelation.h, DnsRelation.h, FileRelation.h)
// ===========================================================================

// Advertise <name> <scheme> <rid> -- a Foreign leaf, by RID, under the
// protocol it speaks.
DEFINE_WORK_FUNC(Embassy, Advertise)
{
    (void)ctx;
    std::string name, kind, info;
    data >> name >> kind >> info;
    const bool ok = self.Advertise(name, kind, info);
    data.reset(); data << ok;
}
DEFINE_WORK_FUNC(Embassy, Withdraw)
{
    (void)ctx;
    std::string name;
    data >> name;
    const bool ok = self.Withdraw(name);
    data.reset(); data << ok;
}
// List [<scheme>] -- "name scheme rid" per line; nothing while closed.
DEFINE_WORK_FUNC(Embassy, List)
{
    (void)ctx;
    std::string kind;
    data >> kind;
    std::string all = self.Listing(kind);
    if (all.size() >= ETCS::Buffer::bufsize) all.resize(ETCS::Buffer::bufsize - 4), all += "...";
    data.reset();
    data.write(all.c_str());
}
// Request <relation> <question> -- the answer inline, cut to one Buffer. A
// caller wanting the whole answer finds the relation in List and calls
// Foreign_::Exchange itself.
DEFINE_WORK_FUNC(Embassy, Request)
{
    std::string name;
    data >> name;
    std::string question = data.restAsString();
    while (!question.empty() && question.front() == ' ') question.erase(0, 1);
    std::string answer;
    const bool ok = self.Request(name, question, answer, ctx);
    ETCS_LOG("Embassy::Request", name << ": " << (ok ? "answered " : "no answer ") << answer.size() << " byte(s).");
    if (answer.size() >= ETCS::Buffer::bufsize) answer.resize(ETCS::Buffer::bufsize - 4), answer += "...";
    data.reset();
    if (ok) data.write(answer.c_str());
}
DEFINE_WORK_FUNC(Embassy, Open)
{
    (void)ctx;
    const bool ok = self.Open(data);
    data.reset(); data << ok;
}
DEFINE_WORK_FUNC(Embassy, Close)
{
    (void)ctx;
    const bool ok = self.Close();
    data.reset(); data << ok;
}
DEFINE_WORK_FUNC(Embassy, IsOpen)
{
    (void)ctx;
    const bool open = self.IsOpen();
    data.reset(); data << open;
}
DEFINE_WORK_FUNC(Embassy, Delete) { (void)ctx; (void)data; self.Delete(); }

// One relation per stranger: configure, then Activate <stand-in rid>. From
// then on every configuration verb refuses (delete and remake to change it).
DEFINE_WORK_FUNC(HttpsRelation, Origin)
{
    (void)ctx;
    std::string v;
    data >> v;
    const bool ok = self.Origin(v);
    data.reset(); data << ok;
}
DEFINE_WORK_FUNC(HttpsRelation, Target)
{
    (void)ctx;
    const std::string v = data.toString();
    const bool ok = self.Target(v);
    data.reset(); data << ok;
}
DEFINE_WORK_FUNC(HttpsRelation, SetCaFile)
{
    (void)ctx;
    std::string v;
    data >> v;
    const bool ok = self.SetCaFile(v);
    data.reset(); data << ok;
}
// Secret <name> <path> -- {secret:<name>} in a question reads <path> at send.
DEFINE_WORK_FUNC(HttpsRelation, Secret)
{
    (void)ctx;
    std::string name, path;
    data >> name >> path;
    const bool ok = self.Secret(name, path);
    data.reset(); data << ok;
}
DEFINE_WORK_FUNC(HttpsRelation, Activate)
{
    (void)ctx;
    ETCS::RID rid = 0;
    data >> rid;
    const bool ok = self.Activate(rid);
    data.reset(); data << ok;
}
// Ask <METHOD> /path -- Exchange directly, the answer cut to one Buffer.
DEFINE_WORK_FUNC(HttpsRelation, Ask)
{
    const std::string question = data.toString();
    std::string answer;
    const bool ok = self.Exchange(question, answer, ctx);
    if (answer.size() >= ETCS::Buffer::bufsize) answer.resize(ETCS::Buffer::bufsize - 4), answer += "...";
    data.reset();
    if (ok) data.write(answer.c_str());
}
DEFINE_WORK_FUNC(HttpsRelation, Delete) { (void)ctx; (void)data; self.Delete(); }

DEFINE_WORK_FUNC(DnsRelation, Target)
{
    (void)ctx;
    const std::string v = data.toString();
    const bool ok = self.Target(v);
    data.reset(); data << ok;
}
DEFINE_WORK_FUNC(DnsRelation, Activate)
{
    (void)ctx;
    ETCS::RID rid = 0;
    data >> rid;
    const bool ok = self.Activate(rid);
    data.reset(); data << ok;
}
DEFINE_WORK_FUNC(DnsRelation, Ask)
{
    const std::string question = data.toString();
    std::string answer;
    const bool ok = self.Exchange(question, answer, ctx);
    ETCS_LOG("DnsRelation", question << " -> " << (ok ? (answer.empty() ? "(no records)" : answer) : "no answer"));
    data.reset();
    if (ok) data.write(answer.c_str());
}
DEFINE_WORK_FUNC(DnsRelation, Delete) { (void)ctx; (void)data; self.Delete(); }

// FileRelation: one directory on a medium that does not run ETCS
// (FileRelation.h). Root and Target before Activate; locked after.
DEFINE_WORK_FUNC(FileRelation, Root)
{
    (void)ctx;
    std::string dir;
    data >> dir;
    const bool ok = self.Root(dir);
    data.reset(); data << ok;
}
DEFINE_WORK_FUNC(FileRelation, Target)
{
    (void)ctx;
    std::string tags = data.restAsString();
    while (!tags.empty() && tags.front() == ' ') tags.erase(0, 1);
    const bool ok = self.Target(tags);
    data.reset(); data << ok;
}
DEFINE_WORK_FUNC(FileRelation, Activate)
{
    (void)ctx;
    ETCS::RID rid = 0;
    data >> rid;
    const bool ok = self.Activate(rid);
    data.reset(); data << ok;
}
// Ask LIST | GET <name> | DROP <name> -- one line, the answer cut to one
// Buffer. A PUT carries a body, so it comes from a stand-in, not a line.
DEFINE_WORK_FUNC(FileRelation, Ask)
{
    const std::string question = data.toString();
    std::string answer;
    const bool ok = self.Exchange(question, answer, ctx);
    if (answer.size() >= ETCS::Buffer::bufsize) answer.resize(ETCS::Buffer::bufsize - 4), answer += "...";
    data.reset();
    if (ok) data.write(answer.c_str());
}
DEFINE_WORK_FUNC(FileRelation, Delete) { (void)ctx; (void)data; self.Delete(); }

#endif
