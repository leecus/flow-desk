#pragma once
#include "theme.h"
#include <wrl/client.h>
#include <array>

namespace fd {

enum class Icon : uint8_t {
    Sidebar, Preview, Single, Split, Quad, List, Grid,
    Plus, Minus, Close, Maximize, Restore, Check, Star, Sun, Moon,
    Back, Forward, Up, Down, Chevron, Refresh, Search, External,
    FolderPlus, Cut, Copy, Paste, Rename, Trash,
    Home, Desktop, Download, Drive, Folder, File, Document, Code, Picture,
    Video, Play, Music, Archive, Application, Sheet, Presentation,
    Count
};

// Paths use a 24-unit grid. They belong to the D2D factory and can be reused
// across DPI changes, render targets and palette switches.
class Icons {
    using Path = Microsoft::WRL::ComPtr<ID2D1PathGeometry>;
    std::array<Path, static_cast<size_t>(Icon::Count)> paths;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> stroke;

    static Path Build(ID2D1Factory* factory, Icon id) {
        Path path;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(factory->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) return {};
        bool open = false;
        auto finish = [&](bool close = false) {
            if (open) sink->EndFigure(close ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
            open = false;
        };
        auto move = [&](float x, float y) {
            finish();
            sink->BeginFigure({x, y}, D2D1_FIGURE_BEGIN_FILLED);
            open = true;
        };
        auto line = [&](float x, float y) { sink->AddLine({x, y}); };
        auto curve = [&](float a, float b, float c, float d, float x, float y) {
            sink->AddBezier(D2D1::BezierSegment({a, b}, {c, d}, {x, y}));
        };
        auto segment = [&](float x, float y, float u, float v) { move(x, y); line(u, v); };
        auto box = [&](float l, float t, float r, float b, float radius) {
            float k = 0.448f * radius;
            move(l + radius, t); line(r - radius, t);
            curve(r - k, t, r, t + k, r, t + radius); line(r, b - radius);
            curve(r, b - k, r - k, b, r - radius, b); line(l + radius, b);
            curve(l + k, b, l, b - k, l, b - radius); line(l, t + radius);
            curve(l, t + k, l + k, t, l + radius, t); finish(true);
        };
        auto circle = [&](float x, float y, float r) { box(x - r, y - r, x + r, y + r, r); };
        auto page = [&]() {
            move(6.5f, 2.5f); line(14, 2.5f); line(19.5f, 8); line(19.5f, 19.5f);
            curve(19.5f, 21, 19, 21.5f, 17.5f, 21.5f); line(6.5f, 21.5f);
            curve(5, 21.5f, 4.5f, 21, 4.5f, 19.5f); line(4.5f, 4.5f);
            curve(4.5f, 3, 5, 2.5f, 6.5f, 2.5f); finish(true);
            move(13.5f, 3); line(13.5f, 7); curve(13.5f, 8, 14, 8.5f, 15, 8.5f); line(19, 8.5f);
        };

        switch (id) {
        case Icon::Sidebar: case Icon::Preview: case Icon::Single: case Icon::Split: case Icon::Quad:
            box(2.5f, 4, 21.5f, 20, 3);
            if (id == Icon::Sidebar) segment(9, 4, 9, 20);
            if (id == Icon::Preview) segment(15, 4, 15, 20);
            if (id == Icon::Split || id == Icon::Quad) segment(12, 4, 12, 20);
            if (id == Icon::Quad) segment(2.5f, 12, 21.5f, 12);
            break;
        case Icon::List:
            for (float y : {5.f, 12.f, 19.f}) { segment(3, y, 4.5f, y); segment(9, y, 21, y); }
            break;
        case Icon::Grid:
            for (float x : {3.f, 14.f}) for (float y : {3.f, 14.f}) box(x, y, x + 7, y + 7, 1.5f);
            break;
        case Icon::Plus: segment(12, 4, 12, 20); [[fallthrough]];
        case Icon::Minus: segment(4, 12, 20, 12); break;
        case Icon::Close: segment(5, 5, 19, 19); segment(19, 5, 5, 19); break;
        case Icon::Maximize: box(5, 5, 19, 19, 1.5f); break;
        case Icon::Restore:
            box(4, 8, 16, 20, 2); move(8, 5); curve(8, 4, 9, 4, 10, 4);
            line(18, 4); curve(19, 4, 20, 5, 20, 6); line(20, 14); curve(20, 15, 20, 16, 19, 16); break;
        case Icon::Check: move(4, 12); line(9.5f, 17.5f); line(20, 6.5f); break;
        case Icon::Star:
            move(12, 2.6f); line(15, 8.5f); line(21.6f, 9.5f); line(16.8f, 14.2f); line(18, 20.8f);
            line(12, 17.8f); line(6, 20.8f); line(7.2f, 14.2f); line(2.4f, 9.5f); line(9, 8.5f); finish(true); break;
        case Icon::Sun:
            circle(12, 12, 4.5f); segment(12, 1.5f, 12, 4); segment(12, 20, 12, 22.5f);
            segment(1.5f, 12, 4, 12); segment(20, 12, 22.5f, 12);
            segment(4.6f, 4.6f, 6.3f, 6.3f); segment(19.4f, 4.6f, 17.7f, 6.3f);
            segment(4.6f, 19.4f, 6.3f, 17.7f); segment(19.4f, 19.4f, 17.7f, 17.7f); break;
        case Icon::Moon:
            move(20.8f, 14); curve(20, 18, 16.3f, 21, 12, 21); curve(7, 21, 3, 17, 3, 12);
            curve(3, 7.7f, 6, 4, 10, 3.2f); curve(7, 10, 14, 17, 20.8f, 14); finish(true); break;
        case Icon::Back: move(11, 5); line(4, 12); line(11, 19); segment(4, 12, 20, 12); break;
        case Icon::Forward: move(13, 5); line(20, 12); line(13, 19); segment(4, 12, 20, 12); break;
        case Icon::Up: move(5, 11); line(12, 4); line(19, 11); segment(12, 4, 12, 20); break;
        case Icon::Down: move(5, 9); line(12, 16); line(19, 9); break;
        case Icon::Chevron: move(9, 5); line(16, 12); line(9, 19); break;
        case Icon::Refresh:
            move(20, 9); curve(18.6f, 5.3f, 15.4f, 3.5f, 12, 3.5f);
            curve(7.1f, 3.5f, 3.5f, 7.3f, 3.5f, 12); curve(3.5f, 16.7f, 7.1f, 20.5f, 12, 20.5f);
            curve(15.8f, 20.5f, 19, 18, 20, 15); move(20, 3.5f); line(20, 9); line(14.5f, 9); break;
        case Icon::Search: circle(10.5f, 10.5f, 7.5f); segment(16, 16, 21, 21); break;
        case Icon::External:
            move(10, 4); line(6, 4); curve(4, 4, 3, 5, 3, 7); line(3, 18);
            curve(3, 20, 4, 21, 6, 21); line(17, 21); curve(19, 21, 20, 20, 20, 18); line(20, 14);
            move(14, 3); line(21, 3); line(21, 10); segment(21, 3, 11, 13); break;
        case Icon::Cut:
            circle(6, 6, 3); circle(6, 18, 3); segment(8.5f, 8, 20, 19);
            segment(8.5f, 16, 20, 5); break;
        case Icon::Copy:
            box(8, 8, 21, 21, 3); move(15, 5); curve(15, 4, 14, 3, 12, 3); line(6, 3);
            curve(4, 3, 3, 4, 3, 6); line(3, 12); curve(3, 14, 4, 15, 5, 15); break;
        case Icon::Paste:
            box(8.5f, 2, 15.5f, 7, 2); move(8, 4.5f); line(6, 4.5f);
            curve(5, 4.5f, 4, 5.5f, 4, 7); line(4, 19); curve(4, 20.5f, 5, 21.5f, 6.5f, 21.5f);
            line(17.5f, 21.5f); curve(19, 21.5f, 20, 20.5f, 20, 19); line(20, 7);
            curve(20, 5.5f, 19, 4.5f, 18, 4.5f); line(16, 4.5f); break;
        case Icon::Rename:
            move(4, 15); line(15.5f, 3.5f); curve(17, 2, 18.4f, 2.4f, 20, 4);
            curve(21.6f, 5.6f, 22, 7, 20.5f, 8.5f); line(9, 20); line(3, 21); finish(true);
            segment(14, 5, 19, 10); segment(14, 21, 21, 21); break;
        case Icon::Trash:
            segment(3, 6, 21, 6); move(9, 5); line(9, 4); curve(9, 3, 9.5f, 2.5f, 11, 2.5f);
            line(13, 2.5f); curve(14.5f, 2.5f, 15, 3, 15, 4); line(15, 5);
            move(5.5f, 6); line(6.3f, 19); curve(6.4f, 20.5f, 7, 21, 8.5f, 21);
            line(15.5f, 21); curve(17, 21, 17.6f, 20.5f, 17.7f, 19); line(18.5f, 6);
            segment(10, 10, 10, 17); segment(14, 10, 14, 17); break;
        case Icon::Home:
            move(3, 10); line(12, 2.5f); line(21, 10); line(21, 19);
            curve(21, 20, 20, 21, 19, 21); line(15, 21); line(15, 13); line(9, 13); line(9, 21);
            line(5, 21); curve(4, 21, 3, 20, 3, 19); finish(true); break;
        case Icon::Desktop: box(2, 3.5f, 22, 16.5f, 3); segment(12, 17, 12, 20.5f); segment(8, 21, 16, 21); break;
        case Icon::Download:
            segment(12, 2.5f, 12, 15); move(6.5f, 10); line(12, 15.5f); line(17.5f, 10);
            move(3, 15); line(3, 18); curve(3, 20, 4, 21, 6, 21); line(18, 21);
            curve(20, 21, 21, 20, 21, 18); line(21, 15); break;
        case Icon::Drive:
            box(2, 12, 22, 20, 3); move(2.5f, 13.5f); line(5, 6);
            curve(5.4f, 4.6f, 6, 4, 8, 4); line(16, 4); curve(18, 4, 18.6f, 4.6f, 19, 6);
            line(21.5f, 13.5f); segment(6, 16, 8, 16); break;
        case Icon::FolderPlus:
        case Icon::Folder:
            move(2, 7); curve(2, 5, 3, 4, 5, 4); line(9, 4);
            curve(10, 4, 10.3f, 4.2f, 11, 5); line(12.5f, 6.5f); line(19, 6.5f);
            curve(21, 6.5f, 22, 7.5f, 22, 9.5f); line(22, 17);
            curve(22, 19, 21, 20, 19, 20); line(5, 20); curve(3, 20, 2, 19, 2, 17); finish(true);
            if (id == Icon::FolderPlus) {
                segment(8, 13, 16, 13);
                segment(12, 9, 12, 17);
            }
            break;
        case Icon::File: page(); break;
        case Icon::Document: page(); segment(8.5f, 12, 15.5f, 12); segment(8.5f, 16, 13.5f, 16); break;
        case Icon::Code:
            move(7, 7); line(2, 12); line(7, 17); move(17, 7); line(22, 12); line(17, 17);
            segment(14, 4, 10, 20); break;
        case Icon::Picture:
            box(2.5f, 3, 21.5f, 21, 3); circle(8, 8.5f, 1.8f);
            move(4, 20); line(10, 13.5f); line(12.5f, 16); line(17, 11); line(21, 15); break;
        case Icon::Video:
            box(2, 5, 16, 19, 3); move(16, 10); line(22, 6.5f); line(22, 17.5f); line(16, 14); break;
        case Icon::Play: move(7, 4); line(20, 12); line(7, 20); finish(true); break;
        case Icon::Music:
            circle(5.5f, 18.5f, 3); circle(16.5f, 16, 3);
            move(8.5f, 18.5f); line(8.5f, 5); line(19.5f, 2.5f); line(19.5f, 16); break;
        case Icon::Archive:
            box(2.5f, 4, 21.5f, 9, 1.5f); move(4, 9); line(4, 20); line(20, 20);
            line(20, 9); segment(9, 13, 15, 13); break;
        case Icon::Application: box(2, 4, 22, 20, 3); segment(2, 9, 22, 9); break;
        case Icon::Sheet: box(3, 3, 21, 21, 3); segment(3, 9, 21, 9); segment(3, 15, 21, 15); segment(10, 9, 10, 21); break;
        case Icon::Presentation:
            box(3, 3, 21, 16, 2); move(6, 12); line(10, 8); line(13, 11); line(17, 7);
            move(7, 21); line(12, 16); line(17, 21); break;
        case Icon::Count: return {};
        }
        finish();
        if (FAILED(sink->Close())) return {};
        return path;
    }

public:
    void Draw(ID2D1Factory* factory, ID2D1RenderTarget* target, ID2D1SolidColorBrush* brush,
              Icon id, RectF box, D2D1_COLOR_F color, float size, float weight = 1.8f, float fill = 0) {
        const size_t index = static_cast<size_t>(id);
        if (index >= paths.size() || box.empty()) return;
        auto& path = paths[index];
        if (!path) path = Build(factory, id);
        if (!path) return;
        if (!stroke) {
            auto props = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
            factory->CreateStrokeStyle(props, nullptr, 0, &stroke);
        }
        D2D1_MATRIX_3X2_F previous;
        target->GetTransform(&previous);
        float scale = size / 24.f;
        target->SetTransform(D2D1::Matrix3x2F(scale, 0, 0, scale,
            box.x + (box.w - size) * 0.5f, box.y + (box.h - size) * 0.5f) * previous);
        if (fill > 0) {
            brush->SetColor(WithAlpha(color, color.a * fill));
            target->FillGeometry(path.Get(), brush);
        }
        brush->SetColor(color);
        target->DrawGeometry(path.Get(), brush, weight, stroke.Get());
        target->SetTransform(previous);
    }
};

} // namespace fd
