#include "settings_ui.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <iterator>

#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#endif

#include "i18n.h"
#include "template.h"
#include "jobs.h"
#include "update.h"
#include "util.h"
#include "version.h"

const char* EmbeddedChangelog();   // i18n.cpp (CHANGELOG.md, embedded at build time)

using aimp::SameIID;
using i18n::T;

namespace {

enum Ids {
    // General
    IDC_ENABLE = 200, IDC_TYPE, IDC_STATUSDISP, IDC_TIMESTAMPS, IDC_PAUSED, IDC_PAUSEDMIN, IDC_HIDESTREAMS, IDC_EXCLUDE,
    IDC_STATUS, IDC_APPNAME, IDC_BUTTONS, IDC_BTN1LABEL, IDC_BTN1URL, IDC_BTN2LABEL, IDC_BTN2URL, IDC_DISPSCROLL,
    // Display
    IDC_DETAILS = 300, IDC_STATE, IDC_LARGETEXT, IDC_SMALLTEXT, IDC_SMALLICON, IDC_BARLEN, IDC_REFRESH, IDC_TITLELINK,
    IDC_TITLELINKCUSTOM, IDC_TITLELINKURL, IDC_PREVIEW, IDC_ROTATE, IDC_ADVANCED, IDC_PLACEHOLDERS,
    // Templates (advanced placeholders, only shown when they are switched on)
    IDC_TPLDETAILS = 350, IDC_TPLSTATE, IDC_TPLLARGETEXT, IDC_TPLSMALLTEXT, IDC_TPLPREVIEW, IDC_PRESET, IDC_PRESETNAME,
    IDC_PRESETSAVE, IDC_PRESETDELETE, IDC_TPLSET, IDC_TPLSETHINT, IDC_TPLHINT, IDC_TPLSCROLL, IDC_AUTOPRESETS,
    IDC_AUTOHINT, IDC_RULESTATUS,
    // automatic preset rules: one id per rule and column
    IDC_RULEFIELD = 3000, IDC_RULEOP = 3010, IDC_RULETEXT = 3020, IDC_RULEPRESET = 3030,
    // placeholder buttons: one paint box per group (Templates tab, Display tab)
    IDC_TPLCHIPS = 3100, IDC_DISPCHIPS = 3200,
    // Cover art
    IDC_COVER = 400, IDC_EMBEDDED, IDC_FOLDER, IDC_FOLDERNAMES, IDC_UPLOADHOST, IDC_IMGURID, IDC_PREFERLOCAL,
    IDC_CLEARCACHE, IDC_CACHEINFO, IDC_COVERIMG, IDC_COVERINFO, IDC_COVERLINK, IDC_PREFETCH,
    // Online sources
    IDC_SPOTIFY = 600, IDC_SPOTIFYID, IDC_SPOTIFYSECRET, IDC_DEEZER, IDC_ITUNES, IDC_BANDCAMP, IDC_DISCOGS,
    IDC_DISCOGSTOKEN, IDC_MUSICBRAINZ,
    // Advanced
    IDC_CONN = 700, IDC_TRANSPORT, IDC_TEST, IDC_RECONNECT, IDC_ACTIONINFO, IDC_LOG, IDC_EXCLUDEPL, IDC_LANG,
    IDC_CUSTOMAPP, IDC_CLIENTIDLABEL, IDC_CLIENTID, IDC_OPENPORTAL, IDC_EXPORT, IDC_IMPORT, IDC_OPENFOLDER, IDC_IOINFO,
    // About
    IDC_AVATAR = 800, IDC_ABOUTTITLE, IDC_ABOUTVERSION, IDC_UPDCHECK, IDC_UPDFREQ, IDC_UPDAUTO, IDC_CHECKNOW,
    IDC_UPDSTATUS, IDC_INSTALL, IDC_NOTES, IDC_PKGFOLDER, IDC_CHANGELOG, IDC_DONATE,
};

enum Kind { kLabel, kCheck, kEdit, kCombo, kButton, kMemo, kImage, kPaint };

const int kRowH = 22;   // height of edits / combos
const int kTabDisplay = 1;
const int kTabTemplates = 2;
// Display tab edit -> the multi-line field of the same text on the Templates tab (fields in TemplateText order)
const int kTemplateFields[][2] = {{IDC_DETAILS, IDC_TPLDETAILS}, {IDC_STATE, IDC_TPLSTATE},
                                  {IDC_LARGETEXT, IDC_TPLLARGETEXT}, {IDC_SMALLTEXT, IDC_TPLSMALLTEXT}};
const char* const kSetHints[3] = {nullptr, "Tpl.HintPaused", "Tpl.HintStream"};

// The placeholders under the text fields, in groups; a click inserts one at the text cursor (InsertPlaceholder)
struct PlaceholderGroup {
    const char* key;
    const wchar_t* items[12];   // up to the first nullptr
};
const PlaceholderGroup kTemplateGroups[] = {
    {"Tpl.GroupTrack", {L"%title%", L"%artist%", L"%album%", L"%albumartist%", L"%year%", L"%genre%", L"%track%",
                        L"%tracktotal%", L"%disc%", L"%disctotal%"}},
    {"Tpl.GroupPlayback", {L"%status%", L"%pos%", L"%dur%", L"%percent%", L"%bar%", L"%playlist%", L"%next%",
                           L"%playcount%"}},
    {"Tpl.GroupAudio", {L"%codec%", L"%bitrate%", L"%samplerate%", L"%bitdepth%", L"%channels%", L"%filename%",
                        L"%ext%", L"%filesize%", L"%filesizebytes%"}},
    {"Tpl.GroupTags", {L"%composer%", L"%lyricist%", L"%conductor%", L"%copyright%", L"%comment%", L"%mood%",
                       L"%isrc%", L"%key%", L"%bpm%", L"%rating%"}},
    {"Tpl.GroupFuncs", {L"%IF(A,B,C)", L"%IFEqual(A,B,C,D)", L"%IFGreater(A,B,C,D)", L"%IFGreaterOrEqual(A,B,C,D)",
                        L"||"}},
};
const PlaceholderGroup kDisplayGroups[] = {   // without advanced templates: only these
    {"Tpl.GroupTrack", {L"%title%", L"%artist%", L"%album%", L"%albumartist%", L"%year%", L"%genre%", L"%track%"}},
    {"Tpl.GroupPlayback", {L"%status%", L"%pos%", L"%dur%", L"%percent%", L"%bar%", L"%playlist%", L"%next%",
                           L"||"}},
    {"Tpl.GroupFile", {L"%filename%", L"%ext%"}},
};
// the fields a placeholder can go into (the first one when none was clicked yet); links get no spaces
const int kDisplayTargets[] = {IDC_DETAILS, IDC_STATE, IDC_LARGETEXT, IDC_SMALLTEXT, IDC_TITLELINKURL,
                               IDC_BTN1LABEL, IDC_BTN1URL, IDC_BTN2LABEL, IDC_BTN2URL};
const int kTemplateTargets[] = {IDC_TPLDETAILS, IDC_TPLSTATE, IDC_TPLLARGETEXT, IDC_TPLSMALLTEXT};
bool IsLinkField(int id) { return id == IDC_TITLELINKURL || id == IDC_BTN1URL || id == IDC_BTN2URL; }
// "||" (switch between texts every RotateSeconds) only works in the four texts, not in links and button labels
const wchar_t* const kRotate = L"||";
bool RotatesText(int id) {
    return id != IDC_TITLELINKURL && id != IDC_BTN1LABEL && id != IDC_BTN1URL && id != IDC_BTN2LABEL && id != IDC_BTN2URL;
}
const float kChipH = 20, kChipGap = 5, kChipPad = 14, kTabGap = 2;
// the groups of a placeholder bar (SettingsPage::ChipBox)
template <class Box, size_t N> Box ChipGroups(const PlaceholderGroup (&groups)[N]) {
    Box b;
    for (const PlaceholderGroup& g : groups) {
        b.groups.push_back({g.key, {}});
        for (const wchar_t* item : g.items)
            if (item) b.groups.back().items.push_back(item);
    }
    return b;
}

#ifdef _WIN32
const wchar_t* const kNewLine = L"\r\n";
#else
const wchar_t* const kNewLine = L"\n";
#endif

std::wstring RepoUrl() { return L"https://github.com/" + util::FromUtf8(AIMP_DISCORD_RPC_REPO); }

// About tab: a click on the head of the author's picture says "pat", one on the nose "boop!" (areas as parts of the
// picture, the nose with some room around it, mostly above; they do not overlap, anywhere else nothing happens).
// The word rises from (ax, ay) by 'rise' and fades.
struct AvatarSpot { float x0, y0, x1, y1; const wchar_t* text; float ax, ay, rise; };
const AvatarSpot kAvatarSpots[] = {{0.22f, 0.075f, 0.74f, 0.36f, L"pat", 0.48f, 0.30f, 10},
                                   {0.30f, 0.44f, 0.66f, 0.75f, L"boop!", 0.485f, 0.64f, 16}};
const uint64_t kFxMs = 1100;   // length of the animation

#ifdef _WIN32
SettingsPage* g_fxPage = nullptr;   // the page whose animation runs (its timer is a thread timer: no window of ours)
void CALLBACK FxTimer(HWND, UINT, UINT_PTR, DWORD) {
    if (g_fxPage) g_fxPage->TickFx();
}
#endif

// Forwards the events of one control: changes (check box, edit, combo box, button click) and drawing (paint box).
class Events final : public IAIMPUIChangeEvents, public IAIMPUIDrawEvents, public IAIMPUIMouseWheelEvents,
                     public IAIMPUIMouseEvents {
public:
    Events(SettingsPage* page, int id, bool mouse) : page_(page), id_(id), mouse_(mouse) {}

    HRESULT __unknwncall QueryInterface(REFIID riid, LPVOID* ppv) override {
        if (!ppv) return E_POINTER;
        if (SameIID(riid, IID_IUnknown) || SameIID(riid, IID_IAIMPUIChangeEvents)) {
            *ppv = static_cast<IAIMPUIChangeEvents*>(this);
        } else if (SameIID(riid, IID_IAIMPUIDrawEvents)) {
            *ppv = static_cast<IAIMPUIDrawEvents*>(this);
        } else if (SameIID(riid, IID_IAIMPUIMouseWheelEvents)) {   // scroll boxes in AIMP 4 (see BeginScroll)
            *ppv = static_cast<IAIMPUIMouseWheelEvents*>(this);
        } else if (mouse_ && SameIID(riid, IID_IAIMPUIMouseEvents)) {   // placeholder buttons, author picture
            *ppv = static_cast<IAIMPUIMouseEvents*>(this);
        } else {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    DWORD __unknwncall AddRef() override { return (DWORD)++ref_; }
    DWORD __unknwncall Release() override {
        DWORD r = (DWORD)--ref_;
        if (r == 0) delete this;
        return r;
    }
    void WINAPI OnChanged(IUnknown*) override {
        if (page_) page_->OnControlChanged(id_);
    }
#ifdef _WIN32
    void WINAPI OnDraw(IUnknown*, HCANVAS canvas, const RECT& r) override {   // by reference: see apiGUI.h
#else
    void WINAPI OnDraw(IUnknown*, HCANVAS canvas, const RECT r) override {
#endif
        if (page_) page_->OnDraw(id_, canvas, r);
    }
    BOOL WINAPI OnMouseWheel(IUnknown*, INT32 delta, INT32, INT32, WORD) override {
        return page_ && page_->OnWheel(id_, delta) ? 1 : 0;
    }
    void WINAPI OnMouseDoubleClick(IUnknown*, TAIMPUIMouseButton b, INT32 x, INT32 y, WORD) override {
        if (page_ && b == umbLeft) page_->OnMouse(id_, 1, x, y);   // a quick second click inserts once more
    }
    void WINAPI OnMouseDown(IUnknown*, TAIMPUIMouseButton b, INT32 x, INT32 y, WORD) override {
        if (page_ && b == umbLeft) page_->OnMouse(id_, 1, x, y);
    }
    void WINAPI OnMouseLeave(IUnknown*) override {
        if (page_) page_->OnMouse(id_, 3, -1, -1);
    }
    void WINAPI OnMouseMove(IUnknown*, INT32 x, INT32 y, WORD) override {
        if (page_) page_->OnMouse(id_, 0, x, y);
    }
    void WINAPI OnMouseUp(IUnknown*, TAIMPUIMouseButton b, INT32 x, INT32 y, WORD) override {
        if (page_ && b == umbLeft) page_->OnMouse(id_, 2, x, y);
    }
    void Detach() { page_ = nullptr; }

private:
    SettingsPage* page_;
    int id_;
    bool mouse_;
    std::atomic<long> ref_{1};
};

// The form needs an events object; nothing to do in it.
class FormEvents final : public IAIMPUIFormEvents {
public:
    HRESULT __unknwncall QueryInterface(REFIID riid, LPVOID* ppv) override {
        if (!ppv) return E_POINTER;
        if (SameIID(riid, IID_IUnknown) || SameIID(riid, IID_IAIMPUIFormEvents)) {
            *ppv = static_cast<IAIMPUIFormEvents*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    DWORD __unknwncall AddRef() override { return (DWORD)++ref_; }
    DWORD __unknwncall Release() override {
        DWORD r = (DWORD)--ref_;
        if (r == 0) delete this;
        return r;
    }
    void WINAPI OnActivated(IAIMPUIForm*) override {}
    void WINAPI OnDeactivated(IAIMPUIForm*) override {}
    void WINAPI OnCreated(IAIMPUIForm*) override {}
    void WINAPI OnDestroyed(IAIMPUIForm*) override {}
    void WINAPI OnCloseQuery(IAIMPUIForm*, BOOL* canClose) override { if (canClose) *canClose = 1; }
    void WINAPI OnLocalize(IAIMPUIForm*) override {}
    void WINAPI OnShortCut(IAIMPUIForm*, WORD, WORD, BOOL*) override {}

private:
    std::atomic<long> ref_{1};
};

const int kPages = 7;
const char* const kTabKeys[kPages] = {"Tab.General", "Tab.Display", "Tab.Templates", "Tab.Cover", "Tab.Sources",
                                      "Tab.Advanced", "Tab.About"};

bool OnlyChars(const std::string& s, const char* allowed) {
    return !s.empty() && s.find_first_not_of(allowed) == std::string::npos;
}

std::wstring Platform() {
#if defined(_WIN64)
    std::wstring p = L"Windows x64";
#elif defined(_WIN32)
    std::wstring p = L"Windows x86";
#else
    std::wstring p = L"Linux x86_64";
#endif
    return util::UnderWine() ? p + L" (Wine)" : p;
}

std::wstring StatusText(const PresenceStatus& st) {
    switch (st.kind) {
        case PresenceStatus::Disabled: return T("St.Disabled");
        case PresenceStatus::Connected: {
            std::wstring name = util::FromUtf8(st.user.globalName.empty() ? st.user.name : st.user.globalName);
            std::wstring s = name.empty() ? T("St.Connected") : util::Subst(T("St.ConnectedAs"), name);
            return st.testing ? s + L" - " + T("St.Testing") : s;
        }
        case PresenceStatus::NotConnected: {
            std::wstring detail = st.errorDetail.empty() ? std::wstring() : L" (" + util::FromUtf8(st.errorDetail) + L")";
            switch (st.error) {
                case IpcError::Rejected:  return util::Subst(T("St.Rejected"), detail);
                case IpcError::Closed:    return util::Subst(T("St.Closed"), detail);
                case IpcError::Handshake:
                case IpcError::NoAnswer:  return T("St.NoAnswer");
                default:                  return T("St.NotRunning");
            }
        }
        default: return T("St.Waiting");
    }
}

// "embedded|catbox.moe" -> "cover in the file's tags, uploaded to catbox.moe"; "Deezer" -> "found on Deezer"
std::wstring SourceText(const std::string& source) {
    if (source.empty()) return T("Cov.SrcCache");
    size_t bar = source.find('|');
    if (bar == std::string::npos) return util::Subst(T("Cov.SrcOnline"), util::FromUtf8(source));
    std::wstring local = T(source.compare(0, bar, "folder") == 0 ? "Cov.SrcFolder" : "Cov.SrcEmbedded");
    return util::Subst(T("Cov.SrcUploaded"), local, util::FromUtf8(source.substr(bar + 1)));
}

std::wstring HiddenText(Hidden h) {
    switch (h) {
        case Hidden::Disabled:       return T("Prev.HiddenDisabled");
        case Hidden::Stream:         return T("Prev.HiddenStream");
        case Hidden::PathFilter:     return T("Prev.HiddenPath");
        case Hidden::PlaylistFilter: return T("Prev.HiddenPlaylist");
        case Hidden::Paused:         return T("Prev.HiddenPaused");
        case Hidden::PausedTimeout:  return T("Prev.HiddenTimeout");
        default:                     return T("Prev.HiddenStopped");
    }
}

// "  - text ..." -> lines of at most 'width' characters, continuation lines indented like the text
std::wstring Wrap(const std::wstring& text, size_t width) {
    size_t indent = text.find_first_not_of(L" \u2022-");
    if (indent == std::wstring::npos) indent = 0;
    std::wstring out, line;
    auto emit = [&] {
        out += (out.empty() ? text.substr(0, indent) : std::wstring(indent, L' ')) + line + kNewLine;
        line.clear();
    };
    for (const std::wstring& word : util::Split(text.substr(indent), L' ')) {
        if (!line.empty() && indent + line.size() + 1 + word.size() > width) emit();
        line += (line.empty() ? L"" : L" ") + word;
    }
    emit();
    return out;
}

// Markdown links "[text](url)" -> "text"
std::wstring StripLinks(std::wstring s) {
    for (size_t a = s.find(L'['); a != std::wstring::npos; a = s.find(L'[', a + 1)) {
        const size_t b = s.find(L"](", a);
        const size_t c = b == std::wstring::npos ? b : s.find(L')', b);
        if (c == std::wstring::npos) break;
        s = s.substr(0, a) + s.substr(a + 1, b - a - 1) + s.substr(c + 1);
    }
    return s;
}

// CHANGELOG.md -> plain text for the memo on the About tab (the newest version - the installed one - first)
std::wstring ChangelogText() {
    std::wstring out, item;
    const std::wstring lang = i18n::Active();
    if (lang == L"ru" || lang == L"uk") out = Wrap(T("About.AiNote"), 76) + kNewLine;   // AI translation
    bool first = true;
    auto flush = [&] {
        if (!item.empty()) out += Wrap(item, 76);
        item.clear();
    };
    for (std::wstring line : util::Split(util::FromUtf8(EmbeddedChangelog()), L'\n')) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        const bool nested = line.rfind(L"  ", 0) == 0;
        std::wstring t = StripLinks(util::ReplaceAll(util::ReplaceAll(util::Trim(line), L"*", L""), L"`", L""));   // Markdown
        if (t.rfind(L"## ", 0) == 0) {
            flush();
            std::wstring v = t.substr(3);
            if (!first) out += kNewLine;
            out += util::Subst(T("About.ChangelogVersion"), v);
            if (util::FindVersion(v) == AIMP_DISCORD_RPC_VERSION_W) out += L"  " + T("About.Installed");
            out += kNewLine;
            first = false;
        } else if (t.rfind(L"### ", 0) == 0) {
            flush();
            out += t.substr(4) + L":" + kNewLine;
        } else if (t.rfind(L"- ", 0) == 0) {
            flush();
            item = (nested ? L"      - " : L"  • ") + t.substr(2);
        } else if (!t.empty() && !item.empty()) {
            item += L" " + t;   // continuation line of a list item
        } else {
            flush();
        }
    }
    flush();
    return out;
}

}  // namespace

// ================================================================================ creation

SettingsPage* SettingsPage::Create(IAIMPCore* core, HWND parent, std::function<void()> onModified) {
    if (!core) return nullptr;
    SettingsPage* p = new SettingsPage();
    p->core_ = core;
    p->onModified_ = std::move(onModified);
    if (!p->Build(parent)) {
        p->Destroy();
        return nullptr;
    }
    p->Load();
    // picture for the About tab (from the disk cache, else downloaded in the background)
    jobs::FetchImage("author", L"https://avatars.githubusercontent.com/u/" + util::FromUtf8(AIMP_DISCORD_RPC_GITHUB_ID) +
                                   L"?s=128&v=4",
                     L"author.png", 7);
    return p;
}

bool SettingsPage::Build(HWND parent) {
    if (FAILED(core_->QueryInterface(IID_IAIMPServiceUI, reinterpret_cast<void**>(&ui_))) || !ui_) {
        util::Log(L"AIMP UI service not available - no settings page");
        return false;
    }
    formEvents_ = new FormEvents();
    IAIMPString* name = aimp::MakeString(core_, L"DiscordRPCSettings");
    HRESULT hr = ui_->CreateForm(parent, AIMPUI_SERVICE_CREATEFORM_FLAGS_CHILD, name, formEvents_, &form_);
    if (name) name->Release();
    if (FAILED(hr) || !form_) {
        util::Log(L"Could not create the settings form (0x%08x)", (unsigned)hr);
        form_ = nullptr;
        return false;
    }
    form_->SetValueAsInt32(AIMPUI_FORM_PROPID_BORDERSTYLE, AIMPUI_FLAGS_BORDERSTYLE_NONE);
#ifdef _WIN32
    if (parent) {   // fill AIMP's frame area; AIMP resizes it afterwards together with the dialog
        RECT rc;
        GetClientRect(parent, &rc);
        TAIMPUIControlPlacement pl = {};
        pl.Alignment = ualNone;
        pl.Bounds = rc;
        form_->SetPlacement(pl);
    }
#endif

    // tabs fill the whole form
    name = aimp::MakeString(core_, L"Tabs");
    hr = ui_->CreateControl(form_, form_, name, nullptr, IID_IAIMPUIPageControl, reinterpret_cast<void**>(&tabs_));
    if (name) name->Release();
    if (FAILED(hr) || !tabs_) {
        tabs_ = nullptr;
        return false;
    }
    TAIMPUIControlPlacement pl = {};
    pl.Alignment = ualClient;
    tabs_->SetPlacement(pl);
    anonymous_.push_back(tabs_);

    IAIMPUITabSheet* sheets[kPages] = {};
    for (int i = 0; i < kPages; ++i) {
        name = aimp::MakeString(core_, L"Page" + std::to_wstring(i));
        hr = tabs_->Add(name, &sheets[i]);
        if (name) name->Release();
        if (FAILED(hr) || !sheets[i]) return false;
        anonymous_.push_back(sheets[i]);
        Text(sheets[i], AIMPUI_TABSHEET_PROPID_CAPTION, kTabKeys[i]);
    }
    BuildGeneral(sheets[0]);
    BuildDisplay(sheets[1]);
    BuildTemplates(sheets[2]);
    BuildCover(sheets[3]);
    BuildSources(sheets[4]);
    BuildAdvanced(sheets[5]);
    BuildAbout(sheets[6]);
    templatesSheet_ = sheets[kTabTemplates];
    tabs_->SetValueAsInt32(AIMPUI_PAGECONTROL_PROPID_ACTIVE, 0);

    hwnd_ = form_->GetHandle();
    return true;
}

void SettingsPage::Destroy() {
    StopFx(true);
    for (IUnknown* h : handlers_) {
        static_cast<Events*>(static_cast<IAIMPUIChangeEvents*>(h))->Detach();
        h->Release();
    }
    handlers_.clear();
    for (auto& kv : images_)
        if (kv.second) kv.second->Release();
    images_.clear();
    for (auto& kv : items_) kv.second->Release();
    items_.clear();
    for (IAIMPUIControl* c : anonymous_) c->Release();
    anonymous_.clear();
    texts_.clear();
    tabs_ = nullptr;
    if (form_) {
        form_->Destroy(0);
        // AIMP 4 frees the form object together with the form ("Invalid pointer operation" on a further Release)
        const int v = aimp::Version(core_);
        if (v == 0 || v >= 500) form_->Release();
        form_ = nullptr;
    }
    if (formEvents_) {
        formEvents_->Release();
        formEvents_ = nullptr;
    }
    if (ui_) {
        ui_->Release();
        ui_ = nullptr;
    }
    hwnd_ = 0;
    jobs::ForgetImages();
    delete this;
}

// ================================================================================ control factory

IAIMPUIControl* SettingsPage::Create(IAIMPUIWinControl* parent, int id, REFIID iid, bool events, bool mouse) {
    IUnknown* handler = nullptr;
    if (events) {
        handler = static_cast<IAIMPUIChangeEvents*>(new Events(this, id, mouse));
        handlers_.push_back(handler);
    }
    IAIMPString* name = aimp::MakeString(core_, L"c" + std::to_wstring(++nextName_));
    void* obj = nullptr;
    HRESULT hr = ui_->CreateControl(form_, parent, name, handler, iid, &obj);
    if (name) name->Release();
    if (FAILED(hr) || !obj) return nullptr;
    // every control interface derives from IAIMPUIControl as its first (only) base
    IAIMPUIControl* c = static_cast<IAIMPUIControl*>(obj);
    if (id) {
        auto old = items_.find(id);
        if (old != items_.end()) old->second->Release();
        items_[id] = c;
    } else {
        anonymous_.push_back(c);
    }
    return c;
}

void SettingsPage::Place(IAIMPUIControl* c, int x, int y, int w, int h) {
    if (!c) return;
    TAIMPUIControlPlacement pl = {};
    pl.Alignment = ualNone;
    // Anchors (left / top / right / bottom = 0 or 1): anchor to the top-left corner. Without anchors AIMP's UI
    // (like Delphi's VCL) keeps a control's relative position when the tab sheet grows from its initial small
    // size to the dialog size - every control then drifts to the middle or out of view.
    pl.Anchors.left = 1;
    pl.Anchors.top = 1;
    pl.Bounds.left = x;
    pl.Bounds.top = y;
    pl.Bounds.right = x + w;
    pl.Bounds.bottom = y + h;
    c->SetPlacement(pl);
    if (building_) {
        building_->rows.push_back({c, y, y + h});
        building_->content = std::max(building_->content, y + h);
    }
}

// A scroll box filling the page above the live preview. The mouse wheel is AIMP's job from AIMP 5 on (and in AIMP
// for Linux, which stops scrolling when a wheel handler is attached); for AIMP 4 the page scrolls (OnWheel).
IAIMPUIWinControl* SettingsPage::BeginScroll(IAIMPUIWinControl* page, int id, int height) {
#ifdef _WIN32
    const bool ownWheel = aimp::Version(core_) < 500;
#else
    const bool ownWheel = false;
#endif
    IAIMPUIControl* box = Create(page, id, IID_IAIMPUIScrollBox, ownWheel);
    if (!box) return page;
    box->SetValueAsInt32(AIMPUI_SCROLLBOX_PROPID_BORDERS, 0);
    Place(box, 0, 0, 465, height);   // the scroll bar takes the right 17 px: controls end at 440
    // The controls go onto one panel in the box, so scrolling moves one window. AIMP for Linux moves every child of
    // the box itself and leaves some of them in the wrong place when there are many (dragging the scroll bar).
    // AIMP 4 scrolls by MakeVisible (OnWheel), which only works for the box's own children: no panel there.
    IAIMPUIControl* panel = ownWheel ? nullptr : Create(static_cast<IAIMPUIScrollBox*>(box), 0, IID_IAIMPUIPanel, false);
    if (panel) {
        panel->SetValueAsInt32(AIMPUI_PANEL_PROPID_BORDERS, 0);
        panel->SetValueAsInt32(AIMPUI_PANEL_PROPID_TRANSPARENT, 1);
        Place(panel, 0, 0, 448, height);
    }
    building_ = &scrolls_[id];
    building_->height = height;
    building_->panel = panel;
    return panel ? static_cast<IAIMPUIWinControl*>(static_cast<IAIMPUIPanel*>(panel))
                 : static_cast<IAIMPUIScrollBox*>(box);
}

void SettingsPage::EndScroll() {
    if (building_ && building_->panel) {   // the panel as high as its controls: the box scrolls that far
        ScrollArea* a = building_;
        building_ = nullptr;
        Place(a->panel, 0, 0, 448, a->content + 8);
    }
    building_ = nullptr;
}

void SettingsPage::Text(IAIMPUIControl* c, int prop, const char* key) {
    if (!c || !key) return;
    aimp::SetPropString(core_, c, prop, T(key));
    texts_.push_back({c, prop, key});
}

void SettingsPage::Label(IAIMPUIWinControl* p, const char* key, int x, int y, int w, int h, int id) {
    IAIMPUIControl* c = Create(p, id, IID_IAIMPUILabel, false);
    if (!c) return;
    if (id) kinds_[id] = kLabel;
    c->SetValueAsInt32(AIMPUI_LABEL_PROPID_AUTOSIZE, 0);
    c->SetValueAsInt32(AIMPUI_LABEL_PROPID_WORDWRAP, h > 20 ? 1 : 0);
    if (key) Text(c, AIMPUI_LABEL_PROPID_TEXT, key);
    else aimp::SetPropString(core_, c, AIMPUI_LABEL_PROPID_TEXT, std::wstring());   // AIMP shows the control's name ("c72") otherwise
    Place(c, x, y, w, h);
}

void SettingsPage::Link(IAIMPUIWinControl* p, const char* key, const std::wstring& url, int x, int y, int w, int id) {
    IAIMPUIControl* c = Create(p, id, IID_IAIMPUILabel, false);
    if (!c) return;
    if (id) kinds_[id] = kLabel;
    c->SetValueAsInt32(AIMPUI_LABEL_PROPID_AUTOSIZE, 0);
    Text(c, AIMPUI_LABEL_PROPID_TEXT, key);
    if (!url.empty()) aimp::SetPropString(core_, c, AIMPUI_LABEL_PROPID_URL, url);   // AIMP opens it on click
    Place(c, x, y, w, 18);
}

void SettingsPage::Check(IAIMPUIWinControl* p, int id, const char* key, int x, int y, int w) {
    IAIMPUIControl* c = Create(p, id, IID_IAIMPUICheckBox, true);
    if (!c) return;
    kinds_[id] = kCheck;
    c->SetValueAsInt32(AIMPUI_CHECKBOX_PROPID_AUTOSIZE, 0);
    Text(c, AIMPUI_CHECKBOX_PROPID_CAPTION, key);
    Place(c, x, y, w, 20);
}

void SettingsPage::Edit(IAIMPUIWinControl* p, int id, int x, int y, int w, bool password) {
    IAIMPUIControl* c = Create(p, id, IID_IAIMPUIEdit, true);
    if (!c) return;
    kinds_[id] = kEdit;
    if (password) c->SetValueAsInt32(AIMPUI_EDIT_PROPID_PASSWORDCHAR, '*');
    Place(c, x, y, w, kRowH);
}

void SettingsPage::Combo(IAIMPUIWinControl* p, int id, std::initializer_list<const char*> keys, int x, int y, int w) {
    IAIMPUIControl* c = Create(p, id, IID_IAIMPUIComboBox, true);
    if (!c) return;
    kinds_[id] = kCombo;
    c->SetValueAsInt32(AIMPUI_COMBOBOX_PROPID_STYLE, AIMPUI_COMBOBOX_STYLE_LIST);
    comboKeys_[id] = std::vector<const char*>(keys);
    for (const char* key : keys) {
        IAIMPString* s = aimp::MakeString(core_, T(key));
        if (!s) continue;
        static_cast<IAIMPUIComboBox*>(c)->Add(s, 0);
        s->Release();
    }
    Place(c, x, y, w, kRowH);
}

void SettingsPage::Button(IAIMPUIWinControl* p, int id, const char* key, int x, int y, int w) {
    IAIMPUIControl* c = Create(p, id, IID_IAIMPUIButton, true);
    if (!c) return;
    kinds_[id] = kButton;
    Text(c, AIMPUI_BUTTON_PROPID_CAPTION, key);
    Place(c, x, y, w, 25);
}

void SettingsPage::Memo(IAIMPUIWinControl* p, int id, int x, int y, int w, int h, bool editable) {
    IAIMPUIControl* c = Create(p, id, IID_IAIMPUIMemo, editable);
    if (!c) return;
    kinds_[id] = kMemo;
    c->SetValueAsInt32(AIMPUI_BASEEDIT_PROPID_READONLY, editable ? 0 : 1);
    Place(c, x, y, w, h);
}

void SettingsPage::Paint(IAIMPUIWinControl* p, int id, int x, int y, int w, int h, bool mouse) {
    if (IAIMPUIControl* c = Create(p, id, IID_IAIMPUIPaintBox, true, mouse)) {
        kinds_[id] = kPaint;
        Place(c, x, y, w, h);
    }
}

void SettingsPage::Image(IAIMPUIWinControl* p, int id, int x, int y, int w, int h) {
    IAIMPUIControl* c = Create(p, id, IID_IAIMPUIImage, false);
    if (!c) return;
    kinds_[id] = kImage;
    c->SetValueAsInt32(AIMPUI_IMAGE_PROPID_IMAGESTRETCHMODE, AIMP_IMAGE_DRAW_STRETCHMODE_FIT | AIMP_IMAGE_DRAW_QUALITY_HIGH);
    c->SetValueAsInt32(AIMPUI_CONTROL_PROPID_VISIBLE, 0);   // shown as soon as the picture is there
    Place(c, x, y, w, h);
}

// A group of placeholder buttons: heading, then the buttons in rows (one paint box, drawn in OnDraw)
// Tabs for the groups in one row (squeezed if the language makes them too wide), under them the placeholders of the
// selected group, flowing over the rows.
float SettingsPage::LayoutChips(ChipBox& b) {
    b.chips.clear();
    std::vector<float> widths;
    float sum = 0;
    for (const ChipGroup& g : b.groups) {
        widths.push_back(MeasureChipText(T(g.key)));
        sum += widths.back();
    }
    const float n = (float)b.groups.size(), gaps = kTabGap * (n - 1);
    const float pad = std::max(8.0f, std::min(kChipPad + 4, (b.width - gaps - sum) / n));   // less padding first
    sum += pad * n;
    for (float& w : widths) w += pad;
    const float squeeze = sum + gaps > b.width ? (b.width - gaps) / sum : 1.0f;   // then cut the texts ("…")
    float x = 0;
    for (size_t i = 0; i < b.groups.size(); ++i) {
        Chip c;
        c.text = T(b.groups[i].key);
        c.kind = (int)i == b.group ? 2 : 1;
        c.x = x;
        c.w = widths[i] * squeeze;
        c.h = kChipH;
        x += c.w + kTabGap;
        b.chips.push_back(c);
    }
    const float first = kChipH + 6;
    float top = first;
    x = 0;
    for (const std::wstring& item : b.groups[(size_t)b.group].items) {
        Chip c;
        c.text = item;
        c.w = std::min(b.width, std::max(MeasureChipText(c.text) + kChipPad, 2 * kChipH));   // "||" not too thin
        if (x > 0 && x + c.w > b.width) {
            x = 0;
            top += kChipH + kChipGap;
        }
        c.x = x;
        c.y = top;
        c.h = kChipH;
        x += c.w + kChipGap;
        b.chips.push_back(c);
    }
    return top + kChipH + 1;
}

int SettingsPage::BarHeight(ChipBox& b) {   // as high as the largest group needs
    float h = 0;
    for (b.group = 0; b.group < (int)b.groups.size(); ++b.group) h = std::max(h, LayoutChips(b));
    b.group = 0;
    return (int)std::ceil(h);
}

// The bar stays put above the live preview while the fields scroll, so the fields and the placeholders are in
// view together.
void SettingsPage::PlaceholderBar(IAIMPUIWinControl* page, int id, ChipBox box, int y, int h) {
    if (IAIMPUIControl* c = Create(page, id, IID_IAIMPUIPaintBox, true, true)) {
        kinds_[id] = kPaint;
        Text(c, AIMPUI_CONTROL_PROPID_HINT, "Tpl.BarHint");
        box.group = 0;
        LayoutChips(box);
        Place(c, 10, y, (int)box.width, h);
        chips_[id] = box;
    }
}

// ================================================================================ value access

IAIMPUIControl* SettingsPage::Item(int id) const {
    auto it = items_.find(id);
    return it == items_.end() ? nullptr : it->second;
}

void SettingsPage::SetCheck(int id, bool v) {
    if (IAIMPUIControl* c = Item(id))
        c->SetValueAsInt32(AIMPUI_CHECKBOX_PROPID_STATE, v ? AIMPUI_CHECKSTATE_CHECKED : AIMPUI_CHECKSTATE_UNCHECKED);
}
bool SettingsPage::GetCheck(int id) const {
    INT32 v = 0;
    IAIMPUIControl* c = Item(id);
    return c && SUCCEEDED(c->GetValueAsInt32(AIMPUI_CHECKBOX_PROPID_STATE, &v)) && v == AIMPUI_CHECKSTATE_CHECKED;
}

void SettingsPage::SetText(int id, const std::wstring& s) {
    IAIMPUIControl* c = Item(id);
    if (!c) return;
    auto k = kinds_.find(id);
    const int kind = k == kinds_.end() ? kEdit : k->second;
    const int prop = kind == kLabel  ? AIMPUI_LABEL_PROPID_TEXT
                   : kind == kButton ? AIMPUI_BUTTON_PROPID_CAPTION
                   : kind == kCheck  ? AIMPUI_CHECKBOX_PROPID_CAPTION
                                     : AIMPUI_BASEEDIT_PROPID_TEXT;
    aimp::SetPropString(core_, c, prop, s);
}
std::wstring SettingsPage::GetText(int id) const { return aimp::PropString(Item(id), AIMPUI_BASEEDIT_PROPID_TEXT); }

void SettingsPage::SetSel(int id, int index) {
    if (IAIMPUIControl* c = Item(id)) c->SetValueAsInt32(AIMPUI_COMBOBOX_PROPID_ITEMINDEX, index);
}
int SettingsPage::GetSel(int id) const {
    INT32 v = -1;
    IAIMPUIControl* c = Item(id);
    if (!c || FAILED(c->GetValueAsInt32(AIMPUI_COMBOBOX_PROPID_ITEMINDEX, &v))) return -1;
    return v;
}

int SettingsPage::GetInt(int id, int def) const {
    std::wstring t = util::Trim(GetText(id));
    if (t.empty()) return def;
    wchar_t* end = nullptr;
    long v = wcstol(t.c_str(), &end, 10);
    return (end == t.c_str()) ? def : (int)v;
}

void SettingsPage::SetVisible(int id, bool v) {
    if (IAIMPUIControl* c = Item(id)) c->SetValueAsInt32(AIMPUI_CONTROL_PROPID_VISIBLE, v ? 1 : 0);
}
void SettingsPage::SetEnabled(int id, bool v) {
    if (IAIMPUIControl* c = Item(id)) c->SetValueAsInt32(AIMPUI_CONTROL_PROPID_ENABLED, v ? 1 : 0);
}
void SettingsPage::SetUrl(int id, const std::wstring& url) {
    if (IAIMPUIControl* c = Item(id)) aimp::SetPropString(core_, c, AIMPUI_LABEL_PROPID_URL, url);
}
void SettingsPage::SetImage(int id, IAIMPImage* img) {
    IAIMPUIControl* c = Item(id);
    if (!c) return;
    if (img) c->SetValueAsObject(AIMPUI_IMAGE_PROPID_IMAGE, img);
    c->SetValueAsInt32(AIMPUI_CONTROL_PROPID_VISIBLE, img ? 1 : 0);
}

IAIMPImage* SettingsPage::MakeImage(const std::string& bytes) {
    if (bytes.empty()) return nullptr;
    IAIMPMemoryStream* ms = nullptr;
    IAIMPImage* img = nullptr;
    if (FAILED(core_->CreateObject(IID_IAIMPMemoryStream, reinterpret_cast<void**>(&ms))) || !ms) return nullptr;
    DWORD written = 0;
    ms->Write(const_cast<char*>(bytes.data()), (DWORD)bytes.size(), &written);
    ms->Seek(0, AIMP_STREAM_SEEKMODE_FROM_BEGINNING);
    if (FAILED(core_->CreateObject(IID_IAIMPImage, reinterpret_cast<void**>(&img))) || !img ||
        FAILED(img->LoadFromStream(ms))) {
        if (img) img->Release();
        img = nullptr;
    }
    ms->Release();
    return img;
}

int SettingsPage::ActiveTab() const {
    INT32 v = -1;
    if (!tabs_ || FAILED(tabs_->GetValueAsInt32(AIMPUI_PAGECONTROL_PROPID_ACTIVE, &v))) return -1;
    return v;
}

// ================================================================================ layout (fits 465 x 420 at 96 DPI: AIMP's page is about 478 px wide,
// the rest is a right margin like the one on the left)

void SettingsPage::BuildGeneral(IAIMPUIWinControl* p) {
    int y = 8;
    Check(p, IDC_ENABLE, "Gen.Enable", 10, y, 455);                                         y += 28;
    Label(p, "Gen.ActivityType", 10, y + 3, 195);
    Combo(p, IDC_TYPE, {"Gen.TypeListening", "Gen.TypePlaying"}, 210, y, 255);              y += 30;
    Label(p, "Gen.StatusText", 10, y + 3, 195);
    Combo(p, IDC_STATUSDISP, {"Gen.StatusApp", "Gen.StatusState", "Gen.StatusDetails"}, 210, y, 255); y += 30;
    Label(p, "Gen.AppName", 10, y + 3, 195);
    Edit(p, IDC_APPNAME, 210, y, 255);                                                      y += 32;
    Check(p, IDC_TIMESTAMPS, "Gen.Timestamps", 10, y, 455);                                 y += 26;
    Label(p, "Gen.Paused", 10, y + 3, 195);
    Combo(p, IDC_PAUSED, {"Gen.PausedShow", "Gen.PausedHide"}, 210, y, 255);                y += 30;
    Label(p, "Gen.ClearAfter", 10, y + 3, 390);
    Edit(p, IDC_PAUSEDMIN, 405, y, 60);                                                     y += 30;
    Check(p, IDC_HIDESTREAMS, "Gen.HideStreams", 10, y, 455);                               y += 26;
    Label(p, "Gen.ExcludePaths", 10, y, 455);                                               y += 20;
    Edit(p, IDC_EXCLUDE, 10, y, 455);                                                       y += 34;
    Label(p, nullptr, 10, y, 455, 34, IDC_STATUS);
}

void SettingsPage::BuildDisplay(IAIMPUIWinControl* page) {
    // the settings scroll (title link and buttons are below the fold), the placeholder bar and the live preview stay
    // at the bottom
    ChipBox bar = ChipGroups<ChipBox>(kDisplayGroups);
    const int barH = BarHeight(bar);
    const int boxH = 420 - kPreviewHeight - 6 - barH - 6;
    IAIMPUIWinControl* p = BeginScroll(page, IDC_DISPSCROLL, boxH);
    int y = 8;
    Label(p, "Disp.Details", 10, y + 3, 145);   Edit(p, IDC_DETAILS, 160, y, 280);         y += 26;
    Label(p, "Disp.State", 10, y + 3, 145);     Edit(p, IDC_STATE, 160, y, 280);           y += 26;
    Label(p, "Disp.LargeText", 10, y + 3, 145); Edit(p, IDC_LARGETEXT, 160, y, 280);       y += 26;
    Label(p, "Disp.SmallText", 10, y + 3, 145); Edit(p, IDC_SMALLTEXT, 160, y, 280);       y += 28;
    // how the placeholder bar works (or that the four texts are on the Templates tab)
    Label(p, "Tpl.Hint", 10, y, 430, 46, IDC_PLACEHOLDERS);                                y += 50;
    Check(p, IDC_SMALLICON, "Disp.SmallIcon", 10, y, 262);
    Check(p, IDC_ADVANCED, "Disp.Advanced", 275, y, 165);                                   y += 24;
    Label(p, "Disp.BarLength", 10, y + 3, 150); Edit(p, IDC_BARLEN, 165, y, 45);
    Label(p, "Disp.Refresh", 220, y + 3, 155);  Edit(p, IDC_REFRESH, 380, y, 60);           y += 26;
    Label(p, "Disp.Rotate", 10, y + 3, 365);    Edit(p, IDC_ROTATE, 380, y, 60);            y += 30;
    // links: the clickable title and the two buttons under the presence (placeholders work in labels and links)
    Check(p, IDC_TITLELINK, "Disp.TitleLink", 10, y, 430);                                  y += 22;
    Check(p, IDC_TITLELINKCUSTOM, "Disp.OwnLink", 28, y + 1, 127);
    Edit(p, IDC_TITLELINKURL, 160, y, 280);                                                 y += 28;
    Check(p, IDC_BUTTONS, "Gen.Buttons", 10, y, 430);                                       y += 24;
    Label(p, "Gen.Button1", 28, y + 3, 67); Edit(p, IDC_BTN1LABEL, 100, y, 120); Edit(p, IDC_BTN1URL, 226, y, 214); y += 26;
    Label(p, "Gen.Button2", 28, y + 3, 67); Edit(p, IDC_BTN2LABEL, 100, y, 120); Edit(p, IDC_BTN2URL, 226, y, 214); y += 30;
    EndScroll();
    const int barY = p == page ? y : boxH + 4;
    PlaceholderBar(page, IDC_DISPCHIPS, bar, barY, barH);
    // live preview: what Discord will show (drawn in OnDraw)
    Paint(page, IDC_PREVIEW, 10, barY + barH + 6, kPreviewWidth, kPreviewHeight);
}

void SettingsPage::BuildTemplates(IAIMPUIWinControl* page) {
    // the settings scroll (the automatic presets are below the fold), the placeholder bar and the live preview stay
    // at the bottom
    ChipBox bar = ChipGroups<ChipBox>(kTemplateGroups);
    const int barH = BarHeight(bar);
    const int boxH = 420 - kPreviewHeight - 6 - barH - 6;
    IAIMPUIWinControl* p = BeginScroll(page, IDC_TPLSCROLL, boxH);
    int y = 8;
    // presets: list (items: FillPresets), name, save, delete
    Label(p, "Tpl.Preset", 10, y + 3, 55);
    if (IAIMPUIControl* c = Create(p, IDC_PRESET, IID_IAIMPUIComboBox, true)) {
        kinds_[IDC_PRESET] = kCombo;
        c->SetValueAsInt32(AIMPUI_COMBOBOX_PROPID_STYLE, AIMPUI_COMBOBOX_STYLE_LIST);
        Place(c, 68, y, 130, kRowH);
    }
    Edit(p, IDC_PRESETNAME, 204, y, 76);
    Button(p, IDC_PRESETSAVE, "Tpl.Save", 285, y - 1, 78);
    Button(p, IDC_PRESETDELETE, "Tpl.Delete", 367, y - 1, 73);                            y += 28;
    // which texts the fields show: normal, while paused, for radio streams
    Label(p, "Tpl.For", 10, y + 3, 145);
    Combo(p, IDC_TPLSET, {"Tpl.SetPlay", "Tpl.SetPaused", "Tpl.SetStream"}, 160, y, 130);
    Label(p, nullptr, 298, y - 4, 142, 40, IDC_TPLSETHINT);                                 y += 38;
    Label(p, "Disp.Details", 10, y + 3, 145);   Memo(p, IDC_TPLDETAILS, 160, y, 280, 46, true);   y += 50;
    Label(p, "Disp.State", 10, y + 3, 145);     Memo(p, IDC_TPLSTATE, 160, y, 280, 34, true);     y += 38;
    Label(p, "Disp.LargeText", 10, y + 3, 145); Memo(p, IDC_TPLLARGETEXT, 160, y, 280, 34, true); y += 38;
    Label(p, "Disp.SmallText", 10, y + 3, 145); Memo(p, IDC_TPLSMALLTEXT, 160, y, 280, 34, true); y += 38;
    Label(p, "Tpl.Hint", 10, y, 430, 46, IDC_TPLHINT);                                      y += 46;
    Label(p, "Tpl.TagsNote", 10, y, 430, 32);                                               y += 34;
    Label(p, "Tpl.ListEscape", 10, y, 430, 64);                                             y += 64;
    Label(p, "Tpl.ListBreaks", 10, y, 430, 32);                                             y += 38;
    // automatic presets: "if <field> <contains / equals> <text> -> preset", the first matching rule wins
    Check(p, IDC_AUTOPRESETS, "Tpl.Auto", 10, y, 430);                                      y += 22;
    Label(p, "Tpl.AutoHint", 10, y, 430, 30, IDC_AUTOHINT);                                 y += 32;
    Label(p, nullptr, 10, y, 430, 18, IDC_RULESTATUS);                                      y += 22;   // rule in use
    for (int i = 0; i < Config::kRules; ++i) {
        Label(p, nullptr, 10, y + 3, 22, 18, 0);
        if (!anonymous_.empty()) aimp::SetPropString(core_, anonymous_.back(), AIMPUI_LABEL_PROPID_TEXT, std::to_wstring(i + 1) + L".");
        Combo(p, IDC_RULEFIELD + i, {"Tpl.RulePlaylist", "Tpl.RuleGenre", "Tpl.RuleArtist", "Tpl.RuleAlbum",
                                     "Tpl.RuleTitle", "Tpl.RulePath", "Tpl.RuleComment", "Tpl.RuleCodec",
                                     "Tpl.RuleStream"}, 34, y, 112);
        Combo(p, IDC_RULEOP + i, {"Tpl.RuleContains", "Tpl.RuleEquals"}, 150, y, 92);
        Edit(p, IDC_RULETEXT + i, 246, y, 92);
        if (IAIMPUIControl* c = Create(p, IDC_RULEPRESET + i, IID_IAIMPUIComboBox, true)) {   // items: FillRulePresets
            kinds_[IDC_RULEPRESET + i] = kCombo;
            c->SetValueAsInt32(AIMPUI_COMBOBOX_PROPID_STYLE, AIMPUI_COMBOBOX_STYLE_LIST);
            Place(c, 342, y, 98, kRowH);
        }
        y += 26;
    }
    Label(p, nullptr, 10, y, 18, 18, 0);   // AIMP for Linux scrolls only to the top of the last control: a spacer
    if (!anonymous_.empty()) aimp::SetPropString(core_, anonymous_.back(), AIMPUI_LABEL_PROPID_TEXT, L" ");
    EndScroll();
    const int barY = p == page ? y + 24 : boxH + 4;
    PlaceholderBar(page, IDC_TPLCHIPS, bar, barY, barH);
    Paint(page, IDC_TPLPREVIEW, 10, barY + barH + 6, kPreviewWidth, kPreviewHeight);
}

void SettingsPage::BuildCover(IAIMPUIWinControl* p) {
    int y = 8;
    Check(p, IDC_COVER, "Cov.Enable", 10, y, 455);                                          y += 24;
    Label(p, "Cov.Info", 10, y, 455, 62);                                                   y += 66;
    // left: options, right: the current cover and where it comes from
    const int top = y;
    Check(p, IDC_EMBEDDED, "Cov.Embedded", 10, y, 315);                                     y += 24;
    Check(p, IDC_FOLDER, "Cov.Folder", 10, y, 315);                                         y += 24;
    Label(p, "Cov.FolderNames", 28, y + 3, 112); Edit(p, IDC_FOLDERNAMES, 145, y, 180);      y += 30;
    Label(p, "Cov.Upload", 10, y + 3, 130);
    Combo(p, IDC_UPLOADHOST, {"Cov.UploadOff", "Cov.UploadCatbox", "Cov.UploadImgur", "Cov.UploadX0"}, 145, y, 180); y += 30;
    Label(p, "Cov.ImgurId", 28, y + 3, 112);     Edit(p, IDC_IMGURID, 145, y, 100);
    Link(p, "Cov.GetImgurId", L"https://api.imgur.com/oauth2/addclient", 252, y + 3, 73);   y += 30;
    Check(p, IDC_PREFERLOCAL, "Cov.PreferLocal", 10, y, 315);                                y += 24;
    Label(p, "Cov.PublicNote", 10, y, 315, 34);                                            y += 38;
    Check(p, IDC_PREFETCH, "Cov.Prefetch", 10, y, 315);   // the next track's cover is ready when it starts

    Label(p, "Cov.Current", 335, top, 130, 32);
    Image(p, IDC_COVERIMG, 340, top + 34, 120, 120);
    Label(p, nullptr, 335, top + 160, 130, 64, IDC_COVERINFO);
    Link(p, "Cov.OpenImage", std::wstring(), 335, top + 228, 130, IDC_COVERLINK);
    SetVisible(IDC_COVERLINK, false);   // shown with the cover

    y = top + 256;
    Button(p, IDC_CLEARCACHE, "Cov.ClearCache", 10, y, 190);
    Label(p, nullptr, 210, y + 4, 255, 18, IDC_CACHEINFO);
}

void SettingsPage::BuildSources(IAIMPUIWinControl* p) {
    int y = 8;
    Label(p, "Src.Info", 10, y, 455, 50);                                                   y += 54;
    Check(p, IDC_SPOTIFY, "Src.Spotify", 10, y, 330);
    Link(p, "Src.CreateApp", L"https://developer.spotify.com/dashboard", 345, y + 1, 120);   y += 28;
    Label(p, "Src.ClientId", 28, y + 3, 122);     Edit(p, IDC_SPOTIFYID, 155, y, 310);      y += 28;
    Label(p, "Src.ClientSecret", 28, y + 3, 122); Edit(p, IDC_SPOTIFYSECRET, 155, y, 310, true); y += 34;
    Check(p, IDC_DEEZER, "Src.Deezer", 10, y, 455);                                         y += 24;
    Check(p, IDC_ITUNES, "Src.Itunes", 10, y, 455);                                         y += 24;
    Check(p, IDC_BANDCAMP, "Src.Bandcamp", 10, y, 455);                                     y += 28;
    Check(p, IDC_DISCOGS, "Src.Discogs", 10, y, 330);
    Link(p, "Src.GetToken", L"https://www.discogs.com/settings/developers", 345, y + 1, 120); y += 28;
    Label(p, "Src.Token", 28, y + 3, 122);        Edit(p, IDC_DISCOGSTOKEN, 155, y, 310, true); y += 34;
    Check(p, IDC_MUSICBRAINZ, "Src.MusicBrainz", 10, y, 455);
}

void SettingsPage::BuildAdvanced(IAIMPUIWinControl* p) {
    int y = 8;
    Label(p, nullptr, 10, y, 455, 34, IDC_CONN);                                            y += 36;
    Label(p, nullptr, 10, y, 455, 34, IDC_TRANSPORT);                                       y += 38;
    Button(p, IDC_TEST, "Adv.Test", 10, y, 190);
    Button(p, IDC_RECONNECT, "Adv.Reconnect", 210, y, 150);
    Label(p, nullptr, 370, y - 3, 95, 32, IDC_ACTIONINFO);                                 y += 32;
    Label(p, "Adv.Log", 10, y, 455);                                                        y += 18;
    Memo(p, IDC_LOG, 10, y, 455, 92);                                                       y += 100;
    Label(p, "Adv.ExcludePlaylists", 10, y + 3, 290); Edit(p, IDC_EXCLUDEPL, 305, y, 160);   y += 30;
    Label(p, "Adv.Language", 10, y + 3, 128);
    if (IAIMPUIControl* c = Create(p, IDC_LANG, IID_IAIMPUIComboBox, true)) {   // items: FillLanguages
        kinds_[IDC_LANG] = kCombo;
        c->SetValueAsInt32(AIMPUI_COMBOBOX_PROPID_STYLE, AIMPUI_COMBOBOX_STYLE_LIST);
        Place(c, 145, y, 240, kRowH);
    }
    y += 32;
    Check(p, IDC_CUSTOMAPP, "Adv.CustomApp", 10, y, 455);                                   y += 26;
    Label(p, "Adv.AppId", 28, y + 3, 122, 18, IDC_CLIENTIDLABEL);
    Edit(p, IDC_CLIENTID, 155, y, 200);
    Link(p, "Adv.Portal", L"https://discord.com/developers/applications", 365, y + 3, 100, IDC_OPENPORTAL); y += 32;
    Label(p, "Adv.SettingsFile", 10, y + 4, 130);
    Button(p, IDC_EXPORT, "Adv.Export", 145, y, 100);
    Button(p, IDC_IMPORT, "Adv.Import", 252, y, 100);
    Link(p, "Adv.OpenFolder", util::FileUrl(config::DataDir()), 362, y + 4, 103, IDC_OPENFOLDER); y += 30;
    Label(p, nullptr, 10, y, 455, 18, IDC_IOINFO);
}

void SettingsPage::BuildAbout(IAIMPUIWinControl* p) {
    Paint(p, IDC_AVATAR, 10, 8, 64, 64, true);   // drawn with rounded corners (OnDraw), "boop!" / "pat" (AvatarMouse)
    Label(p, "About.Title", 86, 8, 379, 26, IDC_ABOUTTITLE);
    if (IAIMPUIControl* c = Item(IDC_ABOUTTITLE)) {
        c->SetValueAsInt32(AIMPUI_LABEL_PROPID_WORDWRAP, 0);
        c->SetValueAsInt32(AIMPUI_LABEL_PROPID_TEXTSTYLE, AIMPUI_FLAGS_FONT_BOLD);
        c->SetValueAsInt32(AIMPUI_LABEL_PROPID_TEXTSIZE, 13);
    }
    Label(p, nullptr, 86, 36, 379, 18, IDC_ABOUTVERSION);
    Link(p, "About.Author", L"https://github.com/RainBowFl4sh", 86, 56, 239);
    Link(p, "About.Donate", L"https://www.paypal.com/donate/?hosted_button_id=TNTR6BR72JZ6E", 330, 56, 135,
         IDC_DONATE);
    if (IAIMPUIControl* c = Item(IDC_DONATE)) c->SetValueAsInt32(AIMPUI_LABEL_PROPID_TEXTALIGN, AIMPUI_ALIGN_FAR);   // quiet, at the right edge
    int y = 84;
    Link(p, "About.GitHub", RepoUrl(), 10, y, 140);
    Link(p, "About.Releases", RepoUrl() + L"/releases", 160, y, 140);
    Link(p, "About.Issues", RepoUrl() + L"/issues", 310, y, 155);                           y += 28;
    Check(p, IDC_UPDCHECK, "About.UpdateCheck", 10, y, 185);
    Combo(p, IDC_UPDFREQ, {"Upd.EveryStart", "Upd.Daily", "Upd.Weekly", "Upd.Monthly"}, 200, y, 160);
    Button(p, IDC_CHECKNOW, "About.CheckNow", 368, y - 1, 97);                             y += 30;
    Check(p, IDC_UPDAUTO, "About.UpdateAuto", 10, y, 455);                                  y += 26;
    Label(p, nullptr, 10, y, 335, 34, IDC_UPDSTATUS);
    Button(p, IDC_INSTALL, nullptr, 355, y, 110);
    Link(p, "About.WhatsNew", RepoUrl() + L"/releases/latest", 355, y + 28, 110, IDC_NOTES);
    Link(p, "About.ShowFile", std::wstring(), 355, y + 28, 110, IDC_PKGFOLDER);             y += 52;
    Label(p, "About.Changelog", 10, y, 455);                                                y += 18;
    Memo(p, IDC_CHANGELOG, 10, y, 455, 412 - y);
    SetText(IDC_ABOUTVERSION, util::Subst(T("About.Version"), AIMP_DISCORD_RPC_VERSION_W, Platform()));
    SetText(IDC_CHANGELOG, ChangelogText());
    SetVisible(IDC_INSTALL, false);
    SetVisible(IDC_NOTES, false);
    SetVisible(IDC_PKGFOLDER, false);
}

// ================================================================================ behaviour

void SettingsPage::FillLanguages(const std::wstring& selected) {
    IAIMPUIControl* c = Item(IDC_LANG);
    if (!c) return;
    IAIMPUIComboBox* cb = static_cast<IAIMPUIComboBox*>(c);
    cb->Clear();
    langCodes_.assign(1, std::wstring());
    const std::wstring aimp = i18n::AimpLanguage();
    std::vector<std::wstring> items = {aimp.empty() ? T("Adv.LangAutoUnknown") : util::Subst(T("Adv.LangAuto"), aimp)};
    for (const i18n::Language& l : i18n::Available()) {
        langCodes_.push_back(l.code);
        items.push_back(l.name);
    }
    int sel = 0;
    for (size_t i = 0; i < items.size(); ++i) {
        if (IAIMPString* s = aimp::MakeString(core_, items[i])) {
            cb->Add(s, 0);
            s->Release();
        }
        if (i > 0 && util::Lower(langCodes_[i]) == util::Lower(selected)) sel = (int)i;
    }
    SetSel(IDC_LANG, sel);
}

void SettingsPage::UpdateEnabled() {
    const bool custom = GetCheck(IDC_CUSTOMAPP);
    for (int id : {IDC_CLIENTIDLABEL, IDC_CLIENTID, IDC_OPENPORTAL}) SetVisible(id, custom);
    const bool link = GetCheck(IDC_TITLELINK);
    SetEnabled(IDC_TITLELINKCUSTOM, link);
    SetEnabled(IDC_TITLELINKURL, link && GetCheck(IDC_TITLELINKCUSTOM));
    for (int id : {IDC_BTN1LABEL, IDC_BTN1URL, IDC_BTN2LABEL, IDC_BTN2URL}) SetEnabled(id, GetCheck(IDC_BUTTONS));
    const bool upd = GetCheck(IDC_UPDCHECK);
    SetEnabled(IDC_UPDFREQ, upd);
    SetEnabled(IDC_UPDAUTO, upd);
    // advanced placeholders: the texts are edited in the multi-line fields of the Templates tab
    const bool adv = GetCheck(IDC_ADVANCED);
    if (templatesSheet_) templatesSheet_->SetValueAsInt32(AIMPUI_TABSHEET_PROPID_VISIBLE, adv ? 1 : 0);
    for (const auto& f : kTemplateFields) SetEnabled(f[0], !adv);
    const bool rules = GetCheck(IDC_AUTOPRESETS);
    for (int i = 0; i < Config::kRules; ++i) {
        for (int id : {IDC_RULEFIELD + i, IDC_RULEOP + i, IDC_RULEPRESET + i}) SetEnabled(id, rules);
        const bool stream = GetSel(IDC_RULEFIELD + i) == Config::kRuleStream;   // needs no text
        SetEnabled(IDC_RULEOP + i, rules && !stream);
        SetEnabled(IDC_RULETEXT + i, rules && !stream);
    }
    SetText(IDC_PLACEHOLDERS, T(adv ? "Disp.PlaceholdersAdvanced" : "Tpl.Hint"));
}

void SettingsPage::ActionInfo(const char* key) {
    SetText(IDC_ACTIONINFO, key ? T(key) : std::wstring());
    actionUntil_ = key ? util::TickMs() + 15000 : 0;
}

// The mouse wheel over a list (combo box) in a scroll box would pick another item while the page scrolls past it, so
// an unfocused list passes the wheel on to the page. AIMP 4 does not scroll a scroll box itself at all (its wheel
// handler, see BeginScroll).
bool SettingsPage::OnWheel(int id, int delta) {
    if (scrolls_.count(id)) {
        ScrollStep(id, delta);
        return false;
    }
    auto item = items_.find(id);
    auto kind = kinds_.find(id);
    if (item == items_.end() || kind == kinds_.end() || kind->second != kCombo) return false;
    IAIMPUIControl* c = item->second;
    int focused = 0;
    if (SUCCEEDED(c->GetValueAsInt32(AIMPUI_WINCONTROL_PROPID_FOCUSED, &focused)) && focused) return false;   // picks
    for (auto& [box, area] : scrolls_)
        for (const ScrollRow& r : area.rows)
            if (r.control == c) {
                ScrollStep(box, delta);
                return true;
            }
    return false;
}

// The box only offers MakeVisible, so the step makes the row at the new top (up) or bottom edge (down) visible. The
// current position comes from the controls (the user may have dragged the scroll bar).
bool SettingsPage::ScrollStep(int id, int delta) {
    auto box = items_.find(id);
    auto area = scrolls_.find(id);
    if (box == items_.end() || area == scrolls_.end() || delta == 0 || area->second.rows.empty()) return false;
    ScrollArea& a = area->second;
    TAIMPUIControlPlacement pl = {};
    if (a.panel && SUCCEEDED(a.panel->GetPlacement(&pl)))
        a.top = -pl.Bounds.top;
    else if (!a.panel && SUCCEEDED(a.rows.front().control->GetPlacement(&pl)))
        a.top = a.rows.front().top - pl.Bounds.top;
    // the farthest row that is hidden now and fully visible after a step of about two rows; else the next hidden row
    const bool down = delta < 0;
    const int step = down ? a.top + a.height + 52 : a.top - 52;
    const ScrollRow* target = nullptr;
    const ScrollRow* next = nullptr;
    for (const ScrollRow& r : a.rows) {
        if (r.control == a.panel) continue;
        const bool hidden = down ? r.bottom > a.top + a.height : r.top < a.top;
        if (!hidden) continue;
        if (down ? r.bottom <= step : r.top >= step) {
            if (!target || (down ? r.bottom > target->bottom : r.top < target->top)) target = &r;
        } else if (!next || (down ? r.bottom < next->bottom : r.top > next->top)) {
            next = &r;
        }
    }
    if (!target) target = next;
    if (!target) return false;
    // MakeVisible scrolls just far enough: the row ends at the bottom / starts at the top
    a.top = down ? target->bottom - a.height : target->top;
    static_cast<IAIMPUIScrollBox*>(box->second)->MakeVisible(target->control);
    return true;
}

void SettingsPage::OnControlChanged(int id) {
    switch (id) {   // actions, not settings: they never enable AIMP's "Apply" button
        case IDC_CLEARCACHE:
            Worker().ClearCoverCache();
            SetText(IDC_CACHEINFO, T("Cov.Cleared"));
            return;
        case IDC_TEST:
            Worker().SendTest();
            reconnectFrom_ = -1;
            ActionInfo("Adv.TestSent");
            return;
        case IDC_RECONNECT:
            reconnectFrom_ = Worker().Status().connects;
            Worker().Reconnect();
            ActionInfo("Adv.Reconnecting");
            actionUntil_ = util::TickMs() + 30000;   // "Connected." replaces it as soon as the connection is back
            return;
        case IDC_EXPORT:   ExportSettings(); return;
        case IDC_IMPORT:   ImportSettings(); return;
        case IDC_CHECKNOW: update::Check(); return;
        case IDC_INSTALL:  update::Install(); return;
        case IDC_PRESETSAVE:   SavePresetSlot(); return;     // presets are stored at once (like an export)
        case IDC_PRESETDELETE: DeletePresetSlot(); return;
        default: break;
    }
    if (loading_ || id == IDC_PRESETNAME || id == IDC_DISPSCROLL || id == IDC_TPLSCROLL) return;   // (the name only matters for "Save")
    for (int t : kDisplayTargets) if (id == t) lastField_[0] = id;   // placeholder buttons insert here
    for (int t : kTemplateTargets) if (id == t) lastField_[1] = id;
    if (id == IDC_TPLSET) {   // only another view of the texts
        ShowTemplateSet(std::max(0, std::min(2, GetSel(IDC_TPLSET))));
        previewDirty_ = true;
        if (IAIMPUIControl* c = Item(IDC_TPLPREVIEW)) c->Invalidate();
        return;
    }
    if (id == IDC_PRESET) {
        const int slot = GetSel(IDC_PRESET);
        if (slot < 0 || slot >= Config::kPresets || config::Get().presets[slot].name.empty()) {
            SetText(IDC_PRESETNAME, std::wstring());   // a free slot: the next "Save" fills it
            return;
        }
        LoadPresetSlot(slot);
    }
    if (id == IDC_ADVANCED && GetCheck(IDC_ADVANCED)) {   // switched on: the multi-line fields start with the texts
        for (int f = 0; f < 4; ++f) tpl_[0][f] = GetText(kTemplateFields[f][0]);
        ShowTemplateSet(tplSet_);
    }
    for (int f = 0; f < 4; ++f) {   // multi-line field changed: stored as one line, the Display tab shows it
        if (id != kTemplateFields[f][1]) continue;
        tpl_[tplSet_][f] = tmpl::Flatten(GetText(id));
        if (tplSet_ != 0) continue;
        loading_ = true;
        SetText(kTemplateFields[f][0], tpl_[0][f]);
        loading_ = false;
    }
    UpdateEnabled();
    previewDirty_ = true;
    if (IAIMPUIControl* c = Item(IDC_PREVIEW)) c->Invalidate();   // the live preview follows every change
    if (IAIMPUIControl* c = Item(IDC_TPLPREVIEW)) c->Invalidate();
    if (onModified_) onModified_();                              // enables AIMP's "Apply" button
}

void SettingsPage::Load(const Config* from) {
    if (!form_) return;
    loading_ = true;
    const Config c = from ? *from : config::Get();

    SetCheck(IDC_ENABLE, c.enabled);
    SetSel(IDC_TYPE, c.activityType == 0 ? 1 : 0);
    SetSel(IDC_STATUSDISP, c.statusDisplay);
    SetText(IDC_APPNAME, c.activityName);
    SetCheck(IDC_TIMESTAMPS, c.showTimestamps);
    SetSel(IDC_PAUSED, c.pausedBehavior == 0 ? 0 : 1);
    SetText(IDC_PAUSEDMIN, std::to_wstring(c.clearAfterPaused));
    SetCheck(IDC_HIDESTREAMS, c.hideStreams);
    SetText(IDC_EXCLUDE, c.excludePaths);
    SetCheck(IDC_BUTTONS, c.buttons);
    SetText(IDC_BTN1LABEL, c.button1Label);
    SetText(IDC_BTN1URL, c.button1Url);
    SetText(IDC_BTN2LABEL, c.button2Label);
    SetText(IDC_BTN2URL, c.button2Url);

    SetText(IDC_DETAILS, c.details);
    SetText(IDC_STATE, c.state);
    SetText(IDC_LARGETEXT, c.largeText);
    SetText(IDC_SMALLTEXT, c.smallText);
    for (int set = 0; set < 3; ++set)
        for (int f = 0; f < 4; ++f) tpl_[set][f] = TemplateText(c, set, f);
    SetSel(IDC_TPLSET, 0);
    ShowTemplateSet(0);
    loadedPreset_ = 0;
    FillPresets(std::max(0, config::Get().activePreset - 1));   // presets are no page setting: always the stored ones
    SetCheck(IDC_ADVANCED, c.advancedTemplates);
    SetCheck(IDC_AUTOPRESETS, c.autoPresets);
    for (int i = 0; i < Config::kRules; ++i) {
        SetSel(IDC_RULEFIELD + i, c.rules[i].field);
        SetSel(IDC_RULEOP + i, c.rules[i].equals ? 1 : 0);
        SetText(IDC_RULETEXT + i, c.rules[i].text);
        SetSel(IDC_RULEPRESET + i, c.rules[i].preset);
    }
    SetCheck(IDC_SMALLICON, c.showSmallIcon);
    SetText(IDC_BARLEN, std::to_wstring(c.barLength));
    SetText(IDC_REFRESH, std::to_wstring(c.refreshSeconds));
    SetText(IDC_ROTATE, std::to_wstring(c.rotateSeconds));
    SetCheck(IDC_TITLELINK, c.titleLink);
    SetCheck(IDC_TITLELINKCUSTOM, c.titleLinkCustom);
    SetText(IDC_TITLELINKURL, c.titleLinkUrl);

    SetCheck(IDC_COVER, c.coverEnabled);
    SetCheck(IDC_EMBEDDED, c.srcEmbedded);
    SetCheck(IDC_FOLDER, c.srcFolder);
    SetText(IDC_FOLDERNAMES, c.coverNames);
    SetSel(IDC_UPLOADHOST, c.uploadHost);
    SetText(IDC_IMGURID, c.imgurClientId);
    SetCheck(IDC_PREFERLOCAL, c.preferLocal);
    SetCheck(IDC_PREFETCH, c.coverPrefetch);
    SetCheck(IDC_SPOTIFY, c.srcSpotify);
    SetText(IDC_SPOTIFYID, c.spotifyId);
    SetText(IDC_SPOTIFYSECRET, c.spotifySecret);
    SetCheck(IDC_DEEZER, c.srcDeezer);
    SetCheck(IDC_ITUNES, c.srcItunes);
    SetCheck(IDC_BANDCAMP, c.srcBandcamp);
    SetCheck(IDC_DISCOGS, c.srcDiscogs);
    SetText(IDC_DISCOGSTOKEN, c.discogsToken);
    SetCheck(IDC_MUSICBRAINZ, c.srcMusicBrainz);

    SetText(IDC_EXCLUDEPL, c.excludePlaylists);
    FillLanguages(c.language);
    SetCheck(IDC_CUSTOMAPP, c.useCustomApp);
    SetText(IDC_CLIENTID, c.customClientId);

    SetCheck(IDC_UPDCHECK, c.updateCheck);
    SetSel(IDC_UPDFREQ, c.updateFrequency);
    SetCheck(IDC_UPDAUTO, c.updateAuto);
    UpdateEnabled();

    loading_ = false;
    previewDirty_ = true;
    jobs::FetchDiscordAssets(config::Get().clientId);   // logo / play / pause pictures of the Discord application
    Refresh();
}

void SettingsPage::Collect(Config& c) const {
    c.enabled          = GetCheck(IDC_ENABLE);
    c.activityType     = (GetSel(IDC_TYPE) == 1) ? 0 : 2;
    c.statusDisplay    = std::max(0, std::min(2, GetSel(IDC_STATUSDISP)));
    c.activityName     = GetText(IDC_APPNAME);
    c.showTimestamps   = GetCheck(IDC_TIMESTAMPS);
    c.pausedBehavior   = (GetSel(IDC_PAUSED) == 0) ? 0 : 1;
    c.clearAfterPaused = std::max(0, GetInt(IDC_PAUSEDMIN, 0));
    c.hideStreams      = GetCheck(IDC_HIDESTREAMS);
    c.excludePaths     = GetText(IDC_EXCLUDE);
    c.buttons          = GetCheck(IDC_BUTTONS);
    c.button1Label     = GetText(IDC_BTN1LABEL);
    c.button1Url       = util::Trim(GetText(IDC_BTN1URL));
    c.button2Label     = GetText(IDC_BTN2LABEL);
    c.button2Url       = util::Trim(GetText(IDC_BTN2URL));

    c.advancedTemplates = GetCheck(IDC_ADVANCED);
    for (int f = 0; f < 4; ++f)   // advanced: the Templates tab's texts, else the Display tab's edits
        TemplateText(c, 0, f) = c.advancedTemplates ? tpl_[0][f] : GetText(kTemplateFields[f][0]);
    for (int set = 1; set < 3; ++set)
        for (int f = 0; f < 4; ++f) TemplateText(c, set, f) = tpl_[set][f];
    if (loadedPreset_) c.activePreset = loadedPreset_;
    if (Item(IDC_AUTOPRESETS)) {
        c.autoPresets = GetCheck(IDC_AUTOPRESETS);
        for (int i = 0; i < Config::kRules; ++i) {
            Config::PresetRule& r = c.rules[i];
            r.field = std::max(0, std::min(Config::kRuleFields - 1, GetSel(IDC_RULEFIELD + i)));
            r.equals = GetSel(IDC_RULEOP + i) == 1;
            r.text = util::Trim(GetText(IDC_RULETEXT + i));
            r.preset = std::max(0, std::min(Config::kPresets, GetSel(IDC_RULEPRESET + i)));
        }
    }
    c.showSmallIcon   = GetCheck(IDC_SMALLICON);
    c.barLength       = std::max(4, std::min(30, GetInt(IDC_BARLEN, 12)));
    c.refreshSeconds  = std::max(5, GetInt(IDC_REFRESH, 15));
    c.rotateSeconds   = std::max(5, std::min(3600, GetInt(IDC_ROTATE, 5)));
    c.titleLink       = GetCheck(IDC_TITLELINK);
    c.titleLinkCustom = GetCheck(IDC_TITLELINKCUSTOM);
    c.titleLinkUrl    = util::Trim(GetText(IDC_TITLELINKURL));
    if (c.titleLinkUrl.empty()) c.titleLinkUrl = kDefaultTitleLink;

    c.coverEnabled   = GetCheck(IDC_COVER);
    c.srcEmbedded    = GetCheck(IDC_EMBEDDED);
    c.srcFolder      = GetCheck(IDC_FOLDER);
    c.coverNames     = GetText(IDC_FOLDERNAMES);
    c.uploadHost     = std::max(0, std::min(3, GetSel(IDC_UPLOADHOST)));
    c.imgurClientId  = util::Trim(GetText(IDC_IMGURID));
    c.preferLocal    = GetCheck(IDC_PREFERLOCAL);
    c.coverPrefetch  = GetCheck(IDC_PREFETCH);
    c.srcSpotify     = GetCheck(IDC_SPOTIFY);
    c.spotifyId      = util::Trim(GetText(IDC_SPOTIFYID));
    c.spotifySecret  = util::Trim(GetText(IDC_SPOTIFYSECRET));
    c.srcDeezer      = GetCheck(IDC_DEEZER);
    c.srcItunes      = GetCheck(IDC_ITUNES);
    c.srcBandcamp    = GetCheck(IDC_BANDCAMP);
    c.srcDiscogs     = GetCheck(IDC_DISCOGS);
    c.discogsToken   = util::Trim(GetText(IDC_DISCOGSTOKEN));
    c.srcMusicBrainz = GetCheck(IDC_MUSICBRAINZ);

    c.excludePlaylists = GetText(IDC_EXCLUDEPL);
    const int lang     = GetSel(IDC_LANG);
    c.language         = (lang > 0 && lang < (int)langCodes_.size()) ? langCodes_[lang] : std::wstring();
    c.useCustomApp     = GetCheck(IDC_CUSTOMAPP);
    c.customClientId   = util::Trim(GetText(IDC_CLIENTID));

    c.updateCheck     = GetCheck(IDC_UPDCHECK);
    c.updateFrequency = std::max(0, std::min(3, GetSel(IDC_UPDFREQ)));
    c.updateAuto      = GetCheck(IDC_UPDAUTO);
}

void SettingsPage::Save() {
    if (!form_) return;
    const std::wstring oldLanguage = config::Get().language;
    config::Update([this](Config& c) { Collect(c); });
    loadedPreset_ = 0;
    const Config c = config::Get();
    Worker().Refresh();
    jobs::FetchDiscordAssets(c.clientId);
    if (c.language != oldLanguage) {
        i18n::SetOverride(c.language);
        Localize();
    }
}

void SettingsPage::Localize() {
    if (!form_) return;
    loading_ = true;
    for (const TextRef& t : texts_) aimp::SetPropString(core_, t.control, t.prop, T(t.key));
    for (auto& kv : comboKeys_) {
        IAIMPUIControl* c = Item(kv.first);
        if (!c) continue;
        const int sel = GetSel(kv.first);
        IAIMPUIComboBox* cb = static_cast<IAIMPUIComboBox*>(c);
        cb->Clear();
        for (const char* key : kv.second) {
            if (IAIMPString* s = aimp::MakeString(core_, T(key))) {
                cb->Add(s, 0);
                s->Release();
            }
        }
        SetSel(kv.first, sel);
    }
    const int lang = GetSel(IDC_LANG);
    FillLanguages(lang > 0 && lang < (int)langCodes_.size() ? langCodes_[lang] : std::wstring());
    FillPresets(GetSel(IDC_PRESET));
    SetText(IDC_TPLSETHINT, kSetHints[tplSet_] ? T(kSetHints[tplSet_]) : std::wstring());
    SetText(IDC_ABOUTVERSION, util::Subst(T("About.Version"), AIMP_DISCORD_RPC_VERSION_W, Platform()));
    SetText(IDC_CHANGELOG, ChangelogText());
    for (int id : {IDC_CACHEINFO, IDC_ACTIONINFO, IDC_IOINFO}) SetText(id, std::wstring());
    loading_ = false;
    statusShown_ = false;   // dynamic texts: build them again
    shownCoverText_.clear();
    shownUpdate_.clear();
    previewDirty_ = true;
    for (auto& kv : chips_) {   // group tabs in the new language
        LayoutChips(kv.second);
        if (IAIMPUIControl* c = Item(kv.first)) c->Invalidate();
    }
    UpdateEnabled();   // placeholder list of the Display tab (normal / advanced)
    Refresh();
}

// ---- Templates tab: sets of texts and presets

void SettingsPage::ShowTemplateSet(int set) {
    tplSet_ = set;
    const bool was = loading_;
    loading_ = true;
    for (int f = 0; f < 4; ++f) SetText(kTemplateFields[f][1], tmpl::Pretty(tpl_[set][f]));   // nested functions on lines of their own
    SetText(IDC_TPLSETHINT, kSetHints[set] ? T(kSetHints[set]) : std::wstring());
    loading_ = was;
}

void SettingsPage::FillPresets(int select) {
    IAIMPUIControl* c = Item(IDC_PRESET);
    if (!c) return;
    const Config cfg = config::Get();
    const bool was = loading_;
    loading_ = true;
    IAIMPUIComboBox* cb = static_cast<IAIMPUIComboBox*>(c);
    cb->Clear();
    for (int i = 0; i < Config::kPresets; ++i) {
        const std::wstring& name = cfg.presets[i].name;
        const std::wstring item = std::to_wstring(i + 1) + L": " + (name.empty() ? T("Tpl.Free") : name);
        if (IAIMPString* s = aimp::MakeString(core_, item)) {
            cb->Add(s, 0);
            s->Release();
        }
    }
    if (select < 0 || select >= Config::kPresets) select = -1;
    SetSel(IDC_PRESET, select);
    SetText(IDC_PRESETNAME, select >= 0 ? cfg.presets[select].name : std::wstring());
    FillRulePresets();
    loading_ = was;
}

void SettingsPage::FillRulePresets() {
    const Config cfg = config::Get();
    const bool was = loading_;
    loading_ = true;
    for (int i = 0; i < Config::kRules; ++i) {
        IAIMPUIControl* c = Item(IDC_RULEPRESET + i);
        if (!c) continue;
        const int sel = GetSel(IDC_RULEPRESET + i);
        IAIMPUIComboBox* cb = static_cast<IAIMPUIComboBox*>(c);
        cb->Clear();
        for (int k = 0; k <= Config::kPresets; ++k) {
            const std::wstring item = k == 0 ? T("Tpl.RuleOff")
                : cfg.presets[k - 1].name.empty() ? std::to_wstring(k)   // a free place: just its number (narrow list)
                : std::to_wstring(k) + L": " + cfg.presets[k - 1].name;
            if (IAIMPString* str = aimp::MakeString(core_, item)) {
                cb->Add(str, 0);
                str->Release();
            }
        }
        SetSel(IDC_RULEPRESET + i, std::max(0, sel));
    }
    loading_ = was;
}

int SettingsPage::PresetSlot() const {
    const int sel = GetSel(IDC_PRESET);
    if (sel >= 0 && sel < Config::kPresets) return sel;
    const Config c = config::Get();
    for (int i = 0; i < Config::kPresets; ++i)
        if (c.presets[i].name.empty()) return i;
    return -1;   // all slots in use and none selected
}

void SettingsPage::SavePresetSlot() {
    const int slot = PresetSlot();
    if (slot < 0) return;
    Config page = config::Get();
    Collect(page);
    for (int f = 0; f < 4; ++f) TemplateText(page, 0, f) = tpl_[0][f];   // the Templates tab's texts
    const std::wstring name = GetText(IDC_PRESETNAME);
    config::Update([&](Config& c) {
        SavePreset(page, slot, name);
        c.presets[slot] = page.presets[slot];
        c.activePreset = slot + 1;
    });
    FillPresets(slot);
    PresetsChanged();
}

void SettingsPage::DeletePresetSlot() {
    const int slot = GetSel(IDC_PRESET);
    if (slot < 0 || slot >= Config::kPresets) return;
    config::Update([&](Config& c) {
        c.presets[slot] = Config::Preset();
        if (c.activePreset == slot + 1) c.activePreset = 0;
    });
    if (loadedPreset_ == slot + 1) loadedPreset_ = 0;
    FillPresets(slot);
    PresetsChanged();
}

void SettingsPage::LoadPresetSlot(int index) {
    Config c = config::Get();
    if (!LoadPreset(c, index)) return;
    for (int set = 0; set < 3; ++set)
        for (int f = 0; f < 4; ++f) tpl_[set][f] = TemplateText(c, set, f);
    loading_ = true;
    for (int f = 0; f < 4; ++f) SetText(kTemplateFields[f][0], tpl_[0][f]);
    SetCheck(IDC_ADVANCED, true);
    SetText(IDC_PRESETNAME, c.presets[index].name);
    loading_ = false;
    ShowTemplateSet(tplSet_);
    loadedPreset_ = index + 1;
}

// ---- export / import (Advanced tab)

#ifdef _WIN32
// The usual Windows "Save as" / "Open" dialog. AIMP's dialog service (IAIMPUIFileDialogs) showed nothing in AIMP
// on Windows, so the Windows dialog is used there (Linux: AIMP's service).
static std::wstring WindowsFileDialog(HWND page, bool save, const std::wstring& title, const std::wstring& type) {
    std::wstring filter = type + L" (*.ini)";
    filter += L'\0';
    filter += L"*.ini";
    filter += L'\0';
    filter += L'\0';
    wchar_t file[MAX_PATH * 2] = L"DiscordRPC-settings.ini";
    if (!save) file[0] = 0;
    const std::wstring dir = config::DataDir();
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = page ? GetAncestor(page, GA_ROOT) : nullptr;   // AIMP's Preferences window
    ofn.lpstrFilter = filter.c_str();
    ofn.lpstrFile = file;
    ofn.nMaxFile = (DWORD)(sizeof(file) / sizeof(file[0]));
    ofn.lpstrInitialDir = dir.c_str();
    ofn.lpstrTitle = title.c_str();
    ofn.lpstrDefExt = L"ini";
    ofn.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_EXPLORER |
                (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST | OFN_HIDEREADONLY);
    // the "Open" dialog changes AIMP's current folder despite OFN_NOCHANGEDIR: put it back afterwards
    wchar_t cwd[MAX_PATH * 2] = {0};
    const DWORD cwdLen = GetCurrentDirectoryW(MAX_PATH * 2, cwd);
    const BOOL ok = save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
    const DWORD err = ok ? 0 : CommDlgExtendedError();
    if (cwdLen && cwdLen < MAX_PATH * 2) SetCurrentDirectoryW(cwd);
    if (err) util::Log(L"File dialog failed (error %lu)", err);
    return ok ? std::wstring(file) : std::wstring();
}
#endif

std::wstring SettingsPage::AskFile(bool save) {
#ifdef _WIN32
    return WindowsFileDialog(hwnd_, save, T(save ? "Adv.ExportTitle" : "Adv.ImportTitle"), T("Adv.FileType"));
#else
    IAIMPUIFileDialogs* dlg = nullptr;
    // (some AIMP builds want no owner form for dialogs)
    if ((FAILED(ui_->CreateObject(form_, nullptr, IID_IAIMPUIFileDialogs, reinterpret_cast<void**>(&dlg))) || !dlg) &&
        (FAILED(ui_->CreateObject(nullptr, nullptr, IID_IAIMPUIFileDialogs, reinterpret_cast<void**>(&dlg))) || !dlg)) {
        util::Log(L"AIMP's file dialog is not available");
        return std::wstring();
    }
    IAIMPString* caption = aimp::MakeString(core_, T(save ? "Adv.ExportTitle" : "Adv.ImportTitle"));
    IAIMPString* filter = aimp::MakeString(core_, T("Adv.FileType") + L" (*.ini)|*.ini");
    IAIMPString* name = save ? aimp::MakeString(core_, L"DiscordRPC-settings.ini") : nullptr;   // suggested name
    HRESULT hr;
    if (save) {
        INT32 index = 0;
        hr = dlg->ExecuteSaveDialog(hwnd_, caption, filter, &name, &index);
    } else {
        hr = dlg->ExecuteOpenDialog(hwnd_, caption, filter, &name);
    }
    std::wstring path = (SUCCEEDED(hr) && name) ? aimp::StringOf(name) : std::wstring();
    for (IAIMPString* s : {caption, filter, name})
        if (s) s->Release();
    dlg->Release();
    return util::Trim(path);
#endif
}

void SettingsPage::ExportSettings() {
    std::wstring path = AskFile(true);
    if (path.empty()) return;
    if (util::FileExt(path) != L"ini") path += L".ini";
    Config c = config::Get();
    Collect(c);   // what the page shows, also changes that were not applied yet
    SetText(IDC_IOINFO, util::Subst(T(config::ExportTo(path, c) ? "Adv.Exported" : "Adv.ExportFailed"), path));
}

void SettingsPage::ImportSettings() {
    const std::wstring path = AskFile(false);
    if (path.empty()) return;
    if (!config::ImportFrom(path)) {
        SetText(IDC_IOINFO, util::Subst(T("Adv.ImportFailed"), path));
        return;
    }
    i18n::SetOverride(config::Get().language);
    Load();
    Localize();
    Worker().Refresh();
    SetText(IDC_IOINFO, util::Subst(T("Adv.Imported"), path));
}

// ---- refresh (about every 500 ms on Windows; on player events and background results on Linux)

void SettingsPage::Refresh() {
    if (!form_) return;
    TickFx();
    const PresenceStatus st = Worker().Status();
    const Snapshot s = Worker().LastSnapshot();
    const Config c = config::Get();
    if (reconnectFrom_ >= 0 && st.connects > reconnectFrom_) {   // the reconnect is done
        reconnectFrom_ = -1;
        ActionInfo("Adv.Reconnected");
        actionUntil_ = util::TickMs() + 5000;
    }
    if (actionUntil_ && util::TickMs() >= actionUntil_) {
        reconnectFrom_ = -1;
        ActionInfo(nullptr);
    }
    RefreshStatus(st, c);
    RefreshCover(st, s, c);
    RefreshImages(st);
    RefreshUpdate();
    RefreshLog();

    // live preview: new track / play state, or the progress bar moves on
    if (s.trackId != previewTrack_ || s.state != previewState_) {
        previewTrack_ = s.trackId;
        previewState_ = s.state;
        previewDirty_ = true;
    }
    const int tab = ActiveTab();
    const bool display = tab == kTabDisplay || tab == kTabTemplates || tab < 0;
    if (tab == kTabDisplay)   // the field with the text cursor: the placeholder buttons insert there
        for (int t : kDisplayTargets) if (Focused(t)) lastField_[0] = t;
    if (tab == kTabTemplates)
        for (int t : kTemplateTargets) if (Focused(t)) lastField_[1] = t;
    bool rotating = false;   // texts with variants switch while the page is open (also for the example track)
    if (display && s.state != PlayState::Playing) {
        Config shown = config::Get();
        Collect(shown);
        rotating = HasVariants(shown);
    }
    if (previewDirty_ || ((s.state == PlayState::Playing || rotating) && display)) {
        previewDirty_ = false;
        if (IAIMPUIControl* pb = Item(IDC_PREVIEW)) pb->Invalidate();
        if (IAIMPUIControl* pb = Item(IDC_TPLPREVIEW)) pb->Invalidate();
    }
}

void SettingsPage::RefreshStatus(const PresenceStatus& st, const Config& c) {
    if (statusShown_ && st == shownStatus_) return;
    statusShown_ = true;
    shownStatus_ = st;
    const std::wstring status = util::Subst(T("Gen.Status"), StatusText(st));
    SetText(IDC_STATUS, status);
    SetText(IDC_CONN, st.lastSent ? status + L"   " + util::Subst(T("Adv.LastUpdate"), util::FormatClock(st.lastSent))
                                  : status);
    const std::wstring& id = st.clientId.empty() ? c.clientId : st.clientId;   // empty before the first presence round
    SetText(IDC_TRANSPORT,
            util::Subst(T("Adv.Channel"), st.endpoint.empty() ? T("Adv.NoChannel") : util::FromUtf8(st.endpoint)) +
                L"   " + util::Subst(T("Adv.AppInUse"), id, T(id == kDefaultClientId ? "Adv.AppBuiltin" : "Adv.AppOwn")));
    previewDirty_ = true;   // user name / avatar
}

void SettingsPage::RefreshCover(const PresenceStatus& st, const Snapshot& s, const Config& c) {
    std::wstring text;
    if (!c.coverEnabled)                    text = T("Cov.Off");
    else if (s.state == PlayState::Stopped) text = T("Cov.Nothing");
    else if (st.coverSearching)             text = T("Cov.Searching");
    else if (st.coverUrl.empty())           text = T("Cov.None");
    else                                    text = util::Subst(T("Cov.Source"), SourceText(st.coverSource));
    if (text != shownCoverText_) {
        shownCoverText_ = text;
        SetText(IDC_COVERINFO, text);
    }
    const std::wstring url = util::FromUtf8(st.coverUrl);
    if (url == shownCoverUrl_) return;
    shownCoverUrl_ = url;
    SetUrl(IDC_COVERLINK, url);
    SetVisible(IDC_COVERLINK, !url.empty());
    IAIMPImage*& img = images_["cover"];
    if (img) img->Release();
    img = nullptr;
    SetImage(IDC_COVERIMG, nullptr);
    if (!url.empty()) jobs::FetchImage("cover", url, std::wstring(), 0);
    previewDirty_ = true;
}

void SettingsPage::RefreshImages(const PresenceStatus& st) {
    // the user's Discord avatar for the member list in the preview
    if (OnlyChars(st.user.id, "0123456789") && OnlyChars(st.user.avatar, "0123456789abcdef_")) {
        const std::wstring key = util::FromUtf8(st.user.id + "_" + st.user.avatar);
        if (key != userAvatarKey_) {
            userAvatarKey_ = key;
            jobs::FetchImage("user", L"https://cdn.discordapp.com/avatars/" + util::FromUtf8(st.user.id) + L"/" +
                                         util::FromUtf8(st.user.avatar) + L".png?size=64",
                             L"user_" + key + L".png", 30);
        }
    }
    for (const char* key : {"cover", "author", "user", "asset:aimp", "asset:play", "asset:pause"}) {
        std::string bytes;
        if (!jobs::TakeImage(key, bytes)) continue;
        IAIMPImage*& img = images_[key];
        if (img) img->Release();
        img = MakeImage(bytes);
        const std::string k = key;
        if (k == "cover") SetImage(IDC_COVERIMG, img);
        if (k == "author")
            if (IAIMPUIControl* a = Item(IDC_AVATAR)) a->Invalidate();
        previewDirty_ = true;
    }
}

void SettingsPage::RefreshUpdate() {
    const update::State u = update::Get();
    const Config c = config::Get();
    const std::wstring checked = c.updateLastCheck ? util::FormatDateTime(c.updateLastCheck) : std::wstring();
    std::wstring text, version = u.version;
    bool install = false;
    switch (u.phase) {
        case update::Phase::Checking:    text = T("Upd.Checking"); break;
        case update::Phase::Available:   text = util::Subst(T("Upd.Available"), u.version); install = true; break;
        case update::Phase::Downloading: text = util::Subst(T("Upd.Downloading"), u.version); break;
        case update::Phase::Opened:      text = util::Subst(T("Upd.Opened"), u.version); break;
        case update::Phase::Restarting:  text = util::Subst(T("Upd.Restarting"), u.version); break;
        case update::Phase::Installed:   text = util::Subst(T("Upd.RestartManual"), u.version); break;
        case update::Phase::Failed:      text = util::Subst(T("Upd.Failed"), u.detail); break;
        case update::Phase::UpToDate:    text = util::Subst(T("Upd.Latest"), checked); break;
        default:
            if (!c.updateLatest.empty() && util::CompareVersions(c.updateLatest, AIMP_DISCORD_RPC_VERSION_W) > 0) {
                version = c.updateLatest;   // found by an earlier check
                text = util::Subst(T("Upd.Available"), version);
                install = true;
            } else {
                text = checked.empty() ? T("Upd.Never") : util::Subst(T("Upd.Latest"), checked);
            }
    }
    const std::wstring key = text + L"|" + (install ? version : std::wstring()) + L"|" + u.detail;
    if (key == shownUpdate_) return;
    shownUpdate_ = key;
    SetText(IDC_UPDSTATUS, text);
    SetText(IDC_INSTALL, util::Subst(T("About.Install"), version));
    SetVisible(IDC_INSTALL, install);
    SetVisible(IDC_NOTES, install);
    const bool opened = u.phase == update::Phase::Opened && !u.detail.empty();
    SetUrl(IDC_PKGFOLDER, opened ? util::FileUrl(util::DirName(u.detail)) : std::wstring());
    SetVisible(IDC_PKGFOLDER, opened);
}

void SettingsPage::RefreshLog() {
    IAIMPUIControl* c = Item(IDC_LOG);
    const uint64_t seq = util::LogSeq();
    if (!c || seq == logSeq_) return;
    const size_t count = logSeq_ == 0 ? 60 : (size_t)std::min<uint64_t>(seq - logSeq_, 60);
    for (const std::wstring& line : util::RecentLog(count, &logSeq_)) {
        if (IAIMPString* s = aimp::MakeString(core_, line)) {
            static_cast<IAIMPUIMemo*>(c)->AddLine(s);
            s->Release();
        }
    }
}

// ---- live preview (Display tab)

void SettingsPage::BuildPreview(bool templatesTab) {
    Config c = config::Get();
    Collect(c);   // what the page shows, also before "Apply"
    config::Resolve(c);
    Snapshot s = Worker().LastSnapshot();
    const int set = templatesTab && c.advancedTemplates ? tplSet_ : 0;   // the set being edited is previewed
    const bool example = s.state == PlayState::Stopped || (s.track.title.empty() && s.track.fileName.empty());
    if (example) {   // nothing is playing: show an example track
        s = Snapshot();
        s.state = PlayState::Playing;
        s.position = 83;
        s.duration = 354;
        s.track.artist = L"Queen";
        s.track.title = L"Bohemian Rhapsody";
        s.track.album = L"A Night at the Opera";
        s.track.year = L"1975";
        s.track.genre = L"Rock";
        s.track.trackNumber = L"11";
        s.track.fileName = L"Queen - Bohemian Rhapsody.flac";
        s.track.playlist = L"Favourites";
        s.track.next = L"Queen - Don't Stop Me Now";
        s.track.extra = {{L"composer", L"Freddie Mercury"}, {L"playcount", L"7"}, {L"filesize", L"13.52 MB"},
                         {L"filesizebytes", L"14176256"}, {L"bitrate", L"1411"}, {L"samplerate", L"44100"},
                         {L"channels", L"2"}, {L"bitdepth", L"16"}, {L"codec", L"FLAC"}, {L"disc", L"1"},
                         {L"tracktotal", L"12"}};
    }
    if (templatesTab) {   // the rule that picks a preset for this track; the preview shows the texts being edited
        const int rule = c.advancedTemplates && c.autoPresets ? MatchingRule(c, s) : -1;
        const bool manual = !example && s.trackId && s.trackId == c.manualTrack;
        const std::wstring line = !c.autoPresets ? std::wstring()
            : manual   ? T("Tpl.RuleManual")
            : rule < 0 ? T(example ? "Tpl.RuleNoneExample" : "Tpl.RuleNone")
                       : util::Subst(T(example ? "Tpl.RuleActiveExample" : "Tpl.RuleActive"), std::to_wstring(rule + 1),
                                     c.presets[c.rules[rule].preset - 1].name);
        if (line != shownRule_) {
            shownRule_ = line;
            SetText(IDC_RULESTATUS, line);
        }
        c.autoPresets = false;
    }
    if (set == 1) {   // as if paused (and shown while paused)
        s.state = PlayState::Paused;
        c.pausedBehavior = 0;
        c.clearAfterPaused = 0;
    } else if (set == 2 && !util::IsUrl(s.track.fileName)) {   // as if a radio stream played
        if (example) {
            s.track = TrackInfo();
            s.track.artist = L"Queen";
            s.track.title = L"Don't Stop Me Now";
            s.track.album = L"Radio Example FM";
            s.track.extra = {{L"bitrate", L"128"}, {L"samplerate", L"44100"}, {L"codec", L"MP3"}};
        }
        s.track.fileName = L"https://stream.example.com/radio";
        s.position = 83;
        s.duration = 0;
        c.hideStreams = false;
    }
    const auto pausedFor = s.state == PlayState::Paused ? std::chrono::steady_clock::now() - s.stamp
                                                        : std::chrono::steady_clock::duration::zero();
    const int step = example ? (int)(util::TickMs() / ((uint64_t)std::max(5, c.rotateSeconds) * 1000))
                             : Worker().RotationStep(c);
    const ActivityTexts t = ComputeTexts(c, s, pausedFor, step);
    const PresenceStatus st = Worker().Status();

    PreviewData& d = preview_;
    d = PreviewData();
    d.hidden = t.hidden != Hidden::No;
    d.message = d.hidden ? HiddenText(t.hidden) : (example ? T("Prev.Example") : std::wstring());
    std::wstring app = c.useCustomApp ? jobs::AppName(c.clientId) : std::wstring(L"AIMP");
    if (app.empty()) app = T("Prev.YourApp");
    if (!t.name.empty()) app = util::FromUtf8(t.name);   // own name instead of the application's
    d.header = util::Subst(T(c.activityType == 0 ? "Prev.Playing" : "Prev.Listening"), app);
    d.details = util::FromUtf8(t.details);
    d.state = util::FromUtf8(t.state);
    d.largeText = util::FromUtf8(t.largeText);
    d.memberLine = c.statusDisplay == 1 ? d.state : c.statusDisplay == 2 ? d.details : d.header;
    const std::wstring user = util::FromUtf8(st.user.globalName.empty() ? st.user.name : st.user.globalName);
    d.userName = user.empty() ? T("Prev.You") : user;
    if (c.showSmallIcon && !t.smallText.empty()) d.iconTip = util::Subst(T("Prev.IconTip"), util::FromUtf8(t.smallText));
    if (!t.detailsUrl.empty()) {
        std::wstring url = util::FromUtf8(t.detailsUrl);
        for (const wchar_t* prefix : {L"https://", L"http://", L"www."})
            if (url.rfind(prefix, 0) == 0) url = url.substr(wcslen(prefix));
        d.linkTip = util::Subst(T("Prev.Link"), url);
    } else {
        d.linkTip = T("Prev.NoLink");
    }
    for (int i = 0; i < 2; ++i) d.buttons[i] = util::FromUtf8(t.buttonLabel[i]);
    if (!d.buttons[0].empty()) d.buttonsTip = T("Prev.ButtonsTip");   // Discord does not show them to oneself
    d.progress = c.showTimestamps && t.playing && c.activityType == 2;
    if (c.showTimestamps && t.playing && c.activityType == 0)
        d.elapsed = util::Subst(T("Prev.Elapsed"), util::FormatTime(t.pos));
    d.pos = t.pos;
    d.dur = t.dur;
    d.playing = t.playing;
    d.smallIcon = c.showSmallIcon;
    auto image = [this](const char* key) -> IAIMPImage* {
        auto it = images_.find(key);
        return it == images_.end() ? nullptr : it->second;
    };
    d.cover = (!example && c.coverEnabled && image("cover")) ? image("cover") : image("asset:aimp");
    d.icon = image(t.playing ? "asset:play" : "asset:pause");
    d.avatar = image("user");
}

void SettingsPage::OnDraw(int id, HCANVAS canvas, const RECT& r) {
    auto chips = chips_.find(id);
    if (chips != chips_.end()) {
        const ChipBox& b = chips->second;
        DrawChips(canvas, r, b.width, b.chips, b.hover);   // r: pixels (scaled with the DPI), the chips in design units
        return;
    }
    if (id == IDC_AVATAR) {
        auto it = images_.find("author");
        if (it == images_.end() || !it->second) return;
        DrawRoundedImage(canvas, r, it->second, 10);
        if (fxSpot_ >= 0) {
            const AvatarSpot& a = kAvatarSpots[fxSpot_];
            DrawAvatarFx(canvas, r, a.text, a.ax, a.ay, a.rise, (float)(util::TickMs() - fxStart_) / kFxMs);
        }
        return;
    }
    BuildPreview(id == IDC_TPLPREVIEW);
    DrawPreview(canvas, r, preview_);
}

// ================================================================================ placeholder buttons

bool SettingsPage::Focused(int id) const {
    INT32 v = 0;
    IAIMPUIControl* c = Item(id);
    return c && SUCCEEDED(c->GetValueAsInt32(AIMPUI_WINCONTROL_PROPID_FOCUSED, &v)) && v;
}

// what: 0 = move, 1 = button down, 2 = button up, 3 = mouse left the box. A click (down and up on the same button)
// inserts its placeholder; the button under the mouse is highlighted.
void SettingsPage::OnMouse(int id, int what, int x, int y) {
    if (id == IDC_AVATAR) {
        AvatarMouse(what, x, y);
        return;
    }
    auto it = chips_.find(id);
    if (it == chips_.end()) return;
    ChipBox& b = it->second;
    int hit = -1;
    // The mouse comes in the control's own units (those of its placement), which are not the pixels of the drawing
    // when AIMP scales the page (e.g. 150 %: drawn 645 wide, mouse 0..430). So map by the placement width.
    float unit = 1;
    TAIMPUIControlPlacement pl = {};
    if (IAIMPUIControl* c = Item(id))
        if (SUCCEEDED(c->GetPlacement(&pl)) && pl.Bounds.right > pl.Bounds.left)
            unit = b.width / (float)(pl.Bounds.right - pl.Bounds.left);
    const float dx = x * unit, dy = y * unit;
    for (size_t i = 0; what != 3 && i < b.chips.size(); ++i) {   // a little into the gaps counts too
        const Chip& c = b.chips[i];
        const float m = c.kind ? 0 : 2;
        if (dx >= c.x - m && dx < c.x + c.w + m && dy >= c.y - m && dy < c.y + c.h + m) hit = (int)i;
    }
    if (what == 1) b.pressed = hit;
    if (what == 2) {
        const int pressed = b.pressed;
        b.pressed = -1;
        if (hit >= 0 && hit == pressed) {
            if (!b.chips[(size_t)hit].kind) {
                InsertPlaceholder(id, b.chips[(size_t)hit].text);
            } else if (hit != b.group) {   // a group tab: show its placeholders
                b.group = hit;
                LayoutChips(b);
                b.hover = -1;
            }
        }
    }
    if (what == 3) b.pressed = -1;
    if (hit != b.hover) {
        b.hover = hit;
        if (IAIMPUIControl* c = Item(id)) c->Invalidate();
    }
}

// ================================================================================ About tab: boop / pat

// A click (down and up in the same area) plays the area's word, from the start again on every click.
void SettingsPage::AvatarMouse(int what, int x, int y) {
    auto img = images_.find("author");
    IAIMPUIControl* c = Item(IDC_AVATAR);
    if (img == images_.end() || !img->second || !c) return;   // nothing to click on before the picture is there
    int hit = -1;
    TAIMPUIControlPlacement pl = {};   // the mouse comes in the units of the placement (see OnMouse)
    const int w = SUCCEEDED(c->GetPlacement(&pl)) ? pl.Bounds.right - pl.Bounds.left : 0;
    const int h = pl.Bounds.bottom - pl.Bounds.top;
    if (what != 3 && w > 0 && h > 0) {
        const float fx = x / (float)w, fy = y / (float)h;
        for (int i = 0; i < (int)std::size(kAvatarSpots); ++i) {
            const AvatarSpot& a = kAvatarSpots[i];
            if (fx >= a.x0 && fx < a.x1 && fy >= a.y0 && fy < a.y1) hit = i;
        }
    }
    if (what == 1) fxPressed_ = hit;
    if (what == 2 && hit >= 0 && hit == fxPressed_) {
        fxSpot_ = hit;
        fxStart_ = util::TickMs();
        StartFx();
        c->Invalidate();
    }
    if (what >= 2) fxPressed_ = -1;
}

// next frame; the last one shows the picture alone again
void SettingsPage::TickFx() {
    if (fxSpot_ < 0) return;
    if (util::TickMs() - fxStart_ >= kFxMs) {
        fxSpot_ = -1;
        StopFx(false);
    }
    if (IAIMPUIControl* c = Item(IDC_AVATAR)) c->Invalidate();
}

// about 30 frames a second: Windows a timer on this (the main) thread, Linux a thread that asks AIMP's main thread
// for a refresh (Refresh calls TickFx)
void SettingsPage::StartFx() {
#ifdef _WIN32
    g_fxPage = this;
    if (!fxTimer_) fxTimer_ = SetTimer(nullptr, 0, 30, FxTimer);
#else
    {
        std::lock_guard<std::mutex> lk(fxMu_);
        fxRun_ = true;
    }
    fxCv_.notify_one();
    if (!fxThread_.joinable())
        fxThread_ = std::thread([this] {
            std::unique_lock<std::mutex> lk(fxMu_);
            while (!fxQuit_) {
                if (!fxRun_) {
                    fxCv_.wait(lk);
                    continue;
                }
                fxCv_.wait_for(lk, std::chrono::milliseconds(30));
                if (fxRun_ && !fxQuit_) {
                    lk.unlock();
                    NotifyUi();
                    lk.lock();
                }
            }
        });
#endif
}

void SettingsPage::StopFx(bool quit) {   // quit: the page goes away
#ifdef _WIN32
    if (fxTimer_) KillTimer(nullptr, fxTimer_);
    fxTimer_ = 0;
    if (g_fxPage == this) g_fxPage = nullptr;
#else
    {
        std::lock_guard<std::mutex> lk(fxMu_);
        fxRun_ = false;
        fxQuit_ = fxQuit_ || quit;
    }
    fxCv_.notify_one();
    if (quit && fxThread_.joinable()) fxThread_.join();
#endif
}

// Inserts a placeholder where the text cursor is: in the field that has it, else the one last clicked or typed in,
// else (at the end) the first field. A space separates it from a word before it and from the next placeholder;
// a function comes with its commas, the cursor after "(".
void SettingsPage::InsertPlaceholder(int box, const std::wstring& placeholder) {
    const bool display = box >= IDC_DISPCHIPS;
    std::vector<int> targets;
    if (display) targets.assign(std::begin(kDisplayTargets), std::end(kDisplayTargets));
    else targets.assign(std::begin(kTemplateTargets), std::end(kTemplateTargets));
    const bool rotate = placeholder == kRotate;
    auto usable = [this, rotate](int id) {
        if (rotate && !RotatesText(id)) return false;
        INT32 enabled = 1;
        IAIMPUIControl* c = Item(id);
        return c && (FAILED(c->GetValueAsInt32(AIMPUI_CONTROL_PROPID_ENABLED, &enabled)) || enabled);
    };
    int& last = lastField_[display ? 0 : 1];
    int target = 0;
    for (int t : targets) if (!target && usable(t) && Focused(t)) target = t;
    bool atEnd = false;
    if (!target && last && usable(last)) target = last;
    for (int t : targets) {
        if (target || !usable(t)) continue;
        target = t;
        atEnd = true;   // never used: the cursor of the field means nothing
    }
    IAIMPUIControl* c = Item(target);
    if (!c) return;
    last = target;

    const std::wstring text = GetText(target);
    INT32 start = (INT32)text.size(), length = 0;
    if (!atEnd) {
        if (FAILED(c->GetValueAsInt32(AIMPUI_BASEEDIT_PROPID_SELSTART, &start))) start = (INT32)text.size();
        if (FAILED(c->GetValueAsInt32(AIMPUI_BASEEDIT_PROPID_SELLENGTH, &length))) length = 0;
    }
    const size_t from = (size_t)std::max(0, std::min(start, (INT32)text.size()));
    const size_t to = from + (size_t)std::max(0, std::min(length, (INT32)(text.size() - from)));
    const wchar_t before = from > 0 ? text[from - 1] : 0, after = to < text.size() ? text[to] : 0;

    std::wstring insert = placeholder;
    size_t cursor;
    const size_t paren = placeholder.find(L'(');
    if (rotate) {   // "a || b": always a space on both sides, the cursor after it (for the next text)
        if (before && !iswspace(before)) insert = L" " + insert;
        if (!iswspace(after)) insert += L" ";
        SetText(target, text.substr(0, from) + insert + text.substr(to));
        c->SetValueAsInt32(AIMPUI_BASEEDIT_PROPID_SELSTART, (INT32)(from + insert.size()));
        c->SetValueAsInt32(AIMPUI_BASEEDIT_PROPID_SELLENGTH, 0);
        OnControlChanged(target);
        return;
    }
    if (paren != std::wstring::npos) {   // %IF(A,B,C) -> %IF(,,) with the cursor in the brackets
        insert = placeholder.substr(0, paren + 1) +
                 std::wstring((size_t)std::count(placeholder.begin(), placeholder.end(), L','), L',') + L")";
        cursor = paren + 1;
    } else {
        cursor = insert.size();
    }
    const bool link = IsLinkField(target);
    if (!link && before && (iswalnum(before) || before == L'%')) {
        insert = L" " + insert;
        ++cursor;
    }
    if (!link && paren == std::wstring::npos && !iswspace(after) && after != L',' && after != L')') {
        insert += L" ";
        ++cursor;
    }
    SetText(target, text.substr(0, from) + insert + text.substr(to));
    c->SetValueAsInt32(AIMPUI_BASEEDIT_PROPID_SELSTART, (INT32)(from + cursor));
    c->SetValueAsInt32(AIMPUI_BASEEDIT_PROPID_SELLENGTH, 0);
    OnControlChanged(target);   // like typing (AIMP may report the change itself too: handling it twice is harmless)
}
