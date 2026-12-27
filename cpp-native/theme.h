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

struct Palette {
    D2D1_COLOR_F chrome, base, card, surface;
    D2D1_COLOR_F ink, sub, muted;
    D2D1_COLOR_F hover, line, lineStrong;
    D2D1_COLOR_F accent, accentHover, onAccent, tint;
    D2D1_COLOR_F danger, dangerTint;
    D2D1_COLOR_F folderBack, folderFront;
    D2D1_COLOR_F themeDots[3];
};

inline Palette MakePalette(bool dark, int themeIdx) {
    int i = std::clamp(themeIdx, 0, 2);
    const uint32_t accLight[3]  = { 0x2563EB, 0x0D9488, 0x7C3AED };
    const uint32_t accLightH[3] = { 0x1D4ED8, 0x0F766E, 0x6D28D9 };
    const uint32_t tintLight[3] = { 0xEEF4FF, 0xEDF8F6, 0xF4F0FF };

    const uint32_t accDark[3]   = { 0x60A5FA, 0x2DD4BF, 0xA78BFA };
    const uint32_t accDarkH[3]  = { 0x93C5FD, 0x5EEAD4, 0xC4B5FD };
    const uint32_t tintDark[3]  = { 0x1C2738, 0x162C2B, 0x241F36 };

    Palette p{};
    for (int k = 0; k < 3; ++k) p.themeDots[k] = Hex(dark ? accDark[k] : accLight[k]);

    if (!dark) {
        p.chrome      = Hex(0xF8F9FA);
        p.base        = Hex(0xF3F4F6);
        p.card        = Hex(0xFFFFFF);
        p.surface     = Hex(0xF3F4F6);
        p.ink         = Hex(0x111827);
        p.sub         = Hex(0x6B7280);
        p.muted       = Hex(0x9CA3AF);
        p.hover       = Hex(0xECEEF2);
        p.line        = Hex(0xE5E7EB);
        p.lineStrong  = Hex(0xD1D5DB);
        p.accent      = Hex(accLight[i]);
        p.accentHover = Hex(accLightH[i]);
        p.onAccent    = Hex(0xFFFFFF);
        p.tint        = Hex(tintLight[i]);
        p.danger      = Hex(0xDC2626);
        p.dangerTint  = Hex(0xFEE2E2);
    } else {
        p.chrome      = Hex(0x111215);
        p.base        = Hex(0x141519);
        p.card        = Hex(0x1A1C21);
        p.surface     = Hex(0x202228);
        p.ink         = Hex(0xF3F4F6);
        p.sub         = Hex(0x9CA3AF);
        p.muted       = Hex(0x6B7280);
        p.hover       = Hex(0x252830);
        p.line        = Hex(0x262932);
        p.lineStrong  = Hex(0x373B47);
        p.accent      = Hex(accDark[i]);
        p.accentHover = Hex(accDarkH[i]);
        p.onAccent    = Hex(0x0B0F17);
        p.tint        = Hex(tintDark[i]);
        p.danger      = Hex(0xF87171);
        p.dangerTint  = Hex(0x35191F);
    }
    p.folderBack  = Hex(0xD99B26);
    p.folderFront = Hex(0xF4BE4F);
    return p;
}

} // namespace fd
