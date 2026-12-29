#define NOMINMAX
#include <windows.h>
#include "accessibility.h"
#include <windowsx.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cmath>
#include <chrono>
#include <string>
#include <vector>
#include <unordered_map>
#include <memory>
#include <optional>
#include <algorithm>

#include "theme.h"
#include "icons.h"
#include "prompt.h"
#include "directory.h"
#include "thumbnails.h"
#include "zip_task.h"

using Microsoft::WRL::ComPtr;
using namespace fd;

namespace {

constexpr int ID_INLINE_EDIT = 5001;
constexpr UINT_PTR THUMB_TIMER = 700;
constexpr UINT_PTR TRIM_TIMER = 701;
constexpr UINT_PTR MOTION_TIMER = 702;
constexpr UINT_PTR GIF_TIMER = 703;
constexpr UINT_PTR ZIP_TIMER = 704;
constexpr UINT_PTR FILTER_TIMER = 710; // one per pane
constexpr float ToolbarHeight = 56.0f;
constexpr float FilterInset = 34.0f;
constexpr float TileHeight = 144.0f;
constexpr float CompactTileHeight = 116.0f;

// IDs are dense within one immutable directory. Even a large selection
// uses one bit per file, and the ordinary single-file path stays constant time.
class FileSelection {
    std::vector<bool> bits_;
    size_t count_ = 0;
    EntryId single_ = 0;
public:
    bool empty() const { return !count_; }
    size_t size() const { return count_; }
    EntryId Single() const { return single_; } // valid only when size() == 1
    bool Contains(EntryId id) const { return id < bits_.size() && bits_[id]; }
    void Clear() {
        if (count_ == 1) bits_[single_] = false;
        else if (count_) std::fill(bits_.begin(), bits_.end(), false);
        count_ = 0;
    }
    void Set(EntryId id, bool value) {
        if (Contains(id) == value) return;
        if (id >= bits_.size()) bits_.resize((size_t)id + 1);
        bits_[id] = value;
        if (value) ++count_; else --count_;
        if (count_ == 1)
            single_ = value ? id : (EntryId)(std::find(bits_.begin(), bits_.end(), true) - bits_.begin());
    }
    void All(const DirectoryView& view) {
        Clear();
        if (view.empty()) return;
        bits_.resize(view.total());
        if (view.visible == view.order) std::fill(bits_.begin(), bits_.end(), true);
        else for (auto id : *view.visible) bits_[id] = true;
        count_ = view.size();
        single_ = view.Id(0);
    }
};

struct TabState {
    std::wstring path;
    std::vector<std::wstring> back, forward;
    std::wstring query;
    bool recursive = true;
    bool filterPending = false;
    bool DeepSearch() const { return recursive && !query.empty(); }
    const wchar_t* SearchName() const { return recursive ? L"搜索当前文件夹及子目录" : L"筛选当前文件夹"; }
    SortSpec sort;
    float scrollY = 0;
    DirectoryView view;
    bool loading = false;
    std::wstring errorMsg;
    FileSelection selected;
    int anchorIdx = -1;
    int focusIdx = -1;

    std::wstring ParentFor(const Entry& e) const {
        return e.parentIndex ? view.results->Parent(e.parentIndex) : path;
    }
    std::wstring PathFor(const Entry& e) const {
        return e.parentIndex ? JoinPath(ParentFor(e), e.name) : JoinPath(path, e.name);
    }
    std::wstring DisplayName(const Entry& e) const {
        if (!e.parentIndex) return e.name;
        const auto& parent = ParentFor(e);
        return e.name + L"  ·  " + parent.substr(path.size() + (path.back() == L'\\' ? 0 : 1));
    }
    bool IsSelected(int row) const { return (size_t)row < view.size() && selected.Contains(view.Id(row)); }
    void ClearSelection() {
        selected.Clear();
        anchorIdx = focusIdx = -1;
    }
    void Select(int row, bool ctrl = false, bool shift = false) {
        if ((size_t)row >= view.size()) return;
        if (shift && anchorIdx >= 0) {
            selected.Clear();
            for (int i = std::min(anchorIdx, row); i <= std::max(anchorIdx, row); ++i)
                selected.Set(view.Id(i), true);
        } else {
            if (!ctrl) selected.Clear();
            const auto id = view.Id(row);
            selected.Set(id, !ctrl || !selected.Contains(id));
            anchorIdx = row;
        }
        focusIdx = row;
    }
    void ReplaceView(DirectoryView next) {
        if (view.partial && next.recursive() && view.query == next.query) {
            // Snapshots of one search are append-only before sorting.
            auto remap = [&](int row) { return (size_t)row < view.size() ? next.FindRow(view.Id(row)) : -1; };
            focusIdx = remap(focusIdx);
            anchorIdx = remap(anchorIdx);
        } else if (view.source != next.source || view.results != next.results || view.query != next.query) {
            ClearSelection();
            scrollY = 0;
        } else if (view.visible != next.visible) {
            auto remap = [&](int row) {
                return (size_t)row < view.size() ? next.FindRow(view.Id(row)) : -1;
            };
            focusIdx = remap(focusIdx);
            anchorIdx = remap(anchorIdx);
        }
        view = std::move(next);
    }
    void Release() {
        view = {};
        filterPending = false;
        loading = false;
        selected = {};
        anchorIdx = focusIdx = -1;
        scrollY = 0;
        errorMsg.clear();
    }
};

struct PaneState {
    std::vector<TabState> tabs;
    std::wstring selectOnLoad;
    int currentTab = 0;
    uint64_t revision = 0;
    bool tiles = false;
    RectF bounds{};
    RectF listRect{};
    RectF scrollTrack{};
    RectF scrollThumb{};
    float contentHeight = 0;
    float renderedRowHeight = 0;
    int renderedColumns = 1;
    RectF pathBoxRect{};
    RectF filterBoxRect{};

    TabState& tab() { return tabs[currentTab]; }
    const TabState& tab() const { return tabs[currentTab]; }
};

enum class HitKind {
    None,
    WinMin, WinMax, WinClose,
    LayoutBtn, FontDec, FontInc, ThemeDot, DarkToggle,
    SidebarToggle, SideLink, SideDrive, SidePin,
    CmdNew, CmdCut, CmdCopy, CmdPaste, CmdRename, CmdDelete, CmdExplore, CmdPreview,
    PaneTab, PaneTabClose, PaneTabsMenu, PaneNewTab, PaneViewList, PaneViewTile,
    PaneBack, PaneFwd, PaneUp, PaneRefresh,
    PaneCrumb, PaneCrumbBlank, PaneFilterBox, PaneFilterClear, PaneSearchScope,
    PaneSortCol, PaneItem, PaneScrollbar,
    SplitterV, SplitterH,
    PreviewClose, PreviewZoomOut, PreviewZoomReset, PreviewZoomIn, PreviewImage
};

struct HitZone {
    RectF rect{};
    HitKind kind = HitKind::None;
    int a = 0;
    int b = 0;
    std::wstring str;
    uint64_t revision = 0;
    int accessId = 0;

    bool SameTarget(const HitZone& other) const {
        if (kind != other.kind || a != other.a || b != other.b || str != other.str) return false;
        return (kind != HitKind::PaneItem && kind != HitKind::PaneTab && kind != HitKind::PaneTabClose)
            || revision == other.revision;
    }
};

class App {
public:
    HWND hwnd = nullptr;
    float dpi = 96.0f;
    float widthDip = 1280.0f, heightDip = 800.0f;

    // Settings / UI state
    bool dark = false;
    int themeIdx = 0;
    int textSize = 15;
    int layoutCount = 2; // 1, 2, 4
    bool showPreview = false;
    float splitV = 0.5f, splitH = 0.5f;
    int activePane = 0;
    int menuPane = -1;
    PaneState panes[4];
    struct QuickLink { Icon icon; std::wstring name, path; };
    std::vector<QuickLink> quickLinks;
    std::optional<bool> sidebarOverride;
    std::vector<std::wstring> pins;
    std::vector<DriveItem> drives;
    RectF sideRect{};
    float sideOffset = 0, sideLimit = 0;
    // Content coordinates for keyboard navigation, including off-screen links.
    struct SideGroup { float top = 0, height = 0; int count = 0; };
    SideGroup sideGroups[3]{};
    bool Pinned() const {
        const auto& path = panes[activePane].tab().path;
        return std::any_of(pins.begin(), pins.end(), [&](const auto& item) { return EqualsICase(item, path); });
    }

    // Preview state
    std::wstring previewPath;
    Entry previewEntry{};
    bool hasPreviewEntry = false;
    uint64_t previewSeq = 0;
    bool previewLoading = false;
    bool previewFailed = false;
    std::wstring previewText;
    float previewTextScroll = 0;
    DecodedImage previewPixels;
    ComPtr<ID2D1Bitmap> previewBitmap;
    ComPtr<IDWriteTextLayout> previewLayout;
    float previewTextHeight = 0;
    float previewZoom = 1.0f;
    RectF previewStageRect{};

    // Interaction state
    std::vector<HitZone> hits;
    int hoverIdx = -1;
    HWND tooltip = nullptr;
    std::wstring tipText;
    std::optional<HitZone> keyFocus;
    bool keyboardMode = false;
    ComPtr<Accessible> automation;
    std::vector<HitZone> previousHits;
    int nextAccessId = 0;
    bool draggingScroll = false;
    int dragScrollPane = -1;
    float dragScrollOffset = 0;
    bool draggingSplitV = false, draggingSplitH = false;
    RectF areaRect{};
    std::wstring lastClickedPath;
    bool minimized = false;
    bool motionPending = false;
    std::chrono::steady_clock::time_point nextMotionPaint{};

    // Inline Edit state (address or filter)
    HWND hEdit = nullptr;
    WNDPROC origEditProc = nullptr;
    HFONT hEditFont = nullptr;
    HBRUSH hEditBrush = nullptr;
    int editPane = -1;
    int editAccessId = 0;
    bool editIsFilter = false;
    std::wstring originalFilter;

    // Direct2D / DirectWrite / WIC
    ComPtr<ID2D1Factory> d2dFactory;
    ComPtr<IDWriteFactory> dwFactory;
    ComPtr<IWICImagingFactory> wicFactory;
    ComPtr<ID2D1HwndRenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<IDWriteTextFormat> fmtBody, fmtBodyBold, fmtSmall, fmtSmallBold, fmtMicro, fmtMono, fmtTitle;
    ComPtr<IDWriteRenderingParams> textParams;
    ComPtr<ID2D1LinearGradientBrush> sidebarBrush;
    Icons icons;
    ThumbCache<ComPtr<ID2D1Bitmap>> thumbBitmaps{ThumbEngine::BitmapBudget, 4096};
    std::vector<ThumbRequest> missing;
    int thumbEdge = 224;
    ComPtr<ID2D1BitmapBrush> imageBrush;
    DirectoryEngine directories;
    ThumbEngine thumbs;
    ZipTask extraction;

    Palette pal{};
    bool comInitialized = false;

