#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cmath>
#include <string>
#include <vector>
#include <set>
#include <unordered_map>
#include <memory>
#include <algorithm>

#include "theme.h"
#include "fs_ops.h"

using Microsoft::WRL::ComPtr;
using namespace fd;

namespace {

constexpr int ID_INLINE_EDIT = 5001;

struct TabState {
    std::wstring path;
    std::vector<std::wstring> back, forward;
    std::wstring query;
    int sortCol = 0;
    bool sortDesc = false;
    float scrollY = 0;
    std::vector<Entry> source;
    std::vector<Entry> view;
    std::wstring errorMsg;
    std::set<int> selected;
    int anchorIdx = -1;
    int focusIdx = -1;
};

struct PaneState {
    std::vector<TabState> tabs;
    int currentTab = 0;
    bool tiles = false;
    RectF bounds{};
    RectF listRect{};
    RectF scrollTrack{};
    RectF scrollThumb{};
    float contentHeight = 0;
    RectF pathBoxRect{};
    RectF filterBoxRect{};

    TabState& tab() { return tabs[currentTab]; }
    const TabState& tab() const { return tabs[currentTab]; }
};

enum class HitKind {
    None,
    WinMin, WinMax, WinClose,
    LayoutBtn, FontDec, FontInc, ThemeDot, DarkToggle,
    SideLink, SideDrive, SidePin,
    CmdNew, CmdCut, CmdCopy, CmdPaste, CmdRename, CmdDelete, CmdExplore, CmdPreview,
    PaneTab, PaneTabClose, PaneNewTab, PaneViewList, PaneViewTile,
    PaneBack, PaneFwd, PaneUp, PaneRefresh,
    PaneCrumb, PaneCrumbBlank, PaneFilterBox,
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
};

// Lightweight modal prompt dialog for New Folder / Rename
struct PromptData {
    std::wstring title;
    std::wstring text;
    bool dark = false;
    bool ok = false;
    HWND hEdit = nullptr;
    HFONT hFont = nullptr;
    HBRUSH hBg = nullptr;
    HBRUSH hEditBg = nullptr;
    COLORREF fg = 0, bg = 0, editBg = 0;
};

LRESULT CALLBACK PromptWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* d = (PromptData*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        auto* cs = (CREATESTRUCTW*)lp;
        d = (PromptData*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)d);
        BOOL darkMode = d->dark ? TRUE : FALSE;
        DwmSetWindowAttribute(hwnd, 20, &darkMode, sizeof(darkMode));
        int round = 2;
        DwmSetWindowAttribute(hwnd, 33, &round, sizeof(round));

