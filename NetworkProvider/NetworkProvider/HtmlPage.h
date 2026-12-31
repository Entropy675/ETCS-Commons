#ifndef NETWORKPROVIDER_HTMLPAGE_H__
#define NETWORKPROVIDER_HTMLPAGE_H__

#include "../../../ontology.h"
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

// HtmlPage -- what this module's server asks of a page, and this module's own.
//
// NOT AN ONTOLOGY FAMILY. Resolving a request path to bytes is one provider's
// transformation, so it lives with the provider that performs it. A page's
// place in the ontology is what its leaf claims (Ephemeral, Lifecycle); this
// is a plain C++ base the two page types here share, and HttpServer reaches a
// page child by its type tag (HttpServer::asPage), the way this module
// already reaches a SocketConnectionState.
class HtmlPage
{
public:
    virtual ~HtmlPage() = default;

    const ETCS::NBuffer& GetHtmlContent() const { return html_content_; }
    const ETCS::NBuffer& GetCssContent() const  { return css_content_; }
    const ETCS::NBuffer& GetJsContent() const   { return js_content_; }

    void SetHtmlFromFile(const ETCS::Buffer& filepath) { LoadFileIntoBuffer(filepath, html_content_, "HTML"); }
    void SetCssFromFile(const ETCS::Buffer& filepath)  { LoadFileIntoBuffer(filepath, css_content_, "CSS"); }
    void SetJsFromFile(const ETCS::Buffer& filepath)   { LoadFileIntoBuffer(filepath, js_content_, "JS"); }

    void SetHtmlRaw(const ETCS::NBuffer& overwrite) { put(html_content_, overwrite); }
    void SetCssRaw(const ETCS::NBuffer& overwrite)  { put(css_content_, overwrite); }
    void SetJsRaw(const ETCS::NBuffer& overwrite)   { put(js_content_, overwrite); }

    // ResolvedAsset -- {bytes, mime}: the one answer shape every page gives.
    // The server builds its whole HTTP response from this without knowing
    // whether the source was a disk tree or a synthesized buffer.
    //
    // THE BYTES ARE SHARED AND NEVER CHANGE. Whoever holds the answer may keep
    // reading them for as long as it holds it, whatever becomes of the page: a
    // page that has new content makes new bytes. A page that rewrites its
    // content in place answers with a copy (FromBuffer).
    //
    // REDIRECT is the third answer, beside "here are the bytes" and "not mine":
    // the page is at another path, and the client is sent there (301). A page's
    // own relative urls resolve against the address it was asked for, so a
    // directory's index has to be read at the spelling that ends in a slash.
    struct ResolvedAsset
    {
        bool                               matched = false;
        std::string                        redirect;
        std::shared_ptr<const std::string> bytes;
        std::string                        mime_type = "application/octet-stream";

        static ResolvedAsset Of(std::shared_ptr<const std::string> b, std::string mime)
        {
            ResolvedAsset a;
            a.matched   = b != nullptr;
            a.bytes     = std::move(b);
            a.mime_type = std::move(mime);
            return a;
        }
        static ResolvedAsset MovedTo(std::string path)
        {
            ResolvedAsset a;
            a.redirect = std::move(path);
            return a;
        }
        template<size_t N>
        static ResolvedAsset FromBuffer(const ETCS::TBuffer<N>& b, std::string mime)
        { return Of(std::make_shared<const std::string>(b.buf, b.written), std::move(mime)); }

        const char* data()   const { return bytes ? bytes->data() : nullptr; }
        size_t      length() const { return bytes ? bytes->size() : 0; }

        // The bytes' own name, as an HTTP ETag. Hashed when asked and never
        // kept: a remount may put new bytes where these were, and a kept name
        // would vouch for the old ones.
        std::string EntityTag() const
        {
            char tag[24];
            snprintf(tag, sizeof tag, "\"%016llx\"",
                     static_cast<unsigned long long>(XXH3_64bits(data(), length())));
            return tag;
        }
    };

    // The routing surface. With resolution asked through this one base, a
    // single server implementation serves every page type.
    // Const because two connections resolve concurrently against the same
    // page instance with no lock anywhere on this path.
    virtual ResolvedAsset Resolve(const std::string& request_path) const = 0;
    virtual bool IsFileBacked() const = 0;

protected:
    // The page has moved since its first state. The leaf puts its "active" flag
    // up, which its IsActive reads and its Reset takes down: only the leaf is an
    // entity.
    virtual void Moved() = 0;

    void put(ETCS::NBuffer& into, const ETCS::NBuffer& from)
    {
        into = from;
        if (into.written) Moved();
    }

    ETCS::NBuffer html_content_;
    ETCS::NBuffer css_content_;
    ETCS::NBuffer js_content_;

    // Centralized secure loader
    void LoadFileIntoBuffer(const ETCS::Buffer& filepath, ETCS::NBuffer& target_buffer, const char* asset_type)
    {
        target_buffer.reset();
        if (!filepath) return;

        std::error_code ec;
        std::filesystem::path allowedRoot = std::filesystem::canonical(std::filesystem::current_path(), ec);
        if (ec) {
            ETCS_LOG("HtmlPage", "Failed to determine canonical root directory.");
            return;
        }

        std::filesystem::path requestedPath(filepath.c_str());
        std::filesystem::path absoluteTarget = std::filesystem::absolute(allowedRoot / requestedPath);
        std::filesystem::path canonicalTarget = std::filesystem::canonical(absoluteTarget, ec);

        if (ec) {
            ETCS_LOG("HtmlPage", asset_type << " file not found or access denied: " << filepath.c_str());
            return;
        }

        auto [root_it, target_it] = std::mismatch(allowedRoot.begin(), allowedRoot.end(), canonicalTarget.begin());
        if (root_it != allowedRoot.end()) {
            ETCS_LOG("HtmlPage", "SECURITY VIOLATION: Path traversal blocked for: " << filepath.c_str());
            return;
        }

        std::ifstream file(canonicalTarget.string(), std::ios::binary | std::ios::ate);
        if (!file.is_open()) {
            ETCS_LOG("HtmlPage", "Failed to open " << asset_type << " file: " << canonicalTarget.string());
            return;
        }

        std::streamsize size = file.tellg();
        if (size < 0) {
            ETCS_LOG("HtmlPage", "Failed to determine file size: " << canonicalTarget.string());
            return;
        }

        if (static_cast<size_t>(size) > target_buffer.bufsize - 1) {
            ETCS_LOG("HtmlPage", "File exceeds NBuffer limit: " << canonicalTarget.string()
                     << " (" << size << " bytes > " << (target_buffer.bufsize - 1) << ")");
            return;
        }

        file.seekg(0, std::ios::beg);
        if (file.read(target_buffer.buf, size)) {
            target_buffer.written = static_cast<size_t>(size);
            target_buffer.buf[target_buffer.written] = '\0';
            if (size) Moved();
            ETCS_LOG("HtmlPage", "Successfully loaded " << size << " bytes of " << asset_type);
        } else {
            ETCS_LOG("HtmlPage", "Stream read failed for: " << canonicalTarget.string());
            target_buffer.reset();
        }
    }
};

#endif // NETWORKPROVIDER_HTMLPAGE_H__
