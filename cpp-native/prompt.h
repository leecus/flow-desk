#pragma once
#include "accessibility.h"
#include "theme.h"
#include <dwmapi.h>
#include <vector>

namespace fd {

// Native controls retain editing, IME, keyboard traversal and accessible names.
// Only the field outline and the two button faces use custom drawing.
class NamePrompt {
public:
    enum class Action { NewFolder, Rename };

    NamePrompt(Action action, const Palette& colors, bool dark, int size)
        : rename(action == Action::Rename), palette(colors), darkMode(dark), fontSize(size),
          background(CreateSolidBrush(ToColorRef(colors.card))) {}
    NamePrompt(const NamePrompt&) = delete;
    NamePrompt& operator=(const NamePrompt&) = delete;
    ~NamePrompt() {
        if (window) DestroyWindow(window);
        if (font) DeleteObject(font);
        if (background) DeleteObject(background);
    }

    HWND Create(HWND owner, const std::wstring& initial) {
        static const wchar_t* className = L"FlowDeskPrompt";
        WNDCLASSW wc{};
        wc.lpfnWndProc = Proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = className;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
        text = initial;
        dpi = (int)GetDpiForWindow(owner);
        constexpr DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
        constexpr DWORD ex = WS_EX_DLGMODALFRAME;
        RECT rc{0, 0, Px(420), Px(166)}, parent{};
        AdjustWindowRectExForDpi(&rc, style, FALSE, ex, dpi);
        const int w = rc.right - rc.left, h = rc.bottom - rc.top;
        GetWindowRect(owner, &parent);
        const int x = parent.left + ((parent.right - parent.left) - w) / 2;
        const int y = parent.top + ((parent.bottom - parent.top) - h) / 2;
        return CreateWindowExW(ex, className, rename ? L"重命名" : L"新建文件夹", style,
                               x, y, w, h, owner, nullptr, wc.hInstance, this);
    }

