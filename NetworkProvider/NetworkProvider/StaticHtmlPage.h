#ifndef STATICHTMLPAGE_H__
#define STATICHTMLPAGE_H__
#include "../../../ontology.h"
#include "HtmlPage.h"
#include <string>

class StaticHtmlPage :
    public HtmlPage, public EphemeralBase<StaticHtmlPage>,
    public LifecycleBase<StaticHtmlPage>
{
public:
    WIRE_TYPE_IDENTITY(StaticHtmlPage);

    // The three fixed sub-paths this page answers to. Previously lived on
    // FileHtmlPage (kMountCssArg/kMountJsArg) because only its mount branch
    // consulted them -- but they were always describing what a STATIC PAGE
    // serves, not what a tree node does with one. Moved here, where the
    // knowledge belongs, which is what lets FileHtmlPage's mount branch
    // collapse to a single forwarding call.
    static constexpr const char* kIndexPath = "/";
    static constexpr const char* kHtmlPath  = "/index.html";
    static constexpr const char* kCssPath   = "/style.css";
    static constexpr const char* kJsPath    = "/app.js";

    StaticHtmlPage() = default;
    virtual ~StaticHtmlPage() = default;

    bool ResetConcrete()
    {
        html_content_.reset();
        css_content_.reset();
        js_content_.reset();
        removeTag("active");
        return true;
    }

    bool IsActiveConcrete() const { return hasTag("active"); }
    bool IsFileBacked() const override { return false; }

    // The three assets, addressed by fixed path, each answered with a copy:
    // the NBuffers are rewritten in place, and a response may still be going
    // out when that happens. Read anew on every request, so a Set*Raw between
    // two is picked up with no re-registration anywhere.
    //
    // A leading-slash-less path is accepted too, so this works identically
    // whether it is reached directly (a server routing "/style.css") or via a
    // tree mount (FileHtmlPage handing down a bare segment).
    HtmlPage::ResolvedAsset Resolve(const std::string& request_path) const override
    {
        std::string p = request_path;
        if (!p.empty() && p.front() != '/') p.insert(p.begin(), '/');

        const ETCS::NBuffer* payload = nullptr;
        const char*          mime    = nullptr;

        if (p.empty() || p == kIndexPath || p == kHtmlPath)
        { payload = &html_content_; mime = "text/html"; }
        else if (p == kCssPath)
        { payload = &css_content_;  mime = "text/css"; }
        else if (p == kJsPath)
        { payload = &js_content_;   mime = "application/javascript"; }

        // written == 0 is a genuine miss, not an empty 200: an unset asset is
        // one this page does not serve, and reporting it as matched would turn
        // every unconfigured page into a silent blank response.
        if (!payload || payload->written == 0) return HtmlPage::ResolvedAsset{};
        return HtmlPage::ResolvedAsset::FromBuffer(*payload, mime);
    }

    bool DeleteConcrete()
    {
        std::string conjugate_key = getSourceModule().toString() + ":" + getSourceTag().toString();
        ETCS_LOG("StaticHtmlPage", "Delete: firing self-DestroyEvent for RID:"
                 << getRID() << " (" << conjugate_key << ")");
        return ETCS::DestroyEvent{conjugate_key.c_str(), this}();
    }

protected:
    void Moved() override { if (!hasTag("active")) addTag("active"); }
};

#endif // STATICHTMLPAGE_H__
