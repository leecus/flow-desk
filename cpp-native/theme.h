#pragma once
#include <d2d1.h>
#include <cstdint>
#include <algorithm>

namespace fd {

struct RectF {
    float x = 0, y = 0, w = 0, h = 0;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
    bool empty() const { return w <= 0 || h <= 0; }
    bool contains(float px, float py) const {
        return px >= x && px < x + w && py >= y && py < y + h;
    }
    RectF inset(float dx, float dy) const {
        return { x + dx, y + dy, std::max(0.0f, w - dx * 2), std::max(0.0f, h - dy * 2) };
    }
    D2D1_RECT_F d2d() const { return D2D1::RectF(x, y, x + w, y + h); }
    D2D1_ROUNDED_RECT rounded(float r) const { return D2D1::RoundedRect(d2d(), r, r); }
};

inline D2D1_COLOR_F Hex(uint32_t rgb, float a = 1.0f) {
    return D2D1::ColorF(((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, a);
}

inline COLORREF ToColorRef(D2D1_COLOR_F c) {
    return RGB((int)(c.r * 255.0f + 0.5f), (int)(c.g * 255.0f + 0.5f), (int)(c.b * 255.0f + 0.5f));
}

inline D2D1_COLOR_F WithAlpha(D2D1_COLOR_F color, float alpha) {
    color.a = alpha;
    return color;
}

inline HFONT EditFont(int size, int dpi) {
    return CreateFontW(-MulDiv(size, dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_TT_ONLY_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                       DEFAULT_PITCH, L"Microsoft YaHei UI");
}

inline int EditHeight(HWND edit, HFONT font, int fallback) {
    HDC dc = GetDC(edit);
    if (!dc) return fallback;
    auto old = SelectObject(dc, font);
    TEXTMETRICW metric{};
    const int height = GetTextMetricsW(dc, &metric) ? metric.tmHeight : fallback;
    SelectObject(dc, old);
    ReleaseDC(edit, dc);
    return height;
}

struct Theme {
    const wchar_t* name;
    uint32_t light, lightHover, lightSelection, dark, darkHover, darkSelection;
};

inline constexpr Theme Themes[] = {
    { L"石墨", 0x242528, 0x404144, 0xE9EAED, 0xF1F1F2, 0xD2D3D5, 0x404145 },
    { L"海蓝", 0x2867C8, 0x2156A9, 0xE4EEFC, 0x91BCFF, 0xBCD8FF, 0x283F5C },
    { L"松绿", 0x187364, 0x135D52, 0xDFF2EB, 0x72D4BA, 0xA4EBDA, 0x21463D },
    { L"紫藤", 0x7651B9, 0x63409F, 0xEFE9FB, 0xC7A5FF, 0xE3CCFF, 0x443458 }
};
inline constexpr int ThemeCount = sizeof(Themes) / sizeof(Themes[0]);

struct Palette {
    D2D1_COLOR_F sidebarTop, sidebarBottom, card, surface;
    D2D1_COLOR_F ink, sub, muted;
    D2D1_COLOR_F hover, line, lineStrong;
    D2D1_COLOR_F accent, accentHover, onAccent, tint;
    D2D1_COLOR_F danger, dangerTint, folder;
    D2D1_COLOR_F themeDots[ThemeCount];
};

inline Palette MakePalette(bool dark, int themeIdx) {
    Palette p{};
    const auto& theme = Themes[std::clamp(themeIdx, 0, ThemeCount - 1)];
    for (int k = 0; k < ThemeCount; ++k)
        p.themeDots[k] = Hex(dark ? Themes[k].dark : Themes[k].light);

    p.sidebarTop    = Hex(dark ? 0x191A1C : 0xEFF2F6);
    p.sidebarBottom = Hex(dark ? 0x18181A : 0xF4F3F6);
    p.card          = Hex(dark ? 0x222325 : 0xFFFFFF);
    p.surface       = Hex(dark ? 0x2C2D30 : 0xF6F7F8);
    p.ink           = Hex(dark ? 0xF4F4F5 : 0x1D1E21);
    p.sub           = Hex(dark ? 0xC6C7CB : 0x484B51);
    p.muted         = Hex(dark ? 0xA6A8AE : 0x656870);
    p.hover         = Hex(dark ? 0xFFFFFF : 0x151B28, dark ? 0.075f : 0.052f);
    p.line          = Hex(dark ? 0x37383B : 0xEAEBED);
    p.lineStrong    = Hex(dark ? 0x48494D : 0xDCDDE1);
    p.accent        = Hex(dark ? theme.dark : theme.light);
    p.accentHover   = Hex(dark ? theme.darkHover : theme.lightHover);
    p.onAccent      = Hex(dark ? 0x141516 : 0xFFFFFF);
    p.tint          = Hex(dark ? theme.darkSelection : theme.lightSelection);
    p.danger        = Hex(dark ? 0xFF9093 : 0xC82D38);
    p.dangerTint    = Hex(dark ? 0x492829 : 0xFDE9E9);
    p.folder        = themeIdx == 0 ? Hex(dark ? 0xB5BDCA : 0x606D7E) : p.accent;
    return p;
}

} // namespace fd