    bool Show(HWND owner, std::wstring& value) {
        HWND dlg = Create(owner, value);
        if (!dlg) return false;
        EnableWindow(owner, FALSE);
        ShowWindow(dlg, SW_SHOW);
        SetFocus(edit);
        const auto dot = text.find_last_of(L'.');
        const auto end = rename && dot != std::wstring::npos && dot > 0 ? dot : text.size();
        SendMessageW(edit, EM_SETSEL, 0, end);
        MSG msg{};
        while (window) {
            const int result = GetMessageW(&msg, nullptr, 0, 0);
            if (result <= 0) {
                DestroyWindow(dlg);
                if (!result) PostQuitMessage((int)msg.wParam);
                break;
            }
            if (msg.message == WM_KEYDOWN && (msg.wParam == VK_ESCAPE || msg.wParam == VK_RETURN)) {
                const bool dismiss = msg.wParam == VK_ESCAPE || GetFocus() == cancel;
                SendMessageW(dlg, WM_COMMAND, dismiss ? IDCANCEL : IDOK, 0);
                continue;
            }
            if (!IsDialogMessageW(dlg, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        }
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
        if (ok) value = std::move(text);
        return ok;
    }

private:
    const bool rename;
    const Palette palette;
    const bool darkMode;
    const int fontSize;
    HBRUSH background;
    HFONT font = nullptr;
    HWND window = nullptr, edit = nullptr, label = nullptr, cancel = nullptr, submit = nullptr;
    RECT field{};
    int dpi = 96;
    bool ok = false;
    std::wstring text;

    int Px(int v) const { return MulDiv(v, dpi, 96); }

    void Layout() {
        HFONT old = font;
        font = EditFont(fontSize, dpi);
        for (HWND h : {label, edit, cancel, submit}) SendMessageW(h, WM_SETFONT, (WPARAM)font, FALSE);
        if (old) DeleteObject(old);
        field = {Px(22), Px(49), Px(398), Px(91)};
        MoveWindow(label, Px(22), Px(14), Px(376), Px(29), TRUE);
        int height = EditHeight(edit, font, Px(fontSize + 7));
        MoveWindow(edit, Px(34), (field.top + field.bottom - height) / 2, Px(352), height, TRUE);
        SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
        MoveWindow(cancel, Px(208), Px(108), Px(90), Px(36), TRUE);
        MoveWindow(submit, Px(308), Px(108), Px(90), Px(36), TRUE);
        InvalidateRect(window, nullptr, FALSE);
    }

    std::vector<uint32_t> pixels;

    // The native edit clips its parent DC. Rasterise the outline independently
    // of that clip and blit it 1:1, including on machines without a D2D device.
    void Rounded(HDC dc, RECT r, D2D1_COLOR_F fill, D2D1_COLOR_F line, int radius, bool active = false) {
        const int w = r.right - r.left, h = r.bottom - r.top;
        const int rad = std::min(Px(radius), std::min(w, h) / 2);
        if (rad < 1) return;
        const int stroke = std::min(rad, active ? MulDiv(3, dpi, 192) : Px(1));
        constexpr int samples = 8, total = samples * samples;
        auto color = [&](int outer, int inner) {
            auto channel = [&](float bg, float edge, float face) {
                return uint32_t(((total - outer) * bg + (outer - inner) * edge + inner * face) *
                                (255.f / total) + .5f);
            };
            return (channel(palette.card.r, line.r, fill.r) << 16) |
                   (channel(palette.card.g, line.g, fill.g) << 8) | channel(palette.card.b, line.b, fill.b);
        };
        const auto border = color(total, 0), inside = color(total, total);
        pixels.assign(size_t(w) * h, border);
        for (int y = stroke; y < h - stroke; ++y)
            std::fill_n(pixels.data() + y * w + stroke, w - 2 * stroke, inside);
        // Supersample one corner only. Mirror it to keep every edge symmetric.
        const int outerRadius = rad * samples * 2, innerRadius = (rad - stroke) * samples * 2;
        for (int y = 0; y < rad; ++y) for (int x = 0; x < rad; ++x) {
            int outer = 0, inner = 0;
            for (int sy = 0; sy < samples; ++sy) for (int sx = 0; sx < samples; ++sx) {
                int dx = outerRadius - 2 * (x * samples + sx) - 1;
                int dy = outerRadius - 2 * (y * samples + sy) - 1;
                int d = dx * dx + dy * dy;
                outer += d <= outerRadius * outerRadius;
                inner += d <= innerRadius * innerRadius;
            }
            const auto value = color(outer, inner);
            pixels[y * w + x] = pixels[y * w + w - 1 - x] = value;
            pixels[(h - 1 - y) * w + x] = pixels[(h - y) * w - 1 - x] = value;
        }
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
        SetDIBitsToDevice(dc, r.left, r.top, w, h, 0, 0, 0, h, pixels.data(), &info, DIB_RGB_COLORS);
    }

    void PaintField(HDC dc) {
        const bool focused = GetFocus() == edit;
        Rounded(dc, field, palette.card, focused ? palette.accent : palette.lineStrong, 11, focused);
    }

    void DrawButton(const DRAWITEMSTRUCT& item) {
        HDC dc = item.hDC;
        const int state = SaveDC(dc);
        RECT r = item.rcItem;
        FillRect(dc, &r, background);
        const bool primary = item.CtlID == IDOK;
        const bool pressed = (item.itemState & ODS_SELECTED) != 0;
        if (item.itemState & ODS_FOCUS) {
            Rounded(dc, r, palette.card, palette.accent, 16);
            InflateRect(&r, -Px(3), -Px(3));
        }
        const auto face = primary ? (pressed ? palette.accentHover : palette.accent)
                                  : (pressed ? palette.surface : palette.card);
        Rounded(dc, r, face, primary ? face : palette.lineStrong, 15);
        SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, ToColorRef(primary ? palette.onAccent : palette.ink));
        wchar_t caption[16]{};
        GetWindowTextW(item.hwndItem, caption, 16);
        DrawTextW(dc, caption, -1, &r, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
        RestoreDC(dc, state);
    }

    static LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<NamePrompt*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            self = static_cast<NamePrompt*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->window = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        }
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
        auto& d = *self;
        switch (msg) {
        case WM_CREATE: {
            BOOL dark = d.darkMode;
            DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
            int round = 2;
            DwmSetWindowAttribute(hwnd, 33, &round, sizeof(round));
            const wchar_t* name = d.rename ? L"新名称" : L"文件夹名称";
            auto child = [&](const wchar_t* type, const wchar_t* value, DWORD style, int id) {
                return CreateWindowW(type, value, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0,
                                     hwnd, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
            };
            d.label = child(L"STATIC", name, SS_CENTERIMAGE, 100);
            d.edit = child(L"EDIT", d.text.c_str(), WS_TABSTOP | ES_AUTOHSCROLL, 101);
            d.cancel = child(L"BUTTON", L"取消", WS_TABSTOP | BS_OWNERDRAW, IDCANCEL);
            d.submit = child(L"BUTTON", d.rename ? L"重命名" : L"创建", WS_TABSTOP | BS_OWNERDRAW, IDOK);
            if (!d.edit || !d.label || !d.cancel || !d.submit) return -1;
            NameEdit(d.edit, name);
            SendMessageW(d.edit, EM_SETLIMITTEXT, 255, 0);
            d.Layout();
            return 0;
        }
        case WM_DPICHANGED: {
            d.dpi = HIWORD(wp);
            auto* r = reinterpret_cast<RECT*>(lp);
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            d.Layout();
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            FillRect(dc, &ps.rcPaint, d.background);
            d.PaintField(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_PRINTCLIENT: {
            RECT client{};
            GetClientRect(hwnd, &client);
            FillRect((HDC)wp, &client, d.background);
            d.PaintField((HDC)wp);
            return 0;
        }
        case WM_DRAWITEM:
            d.DrawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(lp));
            return TRUE;
        case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT:
            SetTextColor((HDC)wp, ToColorRef(d.palette.ink));
            SetBkColor((HDC)wp, ToColorRef(d.palette.card));
            return (LRESULT)d.background;
        case WM_COMMAND:
            if (LOWORD(wp) == IDOK) {
                int len = GetWindowTextLengthW(d.edit);
                d.text.resize(len);
                GetWindowTextW(d.edit, d.text.data(), len + 1);
                d.ok = true;
                DestroyWindow(hwnd);
                return 0;
            }
            if (LOWORD(wp) == IDCANCEL) { DestroyWindow(hwnd); return 0; }
            if (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS)
                InvalidateRect(hwnd, &d.field, FALSE);
            break;
        case WM_DESTROY:
            NameEdit(d.edit, nullptr);
            break;
        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            d.window = nullptr;
            break;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
};

} // namespace fd