        UINT dpi = GetDpiForWindow(hwnd);
        auto S = [&](int v) { return MulDiv(v, (int)dpi, 96); };
        d->hFont = CreateFontW(-S(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
        d->hEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", d->text.c_str(),
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                   S(18), S(18), S(344), S(30), hwnd, (HMENU)101, nullptr, nullptr);
        HWND hCancel = CreateWindowW(L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                     S(200), S(64), S(76), S(30), hwnd, (HMENU)IDCANCEL, nullptr, nullptr);
        HWND hOk = CreateWindowW(L"BUTTON", L"确定", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                 S(286), S(64), S(76), S(30), hwnd, (HMENU)IDOK, nullptr, nullptr);
        SendMessageW(d->hEdit, WM_SETFONT, (WPARAM)d->hFont, TRUE);
        SendMessageW(hCancel, WM_SETFONT, (WPARAM)d->hFont, TRUE);
        SendMessageW(hOk, WM_SETFONT, (WPARAM)d->hFont, TRUE);
        SetFocus(d->hEdit);
        auto dot = d->text.find_last_of(L'.');
        int selEnd = (dot != std::wstring::npos && dot > 0) ? (int)dot : (int)d->text.size();
        SendMessageW(d->hEdit, EM_SETSEL, 0, selEnd);
        return 0;
    }
    case WM_CTLCOLORDLG:
    case WM_CTLCOLORSTATIC:
        if (d) { SetTextColor((HDC)wp, d->fg); SetBkColor((HDC)wp, d->bg); return (LRESULT)d->hBg; }
        break;
    case WM_CTLCOLOREDIT:
        if (d) { SetTextColor((HDC)wp, d->fg); SetBkColor((HDC)wp, d->editBg); return (LRESULT)d->hEditBg; }
        break;
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK && d) {
            int len = GetWindowTextLengthW(d->hEdit);
            d->text.resize(len);
            GetWindowTextW(d->hEdit, d->text.data(), len + 1);
            d->ok = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (LOWORD(wp) == IDCANCEL) { DestroyWindow(hwnd); return 0; }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (d && d->hFont) { DeleteObject(d->hFont); d->hFont = nullptr; }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool ShowPromptDialog(HWND owner, const std::wstring& title, std::wstring& value, const Palette& pal, bool dark) {
    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = PromptWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"FlowDeskPrompt";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        reg = true;
    }
    PromptData d;
    d.title = title;
    d.text = value;
    d.dark = dark;
    d.fg = ToColorRef(pal.ink);
    d.bg = ToColorRef(pal.card);
    d.editBg = ToColorRef(pal.surface);
    d.hBg = CreateSolidBrush(d.bg);
    d.hEditBg = CreateSolidBrush(d.editBg);

    UINT dpi = GetDpiForWindow(owner);
    int w = MulDiv(396, (int)dpi, 96);
    int h = MulDiv(146, (int)dpi, 96);
    RECT rc{};
    GetWindowRect(owner, &rc);
    int x = rc.left + ((rc.right - rc.left) - w) / 2;
    int y = rc.top + ((rc.bottom - rc.top) - h) / 2;

    EnableWindow(owner, FALSE);
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"FlowDeskPrompt", title.c_str(),
                               WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                               x, y, w, h, owner, nullptr, GetModuleHandleW(nullptr), &d);
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) { SendMessageW(dlg, WM_COMMAND, IDCANCEL, 0); continue; }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) { SendMessageW(dlg, WM_COMMAND, IDOK, 0); continue; }
        if (!IsDialogMessageW(dlg, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
    DeleteObject(d.hBg);
    DeleteObject(d.hEditBg);
    if (d.ok) { value = d.text; return true; }
    return false;
}

class App {
public:
    HWND hwnd = nullptr;
    float dpi = 96.0f;
    float widthDip = 1280.0f, heightDip = 800.0f;

    // Settings / UI state
    bool dark = false;
    int themeIdx = 0;
    int textSize = 14;
    int layoutCount = 2; // 1, 2, 4
    bool showPreview = false;
    float splitV = 0.5f, splitH = 0.5f;
    int activePane = 0;
    PaneState panes[4];
    std::vector<std::pair<std::wstring, std::pair<std::wstring, std::wstring>>> quickLinks; // icon, label, path
    std::vector<std::wstring> pins;
    std::vector<DriveItem> drives;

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
    float previewZoom = 1.0f;
    RectF previewStageRect{};

    // Interaction state
    std::vector<HitZone> hits;
    int hoverIdx = -1;
    bool draggingScroll = false;
    int dragScrollPane = -1;
    float dragScrollOffset = 0;
    bool draggingSplitV = false, draggingSplitH = false;
    RectF areaRect{};
    DWORD lastClickTick = 0;
    int lastClickPane = -1, lastClickItem = -1;

    // Inline Edit state (address or filter)
    HWND hEdit = nullptr;
    WNDPROC origEditProc = nullptr;
    HFONT hEditFont = nullptr;
    HBRUSH hEditBrush = nullptr;
    int editPane = -1;
    bool editIsFilter = false;

    // Direct2D / DirectWrite / WIC
    ComPtr<ID2D1Factory> d2dFactory;
    ComPtr<IDWriteFactory> dwFactory;
    ComPtr<IWICImagingFactory> wicFactory;
    ComPtr<ID2D1HwndRenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<IDWriteTextFormat> fmtBody, fmtBodyBold, fmtSmall, fmtSmallBold, fmtMicro, fmtMono, fmtIcon, fmtIconSm, fmtIconLg;
    std::unordered_map<std::wstring, ComPtr<ID2D1Bitmap>> thumbBitmaps;
    ThumbEngine thumbs;

    Palette pal{};

    bool Init(HINSTANCE hInst, const std::wstring& shotDir) {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory.GetAddressOf());
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dwFactory.GetAddressOf()));
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wicFactory));

        pal = MakePalette(dark, themeIdx);

        auto addQuick = [&](const wchar_t* ic, const wchar_t* name, REFKNOWNFOLDERID id) {
            auto p = GetKnownFolder(id);
            if (!p.empty()) quickLinks.push_back({ ic, { name, p } });
        };
        addQuick(L"\uE80F", L"个人目录", FOLDERID_Profile);
        addQuick(L"\uE7F4", L"桌面", FOLDERID_Desktop);
        addQuick(L"\uE896", L"下载", FOLDERID_Downloads);
        addQuick(L"\uE8A5", L"文档", FOLDERID_Documents);
        addQuick(L"\uEB9F", L"图片", FOLDERID_Pictures);
        addQuick(L"\uE714", L"视频", FOLDERID_Videos);
        drives = GetDrives();

        std::wstring startDir = GetKnownFolder(FOLDERID_Profile);
        if (startDir.empty()) startDir = L"C:\\";
        std::wstring dlDir = GetKnownFolder(FOLDERID_Downloads);
        if (dlDir.empty()) dlDir = L"C:\\";
        for (int i = 0; i < 4; ++i) {
            TabState t;
            t.path = (i == 0) ? startDir : (i == 1 ? dlDir : L"C:\\");
            panes[i].tabs.push_back(std::move(t));
        }

        WNDCLASSEXW wc{ sizeof(wc) };
        wc.lpfnWndProc = StaticWndProc;
        wc.hInstance = hInst;
        wc.lpszClassName = L"FlowDeskCppMain";
        wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.style = CS_DBLCLKS;
        RegisterClassExW(&wc);

        int initW = 1280, initH = 800;
        int sx = GetSystemMetrics(SM_CXSCREEN), sy = GetSystemMetrics(SM_CYSCREEN);
        hwnd = CreateWindowExW(0, wc.lpszClassName, L"FlowDesk", WS_OVERLAPPEDWINDOW,
                               (sx - initW) / 2, (sy - initH) / 2, initW, initH,
                               nullptr, nullptr, hInst, this);
        if (!hwnd) return false;

        dpi = (float)GetDpiForWindow(hwnd);
        RebuildTextFormats();
        ApplyNativeChrome();
        thumbs.Start(hwnd);

        for (int i = 0; i < layoutCount; ++i) ReloadPane(i);

        if (!shotDir.empty()) {
            CaptureShots(shotDir);
            return false;
        }

        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);
        return true;
    }

    void Shutdown() {
        thumbs.Stop();
        CloseInlineEdit(false);
        if (hEditBrush) { DeleteObject(hEditBrush); hEditBrush = nullptr; }
        if (hEditFont) { DeleteObject(hEditFont); hEditFont = nullptr; }
        DiscardDeviceResources();
        CoUninitialize();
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
        rt.Reset();
        brush.Reset();
        thumbBitmaps.clear();
        previewBitmap.Reset();
    }

    bool EnsureRenderTarget() {
        if (rt) return true;
        RECT rc{};
        GetClientRect(hwnd, &rc);
        D2D1_SIZE_U sz = D2D1::SizeU(std::max(1L, rc.right - rc.left), std::max(1L, rc.bottom - rc.top));
        if (FAILED(d2dFactory->CreateHwndRenderTarget(
                D2D1::RenderTargetProperties(),
                D2D1::HwndRenderTargetProperties(hwnd, sz, D2D1_PRESENT_OPTIONS_NONE),
                &rt))) return false;
        rt->SetDpi(dpi, dpi);
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
        rt->CreateSolidColorBrush(pal.ink, &brush);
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
        fmtBody      = makeFmt(L"Microsoft YaHei UI", base, DWRITE_FONT_WEIGHT_NORMAL);
        fmtBodyBold  = makeFmt(L"Microsoft YaHei UI", base, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtSmall     = makeFmt(L"Microsoft YaHei UI", base - 1.5f, DWRITE_FONT_WEIGHT_NORMAL);
        fmtSmallBold = makeFmt(L"Microsoft YaHei UI", base - 1.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtMicro     = makeFmt(L"Microsoft YaHei UI", std::max(10.5f, base - 3.0f), DWRITE_FONT_WEIGHT_NORMAL);
        fmtIcon      = makeFmt(L"Segoe MDL2 Assets", 13.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtIconSm    = makeFmt(L"Segoe MDL2 Assets", 10.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtIconLg    = makeFmt(L"Segoe MDL2 Assets", 28.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);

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

    // Reload & directory helpers
    void ReloadPane(int idx) {
        if (idx < 0 || idx >= 4) return;
        auto& t = panes[idx].tab();
        std::wstring err;
        ReadDirectory(t.path, t.source, err);
        t.errorMsg = err;
        ApplyPaneFilterSort(idx, true);
        if (idx == activePane) UpdatePreview();
        Invalidate();
    }

    void ApplyPaneFilterSort(int idx, bool clearSel) {
        auto& t = panes[idx].tab();
        FilterAndSort(t.source, t.query, t.sortCol, t.sortDesc, t.view);
        if (clearSel) {
            t.selected.clear();
            t.anchorIdx = -1;
            t.focusIdx = -1;
            t.scrollY = 0;
        }
        ClampScroll(idx);
    }

    void NavigatePane(int idx, std::wstring path, bool recordHistory = true) {
        path = TrimTrailingSlash(path);
        if (path.empty()) return;
        DWORD attr = GetFileAttributesW(path.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            MessageBoxW(hwnd, (L"路径不存在或无法访问：\n" + path).c_str(), L"FlowDesk", MB_OK | MB_ICONWARNING);
            return;
        }
        auto& t = panes[idx].tab();
        if (recordHistory && !EqualsICase(t.path, path)) {
            t.back.push_back(t.path);
            t.forward.clear();
        }
        t.path = path;
        t.query.clear();
        ReloadPane(idx);
    }

    void TravelPane(int idx, bool forward) {
        auto& t = panes[idx].tab();
        auto& src = forward ? t.forward : t.back;
        auto& dst = forward ? t.back : t.forward;
        if (src.empty()) return;
        std::wstring target = src.back();
        src.pop_back();
        dst.push_back(t.path);
        t.path = target;
        t.query.clear();
        ReloadPane(idx);
    }

    void UpPane(int idx) {
        auto p = ParentPath(panes[idx].tab().path);
        if (!p.empty()) NavigatePane(idx, p);
    }

    void NewTab(int idx, const std::wstring& path) {
        TabState t;
        t.path = path;
        panes[idx].tabs.push_back(std::move(t));
        panes[idx].currentTab = (int)panes[idx].tabs.size() - 1;
        ReloadPane(idx);
    }

    void CloseTab(int idx, int tabIdx) {
        auto& p = panes[idx];
        if (p.tabs.size() <= 1) return;
        p.tabs.erase(p.tabs.begin() + tabIdx);
        if (p.currentTab >= (int)p.tabs.size()) p.currentTab = (int)p.tabs.size() - 1;
        ReloadPane(idx);
    }

    void SetLayout(int n) {
        layoutCount = (n == 1) ? 1 : (n == 4 ? 4 : 2);
        if (activePane >= layoutCount) activePane = 0;
        for (int i = 0; i < layoutCount; ++i) {
            if (panes[i].tab().source.empty() && panes[i].tab().errorMsg.empty()) ReloadPane(i);
        }
        UpdatePreview();
        Invalidate();
    }

    void SetTheme(bool isDark, int theme) {
        dark = isDark;
        themeIdx = std::clamp(theme, 0, 2);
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

    std::vector<std::wstring> SelectedPaths(int idx) {
        std::vector<std::wstring> res;
        auto& t = panes[idx].tab();
        for (int i : t.selected) if (i >= 0 && i < (int)t.view.size()) res.push_back(t.view[i].path);
        return res;
    }

    const Entry* PrimarySelection(int idx) {
        auto& t = panes[idx].tab();
        if (t.selected.size() != 1) return nullptr;
        int i = *t.selected.begin();
        if (i < 0 || i >= (int)t.view.size()) return nullptr;
        return &t.view[i];
    }

    void UpdatePreview() {
        if (!showPreview) {
            previewPath.clear();
            hasPreviewEntry = false;
            previewBitmap.Reset();
            return;
        }
        const Entry* e = PrimarySelection(activePane);
        if (!e) {
            previewPath.clear();
            hasPreviewEntry = false;
            previewBitmap.Reset();
            previewText.clear();
            Invalidate();
            return;
        }
        if (EqualsICase(previewPath, e->path)) return;
        previewPath = e->path;
        previewEntry = *e;
        hasPreviewEntry = true;
        previewBitmap.Reset();
        previewPixels = {};
        previewText.clear();
        previewTextScroll = 0;
        previewZoom = 1.0f;
        previewLoading = false;
        previewFailed = false;

        if (e->folder) {
            Invalidate();
            return;
        }
        if (IsImageExt(e->ext) || IsVideoExt(e->ext)) {
            previewLoading = true;
            uint64_t seq = ++previewSeq;
            thumbs.RequestPreview(e->path, IsVideoExt(e->ext), seq);
        } else if (IsTextExt(e->ext)) {
            previewText = ReadTextPreview(e->path);
        }
        Invalidate();
    }

    void RefreshVisiblePanes() {
        drives = GetDrives();
        for (int i = 0; i < layoutCount; ++i) ReloadPane(i);
    }

    // File actions
    void ActionOpen(int idx) {
        const Entry* e = PrimarySelection(idx);
        if (!e) return;
        if (e->folder) NavigatePane(idx, e->path);
        else OpenWithShell(hwnd, e->path);
    }

    void ActionNewFolder(int idx) {
        std::wstring name = L"新建文件夹";
        if (!ShowPromptDialog(hwnd, L"新建文件夹", name, pal, dark)) return;
        if (name.empty()) return;
        std::wstring dest = JoinPath(panes[idx].tab().path, name);
        if (!CreateDirectoryW(dest.c_str(), nullptr)) {
            MessageBoxW(hwnd, L"无法创建文件夹，名称可能无效或已存在。", L"FlowDesk", MB_OK | MB_ICONWARNING);
            return;
        }
        RefreshVisiblePanes();
    }

    void ActionRename(int idx) {
        const Entry* e = PrimarySelection(idx);
        if (!e) return;
        std::wstring name = e->name;
        if (!ShowPromptDialog(hwnd, L"重命名", name, pal, dark)) return;
        if (name.empty() || name == e->name) return;
        std::wstring dest = JoinPath(panes[idx].tab().path, name);
        if (!MoveFileW(e->path.c_str(), dest.c_str())) {
            MessageBoxW(hwnd, L"重命名失败，请检查名称或文件占用状态。", L"FlowDesk", MB_OK | MB_ICONWARNING);
            return;
        }
        RefreshVisiblePanes();
    }

    void ActionDelete(int idx) {
        auto paths = SelectedPaths(idx);
        if (paths.empty()) return;
        std::wstring msg = L"确定将所选的 " + std::to_wstring(paths.size()) + L" 项移至回收站？";
        if (MessageBoxW(hwnd, msg.c_str(), L"删除确认", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
        RunShellOp(hwnd, FO_DELETE, paths, L"");
        RefreshVisiblePanes();
    }

    void ActionCopy(int idx, bool cut) {
        auto paths = SelectedPaths(idx);
        if (!paths.empty()) ClipboardSetFiles(hwnd, paths, cut);
    }

    void ActionPaste(int idx) {
        if (ClipboardPasteFiles(hwnd, panes[idx].tab().path)) RefreshVisiblePanes();
    }

    // Inline Win32 EDIT for address / filter
    static LRESULT CALLBACK InlineEditProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        auto* app = (App*)GetWindowLongPtrW(h, GWLP_USERDATA);
        if (msg == WM_KEYDOWN) {
            if (wp == VK_RETURN) { app->CloseInlineEdit(true); return 0; }
            if (wp == VK_ESCAPE) { app->CloseInlineEdit(false); return 0; }
        } else if (msg == WM_KILLFOCUS) {
            app->CloseInlineEdit(app->editIsFilter);
            return 0;
        }
        return CallWindowProcW(app->origEditProc, h, msg, wp, lp);
    }

    void OpenInlineEdit(int paneIdx, bool isFilter) {
        CloseInlineEdit(false);
        editPane = paneIdx;
        editIsFilter = isFilter;
        const RectF& r = isFilter ? panes[paneIdx].filterBoxRect : panes[paneIdx].pathBoxRect;
        if (r.empty()) return;

        float scale = dpi / 96.0f;
        int x = (int)((r.x + (isFilter ? 24.0f : 6.0f)) * scale);
        int y = (int)((r.y + 4.0f) * scale);
        int w = std::max(40, (int)((r.w - (isFilter ? 30.0f : 12.0f)) * scale));
        int h = std::max(18, (int)((r.h - 8.0f) * scale));

        const std::wstring& initText = isFilter ? panes[paneIdx].tab().query : panes[paneIdx].tab().path;
        hEdit = CreateWindowExW(0, L"EDIT", initText.c_str(),
                                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                x, y, w, h, hwnd, (HMENU)(INT_PTR)ID_INLINE_EDIT, GetModuleHandleW(nullptr), nullptr);
        if (!hEdit) return;
        if (hEditFont) DeleteObject(hEditFont);
        hEditFont = CreateFontW(-(int)((textSize - 1.0f) * scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
        SendMessageW(hEdit, WM_SETFONT, (WPARAM)hEditFont, TRUE);
        SetWindowLongPtrW(hEdit, GWLP_USERDATA, (LONG_PTR)this);
        origEditProc = (WNDPROC)SetWindowLongPtrW(hEdit, GWLP_WNDPROC, (LONG_PTR)InlineEditProc);
        SetFocus(hEdit);
        SendMessageW(hEdit, EM_SETSEL, 0, -1);
        Invalidate();
    }

    void CloseInlineEdit(bool commit) {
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
        DestroyWindow(h);

        if (commit && pIdx >= 0 && pIdx < 4) {
            if (isF) {
                panes[pIdx].tab().query = text;
                ApplyPaneFilterSort(pIdx, true);
            } else if (!text.empty()) {
                NavigatePane(pIdx, text);
            }
        }
        SetFocus(hwnd);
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

    void DrawFolderIcon(ID2D1RenderTarget* t, float cx, float cy, float scale = 1.0f) {
        float w = 16.0f * scale, h = 13.0f * scale;
        float x = cx - w * 0.5f, y = cy - h * 0.5f;
        FillRect(t, { x, y + 1.0f * scale, 6.5f * scale, 4.0f * scale }, pal.folderBack, 1.8f * scale);
        FillRect(t, { x, y + 2.5f * scale, w, h - 2.5f * scale }, pal.folderBack, 2.2f * scale);
        FillRect(t, { x, y + 4.3f * scale, w, h - 4.3f * scale }, pal.folderFront, 2.2f * scale);
    }

    void DrawBrandMark(ID2D1RenderTarget* t, RectF r) {
        FillRect(t, r, pal.accent, 6.0f);
        RectF in = r.inset(5.0f, 5.0f);
        float gap = 2.0f;
        float lw = (in.w - gap) * 0.44f;
        float rw = in.w - gap - lw;
        float th = (in.h - gap) * 0.52f;
        FillRect(t, { in.x, in.y, lw, in.h }, D2D1::ColorF(1, 1, 1, 0.96f), 1.5f);
        FillRect(t, { in.x + lw + gap, in.y, rw, th }, D2D1::ColorF(1, 1, 1, 0.72f), 1.5f);
        FillRect(t, { in.x + lw + gap, in.y + th + gap, rw, in.h - th - gap }, D2D1::ColorF(1, 1, 1, 0.45f), 1.5f);
    }

    ID2D1Bitmap* GetOrUploadBitmap(ID2D1RenderTarget* t, const std::wstring& path, bool isVideo) {
        if (auto it = thumbBitmaps.find(path); it != thumbBitmaps.end()) return it->second.Get();
        DecodedImage img;
        if (thumbs.TryGetThumb(path, img) && img.width > 0 && img.height > 0) {
            ComPtr<ID2D1Bitmap> bmp;
            D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            if (SUCCEEDED(t->CreateBitmap(D2D1::SizeU(img.width, img.height), img.bgra.data(), img.width * 4, props, &bmp))) {
                auto* ptr = bmp.Get();
                if (thumbBitmaps.size() > 160) thumbBitmaps.clear();
                thumbBitmaps[path] = std::move(bmp);
                return ptr;
            }
        } else if (!thumbs.IsFailed(path)) {
            thumbs.RequestThumb(path, isVideo);
        }
        return nullptr;
    }

    void DrawRoundedBitmap(ID2D1RenderTarget* t, ID2D1Bitmap* bmp, RectF box, float radius) {
        auto sz = bmp->GetSize();
        if (sz.width <= 0 || sz.height <= 0) return;
        float s = std::min(box.w / sz.width, box.h / sz.height);
        float dw = sz.width * s, dh = sz.height * s;
        RectF dst = { box.x + (box.w - dw) * 0.5f, box.y + (box.h - dh) * 0.5f, dw, dh };
        ComPtr<ID2D1RoundedRectangleGeometry> geo;
        d2dFactory->CreateRoundedRectangleGeometry(dst.rounded(radius), &geo);
        ComPtr<ID2D1Layer> layer;
        if (geo && SUCCEEDED(t->CreateLayer(&layer))) {
            t->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), geo.Get()), layer.Get());
            t->DrawBitmap(bmp, dst.d2d(), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            t->PopLayer();
        } else {
            t->DrawBitmap(bmp, dst.d2d(), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
    }

    void AddHit(RectF r, HitKind k, int a = 0, int b = 0, const std::wstring& str = L"") {
        hits.push_back({ r, k, a, b, str });
    }

    bool IsHovered(HitKind k, int a = 0, int b = 0) const {
        if (hoverIdx < 0 || hoverIdx >= (int)hits.size()) return false;
        const auto& h = hits[hoverIdx];
        return h.kind == k && h.a == a && h.b == b;
    }

    bool IsHoveredStr(HitKind k, const std::wstring& s) const {
        if (hoverIdx < 0 || hoverIdx >= (int)hits.size()) return false;
        const auto& h = hits[hoverIdx];
        return h.kind == k && EqualsICase(h.str, s);
    }

    float RowHeight() const { return (float)textSize + 20.0f; }

    void ClampScroll(int idx) {
        auto& p = panes[idx];
        auto& t = p.tab();
        float viewH = std::max(1.0f, p.listRect.h);
        float maxScroll = std::max(0.0f, p.contentHeight - viewH);
        t.scrollY = std::clamp(t.scrollY, 0.0f, maxScroll);
    }

    // Master Layout + Render
    void Render(ID2D1RenderTarget* t, float W, float H) {
        auto prevHits = std::move(hits);
        hits.clear();
        hits.reserve(256);

        // Preserve hover identity across frames
        HitKind hovKind = HitKind::None;
        int hovA = 0, hovB = 0;
        std::wstring hovStr;
        if (hoverIdx >= 0 && hoverIdx < (int)prevHits.size()) {
            hovKind = prevHits[hoverIdx].kind;
            hovA = prevHits[hoverIdx].a;
            hovB = prevHits[hoverIdx].b;
            hovStr = prevHits[hoverIdx].str;
        }
        auto isHov = [&](HitKind k, int a = 0, int b = 0) { return hovKind == k && hovA == a && hovB == b; };
        auto isHovS = [&](HitKind k, const std::wstring& s) { return hovKind == k && EqualsICase(hovStr, s); };

        t->Clear(pal.base);

        const float titleH = 44.0f;
        const float statusH = 26.0f;
        const bool showSide = !(showPreview && W < 1140.0f);
        const float sideW = showSide ? 196.0f : 0.0f;

        // 1. Minimalist Integrated Titlebar
        FillRect(t, { 0, 0, W, titleH }, pal.chrome);
        DrawLine(t, 0, titleH - 0.5f, W, titleH - 0.5f, pal.line);

        DrawBrandMark(t, { 16, 11, 22, 22 });
        float brandW = MeasureTextW(fmtBodyBold.Get(), L"FlowDesk");
        DrawTxt(t, L"FlowDesk", { 46, 0, brandW + 4, titleH }, fmtBodyBold.Get(), pal.ink);
        DrawTxt(t, L"C++", { 46 + brandW + 8, 1, 34, titleH }, fmtMicro.Get(), pal.muted);

        // Layout buttons
        float lx = showSide ? 204.0f : 154.0f;
        struct LayBtn { int n; const wchar_t* ic; const wchar_t* lb; };
        LayBtn lays[3] = { {1, L"\uE739", L"单栏"}, {2, L"\uE8A9", L"双栏"}, {4, L"\uE80A", L"四格"} };
        for (auto& lb : lays) {
            RectF r = { lx, 9, 64, 26 };
            bool on = (layoutCount == lb.n);
            if (on || isHov(HitKind::LayoutBtn, lb.n)) FillRect(t, r, pal.hover, 6.0f);
            DrawTxt(t, lb.ic, { r.x + 8, r.y, 16, r.h }, fmtIcon.Get(), on ? pal.ink : pal.sub, DWRITE_TEXT_ALIGNMENT_CENTER);
            DrawTxt(t, lb.lb, { r.x + 28, r.y, 34, r.h }, on ? fmtSmallBold.Get() : fmtSmall.Get(), on ? pal.ink : pal.sub);
            AddHit(r, HitKind::LayoutBtn, lb.n);
            lx += 68.0f;
        }

        // Caption buttons right
        float rx = W - 6.0f;
        auto drawCap = [&](HitKind k, const wchar_t* ic, bool isClose) {
            rx -= 38.0f;
            RectF r = { rx, 7, 36, 30 };
            bool h = isHov(k);
            if (h) FillRect(t, r, isClose ? Hex(0xDC2626) : pal.hover, 6.0f);
            DrawTxt(t, ic, r, fmtIconSm.Get(), (h && isClose) ? Hex(0xFFFFFF) : (h ? pal.ink : pal.sub), DWRITE_TEXT_ALIGNMENT_CENTER);
            AddHit(r, k);
        };
        drawCap(HitKind::WinClose, L"\uE8BB", true);
        drawCap(HitKind::WinMax, IsZoomed(hwnd) ? L"\uE923" : L"\uE922", false);
        drawCap(HitKind::WinMin, L"\uE921", false);

        rx -= 8.0f;
        DrawLine(t, rx, 15, rx, 29, pal.line);
        rx -= 8.0f;

        // Dark mode icon toggle
        rx -= 28.0f;
        RectF darkR = { rx, 9, 28, 26 };
        if (isHov(HitKind::DarkToggle)) FillRect(t, darkR, pal.hover, 6.0f);
        DrawTxt(t, dark ? L"\uE706" : L"\uE708", darkR, fmtIcon.Get(), pal.sub, DWRITE_TEXT_ALIGNMENT_CENTER);
        AddHit(darkR, HitKind::DarkToggle);
        rx -= 8.0f;

        // 3 Theme Dots
        for (int k = 2; k >= 0; --k) {
            rx -= 22.0f;
            RectF dr = { rx, 9, 22, 26 };
            if (isHov(HitKind::ThemeDot, k)) FillRect(t, dr, pal.hover, 6.0f);
            float sz = (k == themeIdx) ? 13.0f : 10.0f;
            auto col = pal.themeDots[k];
            if (k != themeIdx) col.a = 0.45f;
            FillRect(t, { dr.x + (dr.w - sz) * 0.5f, dr.y + (dr.h - sz) * 0.5f, sz, sz }, col, sz * 0.5f);
            AddHit(dr, HitKind::ThemeDot, k);
        }

        rx -= 8.0f;
        DrawLine(t, rx, 15, rx, 29, pal.line);
        rx -= 8.0f;

        // Font A- 14 A+
        rx -= 28.0f;
        RectF fInc = { rx, 9, 28, 26 };
        if (isHov(HitKind::FontInc)) FillRect(t, fInc, pal.hover, 6.0f);
        DrawTxt(t, L"A+", fInc, fmtSmall.Get(), pal.sub, DWRITE_TEXT_ALIGNMENT_CENTER);
        AddHit(fInc, HitKind::FontInc);

        rx -= 24.0f;
        DrawTxt(t, std::to_wstring(textSize), { rx, 9, 24, 26 }, fmtSmall.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);

        rx -= 28.0f;
        RectF fDec = { rx, 9, 28, 26 };
        if (isHov(HitKind::FontDec)) FillRect(t, fDec, pal.hover, 6.0f);
        DrawTxt(t, L"A−", fDec, fmtSmall.Get(), pal.sub, DWRITE_TEXT_ALIGNMENT_CENTER);
        AddHit(fDec, HitKind::FontDec);

        // 2. Minimalist Bottom Status Bar
        float statusY = H - statusH;
        FillRect(t, { 0, statusY, W, statusH }, pal.chrome);
        DrawLine(t, 0, statusY + 0.5f, W, statusY + 0.5f, pal.line);
        std::wstring stText = L"窗格 " + std::to_wstring(activePane + 1) + L"  ·  " + panes[activePane].tab().path;
        DrawTxt(t, stText, { 14, statusY, W - 28, statusH }, fmtMicro.Get(), pal.muted);

        // 3. Minimalist Sidebar
        if (showSide) {
            RectF sideR = { 0, titleH, sideW, H - titleH - statusH };
            FillRect(t, sideR, pal.chrome);
            DrawLine(t, sideW - 0.5f, titleH, sideW - 0.5f, statusY, pal.line);

            float sy = titleH + 12.0f;
            const std::wstring& curLoc = panes[activePane].tab().path;

            auto drawSection = [&](const wchar_t* title) {
                DrawTxt(t, title, { 18, sy, sideW - 24, 18 }, fmtMicro.Get(), pal.muted);
                sy += 22.0f;
            };
            auto drawLink = [&](const std::wstring& ic, const std::wstring& name, const std::wstring& path) {
                RectF r = { 8, sy, sideW - 16, 32 };
                bool match = EqualsICase(curLoc, path);
                if (match) FillRect(t, r, pal.tint, 6.0f);
                else if (isHovS(HitKind::SideLink, path)) FillRect(t, r, pal.hover, 6.0f);
                DrawTxt(t, ic, { r.x + 8, r.y, 18, r.h }, fmtIcon.Get(), match ? pal.accent : pal.sub, DWRITE_TEXT_ALIGNMENT_CENTER);
                DrawTxt(t, name, { r.x + 34, r.y, r.w - 42, r.h }, match ? fmtBodyBold.Get() : fmtBody.Get(), pal.ink);
                AddHit(r, HitKind::SideLink, 0, 0, path);
                sy += 34.0f;
            };

            drawSection(L"快速访问");
            for (const auto& q : quickLinks) drawLink(q.first, q.second.first, q.second.second);

            if (!pins.empty()) {
                sy += 10.0f;
                drawSection(L"收藏");
                for (const auto& pin : pins) drawLink(L"\uE734", ShortName(pin), pin);
            }

            sy += 10.0f;
            drawSection(L"驱动器");
            for (const auto& d : drives) {
                if (sy + 42.0f > statusY - 46.0f) break;
                RectF r = { 8, sy, sideW - 16, 38 };
                bool match = EqualsICase(curLoc, d.root);
                if (match) FillRect(t, r, pal.tint, 6.0f);
                else if (isHovS(HitKind::SideDrive, d.root)) FillRect(t, r, pal.hover, 6.0f);
                DrawTxt(t, L"\uEDA2", { r.x + 8, r.y + 4, 18, 18 }, fmtIcon.Get(), match ? pal.accent : pal.sub, DWRITE_TEXT_ALIGNMENT_CENTER);
                DrawTxt(t, d.label, { r.x + 34, r.y + 3, 70, 20 }, match ? fmtBodyBold.Get() : fmtBody.Get(), pal.ink);
                DrawTxt(t, d.freeStr, { r.x + 100, r.y + 3, r.w - 108, 20 }, fmtMicro.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_TRAILING);
                // Whisper-thin 2.5px bar
                RectF tr = { r.x + 34, r.y + 28, r.w - 42, 2.5f };
                FillRect(t, tr, pal.line, 1.25f);
                FillRect(t, { tr.x, tr.y, std::max(3.0f, tr.w * d.usedRatio), tr.h }, d.usedRatio > 0.88f ? pal.danger : pal.muted, 1.25f);
                AddHit(r, HitKind::SideDrive, 0, 0, d.root);
                sy += 40.0f;
            }

            // Bottom Pin button
            RectF pinR = { 8, statusY - 40.0f, sideW - 16, 32 };
            if (isHov(HitKind::SidePin)) FillRect(t, pinR, pal.hover, 6.0f);
            DrawTxt(t, L"\uE728", { pinR.x + 8, pinR.y, 18, pinR.h }, fmtIcon.Get(), pal.sub, DWRITE_TEXT_ALIGNMENT_CENTER);
            DrawTxt(t, L"收藏当前目录", { pinR.x + 34, pinR.y, pinR.w - 40, pinR.h }, fmtSmall.Get(), pal.sub);
            AddHit(pinR, HitKind::SidePin);
        }

        // 4. Minimalist Action Bar
        float wsX = sideW;
        float wsW = W - sideW;
        float barY = titleH + 6.0f;
        float barH = 34.0f;
        float bx = wsX + 12.0f;

        auto drawCmd = [&](HitKind k, const wchar_t* ic, const wchar_t* txt, bool primary = false, bool danger = false, float gapAfter = 4.0f) {
            float tw = txt[0] ? MeasureTextW(primary ? fmtSmallBold.Get() : fmtSmall.Get(), txt) : 0;
            float bw = (ic[0] ? 22.0f : 0) + (tw > 0 ? tw + (ic[0] ? 16.0f : 18.0f) : 12.0f);
            RectF r = { bx, barY + 2, bw, 28 };
            bool h = isHov(k);
            if (primary) FillRect(t, r, h ? pal.accentHover : pal.accent, 6.0f);
            else if (h) FillRect(t, r, danger ? pal.dangerTint : pal.hover, 6.0f);

            D2D1_COLOR_F icCol = primary ? pal.onAccent : (h && danger ? pal.danger : pal.sub);
            D2D1_COLOR_F txCol = primary ? pal.onAccent : (h && danger ? pal.danger : pal.ink);
            if (ic[0] && txt[0]) {
                DrawTxt(t, ic, { r.x + 8, r.y, 16, r.h }, fmtIcon.Get(), icCol, DWRITE_TEXT_ALIGNMENT_CENTER);
                DrawTxt(t, txt, { r.x + 28, r.y, r.w - 34, r.h }, primary ? fmtSmallBold.Get() : fmtSmall.Get(), txCol);
            } else if (ic[0]) {
                DrawTxt(t, ic, r, fmtIcon.Get(), icCol, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            AddHit(r, k);
            bx += bw + gapAfter;
        };

        drawCmd(HitKind::CmdNew, L"\uE8F4", L"新建", true, false, 10.0f);
        drawCmd(HitKind::CmdCut, L"\uE8C6", L"剪切");
        drawCmd(HitKind::CmdCopy, L"\uE8C8", L"复制");
        drawCmd(HitKind::CmdPaste, L"\uE77F", L"粘贴", false, false, 10.0f);
        drawCmd(HitKind::CmdRename, L"\uE8AC", L"重命名");
        drawCmd(HitKind::CmdDelete, L"\uE74D", L"删除", false, true);

        // Right-aligned Explore + Preview toggle
        float rbx = W - 12.0f;
        {
            RectF pr = { rbx - 68.0f, barY + 2, 68.0f, 28 };
            bool h = isHov(HitKind::CmdPreview);
            if (showPreview) FillRect(t, pr, pal.tint, 6.0f);
            else if (h) FillRect(t, pr, pal.hover, 6.0f);
            DrawTxt(t, L"\uE890", { pr.x + 9, pr.y, 16, pr.h }, fmtIcon.Get(), showPreview ? pal.accent : pal.sub, DWRITE_TEXT_ALIGNMENT_CENTER);
            DrawTxt(t, L"预览", { pr.x + 29, pr.y, 34, pr.h }, fmtSmall.Get(), showPreview ? pal.accent : pal.sub);
            AddHit(pr, HitKind::CmdPreview);
            rbx -= 74.0f;

            RectF er = { rbx - 30.0f, barY + 2, 30.0f, 28 };
            if (isHov(HitKind::CmdExplore)) FillRect(t, er, pal.hover, 6.0f);
            DrawTxt(t, L"\uE838", er, fmtIcon.Get(), pal.sub, DWRITE_TEXT_ALIGNMENT_CENTER);
            AddHit(er, HitKind::CmdExplore);
        }

        // 5. Stage (Panes + Optional Inspector)
        float stageX = wsX + 8.0f;
        float stageY = barY + barH + 2.0f;
        float stageW = wsW - 16.0f;
        float stageH = statusY - stageY - 8.0f;

        float inspW = showPreview ? std::clamp(W * 0.25f, 272.0f, 400.0f) : 0.0f;
        areaRect = { stageX, stageY, stageW - (showPreview ? inspW + 8.0f : 0.0f), stageH };

        if (layoutCount == 1) {
            panes[0].bounds = areaRect;
            RenderPane(t, 0, isHov, isHovS);
        } else if (layoutCount == 2) {
            float gap = 8.0f;
            float w0 = std::clamp((areaRect.w - gap) * splitV, 260.0f, areaRect.w - gap - 260.0f);
            panes[0].bounds = { areaRect.x, areaRect.y, w0, areaRect.h };
            panes[1].bounds = { areaRect.x + w0 + gap, areaRect.y, areaRect.w - gap - w0, areaRect.h };
            AddHit({ areaRect.x + w0, areaRect.y, gap, areaRect.h }, HitKind::SplitterV);
            RenderPane(t, 0, isHov, isHovS);
            RenderPane(t, 1, isHov, isHovS);
        } else {
            float gap = 8.0f;
            float w0 = std::clamp((areaRect.w - gap) * splitV, 240.0f, areaRect.w - gap - 240.0f);
            float h0 = std::clamp((areaRect.h - gap) * splitH, 175.0f, areaRect.h - gap - 175.0f);
            panes[0].bounds = { areaRect.x, areaRect.y, w0, h0 };
            panes[1].bounds = { areaRect.x + w0 + gap, areaRect.y, areaRect.w - gap - w0, h0 };
            panes[2].bounds = { areaRect.x, areaRect.y + h0 + gap, w0, areaRect.h - gap - h0 };
            panes[3].bounds = { areaRect.x + w0 + gap, areaRect.y + h0 + gap, areaRect.w - gap - w0, areaRect.h - gap - h0 };
            AddHit({ areaRect.x + w0, areaRect.y, gap, areaRect.h }, HitKind::SplitterV);
            AddHit({ areaRect.x, areaRect.y + h0, areaRect.w, gap }, HitKind::SplitterH);
            for (int i = 0; i < 4; ++i) RenderPane(t, i, isHov, isHovS);
        }

        if (showPreview) {
            RectF inspR = { areaRect.right() + 8.0f, stageY, inspW, stageH };
            RenderInspector(t, inspR, isHov);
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

    template<typename F1, typename F2>
    void RenderPane(ID2D1RenderTarget* t, int idx, F1&& isHov, F2&& isHovS) {
        auto& p = panes[idx];
        auto& tab = p.tab();
        bool isAct = (idx == activePane);
        RectF r = p.bounds;

        // Outer clean card
        FillRect(t, r, pal.card, 10.0f);
        StrokeRect(t, r, isAct ? pal.lineStrong : pal.line, 10.0f, 1.0f);

        // Tab Row
        float y = r.y + 8.0f;
        float rightX = r.right() - 10.0f;
        auto drawSmallIconBtn = [&](HitKind k, const wchar_t* ic, bool on = false) {
            rightX -= 26.0f;
            RectF br = { rightX, y, 26, 26 };
            if (on) FillRect(t, br, pal.surface, 6.0f);
            else if (isHov(k, idx)) FillRect(t, br, pal.hover, 6.0f);
            DrawTxt(t, ic, br, fmtIcon.Get(), on ? pal.ink : pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
            AddHit(br, k, idx);
            rightX -= 2.0f;
        };
        drawSmallIconBtn(HitKind::PaneNewTab, L"\uE710");
        drawSmallIconBtn(HitKind::PaneViewTile, L"\uE80A", p.tiles);
        drawSmallIconBtn(HitKind::PaneViewList, L"\uE8FD", !p.tiles);

        float tx = r.x + 10.0f;
        float maxTabsRight = rightX - 6.0f;
        for (int i = 0; i < (int)p.tabs.size(); ++i) {
            bool cur = (i == p.currentTab);
            std::wstring label = ShortName(p.tabs[i].path);
            float lw = std::min(125.0f, MeasureTextW(cur ? fmtSmallBold.Get() : fmtSmall.Get(), label));
            bool showClose = p.tabs.size() > 1;
            float tw = (cur ? 22.0f : 12.0f) + lw + (showClose ? 24.0f : 10.0f);
            if (tx + tw > maxTabsRight) tw = std::max(44.0f, maxTabsRight - tx);
            if (tw < 44.0f) break;
            RectF tr = { tx, y, tw, 26 };
            if (cur) FillRect(t, tr, pal.surface, 6.0f);
            else if (isHov(HitKind::PaneTab, idx, i)) FillRect(t, tr, pal.hover, 6.0f);
            float textX = tr.x + 9.0f;
            if (cur) {
                auto dotCol = isAct ? pal.accent : pal.lineStrong;
                if (!isAct) dotCol.a = 0.55f;
                FillRect(t, { tr.x + 8.0f, tr.y + 10.0f, 6.0f, 6.0f }, dotCol, 3.0f);
                textX = tr.x + 20.0f;
            }
            float textW = std::max(10.0f, tr.w - (textX - tr.x) - (showClose ? 22.0f : 8.0f));
            DrawTxt(t, label, { textX, tr.y, textW, tr.h }, cur ? fmtSmallBold.Get() : fmtSmall.Get(), cur ? pal.ink : pal.sub);
            AddHit(tr, HitKind::PaneTab, idx, i);
            if (showClose) {
                RectF cr = { tr.right() - 20.0f, tr.y + 4, 16, 18 };
                if (isHov(HitKind::PaneTabClose, idx, i)) FillRect(t, cr, pal.hover, 4.0f);
                DrawTxt(t, L"\uE711", cr, fmtIconSm.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
                AddHit(cr, HitKind::PaneTabClose, idx, i);
            }
            tx += tw + 4.0f;
        }

        // Nav + Breadcrumb Bar
        y += 32.0f;
        float nx = r.x + 10.0f;
        auto drawNav = [&](HitKind k, const wchar_t* ic, bool enabled) {
            RectF nr = { nx, y, 26, 28 };
            if (enabled && isHov(k, idx)) FillRect(t, nr, pal.hover, 6.0f);
            auto col = pal.sub;
            if (!enabled) col.a = 0.3f;
            DrawTxt(t, ic, nr, fmtIcon.Get(), col, DWRITE_TEXT_ALIGNMENT_CENTER);
            if (enabled) AddHit(nr, k, idx);
            nx += 26.0f;
        };
        drawNav(HitKind::PaneBack, L"\uE72B", !tab.back.empty());
        drawNav(HitKind::PaneFwd, L"\uE72A", !tab.forward.empty());
        drawNav(HitKind::PaneUp, L"\uE74A", !ParentPath(tab.path).empty());
        nx += 6.0f;

        RectF refR = { r.right() - 36.0f, y, 26, 28 };
        if (isHov(HitKind::PaneRefresh, idx)) FillRect(t, refR, pal.hover, 6.0f);
        DrawTxt(t, L"\uE72C", refR, fmtIcon.Get(), pal.sub, DWRITE_TEXT_ALIGNMENT_CENTER);
        AddHit(refR, HitKind::PaneRefresh, idx);

        p.pathBoxRect = { nx, y, std::max(40.0f, refR.x - 6.0f - nx), 28 };
        bool editingPath = (hEdit && editPane == idx && !editIsFilter);
        FillRect(t, p.pathBoxRect, editingPath ? pal.card : pal.surface, 7.0f);
        if (editingPath) StrokeRect(t, p.pathBoxRect, pal.accent, 7.0f);
        else if (isHov(HitKind::PaneCrumbBlank, idx)) StrokeRect(t, p.pathBoxRect, pal.line, 7.0f);

        if (!editingPath) {
            RenderBreadcrumbs(t, idx, p.pathBoxRect, isHov);
        }

        // Footer
        float footerH = 38.0f;
        RectF footR = { r.x, r.bottom() - footerH, r.w, footerH };
        DrawLine(t, r.x + 1, footR.y + 0.5f, r.right() - 1, footR.y + 0.5f, pal.line);

        std::wstring infoStr = tab.selected.empty()
            ? (std::to_wstring(tab.view.size()) + L" 项")
            : (L"已选 " + std::to_wstring(tab.selected.size()) + L" / " + std::to_wstring(tab.view.size()));
        DrawTxt(t, infoStr, { footR.x + 12, footR.y, footR.w - 170, footR.h }, fmtSmall.Get(), pal.muted);

        float fw = std::min(152.0f, std::max(90.0f, footR.w * 0.38f));
        p.filterBoxRect = { footR.right() - fw - 10.0f, footR.y + 6.0f, fw, 26.0f };
        bool editingFilter = (hEdit && editPane == idx && editIsFilter);
        FillRect(t, p.filterBoxRect, editingFilter ? pal.card : pal.surface, 7.0f);
        if (editingFilter) StrokeRect(t, p.filterBoxRect, pal.accent, 7.0f);
        DrawTxt(t, L"\uE721", { p.filterBoxRect.x + 6, p.filterBoxRect.y, 16, p.filterBoxRect.h }, fmtIconSm.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
        if (!editingFilter) {
            DrawTxt(t, tab.query.empty() ? L"筛选" : tab.query,
                    { p.filterBoxRect.x + 24, p.filterBoxRect.y, p.filterBoxRect.w - 30, p.filterBoxRect.h },
                    fmtSmall.Get(), tab.query.empty() ? pal.muted : pal.ink);
            AddHit(p.filterBoxRect, HitKind::PaneFilterBox, idx);
        }

        // Body (List or Gallery)
        float bodyY = y + 36.0f;
        float bodyH = std::max(10.0f, footR.y - bodyY);
        RectF bodyR = { r.x + 1.0f, bodyY, r.w - 2.0f, bodyH };

        if (!p.tiles) {
            // Column headers
            float hdrH = 30.0f;
            bool showMod = bodyR.w >= 390.0f;
            float sizeW = 84.0f;
            float modW = showMod ? 138.0f : 0.0f;
            float nameW = std::max(80.0f, bodyR.w - sizeW - modW - 28.0f);

            RectF hName = { bodyR.x + 12, bodyR.y, nameW, hdrH };
            RectF hMod  = { hName.right(), bodyR.y, modW, hdrH };
            RectF hSize = { hMod.right(), bodyR.y, sizeW, hdrH };
            auto colTxt = [&](const wchar_t* title, int col) {
                std::wstring s = title;
                if (tab.sortCol == col) s += tab.sortDesc ? L"  ↓" : L"  ↑";
                return s;
            };
            DrawTxt(t, colTxt(L"名称", 0), hName, fmtSmall.Get(), isHov(HitKind::PaneSortCol, idx, 0) ? pal.ink : pal.muted);
            AddHit(hName, HitKind::PaneSortCol, idx, 0);
            if (showMod) {
                DrawTxt(t, colTxt(L"修改时间", 1), hMod, fmtSmall.Get(), isHov(HitKind::PaneSortCol, idx, 1) ? pal.ink : pal.muted);
                AddHit(hMod, HitKind::PaneSortCol, idx, 1);
            }
            DrawTxt(t, colTxt(L"大小", 2), hSize, fmtSmall.Get(), isHov(HitKind::PaneSortCol, idx, 2) ? pal.ink : pal.muted, DWRITE_TEXT_ALIGNMENT_TRAILING);
            AddHit(hSize, HitKind::PaneSortCol, idx, 2);
            DrawLine(t, bodyR.x, bodyR.y + hdrH - 0.5f, bodyR.right(), bodyR.y + hdrH - 0.5f, pal.line);

            p.listRect = { bodyR.x, bodyR.y + hdrH, bodyR.w, std::max(1.0f, bodyR.h - hdrH) };
            float rh = RowHeight();
            p.contentHeight = (float)tab.view.size() * rh + 8.0f;
            ClampScroll(idx);

            t->PushAxisAlignedClip(p.listRect.d2d(), D2D1_ANTIALIAS_MODE_ALIASED);
            if (tab.view.empty()) {
                std::wstring msg = !tab.errorMsg.empty() ? tab.errorMsg : (tab.query.empty() ? L"此文件夹为空" : L"没有匹配的文件");
                DrawTxt(t, msg, { p.listRect.x + 20, p.listRect.y + 36, p.listRect.w - 40, 30 }, fmtBody.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
            } else {
                int first = std::max(0, (int)(tab.scrollY / rh));
                int last = std::min((int)tab.view.size(), (int)std::ceil((tab.scrollY + p.listRect.h) / rh) + 1);
                for (int i = first; i < last; ++i) {
                    const auto& e = tab.view[i];
                    float ry = p.listRect.y + 4.0f + i * rh - tab.scrollY;
                    RectF rowR = { p.listRect.x + 5.0f, ry + 1.0f, p.listRect.w - 18.0f, rh - 2.0f };
                    bool sel = tab.selected.count(i) > 0;
                    if (sel) FillRect(t, rowR, pal.tint, 6.0f);
                    else if (isHov(HitKind::PaneItem, idx, i)) FillRect(t, rowR, pal.hover, 6.0f);

                    if (e.folder) DrawFolderIcon(t, rowR.x + 18.0f, rowR.y + rowR.h * 0.5f, 1.0f);
                    else DrawTxt(t, e.glyph, { rowR.x + 8.0f, rowR.y, 20.0f, rowR.h }, fmtIcon.Get(), pal.sub, DWRITE_TEXT_ALIGNMENT_CENTER);

                    DrawTxt(t, e.name, { rowR.x + 34.0f, rowR.y, std::max(30.0f, nameW - 28.0f), rowR.h }, fmtBody.Get(), pal.ink);
                    if (showMod) DrawTxt(t, e.modStr, { hMod.x, rowR.y, modW - 8.0f, rowR.h }, fmtSmall.Get(), pal.muted);
                    DrawTxt(t, e.sizeStr, { hSize.x, rowR.y, sizeW - 4.0f, rowR.h }, fmtSmall.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_TRAILING);

                    AddHit(rowR, HitKind::PaneItem, idx, i);
                }
            }
            t->PopAxisAlignedClip();
        } else {
            // Gallery / Tile View
            p.listRect = bodyR;
            float tileH = 144.0f;
            float usableW = std::max(120.0f, p.listRect.w - 22.0f);
            int cols = std::max(1, (int)(usableW / 132.0f));
            float tileW = usableW / cols;
            int rows = ((int)tab.view.size() + cols - 1) / cols;
            p.contentHeight = rows * tileH + 10.0f;
            ClampScroll(idx);

            t->PushAxisAlignedClip(p.listRect.d2d(), D2D1_ANTIALIAS_MODE_ALIASED);
            if (tab.view.empty()) {
                std::wstring msg = !tab.errorMsg.empty() ? tab.errorMsg : (tab.query.empty() ? L"此文件夹为空" : L"没有匹配的文件");
                DrawTxt(t, msg, { p.listRect.x + 20, p.listRect.y + 36, p.listRect.w - 40, 30 }, fmtBody.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
            } else {
                int firstRow = std::max(0, (int)(tab.scrollY / tileH));
                int lastRow = std::min(rows, (int)std::ceil((tab.scrollY + p.listRect.h) / tileH) + 1);
                for (int rIdx = firstRow; rIdx < lastRow; ++rIdx) {
                    for (int cIdx = 0; cIdx < cols; ++cIdx) {
                        int i = rIdx * cols + cIdx;
                        if (i >= (int)tab.view.size()) break;
                        const auto& e = tab.view[i];
                        RectF cell = { p.listRect.x + 6.0f + cIdx * tileW + 4.0f,
                                       p.listRect.y + 6.0f + rIdx * tileH - tab.scrollY + 4.0f,
                                       tileW - 8.0f, tileH - 8.0f };
                        bool sel = tab.selected.count(i) > 0;
                        if (sel) { FillRect(t, cell, pal.tint, 10.0f); StrokeRect(t, cell, pal.accent, 10.0f); }
                        else if (isHov(HitKind::PaneItem, idx, i)) FillRect(t, cell, pal.hover, 10.0f);

                        RectF thumbBox = { cell.x + 6.0f, cell.y + 6.0f, cell.w - 12.0f, cell.h - 36.0f };
                        FillRect(t, thumbBox, pal.surface, 8.0f);

                        ID2D1Bitmap* bmp = nullptr;
                        bool isVid = !e.folder && IsVideoExt(e.ext);
                        if (!e.folder && (IsImageExt(e.ext) || isVid)) {
                            bmp = GetOrUploadBitmap(t, e.path, isVid);
                        }
                        if (bmp) {
                            DrawRoundedBitmap(t, bmp, thumbBox.inset(4, 4), 6.0f);
                        } else if (e.folder) {
                            DrawFolderIcon(t, thumbBox.x + thumbBox.w * 0.5f, thumbBox.y + thumbBox.h * 0.5f, 2.0f);
                        } else {
                            DrawTxt(t, e.glyph, thumbBox, fmtIconLg.Get(), pal.sub, DWRITE_TEXT_ALIGNMENT_CENTER);
                        }
                        if (isVid) {
                            RectF mb = { thumbBox.x + 6, thumbBox.bottom() - 22, 22, 18 };
                            FillRect(t, mb, Hex(0x000000, 0.7f), 5.0f);
                            DrawTxt(t, L"\uE768", mb, fmtIconSm.Get(), Hex(0xFFFFFF), DWRITE_TEXT_ALIGNMENT_CENTER);
                        }
                        DrawTxt(t, e.name, { cell.x + 6, thumbBox.bottom() + 4, cell.w - 12, 24 }, fmtSmall.Get(), pal.ink, DWRITE_TEXT_ALIGNMENT_CENTER);
                        AddHit(cell, HitKind::PaneItem, idx, i);
                    }
                }
            }
            t->PopAxisAlignedClip();
        }

        // Minimal Slim Vertical Scrollbar
        p.scrollTrack = {};
        p.scrollThumb = {};
        if (p.contentHeight > p.listRect.h + 1.0f) {
            p.scrollTrack = { p.listRect.right() - 9.0f, p.listRect.y + 4.0f, 6.0f, std::max(20.0f, p.listRect.h - 8.0f) };
            float ratio = p.listRect.h / p.contentHeight;
            float th = std::max(28.0f, p.scrollTrack.h * ratio);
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
                DrawTxt(t, L"/", { cx, box.y, 10, box.h }, fmtSmall.Get(), sc, DWRITE_TEXT_ALIGNMENT_CENTER);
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
        FillRect(t, r, pal.card, 10.0f);
        StrokeRect(t, r, pal.line, 10.0f);

        // Header
        DrawTxt(t, L"预览", { r.x + 14, r.y + 10, r.w - 48, 24 }, fmtSmallBold.Get(), pal.sub);
        RectF closeR = { r.right() - 36, r.y + 10, 24, 24 };
        if (isHov(HitKind::PreviewClose)) FillRect(t, closeR, pal.hover, 6.0f);
        DrawTxt(t, L"\uE711", closeR, fmtIconSm.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
        AddHit(closeR, HitKind::PreviewClose);

        float metaH = hasPreviewEntry ? 68.0f : 0.0f;
        previewStageRect = { r.x + 14, r.y + 42, r.w - 28, std::max(40.0f, r.h - 56.0f - metaH) };
        FillRect(t, previewStageRect, pal.surface, 8.0f);

        auto& tab = panes[activePane].tab();
        if (!hasPreviewEntry) {
            std::wstring msg = tab.selected.empty() ? L"选择一个文件预览" : (L"已选择 " + std::to_wstring(tab.selected.size()) + L" 项");
            DrawTxt(t, msg, previewStageRect, fmtSmall.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
            return;
        }

        // Content inside preview stage
        if (previewEntry.folder) {
            DrawFolderIcon(t, previewStageRect.x + previewStageRect.w * 0.5f, previewStageRect.y + previewStageRect.h * 0.5f, 3.0f);
        } else if (IsImageExt(previewEntry.ext) || IsVideoExt(previewEntry.ext)) {
            if (previewLoading) {
                DrawTxt(t, L"读取中…", previewStageRect, fmtSmall.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
            } else if (previewFailed) {
                DrawTxt(t, L"无法读取预览", previewStageRect, fmtSmall.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
            } else {
                if (!previewBitmap && previewPixels.width > 0) {
                    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                    t->CreateBitmap(D2D1::SizeU(previewPixels.width, previewPixels.height), previewPixels.bgra.data(), previewPixels.width * 4, props, &previewBitmap);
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
                    if (isHov(HitKind::PreviewZoomOut)) FillRect(t, zOut, pal.hover, 5.0f);
                    if (isHov(HitKind::PreviewZoomReset)) FillRect(t, zMid, pal.hover, 5.0f);
                    if (isHov(HitKind::PreviewZoomIn)) FillRect(t, zIn, pal.hover, 5.0f);
                    DrawTxt(t, L"\uE738", zOut, fmtIconSm.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
                    wchar_t zbuf[16];
                    if (previewZoom <= 1.01f) wcscpy_s(zbuf, L"适应");
                    else swprintf_s(zbuf, L"%.0f×", previewZoom);
                    DrawTxt(t, zbuf, zMid, fmtSmall.Get(), pal.sub, DWRITE_TEXT_ALIGNMENT_CENTER);
                    DrawTxt(t, L"\uE710", zIn, fmtIconSm.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
                    AddHit(zOut, HitKind::PreviewZoomOut);
                    AddHit(zMid, HitKind::PreviewZoomReset);
                    AddHit(zIn, HitKind::PreviewZoomIn);
                }
            }
        } else if (IsTextExt(previewEntry.ext)) {
            RectF tr = previewStageRect.inset(10, 10);
            t->PushAxisAlignedClip(tr.d2d(), D2D1_ANTIALIAS_MODE_ALIASED);
            SetColor(pal.ink);
            t->DrawTextW(previewText.c_str(), (UINT32)previewText.size(), fmtMono.Get(),
                         D2D1::RectF(tr.x, tr.y - previewTextScroll, tr.right(), tr.bottom() + 4000.0f), brush.Get());
            t->PopAxisAlignedClip();
        } else {
            DrawTxt(t, L"暂不支持此格式预览", previewStageRect, fmtSmall.Get(), pal.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
        }

        // Clean minimal metadata footer
        float my = previewStageRect.bottom() + 12.0f;
        DrawTxt(t, previewEntry.name, { r.x + 14, my, r.w - 28, 20 }, fmtBodyBold.Get(), pal.ink);
        std::wstring type = previewEntry.folder ? L"文件夹" : (previewEntry.ext.empty() ? L"文件" : previewEntry.ext.substr(1));
        for (auto& c : type) c = (wchar_t)towupper(c);
        std::wstring metaLine = previewEntry.folder ? L"文件夹" : (type + L"  ·  " + previewEntry.sizeStr);
        if (!previewEntry.folder && previewPixels.origW > 0) {
            metaLine = type + L"  ·  " + std::to_wstring(previewPixels.origW) + L" × " + std::to_wstring(previewPixels.origH) + L"  ·  " + previewEntry.sizeStr;
        }
        DrawTxt(t, metaLine, { r.x + 14, my + 22, r.w - 28, 18 }, fmtSmall.Get(), pal.sub);
        DrawTxt(t, previewEntry.modStr, { r.x + 14, my + 42, r.w - 28, 18 }, fmtMicro.Get(), pal.muted);
    }

    void Paint() {
        if (!EnsureRenderTarget()) return;
        rt->BeginDraw();
        Render(rt.Get(), widthDip, heightDip);
        HRESULT hr = rt->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) DiscardDeviceResources();
    }

    void Invalidate() {
        if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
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

    void HandleClick(const HitZone& h, bool rightBtn, bool ctrl, bool shift) {
        if (rightBtn) {
            if (h.kind == HitKind::PaneItem) {
                activePane = h.a;
                auto& t = panes[h.a].tab();
                if (!t.selected.count(h.b)) { t.selected.clear(); t.selected.insert(h.b); t.anchorIdx = t.focusIdx = h.b; }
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
            panes[h.a].currentTab = h.b;
            ReloadPane(h.a);
            break;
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
            panes[h.a].tiles = false;
            Invalidate();
            break;
        case HitKind::PaneViewTile:
            activePane = h.a;
            panes[h.a].tiles = true;
            Invalidate();
            break;
        case HitKind::PaneBack: activePane = h.a; TravelPane(h.a, false); break;
        case HitKind::PaneFwd: activePane = h.a; TravelPane(h.a, true); break;
        case HitKind::PaneUp: activePane = h.a; UpPane(h.a); break;
        case HitKind::PaneRefresh: activePane = h.a; ReloadPane(h.a); break;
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
        case HitKind::PaneSortCol: {
            activePane = h.a;
            auto& t = panes[h.a].tab();
            t.sortDesc = (t.sortCol == h.b) ? !t.sortDesc : false;
            t.sortCol = h.b;
            ApplyPaneFilterSort(h.a, false);
            Invalidate();
            break;
        }
        case HitKind::PaneItem: {
            activePane = h.a;
            auto& t = panes[h.a].tab();
            if (shift && t.anchorIdx >= 0) {
                t.selected.clear();
                int lo = std::min(t.anchorIdx, h.b), hi = std::max(t.anchorIdx, h.b);
                for (int i = lo; i <= hi; ++i) t.selected.insert(i);
            } else if (ctrl) {
                if (t.selected.count(h.b)) t.selected.erase(h.b);
                else t.selected.insert(h.b);
                t.anchorIdx = h.b;
            } else {
                t.selected.clear();
                t.selected.insert(h.b);
                t.anchorIdx = h.b;
            }
            t.focusIdx = h.b;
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

    void ShowContextMenu(int paneIdx) {
        HMENU m = CreatePopupMenu();
        const Entry* e = PrimarySelection(paneIdx);
        AppendMenuW(m, MF_STRING | (e ? 0 : MF_GRAYED), 1, L"打开");
        AppendMenuW(m, MF_STRING | (e && e->folder ? 0 : MF_GRAYED), 2, L"在新标签页打开");
        AppendMenuW(m, MF_STRING, 3, L"预览");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        bool hasSel = !panes[paneIdx].tab().selected.empty();
        AppendMenuW(m, MF_STRING | (hasSel ? 0 : MF_GRAYED), 4, L"剪切");
        AppendMenuW(m, MF_STRING | (hasSel ? 0 : MF_GRAYED), 5, L"复制");
        AppendMenuW(m, MF_STRING, 6, L"粘贴");
        AppendMenuW(m, MF_STRING | (hasSel ? 0 : MF_GRAYED), 7, L"复制路径");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, 8, L"新建文件夹");
        AppendMenuW(m, MF_STRING | (e ? 0 : MF_GRAYED), 9, L"重命名");
        AppendMenuW(m, MF_STRING | (hasSel ? 0 : MF_GRAYED), 10, L"删除");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, 11, L"在资源管理器中打开");

        POINT pt{};
        GetCursorPos(&pt);
        int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
        DestroyMenu(m);
        switch (cmd) {
        case 1: ActionOpen(paneIdx); break;
        case 2: if (e && e->folder) NewTab(paneIdx, e->path); break;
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
        }
    }

    void HandleKey(WPARAM vk) {
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
        auto& p = panes[activePane];
        auto& t = p.tab();

        if (ctrl && !shift && !alt) {
            switch (vk) {
            case '1': p.tiles = false; Invalidate(); return;
            case '2': p.tiles = true; Invalidate(); return;
            case 'T': NewTab(activePane, t.path); return;
            case 'W': CloseTab(activePane, p.currentTab); return;
            case 'L': OpenInlineEdit(activePane, false); return;
            case 'F': OpenInlineEdit(activePane, true); return;
            case 'C': ActionCopy(activePane, false); return;
            case 'X': ActionCopy(activePane, true); return;
            case 'V': ActionPaste(activePane); return;
            case 'A':
                t.selected.clear();
                for (int i = 0; i < (int)t.view.size(); ++i) t.selected.insert(i);
                UpdatePreview(); Invalidate(); return;
            case VK_TAB:
                p.currentTab = (p.currentTab + 1) % (int)p.tabs.size();
                ReloadPane(activePane); return;
            }
        }
        if (ctrl && shift && vk == 'N') { ActionNewFolder(activePane); return; }
        if (alt && vk == 'P') { showPreview = !showPreview; UpdatePreview(); Invalidate(); return; }
        if (alt && vk == VK_LEFT) { TravelPane(activePane, false); return; }
        if (alt && vk == VK_RIGHT) { TravelPane(activePane, true); return; }
        if (!ctrl && !alt) {
            switch (vk) {
            case VK_SPACE: showPreview = !showPreview; UpdatePreview(); Invalidate(); return;
            case VK_ESCAPE: if (showPreview) { showPreview = false; UpdatePreview(); Invalidate(); } return;
            case VK_RETURN: ActionOpen(activePane); return;
            case VK_BACK: UpPane(activePane); return;
            case VK_F2: ActionRename(activePane); return;
            case VK_DELETE: ActionDelete(activePane); return;
            case VK_F5: ReloadPane(activePane); return;
            case VK_DOWN:
            case VK_UP: {
                if (t.view.empty()) return;
                int cur = (t.focusIdx >= 0) ? t.focusIdx : (t.selected.empty() ? -1 : *t.selected.begin());
                int nxt = std::clamp(cur + (vk == VK_DOWN ? 1 : -1), 0, (int)t.view.size() - 1);
                t.selected.clear(); t.selected.insert(nxt); t.anchorIdx = t.focusIdx = nxt;
                float rh = p.tiles ? 144.0f : RowHeight();
                int cols = p.tiles ? std::max(1, (int)(std::max(120.0f, p.listRect.w - 22.0f) / 132.0f)) : 1;
                float itemTop = (nxt / cols) * rh;
                if (itemTop < t.scrollY) t.scrollY = itemTop;
                else if (itemTop + rh > t.scrollY + p.listRect.h) t.scrollY = itemTop + rh - p.listRect.h;
                ClampScroll(activePane);
                UpdatePreview(); Invalidate(); return;
            }
            }
        }
    }

    // Offscreen PNG snapshot for visual self-verification (--shot <dir>)
    void SavePng(const std::wstring& filePath, int w, int h) {
        ComPtr<IWICBitmap> wicBmp;
        if (FAILED(wicFactory->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &wicBmp))) return;
        ComPtr<ID2D1RenderTarget> offRt;
        auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                                  D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
        if (FAILED(d2dFactory->CreateWicBitmapRenderTarget(wicBmp.Get(), props, &offRt))) return;
        ComPtr<ID2D1SolidColorBrush> oldBrush = brush;
        thumbBitmaps.clear();
        previewBitmap.Reset();
        offRt->CreateSolidColorBrush(pal.ink, &brush);
        offRt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
        offRt->BeginDraw();
        Render(offRt.Get(), (float)w, (float)h);
        offRt->EndDraw();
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
        // 1. Light dual-pane
        SetTheme(false, 0);
        SetLayout(2);
        NavigatePane(0, L"D:\\ai_home\\cpp\\FlowDesk", false);
        NavigatePane(1, L"C:\\", false);
        if (!panes[0].tab().view.empty()) panes[0].tab().selected.insert(0);
        SavePng(JoinPath(dir, L"cpp_light.png"), 1280, 800);

        // 2. Light single-pane + preview of README.md or Main.cs
        showPreview = true;
        SetLayout(1);
        for (int i = 0; i < (int)panes[0].tab().view.size(); ++i) {
            if (EqualsICase(panes[0].tab().view[i].name, L"Main.cs")) {
                panes[0].tab().selected.clear();
                panes[0].tab().selected.insert(i);
                break;
            }
        }
        UpdatePreview();
        SavePng(JoinPath(dir, L"cpp_preview.png"), 1280, 800);

        // 3. Dark quad-pane (Pine Emerald)
        showPreview = false;
        SetTheme(true, 1);
        SetLayout(4);
        NavigatePane(0, L"D:\\ai_home\\cpp\\FlowDesk", false);
        NavigatePane(1, L"D:\\ai_home\\cpp\\FlowDesk\\cpp-native", false);
        NavigatePane(2, L"D:\\ai_home\\cpp\\FlowDesk\\installer", false);
        NavigatePane(3, L"C:\\", false);
        SavePng(JoinPath(dir, L"cpp_dark.png"), 1280, 800);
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
        case WM_NCCALCSIZE:
            if (wp == TRUE) {
                if (IsZoomed(h)) {
                    auto* p = (NCCALCSIZE_PARAMS*)lp;
                    int pad = GetSystemMetrics(SM_CXFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
                    p->rgrc[0].left += pad; p->rgrc[0].top += pad;
                    p->rgrc[0].right -= pad; p->rgrc[0].bottom -= pad;
                }
                return 0;
            }
            break;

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
            if (dy < 44.0f && HitTestAt(dx, dy) < 0) return HTCAPTION;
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
            if (rt && pw > 0 && ph > 0) rt->Resize(D2D1::SizeU(pw, ph));
            if (wp == SIZE_MINIMIZED) { thumbs.ClearAll(); thumbBitmaps.clear(); }
            CloseInlineEdit(false);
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
                panes[editPane].tab().query = q;
                ApplyPaneFilterSort(editPane, true);
                Invalidate();
            }
            break;

        case WM_MOUSEMOVE: {
            float x = GET_X_LPARAM(lp) * 96.0f / dpi;
            float y = GET_Y_LPARAM(lp) * 96.0f / dpi;
            if (draggingSplitV && areaRect.w > 0) {
                splitV = std::clamp((x - areaRect.x) / areaRect.w, 0.2f, 0.8f);
                Invalidate();
                return 0;
            }
            if (draggingSplitH && areaRect.h > 0) {
                splitH = std::clamp((y - areaRect.y) / areaRect.h, 0.2f, 0.8f);
                Invalidate();
                return 0;
            }
            if (draggingScroll && dragScrollPane >= 0) {
                auto& p = panes[dragScrollPane];
                float avail = std::max(1.0f, p.scrollTrack.h - p.scrollThumb.h);
                float ratio = std::clamp((y - p.scrollTrack.y - dragScrollOffset) / avail, 0.0f, 1.0f);
                p.tab().scrollY = ratio * std::max(0.0f, p.contentHeight - p.listRect.h);
                Invalidate();
                return 0;
            }
            int idx = HitTestAt(x, y);
            if (idx != hoverIdx) { hoverIdx = idx; Invalidate(); }
            if (idx >= 0) {
                auto k = hits[idx].kind;
                if (k == HitKind::SplitterV) SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                else if (k == HitKind::SplitterH) SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
                else if (k == HitKind::PaneCrumbBlank || k == HitKind::PaneFilterBox) SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
                else SetCursor(LoadCursorW(nullptr, IDC_HAND));
            } else SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, h, 0 };
            TrackMouseEvent(&tme);
            return 0;
        }

        case WM_MOUSELEAVE:
            if (hoverIdx != -1) { hoverIdx = -1; Invalidate(); }
            return 0;

        case WM_LBUTTONDBLCLK: {
            if (hEdit) CloseInlineEdit(editIsFilter);
            SetFocus(h);
            float x = GET_X_LPARAM(lp) * 96.0f / dpi;
            float y = GET_Y_LPARAM(lp) * 96.0f / dpi;
            int idx = HitTestAt(x, y);
            if (idx >= 0) {
                const auto& hz = hits[idx];
                if (hz.kind == HitKind::PaneItem) {
                    activePane = hz.a;
                    auto& t = panes[hz.a].tab();
                    t.selected.clear();
                    t.selected.insert(hz.b);
                    t.anchorIdx = t.focusIdx = hz.b;
                    ActionOpen(hz.a);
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
            if (hEdit) CloseInlineEdit(editIsFilter);
            SetFocus(h);
            float x = GET_X_LPARAM(lp) * 96.0f / dpi;
            float y = GET_Y_LPARAM(lp) * 96.0f / dpi;
            int idx = HitTestAt(x, y);
            if (idx >= 0) {
                const auto& hz = hits[idx];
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
            if (hEdit) CloseInlineEdit(editIsFilter);
            float x = GET_X_LPARAM(lp) * 96.0f / dpi;
            float y = GET_Y_LPARAM(lp) * 96.0f / dpi;
            int idx = HitTestAt(x, y);
            if (idx >= 0) HandleClick(hits[idx], true, false, false);
            else {
                int pi = PaneAt(x, y);
                if (pi >= 0) { activePane = pi; panes[pi].tab().selected.clear(); Invalidate(); ShowContextMenu(pi); }
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            ScreenToClient(h, &pt);
            float x = pt.x * 96.0f / dpi, y = pt.y * 96.0f / dpi;
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            if (showPreview && previewStageRect.contains(x, y) && hasPreviewEntry && IsTextExt(previewEntry.ext)) {
                previewTextScroll = std::max(0.0f, previewTextScroll - delta * 0.45f);
                Invalidate();
                return 0;
            }
            int pi = PaneAt(x, y);
            if (pi >= 0) {
                auto& p = panes[pi];
                float step = p.tiles ? 96.0f : RowHeight() * 2.5f;
                p.tab().scrollY -= (delta / 120.0f) * step;
                ClampScroll(pi);
                Invalidate();
            }
            return 0;
        }

        case WM_KEYDOWN:
            if (!hEdit) HandleKey(wp);
            return 0;

        case WM_SYSKEYDOWN:
            if (!hEdit) HandleKey(wp);
            return 0;

        case WM_APP_THUMB_READY:
            Invalidate();
            return 0;

        case WM_APP_PREVIEW_READY: {
            uint64_t seq = (uint64_t)wp;
            DecodedImage img;
            bool ok = false;
            if (seq == previewSeq && thumbs.TakePreview(seq, img, ok)) {
                previewLoading = false;
                previewFailed = !ok;
                previewBitmap.Reset();
                if (ok) previewPixels = std::move(img);
                Invalidate();
            }
            return 0;
        }

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(h, msg, wp, lp);
    }
};

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR cmdLine, int) {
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
        app.Shutdown();
        return 0;
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    app.Shutdown();
    return 0;
}