    bool Init(HINSTANCE hInst, const std::wstring& shotDir, bool interactive = true) {
        comInitialized = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        if (!comInitialized ||
            FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory.GetAddressOf())) ||
            FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(dwFactory.GetAddressOf()))) ||
            FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&wicFactory)))) return false;

        pal = MakePalette(dark, themeIdx);

        dwFactory->CreateCustomRenderingParams(1.8f, 0.25f, 0.f, DWRITE_PIXEL_GEOMETRY_FLAT,
            DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC, &textParams);
        auto addQuick = [&](Icon icon, const wchar_t* name, REFKNOWNFOLDERID id) {
            auto p = GetKnownFolder(id);
            if (!p.empty()) quickLinks.push_back({icon, name, std::move(p)});
        };
        addQuick(Icon::Home, L"个人目录", FOLDERID_Profile);
        addQuick(Icon::Desktop, L"桌面", FOLDERID_Desktop);
        addQuick(Icon::Download, L"下载", FOLDERID_Downloads);
        addQuick(Icon::Document, L"文档", FOLDERID_Documents);
        addQuick(Icon::Picture, L"图片", FOLDERID_Pictures);
        addQuick(Icon::Video, L"视频", FOLDERID_Videos);
        for (auto& pane : panes) {
            pane.tabs.emplace_back();
            pane.tab().path = L"C:\\";
        }

        WNDCLASSEXW wc{ sizeof(wc) };
        wc.lpfnWndProc = StaticWndProc;
        wc.hInstance = hInst;
        wc.lpszClassName = L"FlowDeskCppMain";
        wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.style = CS_DBLCLKS;
        RegisterClassExW(&wc);

        dpi = (float)GetDpiForSystem();
        RECT area{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
        int sx = area.right - area.left, sy = area.bottom - area.top;
        int initW = std::min(sx, MulDiv(1280, (int)dpi, 96));
        int initH = std::min(sy, MulDiv(800, (int)dpi, 96));
        hwnd = CreateWindowExW(0, wc.lpszClassName, L"FlowDesk", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                               area.left + (sx - initW) / 2, area.top + (sy - initH) / 2, initW, initH,
                               nullptr, nullptr, hInst, this);
        if (!hwnd) return false;

        dpi = (float)GetDpiForWindow(hwnd);
        RECT client{};
        GetClientRect(hwnd, &client);
        widthDip = client.right * 96.f / dpi;
        heightDip = client.bottom * 96.f / dpi;
        AddClipboardFormatListener(hwnd);
        RebuildTextFormats();
        InitTooltips();
        ApplyNativeChrome();
        thumbs.Start(hwnd);
        directories.Start(hwnd);
        directories.RefreshDrives();

        for (int i = 0; i < layoutCount; ++i) ReloadPane(i);

        if (!shotDir.empty()) {
            CaptureShots(shotDir);
            return false;
        }

        if (interactive) {
            ShowWindow(hwnd, SW_SHOW);
            UpdateWindow(hwnd);
        }
        return true;
    }

    void Shutdown() {
        extraction.Stop();
        directories.Stop();
        thumbs.Stop();
        if (hEdit && IsWindow(hEdit)) CloseInlineEdit(false);
        if (IsWindow(hwnd)) DestroyWindow(hwnd);
        if (hEditBrush) { DeleteObject(hEditBrush); hEditBrush = nullptr; }
        if (hEditFont) { DeleteObject(hEditFont); hEditFont = nullptr; }
        DiscardDeviceResources();
        wicFactory.Reset();
        if (std::exchange(comInitialized, false)) CoUninitialize();
    }

    void ApplyNativeChrome() {
        BOOL dm = dark ? TRUE : FALSE;
        DwmSetWindowAttribute(hwnd, 20, &dm, sizeof(dm));
        int round = 2; // DWMWCP_ROUND
        DwmSetWindowAttribute(hwnd, 33, &round, sizeof(round));
        MARGINS m = { 0, 0, 0, 1 };
        DwmExtendFrameIntoClientArea(hwnd, &m);
    }

    void DiscardDeviceResources() {
        thumbBitmaps.Clear();
        imageBrush.Reset();
        sidebarBrush.Reset();
        previewBitmap.Reset();
        brush.Reset();
        rt.Reset();
    }

    bool EnsureRenderTarget() {
        if (rt) return true;
        RECT rc{};
        GetClientRect(hwnd, &rc);
        D2D1_SIZE_U sz = D2D1::SizeU(std::max(1L, rc.right - rc.left), std::max(1L, rc.bottom - rc.top));
        if (FAILED(d2dFactory->CreateHwndRenderTarget(
                D2D1::RenderTargetProperties(),
                // Don't block the input thread on vertical blank. Motion and
                // thumbnail invalidations are batched before entering Paint().
                D2D1::HwndRenderTargetProperties(hwnd, sz, D2D1_PRESENT_OPTIONS_IMMEDIATELY),
                &rt))) return false;
        rt->SetDpi(dpi, dpi);
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        rt->SetTextRenderingParams(textParams.Get());
        if (FAILED(rt->CreateSolidColorBrush(pal.ink, &brush))) {
            rt.Reset();
            return false;
        }
        return true;
    }

    void RebuildTextFormats() {
        auto makeFmt = [&](const wchar_t* face, float sz, DWRITE_FONT_WEIGHT w, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
            ComPtr<IDWriteTextFormat> f;
            dwFactory->CreateTextFormat(face, nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, sz, L"zh-CN", &f);
            if (f) {
                f->SetTextAlignment(align);
                f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
                ComPtr<IDWriteInlineObject> ellip;
                dwFactory->CreateEllipsisTrimmingSign(f.Get(), &ellip);
                f->SetTrimming(&trim, ellip.Get());
            }
            return f;
        };
        float base = (float)textSize;
        fmtBody      = makeFmt(L"Segoe UI", base, DWRITE_FONT_WEIGHT_NORMAL);
        fmtBodyBold  = makeFmt(L"Segoe UI", base, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtSmall     = makeFmt(L"Segoe UI", base - 1, DWRITE_FONT_WEIGHT_NORMAL);
        fmtSmallBold = makeFmt(L"Segoe UI", base - 1, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtMicro     = makeFmt(L"Segoe UI", std::max(12.f, base - 2), DWRITE_FONT_WEIGHT_NORMAL);
        fmtTitle     = makeFmt(L"Segoe UI", base + 2, DWRITE_FONT_WEIGHT_SEMI_BOLD);

        previewLayout.Reset();
        fmtMono.Reset();
        dwFactory->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                    DWRITE_FONT_STRETCH_NORMAL, base - 1.5f, L"zh-CN", &fmtMono);
        if (fmtMono) {
            fmtMono->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            fmtMono->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }
    }

    float MeasureTextW(IDWriteTextFormat* fmt, const std::wstring& s) {
        if (s.empty() || !fmt) return 0;
        ComPtr<IDWriteTextLayout> lay;
        if (FAILED(dwFactory->CreateTextLayout(s.c_str(), (UINT32)s.size(), fmt, 2000.0f, 40.0f, &lay))) return 0;
        DWRITE_TEXT_METRICS m{};
        lay->GetMetrics(&m);
        return m.widthIncludingTrailingWhitespace;
    }

    // A slot belongs to a pane, not to a tab. Switching tabs first invalidates
    // the slot and releases its old, potentially large, snapshot.
    void ReleasePane(int idx) {
        KillTimer(hwnd, FILTER_TIMER + idx);
        directories.Cancel(idx);
        panes[idx].tab().Release();
        panes[idx].selectOnLoad.clear();
        ++panes[idx].revision;
    }

    void ReloadPane(int idx) {
        if (idx < 0 || idx >= layoutCount) return;
        ReleasePane(idx);
        auto& tab = panes[idx].tab();
        tab.loading = true;
        directories.Request(idx, tab.path, {}, tab.query, tab.sort, tab.recursive);
        if (idx == activePane) UpdatePreview();
        Invalidate();
    }

    void ApplyPaneFilterSort(int idx) {
        KillTimer(hwnd, FILTER_TIMER + idx);
        if (idx >= layoutCount) return;
        auto& tab = panes[idx].tab();
        if (tab.DeepSearch() && tab.loading && !tab.filterPending) {
            directories.UpdateSearchSort(idx, tab.sort);
            Invalidate();
            return;
        }
        tab.filterPending = false;
        tab.loading = true;
        directories.Request(idx, tab.path, tab.view, tab.query, tab.sort, tab.recursive);
        Invalidate();
    }

    void FilterChanged(int idx, std::wstring_view input, bool immediate, bool scopeChanged = false) {
        auto& tab = panes[idx].tab();
        auto value = SearchText(input);
        if (tab.query != value || scopeChanged) {
            const bool scan = tab.DeepSearch() || tab.view.recursive();
            tab.query = std::move(value);
            directories.Cancel(idx);
            if (scan || tab.DeepSearch()) {
                tab.Release();
                ++panes[idx].revision;
            } else tab.ClearSelection();
            tab.loading = tab.filterPending = true;
            if (idx == activePane) UpdatePreview();
            Invalidate();
            const UINT delay = tab.DeepSearch() ? (PathIsRootW(tab.path.c_str()) ? 650 : 300) : 120;
            if (!immediate && SetTimer(hwnd, FILTER_TIMER + idx, delay, nullptr)) return;
        }
        if (tab.filterPending) ApplyPaneFilterSort(idx);
    }

    void SetSearchScope(int idx, bool deep) {
        auto& tab = panes[idx].tab();
        if (tab.recursive == deep) return;
        tab.recursive = deep;
        if (!tab.query.empty()) FilterChanged(idx, tab.query, true, true);
        Invalidate();
    }

    void DirectoryReady(int idx) {
        if (idx < 0 || idx > DirectoryEngine::Drives || idx == menuPane) return;
        auto result = directories.Take(idx);
        if (!result) return;
        if (idx == DirectoryEngine::Drives) {
            drives = std::move(result->drives);
            Invalidate();
            return;
        }
        if (idx >= layoutCount) return;
        auto& pane = panes[idx];
        auto& tab = pane.tab();
        if (result->view.recursive() && !result->view.partial && result->view.sort != tab.sort) {
            // The user clicked a header during the final sort. Reuse the complete
            // result set instead of walking the disk again.
            directories.Request(idx, tab.path, result->view, tab.query, tab.sort, true);
            return;
        }
        tab.loading = result->view.partial;
        tab.errorMsg = std::move(result->error);
        tab.ReplaceView(std::move(result->view));
        if (!pane.selectOnLoad.empty() && !tab.loading) {
            if (tab.view.source && tab.query.empty()) {
                for (size_t i = 0; i < tab.view.size(); ++i) {
                    const auto& file = (*tab.view.source)[tab.view.Id(i)];
                    if (file.folder && file.name == pane.selectOnLoad) { tab.Select((int)i); break; }
                }
            }
            pane.selectOnLoad.clear();
        }
        ++pane.revision;
        if (idx == activePane) UpdatePreview();
        RevealFocus(idx);
        Invalidate();
    }

    void NavigatePane(int idx, std::wstring path, bool recordHistory = true) {
        path = TrimTrailingSlash(path);
        if (path.empty()) return;
        auto& t = panes[idx].tab();
        if (PathIsRelativeW(path.c_str())) path = JoinPath(t.path, path);
        auto len = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
        if (!len) return;
        std::wstring full(len, L'\0');
        auto copied = GetFullPathNameW(path.c_str(), len, full.data(), nullptr);
        if (!copied || copied >= len) return;
        full.resize(copied);
        if (recordHistory && !EqualsICase(t.path, full)) {
            t.back.push_back(t.path);
            t.forward.clear();
        }
        t.path = std::move(full);
        t.query.clear();
        ReloadPane(idx);
    }

    void TravelPane(int idx, bool forward) {
        auto& t = panes[idx].tab();
        auto& src = forward ? t.forward : t.back;
        auto& dst = forward ? t.back : t.forward;
        if (src.empty()) return;
        dst.push_back(t.path);
        t.path = std::move(src.back());
        src.pop_back();
        t.query.clear();
        ReloadPane(idx);
    }

    void UpPane(int idx) {
        auto p = ParentPath(panes[idx].tab().path);
        if (!p.empty()) NavigatePane(idx, p);
    }

    void SwitchTab(int idx, int target) {
        auto& p = panes[idx];
        if (target < 0 || target >= (int)p.tabs.size()) return;
        if (p.currentTab != target) {
            ReleasePane(idx);
            p.currentTab = target;
            ReloadPane(idx);
        } else {
            UpdatePreview();
            Invalidate();
        }
    }

    void NewTab(int idx, std::wstring path) {
        auto& p = panes[idx];
        p.tabs.emplace_back();
        p.tabs.back().path = std::move(path);
        SwitchTab(idx, (int)p.tabs.size() - 1);
    }

    void CloseTab(int idx, int tabIdx) {
        auto& p = panes[idx];
        if (p.tabs.size() <= 1 || (size_t)tabIdx >= p.tabs.size()) return;
        const bool current = p.currentTab == tabIdx;
        if (current) ReleasePane(idx);
        p.tabs.erase(p.tabs.begin() + tabIdx);
        if (p.currentTab > tabIdx || p.currentTab >= (int)p.tabs.size()) --p.currentTab;
        ++p.revision;
        if (current) ReloadPane(idx);
        else { UpdatePreview(); Invalidate(); }
    }

    void SetLayout(int n) {
        const int before = layoutCount;
        layoutCount = (n == 1) ? 1 : (n == 4 ? 4 : 2);
        if (activePane >= layoutCount) activePane = 0;
        for (int i = layoutCount; i < before; ++i) ReleasePane(i);
        for (int i = before; i < layoutCount; ++i) ReloadPane(i);
        UpdatePreview();
        Invalidate();
    }

    void ToggleSidebar() {
        sidebarOverride = !sidebarOverride.value_or(!sideRect.empty());
        ShowTip(-1);
        Invalidate();
    }

    void SetTheme(bool isDark, int theme) {
        dark = isDark;
        themeIdx = std::clamp(theme, 0, ThemeCount - 1);
        sidebarBrush.Reset();
        pal = MakePalette(dark, themeIdx);
        ApplyNativeChrome();
        if (hEditBrush) { DeleteObject(hEditBrush); hEditBrush = nullptr; }
        Invalidate();
    }

    void SetTextSize(int sz) {
        textSize = std::clamp(sz, 13, 18);
        RebuildTextFormats();
        Invalidate();
    }

    std::vector<std::wstring> SelectedPaths(int idx) const {
        const auto& tab = panes[idx].tab();
        std::vector<std::wstring> paths;
        if (tab.selected.empty()) return paths;
        paths.reserve(tab.selected.size());
        if (auto e = PrimarySelection(idx)) paths.push_back(tab.PathFor(*e));
        else for (size_t row = 0; row < tab.view.size(); ++row)
            if (tab.IsSelected((int)row)) paths.push_back(tab.PathFor(tab.view[row]));
        return paths;
    }

    std::optional<Entry> PrimarySelection(int idx) const {
        const auto& t = panes[idx].tab();
        if (t.selected.size() != 1) return {};
        const auto id = t.selected.Single();
        if (id >= t.view.total()) return {};
        return t.view.ById(id);
    }

    void UpdatePreview() {
        const auto e = showPreview && !minimized ? PrimarySelection(activePane) : std::nullopt;
        auto path = e ? panes[activePane].tab().PathFor(*e) : std::wstring{};
        if (e && hasPreviewEntry && previewPath == path && previewEntry.modKey == e->modKey &&
            previewEntry.bytes == e->bytes && previewEntry.folder == e->folder) return;
        KillTimer(hwnd, GIF_TIMER);
        previewPath = std::move(path);
        hasPreviewEntry = e.has_value();
        previewEntry = e ? *e : Entry{};
        previewBitmap.Reset();
        previewPixels = {};
        previewText.clear();
        previewLayout.Reset();
        previewTextHeight = 0;
        previewTextScroll = 0;
        previewZoom = 1.0f;
        previewFailed = false;
        previewLoading = e && !e->folder && (IsImageExt(e->ext) || IsVideoExt(e->ext) || IsTextExt(e->ext));
        if (previewLoading) thumbs.SetPreview(++previewSeq, previewPath, previewEntry.ext);
        else thumbs.SetPreview(++previewSeq);
        Invalidate();
    }

    void RefreshVisiblePanes() {
        directories.RefreshDrives();
        thumbs.RetryFailures();
        for (int i = 0; i < layoutCount; ++i) ReloadPane(i);
    }

    // File actions
    static bool CanExtract(const std::optional<Entry>& file) {
        return file && !file->folder && file->ext == L".zip";
    }

    void ActionExtract(int idx, bool choose) {
        const auto entry = PrimarySelection(idx);
        if (extraction.Busy() || !CanExtract(entry)) return;
        const auto& tab = panes[idx].tab();
        auto path = tab.PathFor(*entry);
        auto parent = tab.ParentFor(*entry);
        if (choose) parent = ChooseZipParent(hwnd, parent, entry->name);
        if (parent.empty()) return;
        if (!SetTimer(hwnd, ZIP_TIMER, 120, nullptr) || !extraction.Start(idx, std::move(path), std::move(parent))) {
            KillTimer(hwnd, ZIP_TIMER);
            MessageBoxW(hwnd, L"无法启动解压任务。", L"FlowDesk", MB_OK | MB_ICONWARNING);
        }
    }

    void CheckExtraction() {
        if (menuPane >= 0) return;
        auto completed = extraction.Poll(hwnd);
        if (!completed) return;
        KillTimer(hwnd, ZIP_TIMER);
        if (completed->cancelled) return;
        if (!completed->error.empty()) {
            if (IsWindowVisible(hwnd))
                MessageBoxW(hwnd, completed->error.c_str(), L"解压失败", MB_OK | MB_ICONWARNING);
            else OutputDebugStringW(completed->error.c_str());
            return;
        }
        const int origin = extraction.pane;
        const auto selected = origin == activePane ? PrimarySelection(origin) : std::nullopt;
        const bool reveal = !hEdit && selected && panes[origin].tab().PathFor(*selected) == extraction.source;
        const auto name = ShortName(completed->folder);
        // Do not rerun whole-drive searches or change a pane the user navigated away from.
        bool shown = false;
        for (int i = 0; i < layoutCount; ++i) {
            auto& tab = panes[i].tab();
            if (!tab.query.empty() || !EqualsICase(tab.path, extraction.parent)) continue;
            ReloadPane(i);
            if (reveal && i == origin) {
                panes[i].selectOnLoad = name;
                shown = true;
            }
        }
        if (reveal && !shown) NewTab(origin, completed->folder);
        directories.RefreshDrives();
    }

    void ActionOpen(int idx) {
        const auto e = PrimarySelection(idx);
        if (!e) return;
        auto path = panes[idx].tab().PathFor(*e);
        if (e->folder) NavigatePane(idx, std::move(path));
        else OpenWithShell(hwnd, path);
    }

    bool ValidName(const std::wstring& name) {
        if (!name.empty() && name.size() <= 255 && name.back() != L'.' && name.back() != L' ' &&
            name.find_first_of(L"\\/:*?\"<>|") == std::wstring::npos &&
            std::none_of(name.begin(), name.end(), [](wchar_t c) { return c < 32; })) return true;
        MessageBoxW(hwnd, L"请输入有效的名称，不能包含路径。", L"FlowDesk", MB_OK | MB_ICONWARNING);
        return false;
    }

    void ActionNewFolder(int idx) {
        if (!panes[idx].tab().view.loaded()) return;
        std::wstring name = L"新建文件夹";
        if (!NamePrompt(NamePrompt::Action::NewFolder, pal, dark, textSize).Show(hwnd, name)) return;
        if (!ValidName(name)) return;
        std::wstring dest = JoinPath(panes[idx].tab().path, name);
        if (!CreateDirectoryW(dest.c_str(), nullptr)) {
            MessageBoxW(hwnd, L"无法创建文件夹，名称可能无效或已存在。", L"FlowDesk", MB_OK | MB_ICONWARNING);
            return;
        }
        RefreshVisiblePanes();
    }

    void ActionRename(int idx) {
        const auto e = PrimarySelection(idx);
        if (!e) return;
        const auto directory = panes[idx].tab().ParentFor(*e);
        const auto original = e->name;
        std::wstring name = original;
        if (!NamePrompt(NamePrompt::Action::Rename, pal, dark, textSize).Show(hwnd, name)) return;
        if (name.empty() || name == original || !ValidName(name)) return;
        auto source = JoinPath(directory, original);
        auto dest = JoinPath(directory, name);
        if (!MoveFileW(source.c_str(), dest.c_str())) {
            MessageBoxW(hwnd, L"重命名失败，请检查名称或文件占用状态。", L"FlowDesk", MB_OK | MB_ICONWARNING);
            return;
        }
        RefreshVisiblePanes();
    }

    void ActionDelete(int idx) {
        auto paths = SelectedPaths(idx);
        if (paths.empty()) return;
        std::wstring target = paths.size() == 1 ? L"“" + (panes[idx].tab().view.recursive() ? paths[0] : ShortName(paths[0])) + L"”" :
            L"所选的 " + std::to_wstring(paths.size()) + L" 项";
        std::wstring msg = L"删除" + target + L"？\n无法移入回收站的项目可能会被永久删除。";
        if (MessageBoxW(hwnd, msg.c_str(), L"删除确认", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
        RunShellOp(hwnd, FO_DELETE, paths, L"");
        RefreshVisiblePanes();
    }

    void ActionCopy(int idx, bool cut) {
        auto paths = SelectedPaths(idx);
        if (!paths.empty()) ClipboardSetFiles(hwnd, paths, cut);
    }

    void ActionPaste(int idx) {
        const auto& t = panes[idx].tab();
        if (t.view.loaded() && ClipboardPasteFiles(hwnd, t.path)) RefreshVisiblePanes();
    }

    // Inline Win32 EDIT for address / filter
    static LRESULT CALLBACK InlineEditProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        auto* app = (App*)GetWindowLongPtrW(h, GWLP_USERDATA);
        if (msg == WM_KEYDOWN) {
            if (app->editIsFilter && wp == 'F' && (GetKeyState(VK_CONTROL) & 0x8000)) {
                if (GetKeyState(VK_SHIFT) & 0x8000) app->SetSearchScope(app->editPane, true);
                NameEdit(h, app->panes[app->editPane].tab().SearchName());
                SendMessageW(h, EM_SETSEL, 0, -1);
                return 0;
            }
            if (wp == VK_TAB) {
                bool back = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                app->CloseInlineEdit(app->editIsFilter);
                app->StepFocus(back);
                return 0;
            }
            if (wp == VK_RETURN) { app->CloseInlineEdit(true, true, true); return 0; }
            if (wp == VK_ESCAPE) { app->CloseInlineEdit(false); return 0; }
        } else if (msg == WM_KILLFOCUS) {
            app->CloseInlineEdit(app->editIsFilter, false);
            return 0;
        }
        return CallWindowProcW(app->origEditProc, h, msg, wp, lp);
    }

    static float ScopeWidth(RectF r) { return r.w >= 228 ? 76.f : 32.f; }

    void OpenInlineEdit(int paneIdx, bool isFilter) {
        CloseInlineEdit(false);
        editPane = paneIdx;
        editIsFilter = isFilter;
        originalFilter = isFilter ? panes[paneIdx].tab().query : L"";
        const RectF& r = isFilter ? panes[paneIdx].filterBoxRect : panes[paneIdx].pathBoxRect;
        if (r.empty()) return;

        const float scale = dpi / 96.f;
        if (hEditFont) DeleteObject(hEditFont);
        hEditFont = EditFont(textSize - 1, (int)dpi);
        const int h = EditHeight(hwnd, hEditFont, MulDiv(textSize + 5, (int)dpi, 96));
        const int x = (int)std::round((r.x + (isFilter ? FilterInset : 7.f)) * scale);
        const int y = (int)std::round((r.y + r.h * .5f) * scale - h * .5f);
        const int end = (int)std::round((r.right() - (isFilter ? 34.f + ScopeWidth(r) : 7.f)) * scale);
        const int w = std::max(1, end - x);

        const std::wstring& initText = isFilter ? panes[paneIdx].tab().query : panes[paneIdx].tab().path;
        hEdit = CreateWindowExW(0, L"EDIT", initText.c_str(),
                                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                x, y, w, h, hwnd, (HMENU)(INT_PTR)ID_INLINE_EDIT, GetModuleHandleW(nullptr), nullptr);
        if (!hEdit) return;
        editAccessId = ++nextAccessId;
        NameEdit(hEdit, isFilter ? panes[paneIdx].tab().SearchName() : L"文件夹路径");
        SendMessageW(hEdit, WM_SETFONT, (WPARAM)hEditFont, TRUE);
        SendMessageW(hEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
        SetWindowLongPtrW(hEdit, GWLP_USERDATA, (LONG_PTR)this);
        origEditProc = (WNDPROC)SetWindowLongPtrW(hEdit, GWLP_WNDPROC, (LONG_PTR)InlineEditProc);
        SetFocus(hEdit);
        SendMessageW(hEdit, EM_SETSEL, 0, -1);
        Invalidate();
    }

    void CloseInlineEdit(bool commit, bool returnFocus = true, bool submitted = false) {
        if (!hEdit) return;
        HWND h = hEdit;
        int pIdx = editPane;
        bool isF = editIsFilter;
        hEdit = nullptr;
        editPane = -1;

        std::wstring text;
        int len = GetWindowTextLengthW(h);
        text.resize(len);
        GetWindowTextW(h, text.data(), len + 1);
        NameEdit(h, nullptr);
        SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)origEditProc);
        DestroyWindow(h);

        if (pIdx >= 0 && pIdx < layoutCount) {
            if (isF) {
                const auto& tab = panes[pIdx].tab();
                // Re-submitting a completed query asks the filesystem again. Do not restart
                // a search that was already started by the debounce timer.
                if (submitted && !tab.loading && !tab.query.empty() && tab.query == originalFilter &&
                    tab.query == SearchText(text)) ReloadPane(pIdx);
                else FilterChanged(pIdx, commit ? text : originalFilter, true);
            } else if (commit && !text.empty()) {
                NavigatePane(pIdx, text);
            }
        }
        if (returnFocus) SetFocus(hwnd);
        Invalidate();
    }

    // Drawing helpers
    void SetColor(D2D1_COLOR_F c) { brush->SetColor(c); }

    void FillRect(ID2D1RenderTarget* t, RectF r, D2D1_COLOR_F c, float rad = 0) {
        SetColor(c);
        if (rad > 0) t->FillRoundedRectangle(r.rounded(rad), brush.Get());
        else t->FillRectangle(r.d2d(), brush.Get());
    }

    void StrokeRect(ID2D1RenderTarget* t, RectF r, D2D1_COLOR_F c, float rad = 0, float sw = 1.0f) {
        SetColor(c);
        RectF adj = { r.x + 0.5f, r.y + 0.5f, std::max(0.0f, r.w - 1.0f), std::max(0.0f, r.h - 1.0f) };
        if (rad > 0) t->DrawRoundedRectangle(adj.rounded(rad), brush.Get(), sw);
        else t->DrawRectangle(adj.d2d(), brush.Get(), sw);
    }

    // Fill two concentric shapes. A fractional centred stroke otherwise
    // straddles pixels unevenly at 125% / 150%, especially on the focus ring.
    void EditFrame(ID2D1RenderTarget* t, RectF r, float radius, bool focused, bool hover = false) {
        float dx, dy;
        t->GetDpi(&dx, &dy);
        const float scale = dx / 96.f;
        auto snap = [scale](float value) { return std::round(value * scale) / scale; };
        RectF box{snap(r.x), snap(r.y), snap(r.right()) - snap(r.x), snap(r.bottom()) - snap(r.y)};
        const float stroke = snap(focused ? 1.5f : 1.f);
        const float rad = snap(radius);
        const auto edge = focused ? pal.accent : hover ? WithAlpha(pal.muted, .62f) : pal.lineStrong;
        FillRect(t, box, edge, rad);
        FillRect(t, box.inset(stroke, stroke), pal.card, rad - stroke);
    }

    void DrawLine(ID2D1RenderTarget* t, float x1, float y1, float x2, float y2, D2D1_COLOR_F c, float sw = 1.0f) {
        SetColor(c);
        t->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brush.Get(), sw);
    }

    void DrawTxt(ID2D1RenderTarget* t, const std::wstring& s, RectF r, IDWriteTextFormat* fmt, D2D1_COLOR_F c,
                 DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
        if (s.empty() || !fmt || r.empty()) return;
        fmt->SetTextAlignment(align);
        SetColor(c);
        t->DrawTextW(s.c_str(), (UINT32)s.size(), fmt, r.d2d(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    void DrawIcon(ID2D1RenderTarget* t, Icon icon, RectF box, D2D1_COLOR_F color,
                  float size = 19, float weight = 1.8f, float fill = 0) {
        icons.Draw(d2dFactory.Get(), t, brush.Get(), icon, box, color, size, weight, fill);
    }

    void DrawEntryIcon(ID2D1RenderTarget* t, const Entry& file, RectF box, float size) {
        Icon icon = Icon::File;
        switch (file.kind) {
        case FileKind::Folder: icon = Icon::Folder; break;
        case FileKind::Document: icon = Icon::Document; break;
        case FileKind::Image: icon = Icon::Picture; break;
        case FileKind::Video: icon = Icon::Video; break;
        case FileKind::Music: icon = Icon::Music; break;
        case FileKind::Archive: icon = Icon::Archive; break;
        case FileKind::Application: icon = Icon::Application; break;
        case FileKind::Sheet: icon = Icon::Sheet; break;
        case FileKind::Presentation: icon = Icon::Presentation; break;
        case FileKind::Code: icon = Icon::Code; break;
        case FileKind::Generic: break;
        }
        DrawIcon(t, icon, box, file.folder ? pal.folder : pal.muted, size,
                 size > 24 ? 1.25f : 1.65f, file.folder ? 0.16f : 0);
    }

    void IconButton(ID2D1RenderTarget* t, RectF rect, HitKind kind, Icon icon, bool hover,
                    int index = 0, bool on = false, float size = 19) {
        const bool pane = kind >= HitKind::PaneTab && kind <= HitKind::PaneScrollbar;
        const bool enabled = Enabled(kind, pane ? index : activePane);
        const bool danger = kind == HitKind::CmdDelete && enabled && hover;
        if (on || (hover && enabled))
            FillRect(t, rect, danger ? pal.dangerTint : on ? pal.tint : pal.hover, 8);
        auto color = danger ? pal.danger : on ? pal.accent : hover ? pal.ink : pal.sub;
        if (!enabled) color = WithAlpha(pal.muted, 0.42f);
        DrawIcon(t, icon, rect, color, size, on ? 2.f : 1.8f, on && icon == Icon::Star ? 1.f : 0.f);
        AddHit(rect, kind, index);
    }

    void DrawBrandMark(ID2D1RenderTarget* t, RectF r) {
        FillRect(t, r, pal.accent, 7);
        const auto inner = r.inset(5, 5);
        FillRect(t, {inner.x, inner.y, 6, inner.h}, pal.onAccent, 1.6f);
        FillRect(t, {inner.x + 8, inner.y, 6, 6}, pal.onAccent, 1.6f);
        FillRect(t, {inner.x + 8, inner.y + 8, 6, 6}, WithAlpha(pal.onAccent, 0.62f), 1.6f);
    }

    ID2D1Bitmap* GetOrUploadBitmap(ID2D1RenderTarget* t, const TabState& tab, const Entry& e, bool video) {
        ThumbKey key{tab.PathFor(e), e.modKey, e.bytes, thumbEdge};
        if (auto* hit = thumbBitmaps.Find(key)) return hit->Get();
        DecodedImage img;
        if (!thumbs.TakeThumb(key, img)) {
            missing.push_back({std::move(key), video});
            return nullptr;
        }
        ComPtr<ID2D1Bitmap> bmp;
        auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (FAILED(t->CreateBitmap(D2D1::SizeU(img.width, img.height), img.bgra.data(), img.width * 4, props, &bmp)))
            return nullptr;
        thumbBitmaps.Put(key, std::move(bmp), img.bgra.size());
        auto* uploaded = thumbBitmaps.Find(key);
        return uploaded ? uploaded->Get() : nullptr;
    }

    void DrawRoundedBitmap(ID2D1RenderTarget* t, ID2D1Bitmap* bmp, RectF box, float radius) {
        auto sz = bmp->GetSize();
        if (sz.width <= 0 || sz.height <= 0) return;
        float s = std::min(box.w / sz.width, box.h / sz.height);
        float dw = sz.width * s, dh = sz.height * s;
        RectF dst = { box.x + (box.w - dw) * 0.5f, box.y + (box.h - dh) * 0.5f, dw, dh };
        if (!imageBrush) t->CreateBitmapBrush(bmp, &imageBrush);
        if (!imageBrush) {
            t->DrawBitmap(bmp, dst.d2d(), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            return;
        }
        imageBrush->SetBitmap(bmp);
        imageBrush->SetTransform(D2D1::Matrix3x2F(s, 0, 0, s, dst.x, dst.y));
        t->FillRoundedRectangle(dst.rounded(radius), imageBrush.Get());
        imageBrush->SetBitmap(nullptr);
    }

    void AddHit(RectF r, HitKind k, int a = 0, int b = 0, const std::wstring& str = L"") {
        if (k == HitKind::PaneItem || k == HitKind::SideLink || k == HitKind::SideDrive) {
            // D2D clips the drawing, but hit testing must be clipped separately.
            const auto& clip = k == HitKind::PaneItem ? panes[a].listRect : sideRect;
            float top = std::max(r.y, clip.y);
            r.h = std::min(r.bottom(), clip.bottom()) - top;
            r.y = top;
            if (r.empty()) return;
        }
        hits.push_back({r, k, a, b, str, (unsigned)a < 4 ? panes[a].revision : 0});
    }

    bool Enabled(HitKind k, int idx) const {
        const auto& tab = panes[idx].tab();
        switch (k) {
        case HitKind::CmdCut: case HitKind::CmdCopy: case HitKind::CmdDelete:
            return !tab.selected.empty();
        case HitKind::CmdRename: return tab.selected.size() == 1;
        case HitKind::CmdPaste: return tab.view.loaded() && IsClipboardFormatAvailable(CF_HDROP);
        case HitKind::CmdNew: case HitKind::CmdExplore:
            return tab.view.loaded();
        case HitKind::PaneBack: return !tab.back.empty();
        case HitKind::PaneFwd: return !tab.forward.empty();
        case HitKind::PaneUp: return !ParentPath(tab.path).empty();
        case HitKind::FontDec: return textSize > 13;
        case HitKind::FontInc: return textSize < 18;
        case HitKind::PreviewZoomOut: return previewZoom > 1.f;
        case HitKind::PreviewZoomIn: return previewZoom < 8.f;
        default: return true;
        }
    }

    bool Enabled(const HitZone& h) const {
        return ValidHit(h) && Enabled(h.kind,
            h.kind >= HitKind::PaneTab && h.kind <= HitKind::PaneScrollbar ? h.a : activePane);
    }

    std::wstring Name(const HitZone& h) const {
        if (!ValidHit(h)) return {};
        switch (h.kind) {
        case HitKind::WinMin: return L"最小化";
        case HitKind::WinMax: return IsZoomed(hwnd) ? L"还原" : L"最大化";
        case HitKind::WinClose: return L"关闭窗口";
        case HitKind::LayoutBtn: return h.a == 1 ? L"单栏" : h.a == 2 ? L"双栏" : L"四格";
        case HitKind::FontDec: return L"减小字号";
        case HitKind::FontInc: return L"增大字号";
        case HitKind::ThemeDot: return Themes[std::clamp(h.a, 0, ThemeCount - 1)].name;
        case HitKind::SidebarToggle: return sideRect.empty() ? L"展开侧栏" : L"收起侧栏";
        case HitKind::DarkToggle: return dark ? L"切换到浅色模式" : L"切换到深色模式";
        case HitKind::SideLink:
            if (h.a == 0) for (const auto& q : quickLinks) if (q.path == h.str) return q.name;
            return ShortName(h.str);
        case HitKind::SideDrive:
            for (const auto& d : drives)
                if (d.root == h.str && !d.freeStr.empty()) return d.label + L"  可用 " + d.freeStr;
            return h.str;
        case HitKind::SidePin: return Pinned() ? L"取消收藏" : L"收藏当前文件夹";
        case HitKind::CmdNew: return L"新建文件夹";
        case HitKind::CmdCut: return L"剪切";
        case HitKind::CmdCopy: return L"复制";
        case HitKind::CmdPaste: return L"粘贴";
        case HitKind::CmdRename: return L"重命名";
        case HitKind::CmdDelete: return L"删除";
        case HitKind::CmdExplore: return L"在资源管理器中打开";
        case HitKind::CmdPreview: return showPreview ? L"关闭预览" : L"打开预览";
        case HitKind::PaneTab: return panes[h.a].tabs[h.b].path;
        case HitKind::PaneTabClose: return L"关闭标签页 " + ShortName(panes[h.a].tabs[h.b].path);
        case HitKind::PaneTabsMenu: return L"所有标签页";
        case HitKind::PaneNewTab: return L"新建标签页";
        case HitKind::PaneViewList: return L"详细列表";
        case HitKind::PaneViewTile: return L"缩略图";
        case HitKind::PaneBack: return L"后退";
        case HitKind::PaneFwd: return L"前进";
        case HitKind::PaneUp: return L"上一级";
        case HitKind::PaneRefresh: return L"刷新";
        case HitKind::PaneCrumb: return h.str.empty() ? L"编辑路径" : h.str;
        case HitKind::PaneCrumbBlank: return L"编辑路径";
        case HitKind::PaneFilterBox: return panes[h.a].tab().SearchName();
        case HitKind::PaneSearchScope: return panes[h.a].tab().recursive ? L"仅搜索当前文件夹" : L"包含子目录";
        case HitKind::PaneFilterClear: return L"清除筛选";
        case HitKind::PaneSortCol: return h.b == 0 ? L"按名称排序" : h.b == 1 ? L"按修改时间排序" : L"按大小排序";
        case HitKind::PaneItem: {
            const auto& tab = panes[h.a].tab();
            return tab.view.recursive() ? tab.PathFor(tab.view[h.b]) : tab.view[h.b].name;
        }
        case HitKind::PreviewClose: return L"关闭预览";
        case HitKind::PreviewZoomOut: return L"缩小";
        case HitKind::PreviewZoomReset: return L"适应窗口";
        case HitKind::PreviewZoomIn: return L"放大";
        case HitKind::PreviewImage: return previewEntry.name;
        default: return {};
        }
    }

    const wchar_t* Shortcut(const HitZone& hit) const {
        switch (hit.kind) {
        case HitKind::WinClose: return L"Alt+F4";
        case HitKind::SidebarToggle: return L"Ctrl+B";
        case HitKind::PaneNewTab: return L"Ctrl+T";
        case HitKind::PaneViewList: return L"Ctrl+1";
        case HitKind::PaneViewTile: return L"Ctrl+2";
        case HitKind::PaneBack: return L"Alt+←";
        case HitKind::PaneFwd: return L"Alt+→";
        case HitKind::PaneUp: return L"Backspace";
        case HitKind::PaneRefresh: return L"F5";
        case HitKind::PaneCrumbBlank: return L"Ctrl+L";
        case HitKind::PaneFilterBox: return L"Ctrl+F";
        case HitKind::PaneSearchScope: return panes[hit.a].tab().recursive ? L"" : L"Ctrl+Shift+F";
        case HitKind::CmdCut: return L"Ctrl+X";
        case HitKind::CmdCopy: return L"Ctrl+C";
        case HitKind::CmdPaste: return L"Ctrl+V";
        case HitKind::CmdRename: return L"F2";
        case HitKind::CmdDelete: return L"Delete";
        case HitKind::CmdNew: return L"Ctrl+Shift+N";
        case HitKind::CmdPreview: return L"Alt+P";
        case HitKind::PreviewClose: return L"Esc";
        default: return L"";
        }
    }

    void InitTooltips() {
        INITCOMMONCONTROLSEX init{sizeof(init), ICC_WIN95_CLASSES};
        InitCommonControlsEx(&init);
        tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
            WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!tooltip) return;
        TOOLINFOW info{sizeof(info)};
        info.hwnd = hwnd;
        info.uFlags = TTF_SUBCLASS;
        info.uId = 1;
        info.lpszText = tipText.data();
        SendMessageW(tooltip, TTM_ADDTOOLW, 0, (LPARAM)&info);
        SendMessageW(tooltip, TTM_SETMAXTIPWIDTH, 0, MulDiv(440, (int)dpi, 96));
    }

    RECT Pixels(RectF r) const {
        const float s = dpi / 96.f;
        return {(LONG)std::floor(r.x * s), (LONG)std::floor(r.y * s),
                (LONG)std::ceil(r.right() * s), (LONG)std::ceil(r.bottom() * s)};
    }

    void ShowTip(int index) {
        if (!tooltip || (index < 0 && tipText.empty())) return;
        SendMessageW(tooltip, TTM_POP, 0, 0);
        TOOLINFOW info{sizeof(info)};
        info.hwnd = hwnd;
        info.uId = 1;
        tipText.clear();
        if ((size_t)index < hits.size()) {
            const auto& h = hits[index];
            tipText = Name(h);
            if (h.kind == HitKind::SideLink) tipText = h.str;
            if (h.kind == HitKind::PaneFilterBox && panes[h.a].tab().view.skipped) tipText += L"（已跳过无法读取的目录）";
            if (h.kind == HitKind::PaneCrumbBlank) tipText = panes[h.a].tab().path;
            auto shortcut = Shortcut(h);
            if (*shortcut) tipText += std::wstring(L"   ") + shortcut;
            if (!tipText.empty()) info.rect = Pixels(h.rect);
        }
        info.lpszText = tipText.data();
        SendMessageW(tooltip, TTM_NEWTOOLRECTW, 0, (LPARAM)&info);
        SendMessageW(tooltip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&info);
    }

    float RowHeight() const { return (float)textSize + 22.f; }

    float RowHeight(const PaneState& p) const {
        if (!p.tiles) {
            const float ideal = RowHeight();
            if (p.listRect.empty() || p.bounds.h >= 380) return ideal;
            const float available = std::max(1.f, p.listRect.h - 8);
            const float rows = std::ceil(available / ideal);
            const float fitted = std::floor(available / rows);
            return fitted >= textSize + 14.f ? fitted : ideal;
        }
        if (p.listRect.empty()) return TileHeight;
        // Fit the last row (including its filenames) if shrinking the artwork
        // slightly is enough. A very short pane can always show at least one row.
        const float height = std::max(76.f, p.listRect.h - 10);
        const float rows = std::ceil(height / TileHeight);
        const float fitted = height / rows;
        return rows == 1 || fitted >= CompactTileHeight ? fitted : TileHeight;
    }

    int Columns(const PaneState& p) const {
        return p.tiles ? std::max(1, (int)((p.listRect.w - 22.0f) / 132.0f)) : 1;
    }

    void RevealFocus(int idx) {
        auto& p = panes[idx];
        auto& t = p.tab();
        if ((size_t)t.focusIdx >= t.view.size() || p.listRect.empty()) return;
        const float rowH = RowHeight(p);
        const int row = t.focusIdx / Columns(p);
        const float top = row * rowH;
        if (top < t.scrollY) t.scrollY = top;
        else if (top + rowH + (p.tiles ? 6.f : 4.f) > t.scrollY + p.listRect.h) {
            // Align programmatic scrolling to whole rows. Otherwise the tail of
            // the previous filename can peek out just below the column headers.
            const float space = p.listRect.h - (p.tiles ? 10.f : 8.f);
            const int fit = std::max(1, (int)std::floor(space / rowH + 0.001f));
            t.scrollY = std::max(0, row + 1 - fit) * rowH;
        }
    }

    void SetTiles(int idx, bool tiles) {
        panes[idx].tiles = tiles;
        UpdatePreview();
        Invalidate();
    }

    // Reflow only after the new list rectangle is known. Expanding the sidebar,
    // opening the inspector or changing font size can all change the column count.
    void LayoutRows(int idx, RectF list) {
        auto& p = panes[idx];
        auto& tab = p.tab();
        const float oldHeight = p.listRect.h;
        const float oldRow = p.renderedRowHeight;
        const int oldCols = p.renderedColumns;
        p.listRect = list;
        const float row = RowHeight(p);
        const int cols = Columns(p);
        p.renderedRowHeight = row;
        p.renderedColumns = cols;
        p.contentHeight = ((tab.view.size() + cols - 1) / cols) * row + (p.tiles ? 10 : 8);
        if (oldRow > 0 && (row != oldRow || cols != oldCols || list.h != oldHeight)) {
            const float focusY = (tab.focusIdx / oldCols) * oldRow;
            const bool focused = tab.focusIdx >= 0 && focusY < tab.scrollY + oldHeight &&
                                 focusY + oldRow > tab.scrollY;
            const float top = tab.scrollY / oldRow;
            const int first = (int)top * oldCols;
            tab.scrollY = (first / cols + (top - std::floor(top))) * row;
            if (focused) RevealFocus(idx);
        }
        ClampScroll(idx);
    }

    void ClampScroll(int idx) {
        auto& p = panes[idx];
        auto& t = p.tab();
        float viewH = std::max(1.0f, p.listRect.h);
        float maxScroll = std::max(0.0f, p.contentHeight - viewH);
        t.scrollY = std::clamp(t.scrollY, 0.0f, maxScroll);
    }

    void DrawWorkspace(ID2D1RenderTarget* t, float width, float height, float sideW) {
        t->Clear(pal.card);
        if (sideW <= 0) return;
        if (!sidebarBrush) {
            D2D1_GRADIENT_STOP stops[] = {{0, pal.sidebarTop}, {1, pal.sidebarBottom}};
            ComPtr<ID2D1GradientStopCollection> colors;
            if (SUCCEEDED(t->CreateGradientStopCollection(stops, 2, &colors))) {
                t->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(
                    {0, 0}, {0, height}), colors.Get(), &sidebarBrush);
            }
        }
        const RectF background{0, 0, sideW + 18, height};
        if (sidebarBrush) {
            sidebarBrush->SetEndPoint({0, height});
            t->FillRectangle(background.d2d(), sidebarBrush.Get());
        } else FillRect(t, background, pal.sidebarTop);

        // A single white (or charcoal) canvas. Extend the right corners outside the client area.
        const RectF canvas{sideW, 0, width - sideW + 18, height};
        FillRect(t, canvas, pal.card, 16);
        StrokeRect(t, {sideW - 1, -1, canvas.w + 1, height + 2}, WithAlpha(pal.ink, 0.055f), 17);
    }

    template<typename Hover, typename PathHover>
    void RenderSidebar(ID2D1RenderTarget* t, float w, float h, Hover& hover, PathHover& pathHover) {
        sideRect = {};
        if (w <= 0) return;
        DrawBrandMark(t, {19, 16, 24, 24});
        DrawTxt(t, L"FlowDesk", {53, 0, w - 103, ToolbarHeight}, fmtTitle.Get(), pal.ink);
        IconButton(t, {w - 44, 12, 32, 32}, HitKind::SidebarToggle, Icon::Sidebar,
                   hover(HitKind::SidebarToggle), 0, false, 20);

        const bool compact = h < 640;
        const float linkH = compact ? std::max(32.f, textSize + 16.f) : textSize + 23.f;
        const float driveH = linkH + (compact ? 10 : 14);
        const float headingH = compact ? 26.f : 30.f;
        const float gap = compact ? 10.f : 16.f;
        const float inset = compact ? 8.f : 10.f;
        const float footerH = 62;
        sideRect = {0, ToolbarHeight, w, h - ToolbarHeight - footerH};
        const float needed = inset + headingH + linkH * quickLinks.size() +
            (pins.empty() ? 0 : (gap + headingH + linkH * pins.size())) +
            (drives.empty() ? 0 : (gap + headingH + driveH * drives.size())) + inset;
        sideGroups[0] = {inset + headingH, linkH, (int)quickLinks.size()};
        sideGroups[1] = {sideGroups[0].top + linkH * quickLinks.size() + gap + headingH,
                         linkH, (int)pins.size()};
        sideGroups[2] = {needed - inset - driveH * drives.size(), driveH, (int)drives.size()};
        sideLimit = std::max(0.f, needed - sideRect.h);
        sideOffset = std::clamp(sideOffset, 0.f, sideLimit);
        t->PushAxisAlignedClip(sideRect.d2d(), D2D1_ANTIALIAS_MODE_ALIASED);
        float y = sideRect.y + inset - sideOffset;
        const auto& location = panes[activePane].tab().path;
        auto section = [&](const wchar_t* title) {
            DrawTxt(t, title, {22, y, w - 36, headingH}, fmtMicro.Get(), pal.muted);
            y += headingH;
        };
        int sideIndex = 0;
        auto backdrop = [&](RectF r, const std::wstring& path, HitKind kind, int group) {
            bool match = EqualsICase(location, path);
            if (match) FillRect(t, r, WithAlpha(pal.accent, dark ? 0.115f : 0.085f), 9);
            else if (pathHover(kind, group, path)) FillRect(t, r, pal.hover, 9);
            AddHit(r, kind, group, sideIndex, path);
            return match;
        };
        auto link = [&](Icon icon, const std::wstring& name, const std::wstring& path, int group = 0) {
            const RectF r{10, y + 1, w - 20, linkH - 2};
            y += linkH;
            ++sideIndex;
            if (r.bottom() <= sideRect.y || r.y >= sideRect.bottom()) return;
            bool match = backdrop(r, path, HitKind::SideLink, group);
            DrawIcon(t, icon, {r.x + 10, r.y, 22, r.h}, match ? pal.accent : pal.sub, 19);
            DrawTxt(t, name, {r.x + 42, r.y, r.w - 54, r.h},
                    match ? fmtBodyBold.Get() : fmtBody.Get(), match ? pal.accent : pal.ink);
        };

        section(L"快速访问");
        for (const auto& q : quickLinks) link(q.icon, q.name, q.path);
        if (!pins.empty()) {
            y += gap;
            section(L"收藏");
            for (const auto& pin : pins) link(Icon::Folder, ShortName(pin), pin, 1);
        }
        if (!drives.empty()) {
            y += gap;
            section(L"驱动器");
        }
        for (const auto& d : drives) {
            RectF r{10, y + 1, w - 20, driveH - 2};
            y += driveH;
            ++sideIndex;
            if (r.bottom() <= sideRect.y || r.y >= sideRect.bottom()) continue;
            bool match = backdrop(r, d.root, HitKind::SideDrive, 0);
            const auto color = match ? pal.accent : pal.sub;
            DrawIcon(t, Icon::Drive, {r.x + 10, r.y + 3, 22, r.h - 18}, color, 19);
            float labelW = textSize * 4.1f;
            DrawTxt(t, d.label, {r.x + 42, r.y + 3, labelW, r.h - 18},
                    match ? fmtBodyBold.Get() : fmtBody.Get(), match ? pal.accent : pal.ink);
            DrawTxt(t, d.freeStr, {r.x + 42 + labelW, r.y + 3, r.w - 54 - labelW, r.h - 18},
                    fmtMicro.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_TRAILING);
            if (!d.freeStr.empty()) {
                RectF track{r.x + 42, r.bottom() - 12, r.w - 54, 3};
                FillRect(t, track, WithAlpha(pal.ink, 0.1f), 1.5f);
                track.w = std::clamp(track.w * d.usedRatio, 3.f, track.w);
                FillRect(t, track, d.usedRatio > 0.88f ? pal.danger : WithAlpha(color, 0.76f), 1.5f);
            }
        }
        t->PopAxisAlignedClip();
        if (sideLimit > 0) {
            const float thumbH = sideRect.h * sideRect.h / needed;
            float top = sideRect.y + (sideRect.h - thumbH) * sideOffset / sideLimit;
            FillRect(t, {w - 5, top, 3, thumbH}, WithAlpha(pal.muted, 0.35f), 1.5f);
        }

        // Keep appearance controls accessible when the list of pinned folders scrolls.
        float fy = h - footerH;
        DrawLine(t, 17, fy + 0.5f, w - 17, fy + 0.5f, WithAlpha(pal.ink, 0.09f));
        float x = (w - 200) * 0.5f;
        auto fontButton = [&](HitKind kind, const wchar_t* label) {
            RectF r{x, fy + 15, 28, 32};
            bool enabled = Enabled(kind, activePane);
            if (enabled && hover(kind)) FillRect(t, r, pal.hover, 7);
            DrawTxt(t, label, r, fmtSmallBold.Get(), enabled ? pal.sub : WithAlpha(pal.muted, 0.45f),
                    DWRITE_TEXT_ALIGNMENT_CENTER);
            AddHit(r, kind);
            x += r.w;
        };
        fontButton(HitKind::FontDec, L"A−");
        DrawTxt(t, std::to_wstring(textSize), {x, fy + 15, 22, 32},
                fmtSmall.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
        x += 22;
        fontButton(HitKind::FontInc, L"A+");
        x += 3;
        for (int k = 0; k < ThemeCount; ++k) {
            RectF r{x, fy + 15, 22, 32};
            bool on = k == themeIdx;
            if (hover(HitKind::ThemeDot, k)) FillRect(t, r, pal.hover, 8);
            auto color = pal.themeDots[k];
            const float radius = on ? 8.f : 5.5f;
            FillRect(t, {x + 11 - radius, r.y + 16 - radius, radius * 2, radius * 2},
                     WithAlpha(color, on ? 1.f : 0.76f), radius);
            if (on) DrawIcon(t, Icon::Check, r, pal.onAccent, 11, 3);
            AddHit(r, HitKind::ThemeDot, k);
            x += r.w;
        }
        IconButton(t, {x + 3, fy + 15, 30, 32}, HitKind::DarkToggle,
                   dark ? Icon::Sun : Icon::Moon, hover(HitKind::DarkToggle));
    }

    template<typename Hover>
    void RenderToolbar(ID2D1RenderTarget* t, float sideW, float width, Hover& hover) {
        const bool compact = width - sideW < 800;
        const float button = compact ? 32.f : 36.f;
        float x = sideW + (compact ? 12 : 18);
        if (sideW == 0) {
            IconButton(t, {x, 11, 34, 34}, HitKind::SidebarToggle, Icon::Sidebar,
                       hover(HitKind::SidebarToggle), 0, false, 20);
            x += 44;
        }

        auto cmd = [&](HitKind kind, Icon icon, bool on = false) {
            IconButton(t, {x, 11, button, 34}, kind, icon, hover(kind), 0, on);
            x += button;
        };
        cmd(HitKind::CmdNew, Icon::FolderPlus);
        cmd(HitKind::CmdCut, Icon::Cut);
        cmd(HitKind::CmdCopy, Icon::Copy);
        cmd(HitKind::CmdPaste, Icon::Paste);
        if (!compact) {
            DrawLine(t, x + 7.5f, 19, x + 7.5f, 37, pal.lineStrong);
            x += 15;
        }
        cmd(HitKind::CmdRename, Icon::Rename);
        cmd(HitKind::CmdDelete, Icon::Trash);

        const float captionW = compact ? 36.f : 42.f;
        const float captionX = width - 3 * captionW - 5;
        const float previewW = compact ? button : 76.f;
        const float switchW = compact ? 94.f : 108.f;
        const float right = captionX - (compact ? 6 : 12);
        const float previewX = right - previewW;
        const float switchX = previewX - switchW - (compact ? 6 : 10);
        x = switchX - 2 * button - (compact ? 6 : 12);
        cmd(HitKind::SidePin, Icon::Star, Pinned());
        cmd(HitKind::CmdExplore, Icon::External);

        // The active layout has both a raised surface and a heavier glyph.
        RectF group{switchX, 11, switchW, 34};
        FillRect(t, group, pal.surface, 10);
        const float segmentW = (switchW - 6) / 3;
        auto layout = [&](int i, int count, Icon icon) {
            RectF r{group.x + 3 + segmentW * i, group.y + 3, segmentW, 28};
            const bool current = count == layoutCount;
            if (current) {
                FillRect(t, {r.x, r.y + 1, r.w, r.h}, WithAlpha(pal.ink, 0.08f), 8);
                FillRect(t, r, dark ? pal.lineStrong : pal.card, 8);
                StrokeRect(t, r, WithAlpha(pal.ink, 0.07f), 8);
            } else if (hover(HitKind::LayoutBtn, count)) FillRect(t, r, pal.hover, 7);
            DrawIcon(t, icon, r, current ? pal.accent : pal.muted, 19, current ? 2.f : 1.7f);
            AddHit(r, HitKind::LayoutBtn, count);
        };
        layout(0, 1, Icon::Single);
        layout(1, 2, Icon::Split);
        layout(2, 4, Icon::Quad);

        const RectF preview{previewX, 11, previewW, 34};
        if (compact) {
            IconButton(t, preview, HitKind::CmdPreview, Icon::Preview, hover(HitKind::CmdPreview), 0, showPreview);
        } else {
            if (showPreview || hover(HitKind::CmdPreview))
                FillRect(t, preview, showPreview ? pal.tint : pal.hover, 10);
            StrokeRect(t, preview, showPreview ? WithAlpha(pal.accent, 0.15f) : pal.lineStrong, 10);
            auto color = showPreview ? pal.accent : pal.sub;
            DrawIcon(t, Icon::Preview, {preview.x + 10, 11, 19, 34}, color);
            DrawTxt(t, L"预览", {preview.x + 31, 11, 38, 34}, fmtSmall.Get(), color, DWRITE_TEXT_ALIGNMENT_CENTER);
            AddHit(preview, HitKind::CmdPreview);
        }

        if (!compact) DrawLine(t, right + 10.5f, 18, right + 10.5f, 38, pal.line);
        x = captionX;
        auto caption = [&](HitKind k, Icon icon) {
            RectF r{x, 10, captionW, 36};
            const bool close = k == HitKind::WinClose && hover(k);
            if (hover(k)) FillRect(t, r, close ? Hex(0xCD303A) : pal.hover, 8);
            DrawIcon(t, icon, r, close ? Hex(0xFFFFFF) : pal.sub, 17, 1.65f);
            // At a screen edge the window controls should still be clickable.
            AddHit({x, 0, captionW + (k == HitKind::WinClose ? 5 : 0), r.bottom()}, k);
            x += captionW;
        };
        caption(HitKind::WinMin, Icon::Minus);
        caption(HitKind::WinMax, IsZoomed(hwnd) ? Icon::Restore : Icon::Maximize);
        caption(HitKind::WinClose, Icon::Close);
        DrawLine(t, sideW, ToolbarHeight - 0.5f, width, ToolbarHeight - 0.5f, pal.line);
    }

    // Master Layout + Render
    void Render(ID2D1RenderTarget* t, float W, float H) {
        missing.clear();

        // Preserve hover identity across frames
        HitKind hovKind = HitKind::None;
        int hovA = 0, hovB = 0;
        std::wstring hovStr;
        if (hoverIdx >= 0 && hoverIdx < (int)hits.size()) {
            hovKind = hits[hoverIdx].kind;
            hovA = hits[hoverIdx].a;
            hovB = hits[hoverIdx].b;
            hovStr = hits[hoverIdx].str;
        }
        auto isHov = [&](HitKind k, int a = 0, int b = 0) { return hovKind == k && hovA == a && hovB == b; };
        auto isHovS = [&](HitKind k, int a, const std::wstring& s) { return hovKind == k && hovA == a && EqualsICase(hovStr, s); };

        if (automation) previousHits.swap(hits);
        hits.clear();
        const bool autoSide = !showPreview || layoutCount == 1 || W >= 1060;
        const float sideW = sidebarOverride.value_or(autoSide)
            ? std::clamp(std::round(W * 0.19f), 212.f, 266.f) : 0.f;
        DrawWorkspace(t, W, H, sideW);
        RenderSidebar(t, sideW, H, isHov, isHovS);
        RenderToolbar(t, sideW, W, isHov);

        const float stageY = ToolbarHeight;
        const float stageH = H - stageY;
        const float inspW = showPreview ? std::clamp(std::round(W * 0.26f), 264.f, 424.f) : 0;
        areaRect = {sideW, stageY, W - sideW - inspW, stageH};

        // Bound actual uploads on wide displays: one screen of square thumbnails
        // must fit the bitmap cache, otherwise every repaint would re-decode them.
        const int maxVisible = std::max(1, (int)(areaRect.w / 132.0f)) *
                               std::max(1, (int)(areaRect.h / CompactTileHeight) + (layoutCount == 4 ? 4 : 2));
        thumbEdge = std::min(224, (int)std::sqrt(ThumbEngine::BitmapBudget / (4.0 * maxVisible)));
        thumbEdge = std::max(32, thumbEdge / 16 * 16);

        auto split = [](float extent, float ratio, float minimum) {
            const float half = std::max(0.f, extent / 2.f);
            const float bound = std::min(minimum, half);
            return std::clamp(extent * ratio, bound, std::max(bound, extent - bound));
        };
        if (layoutCount == 1) {
            panes[0].bounds = areaRect;
            RenderPane(t, 0, isHov);
        } else {
            constexpr float gap = 8;
            const float w0 = std::round(split(areaRect.w - gap, splitV, 260));
            const float h0 = layoutCount == 4 ? std::round(split(areaRect.h - gap, splitH, 216)) : areaRect.h;
            const float sx = areaRect.x + w0;
            const float sy = areaRect.y + h0;
            panes[0].bounds = {areaRect.x, areaRect.y, w0, h0};
            panes[1].bounds = {sx + gap, areaRect.y, areaRect.w - gap - w0, h0};
            auto divider = [&](RectF r, HitKind kind, bool moving) {
                bool hot = moving || isHov(kind);
                auto c = hot ? WithAlpha(pal.accent, moving ? 0.58f : 0.32f) : pal.line;
                if (kind == HitKind::SplitterV)
                    DrawLine(t, r.x + 3.5f, r.y, r.x + 3.5f, r.bottom(), c, hot ? 2.f : 1.f);
                else DrawLine(t, r.x, r.y + 3.5f, r.right(), r.y + 3.5f, c, hot ? 2.f : 1.f);
                AddHit(r, kind);
            };
            divider({sx, areaRect.y, gap, areaRect.h}, HitKind::SplitterV, draggingSplitV);
            if (layoutCount == 4) {
                panes[2].bounds = {areaRect.x, sy + gap, w0, areaRect.h - gap - h0};
                panes[3].bounds = {sx + gap, sy + gap, areaRect.w - gap - w0, areaRect.h - gap - h0};
                divider({areaRect.x, sy, areaRect.w, gap}, HitKind::SplitterH, draggingSplitH);
            }
            for (int i = 0; i < layoutCount; ++i) RenderPane(t, i, isHov);
        }
        if (showPreview) RenderInspector(t, {areaRect.right(), stageY, inspW, stageH}, isHov);

        if (!minimized) thumbs.SetVisible(missing);

        if (keyboardMode && GetFocus() == hwnd) {
            auto focus = std::find_if(hits.begin(), hits.end(), [&](const auto& h) { return IsFocused(h); });
            if (focus != hits.end()) {
                auto r = focus->rect;
                if (r.w > 3 && r.h > 3)
                    StrokeRect(t, {r.x + 1, r.y + 1, r.w - 2, r.h - 2}, pal.accent, 5, 2);
            } else keyFocus.reset();
        }

        // Re-sync hoverIdx cleanly
        hoverIdx = -1;
        if (hovKind != HitKind::None) {
            for (int i = (int)hits.size() - 1; i >= 0; --i) {
                if (hits[i].kind == hovKind && hits[i].a == hovA && hits[i].b == hovB && EqualsICase(hits[i].str, hovStr)) {
                    hoverIdx = i;
                    break;
                }
            }
        }
    }

    template<typename Hover>
    void RenderFilter(ID2D1RenderTarget* t, int idx, Hover& hover) {
        const auto& p = panes[idx];
        const auto& tab = p.tab();
        const auto r = p.filterBoxRect;
        const bool editing = hEdit && editPane == idx && editIsFilter;
        const bool filtered = !tab.query.empty();
        EditFrame(t, r, r.h * .34f, editing, hover(HitKind::PaneFilterBox, idx));
        DrawIcon(t, Icon::Search, {r.x + 10, r.y, 18, r.h}, editing || filtered ? pal.accent : pal.muted, 18);

        float scopeW = ScopeWidth(r);
        RectF scope{r.right() - scopeW - 4, r.y + (r.h - 26) / 2, scopeW, 26};
        if (tab.recursive || hover(HitKind::PaneSearchScope, idx))
            FillRect(t, scope, tab.recursive ? pal.tint : pal.hover, 10);
        auto color = tab.recursive ? pal.accent : pal.muted;
        DrawIcon(t, tab.recursive ? Icon::Check : Icon::Folder,
                 {scope.x + (scopeW > 32 ? 5 : 7), scope.y, 18, scope.h}, color, 16);
        if (scopeW > 32)
            DrawTxt(t, L"子目录", {scope.x + 24, scope.y, scope.w - 26, scope.h}, fmtMicro.Get(), color);
        AddHit(scope, HitKind::PaneSearchScope, idx);
        if (!editing) {
            float right = scope.x - (filtered ? 32 : 6);
            const float start = r.x + FilterInset;
            {
                std::wstring info = tab.loading ? L"搜索中…" : tab.selected.empty()
                    ? std::to_wstring(tab.view.size()) + L" 项"
                    : L"已选 " + std::to_wstring(tab.selected.size()) + L" / " + std::to_wstring(tab.view.size());
                float countW = std::ceil(MeasureTextW(fmtMicro.Get(), info)) + 2;
                if (right - start - countW < 65 && !tab.selected.empty()) {
                    info = L"已选 " + std::to_wstring(tab.selected.size());
                    countW = std::ceil(MeasureTextW(fmtMicro.Get(), info)) + 2;
                }
                if (right - start - countW >= 48) {
                    DrawTxt(t, info, {right - countW, r.y, countW, r.h},
                            fmtMicro.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_TRAILING);
                    right -= countW + 12;
                }
            }
            DrawTxt(t, filtered ? tab.query : (right - start < 78 ? L"搜索" : L"搜索文件"),
                    {start, r.y, right - start, r.h}, fmtSmall.Get(), filtered ? pal.ink : pal.muted);
            AddHit({r.x, r.y, scope.x - r.x - (filtered ? 30 : 0), r.h}, HitKind::PaneFilterBox, idx);
        }
        if (filtered) {
            RectF clear{scope.x - 29, r.y + (r.h - 26) / 2, 26, 26};
            IconButton(t, clear, HitKind::PaneFilterClear, Icon::Close, hover(HitKind::PaneFilterClear, idx), idx, false, 15);
        }
    }

    template<typename F1>
    void RenderPane(ID2D1RenderTarget* t, int idx, F1&& isHov) {
        auto& p = panes[idx];
        auto& tab = p.tab();
        bool isAct = (idx == activePane);
        RectF r = p.bounds;

        const bool compact = r.h < 380;
        const bool narrow = r.w < 365;
        const float pad = narrow ? 8.f : 14.f;
        const float buttonW = narrow ? 26.f : 30.f;
        const float buttonH = compact ? 28.f : 32.f;
        float y = r.y + (compact ? 4 : 10);
        float tx = r.x + pad;
        const float viewX = r.right() - pad - 2 * buttonW;
        const bool multiple = p.tabs.size() > 1;
        auto tabWidth = [&](int i) {
            const bool current = i == p.currentTab;
            const auto label = ShortName(p.tabs[i].path);
            float width = std::min(multiple ? 130.f : 290.f,
                MeasureTextW(current ? fmtBodyBold.Get() : fmtBody.Get(), label));
            return std::ceil(width) + (current ? 38 : 16) + (multiple ? 24 : 0);
        };
        const float controlsX = viewX - 6 - buttonW;
        float naturalWidth = 0;
        for (int i = 0; i < (int)p.tabs.size() && tx + naturalWidth <= controlsX; ++i)
            naturalWidth += tabWidth(i) + 4;
        const bool overflow = multiple && tx + naturalWidth > controlsX;
        const float maxTabsRight = controlsX - (overflow ? buttonW : 0);
        int firstTab = 0;
        if (overflow) {
            firstTab = p.currentTab;
            float left = maxTabsRight - tx - tabWidth(firstTab);
            while (firstTab > 0 && left >= tabWidth(firstTab - 1) + 4)
                left -= tabWidth(--firstTab) + 4;
        }
        for (int i = firstTab; i < (int)p.tabs.size(); ++i) {
            const bool cur = i == p.currentTab;
            const auto label = ShortName(p.tabs[i].path);
            const float tw = std::min(tabWidth(i), maxTabsRight - tx);
            if (tw < (multiple ? 52 : 38)) break;
            const RectF tr{tx, y, tw, buttonH};
            const bool active = cur && isAct;
            if (active && (layoutCount > 1 || multiple)) FillRect(t, tr, pal.tint, 9);
            else if ((cur && multiple) || isHov(HitKind::PaneTab, idx, i)) FillRect(t, tr, pal.hover, 9);
            float textX = tx + 8;
            if (cur && tw >= (multiple ? 68 : 48)) {
                const auto icon = p.tabs[i].path.size() == 3 ? Icon::Drive : Icon::Folder;
                DrawIcon(t, icon, {textX, y, 18, tr.h}, active ? pal.accent : pal.muted, 18, 1.75f,
                         active && icon == Icon::Folder ? 0.85f : 0);
                textX += 23;
            }
            const float endX = tr.right() - (multiple ? 26 : 7);
            DrawTxt(t, label, {textX, y, endX - textX, tr.h}, cur ? fmtBodyBold.Get() : fmtBody.Get(),
                    active ? pal.accent : cur ? pal.ink : pal.sub);
            AddHit({tr.x, tr.y, tr.w - (multiple ? 25 : 0), tr.h}, HitKind::PaneTab, idx, i);
            if (multiple) {
                RectF close{tr.right() - 25, y + (tr.h - 22) * 0.5f, 22, 22};
                if (isHov(HitKind::PaneTabClose, idx, i)) FillRect(t, close, pal.hover, 6);
                DrawIcon(t, Icon::Close, close, pal.sub, 14, 2);
                AddHit(close, HitKind::PaneTabClose, idx, i);
            }
            tx += tw + 4;
            if (i >= p.currentTab && tx + 52 > maxTabsRight) break;
        }
        auto tool = [&](float x, HitKind kind, Icon icon, bool on = false) {
            IconButton(t, {x, y, buttonW, buttonH}, kind, icon, isHov(kind, idx), idx, on, 18);
        };
        tx = std::min(tx, maxTabsRight);
        tool(tx, HitKind::PaneNewTab, Icon::Plus);
        if (overflow) tool(tx + buttonW, HitKind::PaneTabsMenu, Icon::Down);
        tool(viewX, HitKind::PaneViewList, Icon::List, !p.tiles);
        tool(viewX + buttonW, HitKind::PaneViewTile, Icon::Grid, p.tiles);

        y += buttonH + (compact ? 2 : 5);
        float nx = r.x + pad;
        tool(nx, HitKind::PaneBack, Icon::Back);
        tool(nx + buttonW, HitKind::PaneFwd, Icon::Forward);
        tool(nx + 2 * buttonW, HitKind::PaneUp, Icon::Up);
        const float refreshX = r.right() - pad - buttonW;
        nx += 3 * buttonW + (narrow ? 2 : 6);
        p.pathBoxRect = {nx, y, refreshX - nx - (narrow ? 2 : 6), buttonH};
        const bool editingPath = hEdit && editPane == idx && !editIsFilter;
        if (editingPath) EditFrame(t, p.pathBoxRect, 8, true);
        else {
            FillRect(t, p.pathBoxRect, isHov(HitKind::PaneCrumbBlank, idx) ? pal.hover : pal.surface, 8);
            RenderBreadcrumbs(t, idx, p.pathBoxRect, isHov);
        }
        tool(refreshX, HitKind::PaneRefresh, Icon::Refresh);

        const float footerH = compact ? 44.f : 64.f;
        const float bodyY = y + buttonH + (compact ? 1 : 5);
        const RectF bodyR{r.x, bodyY, r.w, std::max(1.f, r.bottom() - footerH - bodyY)};
        const float fieldH = compact ? 32.f : 40.f;
        p.filterBoxRect = {r.x + pad, bodyR.bottom() + (compact ? 4 : 8), r.w - 2 * pad, fieldH};

        auto emptyState = [&] {
            std::wstring msg = tab.loading ? (tab.DeepSearch() ? L"搜索中…" : L"读取中…") : !tab.errorMsg.empty() ? tab.errorMsg :
                               tab.query.empty() ? L"此文件夹为空" : L"没有匹配的文件";
            DrawTxt(t, msg, p.listRect.inset(14, 0), fmtBody.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
        };
        if (!p.tiles) {
            const float hdrH = compact ? 26.f : 34.f;
            const float sizeW = std::ceil(textSize * 5.4f);
            const float dateWidth = std::ceil(textSize * 9.1f) + 10;
            // Keep the relative location visible for same-named hits in a narrow pane.
            const bool showMod = bodyR.w >= dateWidth + sizeW + (tab.view.recursive() ? 346 : 196);
            const float modW = showMod ? dateWidth : 0;
            const float edge = pad + 8;
            const float nameW = bodyR.w - sizeW - modW - edge * 2;
            const RectF hName{bodyR.x + edge, bodyR.y, nameW, hdrH};
            const RectF hMod{hName.right(), bodyR.y, modW, hdrH};
            const RectF hSize{hMod.right(), bodyR.y, sizeW, hdrH};
            auto column = [&](RectF box, const wchar_t* label, int col) {
                std::wstring title = label;
                if (tab.sort.column == col) title += tab.sort.descending ? L"  ↓" : L"  ↑";
                DrawTxt(t, title, box, fmtMicro.Get(), isHov(HitKind::PaneSortCol, idx, col) ? pal.ink : pal.muted,
                        col == 2 ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
                AddHit(box, HitKind::PaneSortCol, idx, col);
            };
            column(hName, L"名称", 0);
            if (showMod) column(hMod, L"修改时间", 1);
            column(hSize, L"大小", 2);
            DrawLine(t, bodyR.x + pad, bodyR.y + hdrH - 0.5f, bodyR.right() - pad, bodyR.y + hdrH - 0.5f, pal.line);
            LayoutRows(idx, {bodyR.x, bodyR.y + hdrH, bodyR.w, std::max(1.f, bodyR.h - hdrH)});
            const float rh = p.renderedRowHeight;

            t->PushAxisAlignedClip(p.listRect.d2d(), D2D1_ANTIALIAS_MODE_ALIASED);
            if (tab.view.empty()) {
                emptyState();
            } else {
                int first = std::max(0, (int)(tab.scrollY / rh));
                int last = std::min((int)tab.view.size(), (int)std::ceil((tab.scrollY + p.listRect.h) / rh) + 1);
                for (int i = first; i < last; ++i) {
                    Entry scratch;
                    const auto& e = tab.view.RenderEntry(i, scratch);
                    float ry = p.listRect.y + 4.0f + i * rh - tab.scrollY;
                    RectF rowR{p.listRect.x + pad - 2, ry + 1, p.listRect.w - pad * 2 + 4, rh - 2};
                    if (rowR.y >= p.listRect.bottom() || rowR.bottom() <= p.listRect.y) continue;
                    const bool sel = tab.IsSelected(i);
                    if (sel) {
                        FillRect(t, rowR, pal.tint, 9);
                        FillRect(t, {rowR.x + 2, rowR.y + 8, 3, rowR.h - 16}, pal.accent, 1.5f);
                    } else if (isHov(HitKind::PaneItem, idx, i)) FillRect(t, rowR, pal.hover, 9);

                    DrawEntryIcon(t, e, {hName.x, rowR.y, 20, rowR.h}, 19);
                    RectF nameBox{hName.x + 29, rowR.y, nameW - 36, rowR.h};
                    if (e.parentIndex) DrawTxt(t, tab.DisplayName(e), nameBox, fmtBody.Get(), pal.ink);
                    else DrawTxt(t, e.name, nameBox, fmtBody.Get(), pal.ink);
                    auto detail = sel ? pal.sub : pal.muted;
                    if (showMod) DrawTxt(t, e.ModifiedText(), {hMod.x, rowR.y, modW - 8, rowR.h},
                                         fmtSmall.Get(), detail);
                    if (!e.folder) DrawTxt(t, e.SizeText(), {hSize.x, rowR.y, sizeW, rowR.h},
                                           fmtSmall.Get(), detail, DWRITE_TEXT_ALIGNMENT_TRAILING);

                    if (p.contentHeight > p.listRect.h + 1)
                        rowR.w = std::min(rowR.w, p.listRect.right() - 13 - rowR.x);
                    AddHit(rowR, HitKind::PaneItem, idx, i);
                }
            }
            t->PopAxisAlignedClip();
        } else {
            // Gallery / Tile View
            LayoutRows(idx, bodyR);
            const float tileH = p.renderedRowHeight;
            const float usableW = std::max(120.0f, p.listRect.w - 22.0f);
            const int cols = p.renderedColumns;
            float tileW = usableW / cols;
            int rows = ((int)tab.view.size() + cols - 1) / cols;

            t->PushAxisAlignedClip(p.listRect.d2d(), D2D1_ANTIALIAS_MODE_ALIASED);
            if (tab.view.empty()) {
                emptyState();
            } else {
                int firstRow = std::max(0, (int)(tab.scrollY / tileH));
                int lastRow = std::min(rows, (int)std::ceil((tab.scrollY + p.listRect.h) / tileH) + 1);
                for (int rIdx = firstRow; rIdx < lastRow; ++rIdx) {
                    for (int cIdx = 0; cIdx < cols; ++cIdx) {
                        int i = rIdx * cols + cIdx;
                        if (i >= (int)tab.view.size()) break;
                        Entry scratch;
                        const auto& e = tab.view.RenderEntry(i, scratch);
                        RectF cell = { p.listRect.x + 6.0f + cIdx * tileW + 4.0f,
                                       p.listRect.y + 6.0f + rIdx * tileH - tab.scrollY + 4.0f,
                                       tileW - 8.0f, tileH - 8.0f };
                        if (cell.y + 1 >= p.listRect.bottom() || cell.bottom() - 1 <= p.listRect.y) continue;
                        bool sel = tab.IsSelected(i);
                        if (sel) FillRect(t, cell, pal.tint, 11);
                        else if (isHov(HitKind::PaneItem, idx, i)) FillRect(t, cell, pal.hover, 10.0f);

                        RectF thumbBox = { cell.x + 6.0f, cell.y + 6.0f, cell.w - 12.0f, cell.h - 36.0f };
                        FillRect(t, thumbBox, pal.surface, 8.0f);

                        // The label or margin of a clipped tile can still be visible even
                        // when its thumbnail is entirely outside the viewport.
                        const RectF artwork = thumbBox.inset(4, 4);
                        const bool isVid = e.kind == FileKind::Video;
                        if (artwork.y < p.listRect.bottom() && artwork.bottom() > p.listRect.y) {
                            ID2D1Bitmap* bmp = (e.kind == FileKind::Image || isVid)
                                ? GetOrUploadBitmap(t, tab, e, isVid) : nullptr;
                            if (bmp) DrawRoundedBitmap(t, bmp, artwork, 6.f);
                            else DrawEntryIcon(t, e, thumbBox, std::min(40.f, thumbBox.h - 6));
                        }
                        if (isVid) {
                            RectF badge{thumbBox.x + 5, thumbBox.bottom() - 24, 20, 20};
                            FillRect(t, badge, Hex(0x121212, 0.68f), 10);
                            DrawIcon(t, Icon::Play, badge, Hex(0xFFFFFF), 12, 1.5f, 1);
                        }
                        if (sel) {
                            RectF check{thumbBox.right() - 23, thumbBox.y + 5, 18, 18};
                            FillRect(t, check, pal.accent, 9);
                            DrawIcon(t, Icon::Check, check, pal.onAccent, 13, 2.6f);
                        }
                        DrawTxt(t, e.parentIndex ? tab.DisplayName(e) : e.name, { cell.x + 6, thumbBox.bottom() + 4, cell.w - 12, 24 }, fmtSmall.Get(), pal.ink, DWRITE_TEXT_ALIGNMENT_CENTER);
                        AddHit(cell, HitKind::PaneItem, idx, i);
                    }
                }
            }
            t->PopAxisAlignedClip();
        }

        RenderFilter(t, idx, isHov);

        // Minimal Slim Vertical Scrollbar
        p.scrollTrack = {};
        p.scrollThumb = {};
        if (p.contentHeight > p.listRect.h + 1.0f) {
            p.scrollTrack = { p.listRect.right() - 9.0f, p.listRect.y + 4.0f, 6.0f, std::max(20.0f, p.listRect.h - 8.0f) };
            float ratio = p.listRect.h / p.contentHeight;
            float th = std::min(p.scrollTrack.h, std::max(28.0f, p.scrollTrack.h * ratio));
            float maxS = p.contentHeight - p.listRect.h;
            float ty = p.scrollTrack.y + (p.scrollTrack.h - th) * (tab.scrollY / maxS);
            p.scrollThumb = { p.scrollTrack.x, ty, 5.0f, th };
            auto col = pal.muted;
            col.a = (draggingScroll && dragScrollPane == idx) ? 0.8f : (isHov(HitKind::PaneScrollbar, idx) ? 0.6f : 0.35f);
            FillRect(t, p.scrollThumb, col, 2.5f);
            AddHit({ p.scrollTrack.x - 4.0f, p.scrollTrack.y, 12.0f, p.scrollTrack.h }, HitKind::PaneScrollbar, idx);
        }
    }

    template<typename F1>
    void RenderBreadcrumbs(ID2D1RenderTarget* t, int idx, RectF box, F1&& isHov) {
        std::wstring loc = panes[idx].tab().path;
        std::vector<std::pair<std::wstring, std::wstring>> parts;
        if (loc.size() >= 2 && loc[1] == L':') {
            std::wstring root = loc.substr(0, 3);
            parts.push_back({ loc.substr(0, 2), root });
            std::wstring rest = loc.size() > 3 ? loc.substr(3) : L"";
            std::wstring acc = root;
            size_t pos = 0;
            while (pos < rest.size()) {
                size_t nxt = rest.find(L'\\', pos);
                std::wstring seg = (nxt == std::wstring::npos) ? rest.substr(pos) : rest.substr(pos, nxt - pos);
                if (!seg.empty()) { acc = JoinPath(acc, seg); parts.push_back({ seg, acc }); }
                if (nxt == std::wstring::npos) break;
                pos = nxt + 1;
            }
        } else {
            parts.push_back({ loc, loc });
        }

        struct Seg { std::wstring name; std::wstring target; bool ellipsis; };
        std::vector<Seg> shown;
        if (parts.size() > 4) {
            shown.push_back({ parts[0].first, parts[0].second, false });
            shown.push_back({ L"…", L"", true });
            for (size_t i = parts.size() - 3; i < parts.size(); ++i) shown.push_back({ parts[i].first, parts[i].second, false });
        } else {
            for (auto& pt : parts) shown.push_back({ pt.first, pt.second, false });
        }

        // Measure total width; if wider than box, keep trailing segments visible
        std::vector<float> widths;
        float totalW = 10.0f;
        for (size_t i = 0; i < shown.size(); ++i) {
            bool last = (i + 1 == shown.size());
            float w = std::min(last ? 160.0f : 96.0f, MeasureTextW(last ? fmtSmallBold.Get() : fmtSmall.Get(), shown[i].name)) + 10.0f;
            widths.push_back(w);
            totalW += w + (i > 0 ? 12.0f : 0.0f);
        }
        size_t startIdx = 0;
        while (startIdx + 1 < shown.size() && totalW > box.w - 8.0f) {
            totalW -= widths[startIdx] + 12.0f;
            ++startIdx;
        }

        AddHit(box, HitKind::PaneCrumbBlank, idx);
        t->PushAxisAlignedClip(box.d2d(), D2D1_ANTIALIAS_MODE_ALIASED);
        float cx = box.x + 6.0f;
        for (size_t i = startIdx; i < shown.size(); ++i) {
            bool last = (i + 1 == shown.size());
            if (i > startIdx) {
                auto sc = pal.muted; sc.a = 0.6f;
                DrawIcon(t, Icon::Chevron, {cx, box.y, 10, box.h}, sc, 12, 2);
                cx += 10.0f;
            }
            float w = std::min(widths[i], std::max(24.0f, box.right() - 4.0f - cx));
            RectF sr = { cx, box.y + 3.0f, w, box.h - 6.0f };
            if (isHov(HitKind::PaneCrumb, idx, (int)i)) FillRect(t, sr, pal.hover, 4.0f);
            DrawTxt(t, shown[i].name, { sr.x + 5, sr.y, std::max(8.0f, sr.w - 10), sr.h },
                    last ? fmtSmallBold.Get() : fmtSmall.Get(), last ? pal.ink : pal.sub);
            AddHit(sr, HitKind::PaneCrumb, idx, (int)i, shown[i].ellipsis ? L"" : shown[i].target);
            cx += w + 2.0f;
        }
        t->PopAxisAlignedClip();
    }

    template<typename F1>
    void RenderInspector(ID2D1RenderTarget* t, RectF r, F1&& isHov) {
        DrawLine(t, r.x + 0.5f, r.y, r.x + 0.5f, r.bottom(), pal.line);
        DrawTxt(t, hasPreviewEntry ? previewEntry.name : L"预览",
                {r.x + 18, r.y, r.w - 66, 52}, fmtBodyBold.Get(), pal.ink);
        IconButton(t, {r.right() - 44, r.y + 11, 30, 30}, HitKind::PreviewClose, Icon::Close,
                   isHov(HitKind::PreviewClose), 0, false, 16);

        float metaH = hasPreviewEntry ? 52.0f : 0.0f;
        previewStageRect = {r.x + 16, r.y + 52, r.w - 32, std::max(40.f, r.h - 72 - metaH)};
        FillRect(t, previewStageRect, pal.surface, 12);

        auto& tab = panes[activePane].tab();
        if (!hasPreviewEntry) {
            std::wstring msg = tab.selected.empty() ? L"选择一个文件预览" : (L"已选择 " + std::to_wstring(tab.selected.size()) + L" 项");
            DrawTxt(t, msg, previewStageRect, fmtSmall.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
            return;
        }

        // Content inside preview stage
        if (previewEntry.folder) {
            DrawEntryIcon(t, previewEntry, previewStageRect, 70);
        } else if (IsImageExt(previewEntry.ext) || IsVideoExt(previewEntry.ext)) {
            if (previewLoading) {
                DrawTxt(t, L"读取中…", previewStageRect, fmtSmall.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
            } else if (previewFailed) {
                DrawTxt(t, L"无法读取预览", previewStageRect, fmtSmall.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
            } else {
                if (!previewBitmap && !previewPixels.bgra.empty()) {
                    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                    if (SUCCEEDED(t->CreateBitmap(D2D1::SizeU(previewPixels.width, previewPixels.height),
                        previewPixels.bgra.data(), previewPixels.width * 4, props, &previewBitmap))) {
                        std::vector<uint8_t>().swap(previewPixels.bgra);
                    }
                }
                if (previewBitmap) {
                    RectF imgBox = { previewStageRect.x + 10, previewStageRect.y + 10, previewStageRect.w - 20, previewStageRect.h - 44 };
                    t->PushAxisAlignedClip(imgBox.d2d(), D2D1_ANTIALIAS_MODE_ALIASED);
                    if (previewZoom <= 1.01f) {
                        DrawRoundedBitmap(t, previewBitmap.Get(), imgBox, 6.0f);
                    } else {
                        auto sz = previewBitmap->GetSize();
                        float s = std::min(imgBox.w / sz.width, imgBox.h / sz.height) * previewZoom;
                        float dw = sz.width * s, dh = sz.height * s;
                        RectF dst = { imgBox.x + (imgBox.w - dw) * 0.5f, imgBox.y + (imgBox.h - dh) * 0.5f, dw, dh };
                        t->DrawBitmap(previewBitmap.Get(), dst.d2d(), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    }
                    t->PopAxisAlignedClip();
                    AddHit(imgBox, HitKind::PreviewImage);

                    // Minimal zoom bar
                    float cy = previewStageRect.bottom() - 30.0f;
                    float cx = previewStageRect.x + previewStageRect.w * 0.5f;
                    RectF zOut = { cx - 54, cy, 26, 24 }, zMid = { cx - 24, cy, 48, 24 }, zIn = { cx + 28, cy, 26, 24 };
                    IconButton(t, zOut, HitKind::PreviewZoomOut, Icon::Minus, isHov(HitKind::PreviewZoomOut), 0, false, 16);
                    if (isHov(HitKind::PreviewZoomReset)) FillRect(t, zMid, pal.hover, 5);
                    wchar_t zbuf[16];
                    if (previewZoom <= 1.01f) wcscpy_s(zbuf, L"适应");
                    else swprintf_s(zbuf, L"%.0f×", previewZoom);
                    DrawTxt(t, zbuf, zMid, fmtSmall.Get(), pal.sub, DWRITE_TEXT_ALIGNMENT_CENTER);
                    AddHit(zMid, HitKind::PreviewZoomReset);
                    IconButton(t, zIn, HitKind::PreviewZoomIn, Icon::Plus, isHov(HitKind::PreviewZoomIn), 0, false, 16);
                }
            }
        } else if (IsTextExt(previewEntry.ext)) {
            RectF tr = previewStageRect.inset(10, 10);
            if (previewLoading) {
                DrawTxt(t, L"读取中…", tr, fmtSmall.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
            } else if (previewFailed) {
                DrawTxt(t, L"无法读取预览", tr, fmtSmall.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
            } else if (!previewText.empty() && fmtMono) {
                if (!previewLayout || previewLayout->GetMaxWidth() != tr.w) {
                    previewLayout.Reset();
                    previewTextHeight = 0;
                    // Layout is independent of scrolling, hover and thumbnail paints.
                    if (SUCCEEDED(dwFactory->CreateTextLayout(previewText.c_str(), (UINT32)previewText.size(),
                            fmtMono.Get(), tr.w, 1000000.f, &previewLayout))) {
                        DWRITE_TEXT_METRICS m{};
                        if (SUCCEEDED(previewLayout->GetMetrics(&m))) previewTextHeight = m.height;
                    }
                }
                if (previewLayout) {
                    previewTextScroll = std::clamp(previewTextScroll, 0.f, std::max(0.f, previewTextHeight - tr.h));
                    t->PushAxisAlignedClip(tr.d2d(), D2D1_ANTIALIAS_MODE_ALIASED);
                    SetColor(pal.ink);
                    t->DrawTextLayout(D2D1::Point2F(tr.x, tr.y - previewTextScroll), previewLayout.Get(), brush.Get());
                    t->PopAxisAlignedClip();
                }
            }
        } else {
            DrawTxt(t, L"暂不支持此格式预览", previewStageRect, fmtSmall.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
        }

        // Clean minimal metadata footer
        float my = previewStageRect.bottom() + 12.0f;
        std::wstring type = previewEntry.folder ? L"文件夹" : (previewEntry.ext.empty() ? L"文件" : previewEntry.ext.substr(1));
        for (auto& c : type) c = (wchar_t)towupper(c);
        std::wstring metaLine = previewEntry.folder ? L"文件夹" : (type + L"  ·  " + previewEntry.SizeText());
        if (IsImageExt(previewEntry.ext) && previewPixels.origW > 0) {
            metaLine = type + L"  ·  " + std::to_wstring(previewPixels.origW) + L" × " + std::to_wstring(previewPixels.origH) + L"  ·  " + previewEntry.SizeText();
        }
        DrawTxt(t, metaLine, { r.x + 14, my, r.w - 28, 22 }, fmtSmall.Get(), pal.sub);
        DrawTxt(t, previewEntry.ModifiedText(), { r.x + 14, my + 22, r.w - 28, 20 }, fmtMicro.Get(), pal.muted);
    }

    void Paint() {
        if (minimized || widthDip < 1 || heightDip < 1 || !EnsureRenderTarget()) return;
        if (motionPending) {
            KillTimer(hwnd, MOTION_TIMER);
            motionPending = false;
        }
        nextMotionPaint = std::chrono::steady_clock::now() + std::chrono::milliseconds(16);
        rt->BeginDraw();
        Render(rt.Get(), widthDip, heightDip);
        HRESULT hr = rt->EndDraw();
        if (automation) PublishAccessibility();
        if (hr == D2DERR_RECREATE_TARGET) {
            DiscardDeviceResources();
            hasPreviewEntry = false;
            UpdatePreview();
            Invalidate();
        }
    }

    void Invalidate() {
        if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
    }

    void InvalidateMotion() {
        if (minimized) return;
        using namespace std::chrono;
        const auto delay = ceil<milliseconds>(nextMotionPaint - steady_clock::now()).count();
        // Keep the first scroll responsive. Subsequent events only update
        // geometry until the next frame, without postponing that frame.
        if (delay > 0 && !motionPending)
            motionPending = SetTimer(hwnd, MOTION_TIMER, (UINT)delay, nullptr) != 0;
        if (delay <= 0 || !motionPending) Invalidate();
    }

    int HitTestAt(float x, float y) const {
        for (int i = (int)hits.size() - 1; i >= 0; --i) {
            if (hits[i].rect.contains(x, y)) return i;
        }
        return -1;
    }

    int PaneAt(float x, float y) const {
        for (int i = 0; i < layoutCount; ++i) {
            if (panes[i].bounds.contains(x, y)) return i;
        }
        return -1;
    }

    bool ValidHit(const HitZone& h) const {
        if (h.kind < HitKind::PaneTab || h.kind > HitKind::PaneScrollbar) return true;
        if ((unsigned)h.a >= (unsigned)layoutCount) return false;
        const auto& pane = panes[h.a];
        if (h.kind == HitKind::PaneItem)
            return h.revision == pane.revision && (size_t)h.b < pane.tab().view.size();
        if (h.kind == HitKind::PaneTab || h.kind == HitKind::PaneTabClose)
            return h.revision == pane.revision && (size_t)h.b < pane.tabs.size();
        return true;
    }

    bool IsFocused(const HitZone& h) const {
        if (keyFocus) return keyFocus->SameTarget(h);
        return h.kind == HitKind::PaneItem && h.a == activePane &&
               h.b == panes[h.a].tab().focusIdx && ValidHit(h);
    }

    void FocusControl(HitZone h) {
        if (!Enabled(h)) return;
        keyboardMode = true;
        if (h.kind == HitKind::PaneItem) {
            keyFocus.reset();
            activePane = h.a;
            panes[h.a].tab().focusIdx = h.b;
            UpdatePreview();
        } else keyFocus = std::move(h);
        ShowTip(-1);
        SetFocus(hwnd);
        Invalidate();
    }

    bool StepSidebar(bool back) {
        if (!keyFocus || sideRect.empty()) return false;
        // A drive refresh or pin change can arrive between key events and painting.
        if (sideGroups[0].count != (int)quickLinks.size() || sideGroups[1].count != (int)pins.size() ||
            sideGroups[2].count != (int)drives.size()) return false;
        const int count = sideGroups[0].count + sideGroups[1].count + sideGroups[2].count;
        int index = keyFocus->b;
        switch (keyFocus->kind) {
        case HitKind::SidebarToggle: if (back) return false; index = 0; break;
        case HitKind::FontDec: if (!back) return false; index = count + 1; break;
        case HitKind::FontInc:
            if (!back || Enabled(HitKind::FontDec, activePane)) return false;
            index = count + 1;
            break;
        case HitKind::SideLink: case HitKind::SideDrive: break;
        default: return false;
        }
        index += back ? -1 : 1;
        if (index < 1 || index > count) return false;
        int local = index - 1, group = 0;
        while (group < 2 && local >= sideGroups[group].count) {
            local -= sideGroups[group].count;
            ++group;
        }
        const auto& metrics = sideGroups[group];
        const float y = metrics.top + local * metrics.height;
        sideOffset = std::clamp(sideOffset, std::min(y, y + metrics.height - sideRect.h), y);
        sideOffset = std::clamp(sideOffset, 0.f, sideLimit);
        const auto& path = group == 0 ? quickLinks[local].path : group == 1 ? pins[local] : drives[local].root;
        FocusControl({{}, group == 2 ? HitKind::SideDrive : HitKind::SideLink, group == 1 ? 1 : 0, index, path});
        return true;
    }

    void StepFocus(bool back) {
        if (StepSidebar(back)) return;
        // A file pane is one Tab stop. Use the arrows to navigate rows.
        int rows[4]{-1, -1, -1, -1};
        for (const auto& h : hits) {
            if (h.kind != HitKind::PaneItem || !ValidHit(h)) continue;
            if (rows[h.a] < 0 || h.b == panes[h.a].tab().focusIdx) rows[h.a] = h.b;
        }
        int current = back ? 0 : -1;
        const int count = (int)hits.size();
        for (int i = 0; i < count; ++i)
            if (IsFocused(hits[i])) { current = i; break; }
        for (int i = 0; i < count; ++i) {
            current = (current + (back ? count - 1 : 1)) % count;
            const auto& h = hits[current];
            if (!Enabled(h) || h.kind == HitKind::PreviewImage || Name(h).empty()) continue;
            if (h.kind == HitKind::PaneItem && rows[h.a] != h.b) continue;
            FocusControl(h);
            break;
        }
    }

    void EnsureAutomation() {
        if (automation) return;
        automation.Attach(new Accessible);
        PublishAccessibility();
    }

    void PublishAccessibility() {
        auto frame = std::make_shared<AccessibleFrame>();
        frame->window = hwnd;
        if (GetFocus() == hwnd) frame->focus = 0;
        frame->items.reserve(hits.size());
        for (size_t i = 0; i < hits.size(); ++i) {
            auto& h = hits[i];
            auto name = Name(h);
            if (name.empty()) continue;
            // Reuse identity across paints, but never allow a stale file or
            // tab provider to point at a different target after navigation.
            if (!h.accessId) {
                auto reuse = [&](HitZone& prev) { return prev.accessId && h.SameTarget(prev); };
                if (i < previousHits.size() && reuse(previousHits[i]))
                    h.accessId = std::exchange(previousHits[i].accessId, 0);
                else {
                    auto it = std::find_if(previousHits.begin(), previousHits.end(), reuse);
                    if (it != previousHits.end()) h.accessId = std::exchange(it->accessId, 0);
                    else h.accessId = ++nextAccessId;
                }
            }
            AccessibleItem item;
            item.id = h.accessId;
            item.bounds = Pixels(h.rect);
            item.name = std::move(name);
            item.shortcut = Shortcut(h);
            item.enabled = Enabled(h);
            if (h.kind >= HitKind::PaneTab && h.kind <= HitKind::PaneScrollbar && layoutCount > 1)
                item.status = L"窗格 " + std::to_wstring(h.a + 1) + L" ";
            if (h.kind == HitKind::PaneItem) {
                const auto& tab = panes[h.a].tab();
                const auto& file = tab.view[h.b];
                item.type = UIA_ListItemControlTypeId;
                item.selected = tab.IsSelected(h.b);
                item.status += file.folder ? L"文件夹" : file.SizeText();
            } else if (h.kind == HitKind::PaneSortCol) {
                const auto& sort = panes[h.a].tab().sort;
                item.type = UIA_HeaderItemControlTypeId;
                if (sort.column == h.b) item.status += sort.descending ? L"降序" : L"升序";
            } else if (h.kind == HitKind::PreviewImage) {
                item.type = UIA_ImageControlTypeId;
                item.enabled = false;
            } else if ((h.kind == HitKind::LayoutBtn && h.a == layoutCount) ||
                       (h.kind == HitKind::ThemeDot && h.a == themeIdx) ||
                       (h.kind == HitKind::PaneTab && panes[h.a].currentTab == h.b) ||
                       (h.kind == HitKind::PaneViewTile && panes[h.a].tiles) ||
                       (h.kind == HitKind::PaneViewList && !panes[h.a].tiles)) {
                item.status += L"已选中";
            } else if ((h.kind == HitKind::SideLink || h.kind == HitKind::SideDrive) &&
                       EqualsICase(h.str, panes[activePane].tab().path)) {
                item.status += L"当前位置";
            } else if (h.kind == HitKind::PaneFilterBox) item.status += panes[h.a].tab().query;
            else if (h.kind == HitKind::PaneCrumbBlank) item.status += panes[h.a].tab().path;
            if (frame->focus == 0 && IsFocused(h)) frame->focus = item.id;
            frame->items.push_back(std::move(item));
        }
        if (hEdit && editPane >= 0) {
            const auto& pane = panes[editPane];
            AccessibleItem edit;
            edit.id = editAccessId;
            edit.host = hEdit;
            edit.type = UIA_EditControlTypeId;
            GetWindowRect(hEdit, &edit.bounds);
            MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&edit.bounds), 2);
            edit.name = editIsFilter ? pane.tab().SearchName() : L"文件夹路径";
            if (GetFocus() == hEdit) frame->focus = edit.id;
            frame->items.push_back(std::move(edit));
        }
        previousHits.clear();
        automation->Publish(std::move(frame));
    }

    void HandleAccess(int id, AccessAction action) {
        if (!id) {
            if (action == AccessAction::Focus) SetFocus(hwnd);
            return;
        }
        if (id == editAccessId && hEdit) {
            if (action == AccessAction::Focus) SetFocus(hEdit);
            return;
        }
        auto it = std::find_if(hits.begin(), hits.end(), [=](const auto& h) { return h.accessId == id; });
        if (it == hits.end() || !Enabled(*it)) return;
        HitZone h = *it;
        if (action == AccessAction::Focus) { FocusControl(h); return; }
        if (h.kind != HitKind::PaneItem) {
            if (action == AccessAction::Invoke) HandleClick(h, false, false, false);
            return;
        }
        auto& tab = panes[h.a].tab();
        activePane = h.a;
        keyFocus.reset();
        keyboardMode = true;
        if (action == AccessAction::Select || action == AccessAction::Invoke) tab.Select(h.b);
        else if (action == AccessAction::Add) {
            if (!tab.IsSelected(h.b)) tab.Select(h.b, true);
        } else if (action == AccessAction::Remove) {
            if (tab.IsSelected(h.b)) tab.Select(h.b, true);
        } else return;
        UpdatePreview();
        Invalidate();
        if (action == AccessAction::Invoke) ActionOpen(h.a);
    }

    void HandleClick(HitZone h, bool rightBtn, bool ctrl, bool shift) {
        if (!Enabled(h)) return;
        ShowTip(-1);
        if (h.kind >= HitKind::PaneTab && h.kind <= HitKind::PaneScrollbar && activePane != h.a) {
            activePane = h.a;
            UpdatePreview();
            Invalidate();
        }
        if (rightBtn) {
            if (h.kind == HitKind::PaneItem) {
                activePane = h.a;
                auto& t = panes[h.a].tab();
                if (!t.IsSelected(h.b)) t.Select(h.b);
                UpdatePreview();
                Invalidate();
                ShowContextMenu(h.a);
            } else {
                int pi = PaneAt(h.rect.x + 1, h.rect.y + 1);
                if (pi >= 0) { activePane = pi; ShowContextMenu(pi); }
            }
            return;
        }

        switch (h.kind) {
        case HitKind::WinMin: ShowWindow(hwnd, SW_MINIMIZE); break;
        case HitKind::WinMax: ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE); break;
        case HitKind::WinClose: PostMessageW(hwnd, WM_CLOSE, 0, 0); break;
        case HitKind::LayoutBtn: SetLayout(h.a); break;
        case HitKind::SidebarToggle: ToggleSidebar(); break;
        case HitKind::FontDec: SetTextSize(textSize - 1); break;
        case HitKind::FontInc: SetTextSize(textSize + 1); break;
        case HitKind::ThemeDot: SetTheme(dark, h.a); break;
        case HitKind::DarkToggle: SetTheme(!dark, themeIdx); break;
        case HitKind::SideLink:
        case HitKind::SideDrive:
            NavigatePane(activePane, h.str);
            break;
        case HitKind::SidePin: {
            auto loc = panes[activePane].tab().path;
            auto it = std::find_if(pins.begin(), pins.end(), [&](const auto& s) { return EqualsICase(s, loc); });
            if (it != pins.end()) pins.erase(it); else pins.push_back(loc);
            Invalidate();
            break;
        }
        case HitKind::CmdNew: ActionNewFolder(activePane); break;
        case HitKind::CmdCut: ActionCopy(activePane, true); break;
        case HitKind::CmdCopy: ActionCopy(activePane, false); break;
        case HitKind::CmdPaste: ActionPaste(activePane); break;
        case HitKind::CmdRename: ActionRename(activePane); break;
        case HitKind::CmdDelete: ActionDelete(activePane); break;
        case HitKind::CmdExplore: OpenWithShell(hwnd, panes[activePane].tab().path); break;
        case HitKind::CmdPreview: showPreview = !showPreview; UpdatePreview(); Invalidate(); break;

        case HitKind::PaneTab:
            activePane = h.a;
            SwitchTab(h.a, h.b);
            break;
        case HitKind::PaneTabsMenu: {
            HMENU menu = CreatePopupMenu();
            auto& p = panes[h.a];
            for (int i = 0; i < (int)p.tabs.size(); ++i) {
                std::wstring path = p.tabs[i].path;
                for (size_t j = 0; (j = path.find(L'&', j)) != std::wstring::npos; j += 2)
                    path.insert(j, 1, L'&');
                AppendMenuW(menu, MF_STRING | (i == p.currentTab ? MF_CHECKED : 0), i + 1, path.c_str());
            }
            RECT rc = Pixels(h.rect);
            POINT pt{rc.left, rc.bottom};
            ClientToScreen(hwnd, &pt);
            int target = TrackPopupMenu(menu, TPM_RETURNCMD, pt.x, pt.y, 0, hwnd, nullptr);
            DestroyMenu(menu);
            if (target > 0) SwitchTab(h.a, target - 1);
            break;
        }
        case HitKind::PaneTabClose:
            activePane = h.a;
            CloseTab(h.a, h.b);
            break;
        case HitKind::PaneNewTab:
            activePane = h.a;
            NewTab(h.a, panes[h.a].tab().path);
            break;
        case HitKind::PaneViewList:
            activePane = h.a;
            SetTiles(h.a, false);
            break;
        case HitKind::PaneViewTile:
            activePane = h.a;
            SetTiles(h.a, true);
            break;
        case HitKind::PaneBack: activePane = h.a; TravelPane(h.a, false); break;
        case HitKind::PaneFwd: activePane = h.a; TravelPane(h.a, true); break;
        case HitKind::PaneUp: activePane = h.a; UpPane(h.a); break;
        case HitKind::PaneRefresh: activePane = h.a; thumbs.RetryFailures(); ReloadPane(h.a); break;
        case HitKind::PaneCrumb:
            activePane = h.a;
            if (h.str.empty()) OpenInlineEdit(h.a, false);
            else NavigatePane(h.a, h.str);
            break;
        case HitKind::PaneCrumbBlank:
            activePane = h.a;
            OpenInlineEdit(h.a, false);
            break;
        case HitKind::PaneFilterBox:
            activePane = h.a;
            OpenInlineEdit(h.a, true);
            break;
        case HitKind::PaneSearchScope:
            SetSearchScope(h.a, !panes[h.a].tab().recursive);
            OpenInlineEdit(h.a, true);
            break;
        case HitKind::PaneFilterClear:
            FilterChanged(h.a, L"", true);
            Invalidate();
            break;
        case HitKind::PaneSortCol: {
            activePane = h.a;
            auto& t = panes[h.a].tab();
            t.sort = {h.b, t.sort.column == h.b && !t.sort.descending};
            ApplyPaneFilterSort(h.a);
            Invalidate();
            break;
        }
        case HitKind::PaneItem: {
            activePane = h.a;
            auto& t = panes[h.a].tab();
            t.Select(h.b, ctrl, shift);
            UpdatePreview();
            Invalidate();
            break;
        }
        case HitKind::PreviewClose: showPreview = false; UpdatePreview(); Invalidate(); break;
        case HitKind::PreviewZoomOut: previewZoom = std::max(1.0f, previewZoom * 0.5f); Invalidate(); break;
        case HitKind::PreviewZoomReset: previewZoom = 1.0f; Invalidate(); break;
        case HitKind::PreviewZoomIn: previewZoom = std::min(8.0f, previewZoom * 2.0f); Invalidate(); break;
        case HitKind::PreviewImage: break;
        default: break;
        }
    }

    void ShowContextMenu(int paneIdx, bool keyboard = false) {
        HMENU m = CreatePopupMenu();
        const auto e = PrimarySelection(paneIdx);
        const auto revision = panes[paneIdx].revision;
        AppendMenuW(m, MF_STRING | (e ? 0 : MF_GRAYED), 1, L"打开");
        AppendMenuW(m, MF_STRING | (e && e->folder ? 0 : MF_GRAYED), 2, L"在新标签页打开");
        AppendMenuW(m, MF_STRING, 3, L"预览");
        if (CanExtract(e)) {
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            const UINT state = MF_STRING | (extraction.Busy() ? MF_GRAYED : 0);
            AppendMenuW(m, state, 12, L"解压到同名文件夹");
            AppendMenuW(m, state, 13, L"解压到…");
        }
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        bool hasSel = !panes[paneIdx].tab().selected.empty();
        AppendMenuW(m, MF_STRING | (hasSel ? 0 : MF_GRAYED), 4, L"剪切");
        AppendMenuW(m, MF_STRING | (hasSel ? 0 : MF_GRAYED), 5, L"复制");
        AppendMenuW(m, MF_STRING | (Enabled(HitKind::CmdPaste, paneIdx) ? 0 : MF_GRAYED), 6, L"粘贴");
        AppendMenuW(m, MF_STRING | (hasSel ? 0 : MF_GRAYED), 7, L"复制路径");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING | (Enabled(HitKind::CmdNew, paneIdx) ? 0 : MF_GRAYED), 8, L"新建文件夹\tCtrl+Shift+N");
        AppendMenuW(m, MF_STRING | (e ? 0 : MF_GRAYED), 9, L"重命名");
        AppendMenuW(m, MF_STRING | (hasSel ? 0 : MF_GRAYED), 10, L"删除");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, 11, L"在资源管理器中打开");

        POINT pt{};
        if (keyboard) {
            RectF anchor = panes[paneIdx].listRect;
            for (const auto& hit : hits)
                if (hit.kind == HitKind::PaneItem && IsFocused(hit)) { anchor = hit.rect; break; }
            auto bounds = Pixels(anchor);
            pt = {bounds.left + 16, std::min(bounds.top + 24, bounds.bottom)};
            ClientToScreen(hwnd, &pt);
        } else GetCursorPos(&pt);
        // The menu runs a nested message loop. Keep its selection stable while
        // new search snapshots accumulate in the engine's single result slot.
        menuPane = paneIdx;
        int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
        menuPane = -1;
        PostMessageW(hwnd, WM_APP_DIRECTORY_READY, paneIdx, 0);
        DestroyMenu(m);
        if (revision != panes[paneIdx].revision) return;
        switch (cmd) {
        case 1: ActionOpen(paneIdx); break;
        case 2: if (e && e->folder) NewTab(paneIdx, panes[paneIdx].tab().PathFor(*e)); break;
        case 3: showPreview = true; UpdatePreview(); Invalidate(); break;
        case 4: ActionCopy(paneIdx, true); break;
        case 5: ActionCopy(paneIdx, false); break;
        case 6: ActionPaste(paneIdx); break;
        case 7: {
            std::wstring all;
            for (const auto& p : SelectedPaths(paneIdx)) { if (!all.empty()) all += L"\r\n"; all += p; }
            if (!all.empty()) ClipboardSetText(hwnd, all);
            break;
        }
        case 8: ActionNewFolder(paneIdx); break;
        case 9: ActionRename(paneIdx); break;
        case 10: ActionDelete(paneIdx); break;
        case 11: OpenWithShell(hwnd, panes[paneIdx].tab().path); break;
        case 12: ActionExtract(paneIdx, false); break;
        case 13: ActionExtract(paneIdx, true); break;
        }
    }

    void HandleKey(WPARAM vk) {
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
        auto& p = panes[activePane];
        auto& t = p.tab();

        if (!ctrl && !alt && (vk == VK_APPS || (shift && vk == VK_F10))) {
            if (!keyFocus) ShowContextMenu(activePane, true);
            return;
        }
        if (!ctrl && !alt && vk == VK_TAB) { StepFocus(shift); return; }
        if (!ctrl && !alt && keyFocus && (vk == VK_UP || vk == VK_DOWN) &&
            (keyFocus->kind == HitKind::SideLink || keyFocus->kind == HitKind::SideDrive)) {
            StepSidebar(vk == VK_UP);
            return;
        }
        if (!ctrl && !alt && vk == VK_F6) {
            activePane = (activePane + (shift ? layoutCount - 1 : 1)) % layoutCount;
            auto& tab = panes[activePane].tab();
            keyFocus.reset();
            keyboardMode = true;
            if (tab.focusIdx < 0 && !tab.view.empty()) tab.focusIdx = 0;
            RevealFocus(activePane);
            UpdatePreview();
            Invalidate();
            return;
        }
        if (keyFocus && !ctrl && !alt) {
            if (vk == VK_SPACE || vk == VK_RETURN) {
                auto hit = std::find_if(hits.begin(), hits.end(), [&](const auto& h) { return IsFocused(h); });
                if (hit != hits.end()) HandleClick(*hit, false, false, false);
                return;
            }
            if (vk == VK_ESCAPE) { keyFocus.reset(); Invalidate(); return; }
            if (vk == VK_DELETE || vk == VK_F2) return;
        }
        if (ctrl && !shift && !alt) {
            switch (vk) {
            case 'B': ToggleSidebar(); return;
            case '1': SetTiles(activePane, false); return;
            case '2': SetTiles(activePane, true); return;
            case 'T': NewTab(activePane, t.path); return;
            case 'W': CloseTab(activePane, p.currentTab); return;
            case 'L': OpenInlineEdit(activePane, false); return;
            case 'F': OpenInlineEdit(activePane, true); return;
            case 'C': ActionCopy(activePane, false); return;
            case 'X': ActionCopy(activePane, true); return;
            case 'V': ActionPaste(activePane); return;
            case 'A':
                t.selected.All(t.view);
                UpdatePreview(); Invalidate(); return;
            case VK_TAB:
                SwitchTab(activePane, (p.currentTab + 1) % (int)p.tabs.size()); return;
            }
        }
        if (ctrl && shift && vk == VK_TAB) {
            SwitchTab(activePane, (p.currentTab + (int)p.tabs.size() - 1) % (int)p.tabs.size());
            return;
        }
        if (ctrl && shift && vk == 'F') {
            SetSearchScope(activePane, true);
            OpenInlineEdit(activePane, true);
            return;
        }
        if (ctrl && shift && vk == 'N') { ActionNewFolder(activePane); return; }
        if (alt && vk == 'P') { showPreview = !showPreview; UpdatePreview(); Invalidate(); return; }
        if (alt && vk == VK_LEFT) { TravelPane(activePane, false); return; }
        if (alt && vk == VK_RIGHT) { TravelPane(activePane, true); return; }
        if (!ctrl && !alt) {
            switch (vk) {
            case VK_SPACE:
                if (keyboardMode && t.selected.empty() && t.focusIdx >= 0) t.Select(t.focusIdx);
                showPreview = !showPreview; UpdatePreview(); Invalidate(); return;
            case VK_ESCAPE: if (showPreview) { showPreview = false; UpdatePreview(); Invalidate(); } return;
            case VK_RETURN:
                if (keyboardMode && t.focusIdx >= 0 && !t.IsSelected(t.focusIdx)) t.Select(t.focusIdx);
                ActionOpen(activePane); return;
            case VK_BACK: UpPane(activePane); return;
            case VK_F2: ActionRename(activePane); return;
            case VK_DELETE: ActionDelete(activePane); return;
            case VK_F5: thumbs.RetryFailures(); ReloadPane(activePane); return;
            case VK_HOME: case VK_END:
            case VK_PRIOR: case VK_NEXT:
            case VK_LEFT: case VK_RIGHT:
            case VK_DOWN: case VK_UP: {
                if (t.view.empty()) return;
                keyFocus.reset();
                keyboardMode = true;
                const int cols = Columns(p);
                const int last = (int)t.view.size() - 1;
                const int page = cols * std::max(1, (int)(p.listRect.h / RowHeight(p)));
                int next = t.focusIdx;
                if (vk == VK_HOME) next = 0;
                else if (vk == VK_END) next = last;
                else if (next < 0) next = 0;
                else if (vk == VK_DOWN) next += cols;
                else if (vk == VK_UP) next -= cols;
                else if (vk == VK_LEFT) --next;
                else if (vk == VK_RIGHT) ++next;
                else if (vk == VK_PRIOR) next -= page;
                else if (vk == VK_NEXT) next += page;
                t.Select(std::clamp(next, 0, last), false, shift);
                float before = t.scrollY;
                RevealFocus(activePane);
                if (p.tiles && before != t.scrollY) thumbs.DeferScroll();
                UpdatePreview(); Invalidate(); return;
            }
            }
        }
    }

    // Offscreen PNG snapshot for visual self-verification (--shot <dir>)
    void WaitForSnapshot() {
        // Only used for non-interactive captures. The normal UI never polls or waits.
        const auto until = GetTickCount64() + 8000;
        while (GetTickCount64() < until) {
            MSG message{};
            while (PeekMessageW(&message, hwnd, WM_APP_THUMB_READY, WM_APP_DIRECTORY_READY, PM_REMOVE))
                DispatchMessageW(&message);
            bool loading = previewLoading || thumbs.PendingTiles();
            for (int i = 0; i < layoutCount; ++i) loading |= panes[i].tab().loading;
            if (!loading) return;
            Sleep(5);
        }
    }

    void SavePng(const std::wstring& filePath, int w, int h) {
        ComPtr<IWICBitmap> wicBmp;
        if (FAILED(wicFactory->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &wicBmp))) return;
        ComPtr<ID2D1RenderTarget> offRt;
        auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                                  D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
        if (FAILED(d2dFactory->CreateWicBitmapRenderTarget(wicBmp.Get(), props, &offRt))) return;
        ComPtr<ID2D1SolidColorBrush> oldBrush = brush;
        thumbBitmaps.Clear();
        imageBrush.Reset();
        sidebarBrush.Reset();
        if (previewBitmap) {
            hasPreviewEntry = false;
            UpdatePreview();
        }
        offRt->CreateSolidColorBrush(pal.ink, &brush);
        offRt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        offRt->SetTextRenderingParams(textParams.Get());
        WaitForSnapshot();
        for (int frame = 0; frame < 3; ++frame) {
            offRt->BeginDraw();
            Render(offRt.Get(), (float)w, (float)h);
            offRt->EndDraw();
            if (missing.empty()) break;
            WaitForSnapshot();
        }
        thumbBitmaps.Clear();
        imageBrush.Reset();
        sidebarBrush.Reset();
        if (previewBitmap) {
            previewBitmap.Reset();
            hasPreviewEntry = false;
        }
        brush = oldBrush;

        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapEncoder> enc;
        ComPtr<IWICBitmapFrameEncode> frame;
        if (SUCCEEDED(wicFactory->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromFilename(filePath.c_str(), GENERIC_WRITE)) &&
            SUCCEEDED(wicFactory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
            SUCCEEDED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
            SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) &&
            SUCCEEDED(frame->Initialize(nullptr))) {
            frame->SetSize(w, h);
            WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
            frame->SetPixelFormat(&pf);
            frame->WriteSource(wicBmp.Get(), nullptr);
            frame->Commit();
            enc->Commit();
        }
    }

    void CaptureShots(const std::wstring& dir) {
        CreateDirectoryW(dir.c_str(), nullptr);
        std::wstring here(GetCurrentDirectoryW(0, nullptr), L'\0');
        here.resize(GetCurrentDirectoryW((DWORD)here.size(), here.data()));
        SetTheme(false, 0);
        SetLayout(2);
        NavigatePane(0, here, false);
        NavigatePane(1, ParentPath(here), false);
        WaitForSnapshot();
        if (!panes[0].tab().view.empty()) panes[0].tab().Select(0);
        SavePng(JoinPath(dir, L"cpp_light.png"), 1280, 800);

        showPreview = true;
        SetLayout(1);
        auto& tab = panes[0].tab();
        for (int i = 0; i < (int)tab.view.size(); ++i) {
            if (EqualsICase(tab.view[i].name, L"README.md")) {
                tab.Select(i);
                break;
            }
        }
        UpdatePreview();
        SavePng(JoinPath(dir, L"cpp_preview.png"), 1280, 800);

        showPreview = false;
        SetTheme(true, 0);
        SetLayout(4);
        NavigatePane(3, ParentPath(here), false);
        NavigatePane(1, ParentPath(here), false);
        NavigatePane(2, here, false);
        panes[2].tiles = true;
        SavePng(JoinPath(dir, L"cpp_dark.png"), 1280, 800);

        // Exercise narrow panes, tab overflow and the auto-collapsing sidebar.
        showPreview = true;
        SetTheme(false, 1);
        SetTextSize(18);
        NewTab(1, here);
        NewTab(1, ParentPath(here));
        FilterChanged(0, L".h", true);
        WaitForSnapshot();
        if (!panes[0].tab().view.empty()) panes[0].tab().Select(0);
        UpdatePreview();
        SavePng(JoinPath(dir, L"cpp_compact.png"), 920, 540);

        SetTextSize(15);
        SetLayout(1);
        SetTheme(true, 2);
        FilterChanged(0, L"", true);
        WaitForSnapshot();
        auto& files = panes[0].tab();
        for (int i = 0; i < (int)files.view.size(); ++i) {
            if (files.view[i].kind == FileKind::Image) {
                files.Select(i);
                break;
            }
        }
        SetTiles(0, true);
        SavePng(JoinPath(dir, L"cpp_gallery.png"), 1280, 800);
    }

    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        App* app = (App*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        if (msg == WM_NCCREATE) {
            auto* cs = (CREATESTRUCTW*)lp;
            app = (App*)cs->lpCreateParams;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)app);
        }
        return app ? app->WndProc(hwnd, msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
    }

    LRESULT WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
        case WM_GETOBJECT:
            if ((LONG)lp == UiaRootObjectId && hwnd == h) {
                EnsureAutomation();
                return UiaReturnRawElementProvider(h, wp, lp, automation.Get());
            }
            break;
        case WM_APP_ACCESS:
            if (automation && !minimized && IsWindowEnabled(h)) HandleAccess((int)wp, (AccessAction)lp);
            return 0;
        case WM_SETFOCUS: case WM_KILLFOCUS:
            Invalidate();
            break;
        case WM_NCCALCSIZE: {
            // Windows uses a plain RECT during creation and NCCALCSIZE_PARAMS
            // on subsequent resizes. Both must reserve the same custom chrome.
            if (IsZoomed(h)) {
                auto& rect = wp ? reinterpret_cast<NCCALCSIZE_PARAMS*>(lp)->rgrc[0]
                                : *reinterpret_cast<RECT*>(lp);
                UINT scale = GetDpiForWindow(h);
                int border = GetSystemMetricsForDpi(SM_CXPADDEDBORDER, scale);
                int padX = GetSystemMetricsForDpi(SM_CXFRAME, scale) + border;
                int padY = GetSystemMetricsForDpi(SM_CYFRAME, scale) + border;
                InflateRect(&rect, -padX, -padY);
            }
            return 0;
        }

        case WM_NCHITTEST: {
            POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            RECT rc{}; GetWindowRect(h, &rc);
            if (!IsZoomed(h)) {
                int b = MulDiv(6, (int)dpi, 96);
                bool l = pt.x < rc.left + b, r = pt.x >= rc.right - b;
                bool t = pt.y < rc.top + b, bt = pt.y >= rc.bottom - b;
                if (t && l) return HTTOPLEFT;
                if (t && r) return HTTOPRIGHT;
                if (bt && l) return HTBOTTOMLEFT;
                if (bt && r) return HTBOTTOMRIGHT;
                if (t) return HTTOP;
                if (bt) return HTBOTTOM;
                if (l) return HTLEFT;
                if (r) return HTRIGHT;
            }
            POINT cl = pt; ScreenToClient(h, &cl);
            float dx = cl.x * 96.0f / dpi, dy = cl.y * 96.0f / dpi;
            if (dy < ToolbarHeight && HitTestAt(dx, dy) < 0) return HTCAPTION;
            return HTCLIENT;
        }

        case WM_GETMINMAXINFO: {
            auto* mm = (MINMAXINFO*)lp;
            mm->ptMinTrackSize.x = MulDiv(920, (int)dpi, 96);
            mm->ptMinTrackSize.y = MulDiv(540, (int)dpi, 96);
            return 0;
        }

        case WM_DPICHANGED: {
            dpi = (float)HIWORD(wp);
            if (rt) rt->SetDpi(dpi, dpi);
            auto* nr = (RECT*)lp;
            SetWindowPos(h, nullptr, nr->left, nr->top, nr->right - nr->left, nr->bottom - nr->top, SWP_NOZORDER | SWP_NOACTIVATE);
            Invalidate();
            return 0;
        }

        case WM_SIZE: {
            UINT pw = LOWORD(lp), ph = HIWORD(lp);
            widthDip = pw * 96.0f / dpi;
            heightDip = ph * 96.0f / dpi;
            if (wp == SIZE_MINIMIZED) {
                minimized = true;
                KillTimer(h, THUMB_TIMER);
                KillTimer(h, MOTION_TIMER);
                motionPending = false;
                thumbs.ClearAll();
                thumbBitmaps.Clear();
                imageBrush.Reset();
                sidebarBrush.Reset();
                UpdatePreview();
                // A quick minimize/restore should not reallocate the entire
                // swap chain twice. Only trim it if the window stays hidden.
                if (rt) SetTimer(h, TRIM_TIMER, 2500, nullptr);
            } else {
                KillTimer(h, TRIM_TIMER);
                bool restored = std::exchange(minimized, false);
                const auto size = rt ? rt->GetPixelSize() : D2D1::SizeU();
                if (rt && pw && ph && (size.width != pw || size.height != ph) &&
                    FAILED(rt->Resize(D2D1::SizeU(pw, ph)))) {
                    DiscardDeviceResources();
                    hasPreviewEntry = false;
                    restored = true;
                }
                if (restored) UpdatePreview();
            }
            CloseInlineEdit(editIsFilter, !minimized);
            Invalidate();
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(h, &ps);
            Paint();
            EndPaint(h, &ps);
            return 0;
        }

        case WM_CTLCOLOREDIT:
            if ((HWND)lp == hEdit) {
                SetTextColor((HDC)wp, ToColorRef(pal.ink));
                SetBkColor((HDC)wp, ToColorRef(pal.card));
                if (!hEditBrush) hEditBrush = CreateSolidBrush(ToColorRef(pal.card));
                return (LRESULT)hEditBrush;
            }
            break;

        case WM_COMMAND:
            if (LOWORD(wp) == ID_INLINE_EDIT && HIWORD(wp) == EN_CHANGE && hEdit && editIsFilter && editPane >= 0) {
                int len = GetWindowTextLengthW(hEdit);
                std::wstring q(len, L'\0');
                GetWindowTextW(hEdit, q.data(), len + 1);
                FilterChanged(editPane, q, false);
                Invalidate();
            }
            break;

        case WM_MOUSEMOVE: {
            float x = GET_X_LPARAM(lp) * 96.0f / dpi;
            float y = GET_Y_LPARAM(lp) * 96.0f / dpi;
            if (draggingSplitV && areaRect.w > 0) {
                splitV = std::clamp((x - areaRect.x - 4) / (areaRect.w - 8), 0.2f, 0.8f);
                InvalidateMotion();
                return 0;
            }
            if (draggingSplitH && areaRect.h > 0) {
                splitH = std::clamp((y - areaRect.y - 4) / (areaRect.h - 8), 0.2f, 0.8f);
                InvalidateMotion();
                return 0;
            }
            if (draggingScroll && dragScrollPane >= 0) {
                auto& p = panes[dragScrollPane];
                float avail = std::max(1.0f, p.scrollTrack.h - p.scrollThumb.h);
                float ratio = std::clamp((y - p.scrollTrack.y - dragScrollOffset) / avail, 0.0f, 1.0f);
                p.tab().scrollY = ratio * std::max(0.0f, p.contentHeight - p.listRect.h);
                if (p.tiles) thumbs.DeferScroll();
                InvalidateMotion();
                return 0;
            }
            int idx = HitTestAt(x, y);
            if (idx != hoverIdx || (idx >= 0 && tipText.empty() && !Name(hits[idx]).empty())) {
                hoverIdx = idx;
                ShowTip(idx);
                if (tooltip && !tipText.empty()) {
                    MSG move{h, msg, wp, lp, (DWORD)GetMessageTime()};
                    GetCursorPos(&move.pt);
                    SendMessageW(tooltip, TTM_RELAYEVENT, 0, (LPARAM)&move);
                }
                Invalidate();
            }
            if (idx >= 0) {
                auto k = hits[idx].kind;
                if (k == HitKind::SplitterV) SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                else if (k == HitKind::SplitterH) SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
                else if (k == HitKind::PaneCrumbBlank || k == HitKind::PaneFilterBox) SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
                else SetCursor(LoadCursorW(nullptr, Enabled(hits[idx]) ? IDC_HAND : IDC_ARROW));
            } else SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, h, 0 };
            TrackMouseEvent(&tme);
            return 0;
        }

        case WM_MOUSELEAVE:
            if (hoverIdx != -1) { hoverIdx = -1; ShowTip(-1); Invalidate(); }
            return 0;

        case WM_LBUTTONDBLCLK: {
            if (keyFocus || keyboardMode) {
                keyFocus.reset();
                keyboardMode = false;
                Invalidate();
            }
            if (hEdit) CloseInlineEdit(editIsFilter);
            SetFocus(h);
            float x = GET_X_LPARAM(lp) * 96.0f / dpi;
            float y = GET_Y_LPARAM(lp) * 96.0f / dpi;
            int idx = HitTestAt(x, y);
            if (idx >= 0) {
                const auto& hz = hits[idx];
                if (!ValidHit(hz)) return 0;
                if (hz.kind == HitKind::PaneItem) {
                    activePane = hz.a;
                    auto& t = panes[hz.a].tab();
                    t.Select(hz.b);
                    UpdatePreview();
                    if (lastClickedPath == t.PathFor(t.view[hz.b])) ActionOpen(hz.a);
                    Invalidate();
                    return 0;
                }
                if (hz.kind == HitKind::PreviewImage) {
                    previewZoom = (previewZoom <= 1.01f) ? 2.0f : 1.0f;
                    Invalidate();
                    return 0;
                }
                HandleClick(hz, false, (wp & MK_CONTROL) != 0, (wp & MK_SHIFT) != 0);
            }
            return 0;
        }

        case WM_LBUTTONDOWN: {
            if (keyFocus || keyboardMode) {
                keyFocus.reset();
                keyboardMode = false;
                Invalidate();
            }
            if (hEdit) CloseInlineEdit(editIsFilter);
            SetFocus(h);
            float x = GET_X_LPARAM(lp) * 96.0f / dpi;
            float y = GET_Y_LPARAM(lp) * 96.0f / dpi;
            int idx = HitTestAt(x, y);
            if (idx >= 0) {
                const auto& hz = hits[idx];
                if (!ValidHit(hz)) return 0;
                lastClickedPath = hz.kind == HitKind::PaneItem
                    ? panes[hz.a].tab().PathFor(panes[hz.a].tab().view[hz.b]) : L"";
                if (hz.kind == HitKind::SplitterV) { draggingSplitV = true; SetCapture(h); return 0; }
                if (hz.kind == HitKind::SplitterH) { draggingSplitH = true; SetCapture(h); return 0; }
                if (hz.kind == HitKind::PaneScrollbar) {
                    draggingScroll = true;
                    dragScrollPane = hz.a;
                    auto& p = panes[hz.a];
                    dragScrollOffset = p.scrollThumb.contains(x, y) ? (y - p.scrollThumb.y) : (p.scrollThumb.h * 0.5f);
                    SetCapture(h);
                    return 0;
                }
                HandleClick(hz, false, (wp & MK_CONTROL) != 0, (wp & MK_SHIFT) != 0);
            } else {
                int pi = PaneAt(x, y);
                if (pi >= 0) { activePane = pi; UpdatePreview(); Invalidate(); }
            }
            return 0;
        }

        case WM_LBUTTONUP:
            if (draggingSplitV || draggingSplitH || draggingScroll) {
                draggingSplitV = draggingSplitH = draggingScroll = false;
                dragScrollPane = -1;
                ReleaseCapture();
                Invalidate();
            }
            return 0;

        case WM_RBUTTONDOWN: {
            if (keyFocus || keyboardMode) {
                keyFocus.reset();
                keyboardMode = false;
                Invalidate();
            }
            if (hEdit) CloseInlineEdit(editIsFilter);
            float x = GET_X_LPARAM(lp) * 96.0f / dpi;
            float y = GET_Y_LPARAM(lp) * 96.0f / dpi;
            int idx = HitTestAt(x, y);
            if (idx >= 0) HandleClick(hits[idx], true, false, false);
            else {
                int pi = PaneAt(x, y);
                if (pi >= 0) { activePane = pi; panes[pi].tab().ClearSelection(); UpdatePreview(); Invalidate(); ShowContextMenu(pi); }
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            ScreenToClient(h, &pt);
            float x = pt.x * 96.0f / dpi, y = pt.y * 96.0f / dpi;
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            ShowTip(-1); hoverIdx = -1;
            if (sideRect.contains(x, y)) {
                sideOffset = std::clamp(sideOffset - delta * 0.72f, 0.f, sideLimit);
                InvalidateMotion();
                return 0;
            }
            if (showPreview && previewStageRect.contains(x, y) && hasPreviewEntry && IsTextExt(previewEntry.ext)) {
                previewTextScroll = std::max(0.0f, previewTextScroll - delta * 0.45f);
                InvalidateMotion();
                return 0;
            }
            int pi = PaneAt(x, y);
            if (pi >= 0) {
                auto& p = panes[pi];
                float step = p.tiles ? std::min(96.f, RowHeight(p)) : RowHeight(p) * 2.5f;
                p.tab().scrollY -= (delta / 120.0f) * step;
                ClampScroll(pi);
                if (p.tiles) thumbs.DeferScroll();
                InvalidateMotion();
            }
            return 0;
        }

        case WM_KEYDOWN:
            if (!hEdit) HandleKey(wp);
            return 0;

        case WM_SYSKEYDOWN:
            if (!hEdit && (wp == 'P' || wp == VK_LEFT || wp == VK_RIGHT)) {
                HandleKey(wp);
                return 0;
            }
            break;

        case WM_CLIPBOARDUPDATE:
            if (!minimized) Invalidate();
            return 0;
        case WM_APP_DIRECTORY_READY:
            DirectoryReady((int)wp);
            return 0;
        case WM_APP_THUMB_READY:
            // One notification per batch. Keep progress visible even when the
            // background threads are completing many small images at once.
            if (minimized || !SetTimer(h, THUMB_TIMER, 16, nullptr)) {
                thumbs.Acknowledge();
                if (!minimized) Invalidate();
            }
            return 0;
        case WM_TIMER:
            if (wp == ZIP_TIMER) {
                CheckExtraction();
            } else if (wp == GIF_TIMER) {
                KillTimer(h, GIF_TIMER);
                if (showPreview && !minimized && !previewLoading && hasPreviewEntry && previewEntry.ext == L".gif")
                    thumbs.SetPreview(previewSeq, previewPath, previewEntry.ext);
            } else if (wp == MOTION_TIMER) {
                KillTimer(h, MOTION_TIMER);
                if (std::exchange(motionPending, false) && !minimized) Invalidate();
            } else if (wp == TRIM_TIMER) {
                KillTimer(h, TRIM_TIMER);
                if (minimized && rt && FAILED(rt->Resize(D2D1::SizeU(1, 1)))) DiscardDeviceResources();
            } else if (wp == THUMB_TIMER) {
                KillTimer(h, wp);
                thumbs.Acknowledge();
                if (!minimized) Invalidate();
            } else if (wp >= FILTER_TIMER && wp < FILTER_TIMER + 4) {
                int pane = (int)(wp - FILTER_TIMER);
                if (pane < layoutCount && panes[pane].tab().filterPending) ApplyPaneFilterSort(pane);
            }
            return 0;
        case WM_APP_PREVIEW_READY:
            if ((uint64_t)wp == previewSeq) {
                if (auto result = thumbs.TakePreview(previewSeq)) {
                    previewLoading = false;
                    previewFailed = !result->ok;
                    auto& frame = result->image;
                    if (previewBitmap && result->ok && !frame.bgra.empty() &&
                        previewBitmap->GetPixelSize().width == (UINT)frame.width &&
                        previewBitmap->GetPixelSize().height == (UINT)frame.height &&
                        SUCCEEDED(previewBitmap->CopyFromMemory(nullptr, frame.bgra.data(), frame.width * 4))) {
                        std::vector<uint8_t>().swap(frame.bgra);
                    } else previewBitmap.Reset();
                    previewPixels = std::move(frame);
                    if (result->ok && result->delay && !minimized && showPreview)
                        SetTimer(h, GIF_TIMER, result->delay, nullptr);
                    previewText = std::move(result->text);
                    Invalidate();
                }
            }
            return 0;

        case WM_DESTROY:
            KillTimer(h, ZIP_TIMER);
            extraction.Stop();
            RemoveClipboardFormatListener(h);
            if (automation) {
                automation->Publish(nullptr);
                UiaDisconnectProvider(automation.Get());
                UiaReturnRawElementProvider(h, 0, 0, nullptr);
                automation.Reset();
            }
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(h, msg, wp, lp);
    }
};

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    std::wstring shotDir;
    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 1; i + 1 < argc; ++i) {
            if (wcscmp(argv[i], L"--shot") == 0) shotDir = argv[i + 1];
        }
        LocalFree(argv);
    }

    App app;
    if (!app.Init(hInst, shotDir)) {
        bool captured = app.hwnd && !shotDir.empty();
        app.Shutdown();
        return captured ? 0 : 1;
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    app.Shutdown();
    return 0;
}
