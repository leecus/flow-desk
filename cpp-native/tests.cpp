// Compile this harness as a separate console application with build.ps1 -Test.
// Include the single-TU application to exercise the real window and message handlers.
#include "main.cpp"
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <cstdio>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")

namespace {
namespace fs = std::filesystem;

void Check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct Fixtures {
    fs::path root;
    std::vector<fs::path> files;
    Fixtures() {
        root = fs::temp_directory_path() / (L"FlowDesk-回归-" + std::to_wstring(GetCurrentProcessId())
                                           + L"-" + std::to_wstring(GetTickCount64()));
        Check(fs::create_directory(root), "create temporary directory");
    }
    ~Fixtures() {
        std::error_code ignored;
        for (auto it = files.rbegin(); it != files.rend(); ++it) fs::remove(*it, ignored);
        fs::remove(root, ignored);
    }
    fs::path Add(const std::wstring& name) {
        files.push_back(root / name);
        return files.back();
    }
    fs::path Bitmap(const std::wstring& name) {
        auto path = Add(name);
        BITMAPFILEHEADER header{};
        BITMAPINFOHEADER info{};
        info.biSize = sizeof(info);
        info.biWidth = 320;
        info.biHeight = 240;
        info.biPlanes = 1;
        info.biBitCount = 24;
        std::vector<char> pixels(320 * 240 * 3, 88);
        header.bfType = 0x4d42;
        header.bfOffBits = sizeof(header) + sizeof(info);
        header.bfSize = header.bfOffBits + (DWORD)pixels.size();
        std::ofstream out(path, std::ios::binary);
        out.write((char*)&header, sizeof(header));
        out.write((char*)&info, sizeof(info));
        out.write(pixels.data(), pixels.size());
        Check(out.good(), "write bitmap");
        return path;
    }
};

void TestSearchPages() {
    auto matches = std::make_shared<SearchResults>();
    TabState tab;
    tab.path = L"C:\\";
    DirectoryView live;
    live.partial = true;
    live.query = L"*";
    auto directory = [](int i) {
        return std::wstring(i % 19 == 0 ? L"C:\\短" : L"C:\\非常长的公共目录\\子文件夹") + std::to_wstring(i);
    };
    for (int i = 0; i < 12000; ++i) {
        auto parent = matches->AddParent(directory(i));
        WIN32_FIND_DATAW file{};
        swprintf_s(file.cFileName, L"中文名称%05d.txt", i);
        file.nFileSizeLow = 12000 - i;
        file.ftLastWriteTime.dwLowDateTime = i;
        matches->Append(file, parent);
        if (i == 4095) {
            live.results = std::make_shared<SearchResults>(*matches);
            tab.ReplaceView(live);
            tab.Select(i);
        }
    }
    Check(tab.view.size() == 4096 && tab.IsSelected(4095), "partial snapshot remains unchanged");
    live.results = std::make_shared<SearchResults>(*matches);
    tab.ReplaceView(live);
    Check(tab.view.size() == 12000 && tab.IsSelected(4095), "publish after first 4096 results");
    live.partial = false;
    Check(FilterAndSort(live, L"*", {2, false}), "sort packed rows");
    tab.ReplaceView(live);
    Check(tab.focusIdx == 12000 - 4096 && tab.IsSelected(tab.focusIdx), "selection follows final order");
    for (int i = 0; i < 12000; ++i) {
        auto e = tab.view[11999 - i];
        Check(e.modKey == i && e.ext == L".txt" && tab.ParentFor(e) == directory(i), "packed metadata and path prefix");
    }
    tab.selected.All(tab.view);
    Check(tab.selected.size() == 12000 && tab.IsSelected(11999), "select all packed results");
    WIN32_FIND_DATAW extra{};
    wcscpy_s(extra.cFileName, L"extra");
    while (matches->size() < 66000) matches->Append(extra, 0);
    DirectoryView broad;
    broad.results = matches;
    Check(FilterAndSort(broad, L"*", {2, true}) && broad.size() == 66000 &&
          broad[0].bytes == 12000 && broad[11999].bytes == 1 &&
          broad.Id(12000) == 12000 && broad.Id(65999) == 65999, "parallel sort preserves ID tie break");
}

struct ZipMember {
    std::string name, data;
    uint32_t attributes = 0;
    bool corrupt = false, encrypted = false, deflated = false;
};

// Generate test archives independently of the read-only ZIP library.
void WriteZip(const fs::path& to, std::initializer_list<ZipMember> members) {
    std::string files, directory;
    auto put = [](std::string& dst, uint32_t value, int bytes = 2) {
        while (bytes--) { dst += char(value & 255); value >>= 8; }
    };
    for (auto& m : members) {
        std::string packed = m.data;
        if (m.deflated) {
            // Raw DEFLATE fixture for 128 KiB of 'Z', larger than an output chunk.
            packed.assign("\xed\xc1\x31\x01\x00\x00\x00\xc2\xa0\x9e\xeb\x1f\xc4\xc3\x1a\x40\x01", 17);
            packed.resize(145);
            packed[143] = '\xdc';
        }
        const uint32_t offset = (uint32_t)files.size();
        auto crc = (uint32_t)mz_crc32(0, (const unsigned char*)m.data.data(), m.data.size());
        for (auto dst : {&files, &directory}) {
            const bool central = dst == &directory;
            put(*dst, central ? 0x02014b50 : 0x04034b50, 4);
            if (central) put(*dst, 0x0314);
            put(*dst, 20);
            put(*dst, m.encrypted ? 0x801 : 0x800);
            put(*dst, m.deflated ? 8 : 0);
            put(*dst, 0x56210000, 4);
            put(*dst, m.corrupt ? crc ^ 1u : crc, 4);
            put(*dst, (uint32_t)packed.size(), 4);
            put(*dst, (uint32_t)m.data.size(), 4);
            put(*dst, (uint32_t)m.name.size());
            put(*dst, 0);
            if (central) {
                put(*dst, 0, 4); put(*dst, 0);
                put(*dst, m.attributes, 4);
                put(*dst, offset, 4);
            }
            *dst += m.name;
            if (!central) *dst += packed;
        }
    }
    const uint32_t offset = (uint32_t)files.size();
    files += directory;
    put(files, 0x06054b50, 4); put(files, 0, 4);
    put(files, (uint32_t)members.size()); put(files, (uint32_t)members.size());
    put(files, (uint32_t)directory.size(), 4); put(files, offset, 4); put(files, 0);
    std::ofstream(to, std::ios::binary).write(files.data(), files.size());
}

void TestZip(App& app) {
    Fixtures f;
    auto path = f.Add(L"资料.ZIP");
    const auto root = f.root.wstring();
    auto existing = f.Add(L"资料");
    fs::create_directory(existing);
    std::ofstream(f.Add(L"资料\\保留.txt")) << "keep";
    auto blocked = [&] {
        ZipProgress progress;
        Check(!unzip::Extract(path.wstring(), root, progress).error.empty(), "unsafe or corrupted ZIP rejected");
        for (auto& e : fs::directory_iterator(f.root))
            Check(e.path() == path || e.path() == existing, "no partial output left behind");
    };
    for (const char* bad : {"../escape", "foo\\..\\escape", "/absolute", "C:/drive", "a:stream", "NUL.txt", "x. /y"}) {
        WriteZip(path, {{"ok.txt", "written first"}, {bad, "bad"}});
        blocked();
    }
    WriteZip(path, {{"link", "dest", 0120777u << 16}});
    blocked();
    WriteZip(path, {{"encrypted", "data", 0, false, true}});
    blocked();
    WriteZip(path, {{"bad.txt", "bad crc", 0, true}});
    blocked();
    WriteZip(path, {{"same", "one"}, {"same", "two"}});
    blocked();
    std::ofstream(path) << "not a ZIP";
    blocked();
    const std::string data(131072, 'Z');
    WriteZip(path, {{"./目录/空/", ""}, {"目录/内容.txt", "sample"}, {"zero", ""}, {"large.bin", data, 0, false, false, true}});
    std::stop_source stop;
    stop.request_stop();
    ZipProgress progress;
    Check(unzip::Extract(path.wstring(), root, progress, stop.get_token()).cancelled, "cancel ZIP");
    app.SetLayout(1);
    app.NavigatePane(0, root);
    app.WaitForSnapshot();
    auto& tab = app.panes[0].tab();
    Check(tab.view.size() == 2 && !App::CanExtract(tab.view[0]) && App::CanExtract(tab.view[1]), "ZIP menu availability");
    tab.Select(1);
    app.ActionExtract(0, false);
    Check(app.extraction.Busy(), "ZIP background worker");
    const auto until = GetTickCount64() + 5000;
    while (app.extraction.Busy() && GetTickCount64() < until) {
        SendMessageW(app.hwnd, WM_TIMER, ZIP_TIMER, 0);
        Sleep(2);
    }
    app.WaitForSnapshot();
    auto out = f.Add(L"资料 (2)");
    f.Add(L"资料 (2)\\目录");
    Check(fs::is_directory(f.Add(L"资料 (2)\\目录\\空")), "empty ZIP directory");
    auto contents = f.Add(L"资料 (2)\\目录\\内容.txt");
    auto zero = f.Add(L"资料 (2)\\zero");
    auto large = f.Add(L"资料 (2)\\large.bin");
    Check(fs::file_size(existing / L"保留.txt") == 4 && fs::file_size(contents) == 6 && fs::file_size(zero) == 0,
          "ZIP preserves existing files and extracts Chinese names");
    std::ifstream stream(large, std::ios::binary);
    std::string actual((std::istreambuf_iterator<char>(stream)), {});
    Check(actual == data && app.SelectedPaths(0) == std::vector<std::wstring>{out.wstring()}, "ZIP stream and selected result");
}

void TestSearchAndGif(App& app) {
    Fixtures f;
    fs::create_directory(f.Add(L"甲"));
    fs::create_directory(f.Add(L"甲\\乙"));
    const auto root = f.Add(L"sample.txt");
    const auto nested = f.Add(L"甲\\乙\\sample.txt");
    std::ofstream(root) << "root";
    std::ofstream(nested) << "nested";
    // 2x1 screen with independently positioned red/green pixels, restore-previous
    // and clear-background disposal. Each frame has its own delay.
    const auto gifPath = f.Add(L"甲\\乙\\动画.GIF");
    const uint8_t data[] = {
        'G','I','F','8','9','a',2,0,1,0,128,0,0,255,0,0,0,255,0,
        33,249,4,4,5,0,0,0,44,0,0,0,0,1,0,1,0,0,2,2,68,1,0,
        33,249,4,12,7,0,0,0,44,1,0,0,0,1,0,1,0,0,2,2,76,1,0,
        33,249,4,8,8,0,0,0,44,0,0,0,0,1,0,1,0,0,2,2,76,1,0,
        33,249,4,4,9,0,0,0,44,1,0,0,0,1,0,1,0,0,2,2,68,1,0,59
    };
    std::ofstream(gifPath, std::ios::binary).write((const char*)data, sizeof(data));
    {
        GifPreview gif;
        auto wic = app.wicFactory.Get();
        Check(gif.Open(wic, gifPath.wstring()), "GIF open");
        DecodedImage frame;
        UINT delay = 0;
        Check(gif.Next(wic, frame, delay) && delay == 50 && frame.width == 2 && frame.bgra[2] == 255 && !frame.bgra[7], "GIF first patch");
        Check(gif.Next(wic, frame, delay) && delay == 70 && frame.bgra[2] && frame.bgra[5], "GIF composite");
        Check(gif.Next(wic, frame, delay) && delay == 80 && frame.bgra[1] && !frame.bgra[7], "GIF restore previous");
        Check(gif.Next(wic, frame, delay) && delay == 90 && !frame.bgra[3] && frame.bgra[6], "GIF clear background");
        Check(gif.Next(wic, frame, delay) && delay == 50 && frame.bgra[2] && !frame.bgra[7], "GIF loop");
    }
    app.SetLayout(1);
    app.NavigatePane(0, f.root.wstring());
    app.SetSearchScope(0, false);
    app.FilterChanged(0, L"SAMPLE", true);
    app.WaitForSnapshot();
    auto& tab = app.panes[0].tab();
    Check(tab.view.size() == 1 && tab.PathFor(tab.view[0]) == root.wstring(), "local search");
    app.Paint();
    Check(std::count_if(app.hits.begin(), app.hits.end(), [](auto& h){ return h.kind == HitKind::CmdNew; }) == 1, "toolbar create folder");
    Check(NameFilter(L"*.JpG").Matches(L"照片.jpg") && !NameFilter(L"*.jpg").Matches(L"图.jpg.tmp"), "whole wildcard");
    Check(NameFilter(L"报告?.pdf").Matches(L"报告😀.pdf") && !NameFilter(L"报告?.pdf").Matches(L"报告12.pdf")
          && !NameFilter(L"报告?.pdf").Matches(L"报告.pdf"), "single Unicode character");
    Check(NameFilter(L"a**b*c").Matches(L"abbc") && NameFilter(L"*").Matches(L"README")
          && !NameFilter(L"a*b*c").Matches(L"ac"), "star retries");
    app.FilterChanged(0, L"s?m*.TXT", true);
    app.WaitForSnapshot();
    Check(tab.view.size() == 1 && tab.PathFor(tab.view[0]) == root.wstring(), "local wildcard");
    app.SetSearchScope(0, true);
    app.HandleClick({{}, HitKind::PaneSortCol, 0, 2}, false, false, false);
    app.WaitForSnapshot();
    Check(tab.view.sort.column == 2 && tab.view.size() == 2 && tab.PathFor(tab.view[1]) == nested.wstring(),
          "sort during recursive search with duplicate names");
    const auto packed = tab.view.results;
    app.HandleClick({{}, HitKind::PaneSortCol, 0, 0}, false, false, false);
    app.WaitForSnapshot();
    Check(tab.view.results == packed && tab.view.sort.column == 0, "resorting reuses search pages");
    tab.Select(1);
    app.showPreview = true;
    app.UpdatePreview();
    app.WaitForSnapshot();
    Check(app.previewText == L"nested" && app.SelectedPaths(0).front() == nested.wstring(), "recursive preview and file operations");
    app.FilterChanged(0, L"sample", true);
    app.FilterChanged(0, L"动?.gif", true);
    app.WaitForSnapshot();
    Check(tab.view.size() == 1 && tab.PathFor(tab.view[0]) == gifPath.wstring(), "replace recursive query");
    tab.Select(0);
    app.UpdatePreview();
    app.WaitForSnapshot();
    Check(!app.previewFailed && app.previewPixels.width == 2 && app.previewPixels.bgra[2], "GIF in inspector");
    app.Paint();
    Check(app.previewBitmap != nullptr, "GIF upload");
    SendMessageW(app.hwnd, WM_TIMER, GIF_TIMER, 0);
    MSG msg{};
    const auto until = GetTickCount64() + 3000;
    while (!PeekMessageW(&msg, app.hwnd, WM_APP_PREVIEW_READY, WM_APP_PREVIEW_READY, PM_REMOVE) &&
           GetTickCount64() < until) Sleep(1);
    Check(msg.message == WM_APP_PREVIEW_READY, "GIF playback advances");
    DispatchMessageW(&msg);
    Check(app.previewBitmap && !app.previewFailed, "updated GIF bitmap");
    app.FilterChanged(0, L"", true);
    app.WaitForSnapshot();
    Check(!app.previewBitmap && !tab.view.recursive() && tab.view.size() == 2, "clear recursive search and stop GIF");
    app.SetSearchScope(0, false);
    app.showPreview = false;
}

void TestView() {
    TabState tab;
    DirectoryView view;
    auto entries = std::make_shared<Entries>();
    for (auto name : {L"B2.txt", L"a.txt", L"B10.txt", L"文件夹"}) {
        Entry e;
        e.name = name;
        e.folder = e.name == L"文件夹";
        e.bytes = entries->size();
        entries->push_back(e);
    }
    view.source = entries;
    Check(FilterAndSort(view, L"", {}), "initial sort");
    Check(view[0].folder && view[1].name == L"a.txt" && view[2].name == L"B2.txt", "natural order");
    tab.ReplaceView(view);
    tab.Select(1);
    tab.Select(2, true);
    Check(FilterAndSort(view, L"", {0, true}), "descending sort");
    tab.ReplaceView(view);
    Check(tab.IsSelected(3) && tab.IsSelected(2) && !tab.IsSelected(1), "multi-selection stable");
    Check(tab.focusIdx == 2 && tab.anchorIdx == 2, "focus stable");
    tab.Select(3);
    Check(FilterAndSort(view, L"", {2, false}), "size sort");
    tab.ReplaceView(view);
    Check(tab.IsSelected(2) && tab.focusIdx == 2 && tab.anchorIdx == 2, "anchor stable");
    auto original = view.order;
    Check(FilterAndSort(view, L"b", {2, false}) && view.order == original && view.size() == 2, "reuse order");
    tab.ReplaceView(view);
    Check(tab.selected.empty() && tab.focusIdx == -1, "filter deselects hidden rows");
    tab.selected.All(tab.view);
    Check(tab.selected.size() == 2 && tab.IsSelected(0) && tab.IsSelected(1) && !tab.selected.Contains(1),
          "filtered select all excludes hidden items");
    tab.Select(0, true);
    Check(tab.selected.size() == 1 && tab.selected.Single() == view.Id(1), "toggle back to single");
    tab.Select(1, true);
    Check(!tab.IsSelected(1) && tab.selected.empty(), "toggle last item");
    Check(FilterAndSort(view, L"", {}) && view.size() == 4, "restore view");
    tab.ReplaceView(view);
    tab.selected.All(tab.view);
    Check(tab.selected.size() == 4 && tab.IsSelected(0) && tab.IsSelected(3), "select all");
    tab.Select(0);
    tab.Select(2, false, true);
    Check(tab.selected.size() == 3 && tab.IsSelected(1) && !tab.IsSelected(3), "replace with range");
    std::stop_source cancelled;
    cancelled.request_stop();
    Check(!FilterAndSort(view, L"", {}, cancelled.get_token()), "cancelled sort");
}

void TestCache() {
    ThumbCache<int> cache(12, 3);
    ThumbKey a{L"1.jpg", 1, 1, 224}, b{L"2.jpg", 1, 1, 224}, c{L"3.jpg", 1, 1, 224};
    cache.Put(a, 1, 5);
    cache.Put(b, 2, 4);
    cache.Find(a);
    cache.Put(c, 3, 4);
    Check(!cache.Find(b) && cache.Find(a) && cache.Bytes() == 9, "byte LRU eviction");
    cache.Put(a, 4, 2);
    Check(cache.Size() == 2 && cache.Bytes() == 6 && *cache.Find(a) == 4, "no duplicate LRU node");
    Check(!cache.Find({L"1.jpg", 2, 1, 224}) && !cache.Find({L"1.jpg", 1, 2, 224}), "file versions");
    cache.Put(b, 5, 14);
    Check(!cache.Find(b) && cache.Size() == 2, "reject oversized item");
    cache.Clear();
    Check(!cache.Bytes() && !cache.Size(), "clear cache");
}

void TestOrientation(IWICImagingFactory* wic) {
    // Each pixel's blue channel identifies a different corner or edge.
    BYTE pixels[] = {1,0,0,255, 2,0,0,255, 3,0,0,255, 4,0,0,255, 5,0,0,255, 6,0,0,255};
    ComPtr<IWICBitmap> bitmap;
    Check(SUCCEEDED(wic->CreateBitmapFromMemory(3, 2, GUID_WICPixelFormat32bppPBGRA,
        12, sizeof(pixels), pixels, &bitmap)), "WIC pixel source");
    const char* expected[] = {"", "123456", "321654", "654321", "456123",
                             "142536", "415263", "635241", "362514"};
    for (int i = 1; i <= 8; ++i) {
        DecodedImage image;
        Check(CopyScaledPixels(wic, bitmap.Get(), 3, 2, 224, i, image), "rotate thumbnail");
        Check(image.width == (i >= 5 ? 2 : 3) && image.height == (i >= 5 ? 3 : 2), "orientation dimensions");
        for (size_t j = 0; j < 6; ++j)
            Check(image.bgra[4*j] + '0' == expected[i][j], "EXIF orientation pixels");
    }
}

void TestIconFrames(IWICImagingFactory* wic) {
    // Use the same multi-resolution ICO that app.rc embeds in both builds.
    const auto icon = (fs::path(__FILE__).parent_path().parent_path() / L"flow.ico").wstring();
    DecodedImage image;
    Check(DecodeWithWIC(wic, icon, 1280, image) && image.width == 256 && image.height == 256, "large ICO preview");
    Check(DecodeWithWIC(wic, icon, 96, image) && image.origW == 128 && image.width == 96, "nearest ICO thumbnail");
    Check(DecodeWithWIC(wic, icon, 32, image) && image.origW == 32 && image.width == 32, "exact ICO frame");
}

void TestQueue(const std::wstring& file) {
    ThumbEngine engine;
    ThumbRequest tile{{file, 1, 0, 224}, false};
    engine.SetVisible({tile});
    engine.ClearAll();
    engine.SetVisible({tile});
    Check(engine.PendingTiles(), "minimize + requeue");
    std::vector<ThumbRequest> many;
    for (int i = 0; i < 100; ++i) many.push_back({{file, (uint64_t)i, 0, 224}, false});
    engine.SetVisible(many);
    engine.SetPreview(11, file, L".bmp");
    engine.SetPreview(12, file, L".bmp");
    many.push_back({{file, 101, 0, 224}, false});
    engine.SetVisible(many);
    engine.Start(nullptr);
    auto deadline = GetTickCount64() + 5000;
    std::optional<PreviewResult> preview;
    while (!preview && GetTickCount64() < deadline) {
        preview = engine.TakePreview(12);
        Sleep(2);
    }
    Check(preview && preview->ok && !engine.TakePreview(11), "preview survives full queue");
    engine.ClearAll();
    engine.DeferScroll();
    engine.SetVisible(many);
    engine.SetVisible({tile, tile});
    while (engine.PendingTiles() && GetTickCount64() < deadline) Sleep(2);
    DecodedImage image;
    Check(engine.TakeThumb(tile.key, image) && image.width == 224 && image.height == 168, "decode once");
    Check(!engine.TakeThumb(tile.key, image) && !engine.TakeThumb(many.back().key, image), "stale tiles dropped");
    Fixtures later;
    auto absent = (later.root / L"later.bmp").wstring();
    ThumbRequest failure{{absent, 1, 0, 224}, false};
    engine.SetVisible({failure});
    while (engine.PendingTiles() && GetTickCount64() < deadline) Sleep(2);
    Check(!engine.TakeThumb(failure.key, image), "failed image");
    later.Bitmap(L"later.bmp");
    engine.SetVisible({failure});
    Check(!engine.PendingTiles() && !engine.TakeThumb(failure.key, image), "failure not retried on every paint");
    ++failure.key.modified;
    engine.SetVisible({failure});
    while (engine.PendingTiles() && GetTickCount64() < deadline) Sleep(2);
    Check(engine.TakeThumb(failure.key, image), "changed file bypasses stale negative cache");
    engine.SetPreview(20, file, L".bmp");
    engine.SetPreview(21);
    Check(!engine.TakePreview(20), "cancel preview");
    engine.Stop();
}

void TestApp(App& app, const Fixtures& f) {
    RECT client{}, window{};
    GetClientRect(app.hwnd, &client);
    GetWindowRect(app.hwnd, &window);
    Check(client.right == window.right - window.left && client.bottom == window.bottom - window.top,
          "custom chrome covers the full window before first resize");
    app.NavigatePane(0, f.root.wstring());
    app.WaitForSnapshot();
    auto& pane = app.panes[0];
    Check(pane.tab().view.size() == f.files.size(), "read directory");
    auto first = pane.tab().PathFor(pane.tab().view[0]);
    pane.tab().Select(0);
    app.showPreview = true;
    app.UpdatePreview();
    app.HandleClick({{}, HitKind::PaneSortCol, 0, 0}, false, false, false);
    app.WaitForSnapshot();
    Check(app.SelectedPaths(0) == std::vector<std::wstring>{first}, "operation target stable after sort");
    Check(app.previewPath == first && app.previewText == L"first", "preview matches operation");
    app.Paint();
    auto layout = app.previewLayout.Get();
    app.previewTextScroll = 1000;
    app.Paint();
    Check(layout && app.previewLayout.Get() == layout && app.previewTextScroll == 0, "cached, bounded text layout");
    app.FilterChanged(0, L"im", false);
    app.FilterChanged(0, L"image", true);
    app.WaitForSnapshot();
    Check(pane.tab().view.size() == 1 && !app.hasPreviewEntry, "filter + clear preview");
    pane.tab().Select(0);
    app.UpdatePreview();
    app.WaitForSnapshot();
    Check(app.previewPixels.width == 320, "preview decoded");
    app.SetTiles(0, true);
    app.Paint();
    app.WaitForSnapshot();
    app.Paint();
    Check(app.thumbBitmaps.Size() == 1 && app.previewPixels.bgra.empty(), "bitmap upload releases pixels");
    const auto& e = pane.tab().view[0];
    ThumbKey key{pane.tab().PathFor(e), e.modKey, e.bytes, app.thumbEdge};
    auto bitmap = app.thumbBitmaps.Find(key);
    Check(bitmap && bitmap->Get() && bitmap->Get()->GetPixelSize().width == (UINT)app.thumbEdge,
          "cache hit retains the uploaded Direct2D bitmap");
    auto identity = bitmap->Get();
    app.Paint();
    Check(app.GetOrUploadBitmap(app.rt.Get(), pane.tab(), e, false) == identity && app.missing.empty(),
          "repeated paints reuse the bitmap without decoding again");
    auto renderTarget = app.rt.Get();
    SendMessageW(app.hwnd, WM_SIZE, SIZE_MINIMIZED, 0);
    Check(!app.thumbBitmaps.Size() && !app.hasPreviewEntry, "minimize clears resources");
    Check(app.rt && app.rt->GetPixelSize().width > 1, "brief minimize does not reallocate back buffer");
    SendMessageW(app.hwnd, WM_TIMER, TRIM_TIMER, 0);
    Check(app.rt && app.rt->GetPixelSize().width == 1, "long minimize shrinks the back buffer");
    SendMessageW(app.hwnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(1280, 800));
    app.Paint();
    app.WaitForSnapshot();
    app.Paint();
    Check(app.rt.Get() == renderTarget && app.rt->GetPixelSize().width == 1280, "reuse render target");
    Check(app.thumbBitmaps.Size() == 1 && app.previewBitmap && app.GetOrUploadBitmap(app.rt.Get(), pane.tab(), e, false),
          "restore preview and tiles");
    app.NewTab(0, f.root.wstring());
    Check(!pane.tabs[0].view.source, "inactive tab snapshot released");
    app.CloseTab(0, 0);
    Check(pane.currentTab == 0, "close earlier tab");
    app.NavigatePane(0, (f.root / L"absent").wstring());
    app.NavigatePane(0, f.root.wstring());
    app.WaitForSnapshot();
    Check(pane.tab().errorMsg.empty() && pane.tab().view.size() == f.files.size(), "newest navigation wins");
    app.NavigatePane(0, (f.root / L"absent").wstring());
    app.WaitForSnapshot();
    Check(!pane.tab().errorMsg.empty() && !pane.tab().view.source && !app.Enabled(HitKind::CmdNew, 0),
          "failed navigation leaves no actionable stale directory");
    app.TravelPane(0, false);
    app.FilterChanged(0, L".txt", true);
    app.WaitForSnapshot();
    Check(pane.tab().view.size() == 2 && pane.tab().view.query == L".txt", "filter during navigation");
    app.FilterChanged(0, L"", true);
    app.WaitForSnapshot();
    app.SetLayout(4);
    app.SetLayout(1);
    for (int i = 1; i < 4; ++i) Check(!app.panes[i].tab().view.source, "hidden pane released");
}

void TestAccessibleControls(App& app) {
    app.SetTiles(0, false);
    app.Paint();
    app.EnsureAutomation();
    auto request = [&] {
        MSG msg{};
        Check(PeekMessageW(&msg, app.hwnd, WM_APP_ACCESS, WM_APP_ACCESS, PM_REMOVE), "UIA message");
        DispatchMessageW(&msg);
        app.Paint();
    };
    ComPtr<IRawElementProviderFragment> child;
    ComPtr<ISelectionItemProvider> file;
    ComPtr<IInvokeProvider> tiles;
    int files = 0;
    app.automation->Navigate(NavigateDirection_FirstChild, &child);
    while (child) {
        ComPtr<IRawElementProviderSimple> provider;
        Check(SUCCEEDED(child.As(&provider)), "UIA control");
        VARIANT name{};
        Check(SUCCEEDED(provider->GetPropertyValue(UIA_NamePropertyId, &name)) &&
              name.vt == VT_BSTR && SysStringLen(name.bstrVal), "UIA name");
        ComPtr<ISelectionItemProvider> item;
        if (SUCCEEDED(child.As(&item))) {
            ++files;
            if (wcscmp(name.bstrVal, L"A.txt") == 0) file = item;
        } else if (wcscmp(name.bstrVal, L"缩略图") == 0) {
            Check(SUCCEEDED(child.As(&tiles)), "UIA invoke");
        } else if (wcscmp(name.bstrVal, L"删除") == 0) {
            ComPtr<IInvokeProvider> disabled;
            Check(SUCCEEDED(child.As(&disabled)) && disabled->Invoke() == UIA_E_ELEMENTNOTENABLED, "disabled action");
        }
        VariantClear(&name);
        auto previous = std::move(child);
        Check(SUCCEEDED(previous->Navigate(NavigateDirection_NextSibling, &child)), "UIA traversal");
    }
    Check(file && tiles && files == 3, "UIA all rows");
    Check(SUCCEEDED(file->Select()), "UIA select");
    request();
    BOOL selected = FALSE;
    Check(SUCCEEDED(file->get_IsSelected(&selected)) && selected &&
          app.PrimarySelection(0)->name == L"A.txt", "UIA selection state");
    Check(SUCCEEDED(tiles->Invoke()), "UIA invoke view");
    request();
    Check(app.panes[0].tiles && SUCCEEDED(file->get_IsSelected(&selected)) && selected, "UIA state across paints");
    Check(SUCCEEDED(file->Select()), "queue stale UIA event");
    app.FilterChanged(0, L"B.txt", true);
    app.WaitForSnapshot();
    request();
    Check(!app.PrimarySelection(0) && file->Select() == UIA_E_ELEMENTNOTAVAILABLE, "stale UIA rejected");
    app.FilterChanged(0, L"", true);
    app.WaitForSnapshot();
    app.Paint();
    app.StepFocus(false);
    Check(app.keyFocus && app.keyFocus->kind == HitKind::SidebarToggle, "tab enters sidebar control");
    app.StepFocus(false);
    app.StepFocus(true);
    Check(app.keyFocus && app.keyFocus->kind == HitKind::SidebarToggle, "back tab");
    app.HandleKey(VK_ESCAPE);
    app.HandleKey(VK_END);
    Check(!app.keyFocus && app.panes[0].tab().IsSelected(2), "keyboard moves focus to file");
    app.OpenInlineEdit(0, true);
    Check(app.hEdit != nullptr, "filter edit");
    SetWindowTextW(app.hEdit, L"Im");
    SetWindowTextW(app.hEdit, L"Image");
    SendMessageW(app.hEdit, WM_KEYDOWN, VK_RETURN, 0);
    app.WaitForSnapshot();
    Check(app.panes[0].tab().view.size() == 1 && !app.hEdit, "commit pending search");
    app.OpenInlineEdit(0, true);
    SetWindowTextW(app.hEdit, L"B.txt");
    SendMessageW(app.hEdit, WM_KEYDOWN, VK_ESCAPE, 0);
    app.WaitForSnapshot();
    Check(app.panes[0].tab().view.query == L"Image", "escape restores previous search");
}

HitZone Control(const App& app, HitKind kind, int index = 0) {
    for (const auto& hit : app.hits) if (hit.kind == kind && hit.a == index) return hit;
    throw std::runtime_error("missing control");
}

void TestSearchInput(App& app) {
    Fixtures f;
    fs::create_directory(f.Add(L"资料"));
    fs::create_directory(f.Add(L"资料\\归档"));
    auto file = f.Add(L"资料\\归档\\年度报告1.PDF");
    std::ofstream(file) << "nested";
    app.SetLayout(2);
    app.NavigatePane(1, f.root.wstring());
    app.WaitForSnapshot();
    auto& tab = app.panes[1].tab();
    auto shortcut = [&](bool shift) {
        // Set only this test thread's key state, without injecting OS input.
        BYTE keys[256]{}, previous[256]{};
        GetKeyboardState(previous);
        keys[VK_CONTROL] = 0x80;
        keys[VK_SHIFT] = shift ? 0x80 : 0;
        SetKeyboardState(keys);
        SendMessageW(app.hEdit ? app.hEdit : app.hwnd, WM_KEYDOWN, 'F', 1);
        SetKeyboardState(previous);
    };
    auto click = [&](HitKind kind) {
        app.Paint();
        auto box = app.Pixels(Control(app, kind, 1).rect);
        LPARAM pos = MAKELPARAM((box.left + box.right) / 2, (box.top + box.bottom) / 2);
        SendMessageW(app.hwnd, WM_LBUTTONDOWN, MK_LBUTTON, pos);
        SendMessageW(app.hwnd, WM_LBUTTONUP, 0, pos);
    };
    auto type = [&](const std::wstring& s, bool enter) {
        Check(app.hEdit && app.editPane == 1 && app.editIsFilter, "active search input in second pane");
        SendMessageW(app.hEdit, EM_SETSEL, 0, -1);
        for (wchar_t c : s) SendMessageW(app.hEdit, WM_CHAR, c, 1);
        if (enter) SendMessageW(app.hEdit, WM_KEYDOWN, VK_RETURN, 1);
        const auto until = GetTickCount64() + 3000;
        while (tab.filterPending && GetTickCount64() < until) {
            MSG msg{};
            if (PeekMessageW(&msg, app.hwnd, WM_TIMER, WM_TIMER, PM_REMOVE)) DispatchMessageW(&msg);
            else Sleep(2);
        }
        app.WaitForSnapshot();
        app.Paint();
    };
    click(HitKind::PaneFilterBox);
    type(L"报告", false);
    Check(tab.view.recursive() && tab.view.size() == 1 && tab.PathFor(tab.view[0]) == file.wstring(),
          "default search finds nested Chinese file after debounce");
    shortcut(false);
    Check(tab.recursive && app.hEdit, "Ctrl+F preserves recursive scope in active edit");
    click(HitKind::PaneSearchScope);
    type(L"*报告?.pdf", true);
    Check(!tab.view.recursive() && tab.view.empty(), "local search excludes nested files");
    shortcut(false);
    Check(!tab.recursive && app.hEdit, "Ctrl+F preserves local scope");
    shortcut(true);
    app.WaitForSnapshot();
    Check(tab.view.size() == 1 && tab.PathFor(tab.view[0]) == file.wstring(), "scope change reapplies query");
    type(L"  ＊报告？．pdf ", true);
    Check(tab.view.size() == 1 && tab.PathFor(tab.view[0]) == file.wstring(), "full-width wildcard entry");
    click(HitKind::PaneSearchScope);
    app.WaitForSnapshot();
    auto added = f.Add(L"新增.txt");
    std::ofstream(added) << "new";
    type(L"新增", false);
    Check(tab.view.size() == 1 && tab.PathFor(tab.view[0]) == added.wstring(), "external file after navigation");
    SendMessageW(app.hEdit, WM_KEYDOWN, VK_RETURN, 1);
    app.WaitForSnapshot();
    auto extra = f.Add(L"新增2.txt");
    std::ofstream(extra) << "second";
    click(HitKind::PaneFilterBox);
    SendMessageW(app.hEdit, WM_KEYDOWN, VK_RETURN, 1);
    app.WaitForSnapshot();
    Check(tab.view.size() == 2, "resubmit refreshes unchanged query");
    click(HitKind::PaneSearchScope);
    type(L" \u3000 ", true);
    Check(!tab.view.recursive() && tab.query.empty() && tab.view.size() == 3, "whitespace restores directory");
    Check(NameFilter(L"*.*").Matches(L"README") && SearchText(L"\"＊。jpg\"") == L"*.jpg", "pasted wildcard");
    Check(Control(app, HitKind::PaneSearchScope, 1).rect.w > 32, "scope label visible");
    auto dir = f.root;
    // Enumerate beyond MAX_PATH even when Windows' per-machine long-path setting is disabled.
    while (dir.wstring().size() < MAX_PATH + 10) {
        dir /= L"0123456789abcdef0123456789abcdef";
        auto path = f.Add(L"\\\\?\\" + dir.wstring());
        Check(CreateDirectoryW(path.c_str(), nullptr) != FALSE, "deep search fixture");
    }
    auto deep = f.Add(L"\\\\?\\" + (dir / L"深层文件.md").wstring());
    std::ofstream(deep) << "long path";
    click(HitKind::PaneFilterBox);
    type(L"深层*.md", true);
    Check(tab.view.size() == 1 && FindPath(tab.PathFor(tab.view[0])) == deep.wstring(), "search beyond MAX_PATH");
    click(HitKind::PaneFilterClear);
    app.WaitForSnapshot();
    app.SetLayout(1);
}

void TestWorkspace(App& app, const Fixtures& fixtures) {
    auto click = [&](HitKind kind, int index = 0) {
        auto h = Control(app, kind, index);
        Check(!app.Name(h).empty() && app.Enabled(h), "custom control is named and enabled");
        app.HandleClick(h, false, false, false);
        app.Paint();
    };
    app.Paint();
    click(HitKind::PaneFilterClear);
    app.WaitForSnapshot();
    app.Paint();
    auto& pane = app.panes[0];
    Check(pane.tab().view.size() == fixtures.files.size() && pane.tab().query.empty(), "clear filter action");
    const float previousWidth = app.areaRect.w;
    click(HitKind::SidebarToggle);
    Check(app.sideRect.empty() && app.areaRect.w > previousWidth, "sidebar collapses");
    Check(app.Name(Control(app, HitKind::SidebarToggle)) == L"展开侧栏", "collapsed action name");
    click(HitKind::SidebarToggle);
    Check(!app.sideRect.empty() && app.areaRect.w == previousWidth, "sidebar expands");
    for (int i = 0; i < ThemeCount; ++i) {
        click(HitKind::ThemeDot, i);
        Check(app.themeIdx == i && app.Name(Control(app, HitKind::ThemeDot, i)) == Themes[i].name, "theme swatch");
        bool previous = app.dark;
        click(HitKind::DarkToggle);
        Check(app.dark != previous && app.themeIdx == i, "dark mode preserves theme");
        click(HitKind::DarkToggle);
    }
    for (int i = 0; i < 5; ++i) app.NewTab(0, fixtures.root.wstring());
    for (int i = 0; i < 14; ++i) app.pins.push_back(fixtures.root.wstring() + L"\\" + std::to_wstring(i));
    struct Size { int width, height, layout, font; bool preview; std::optional<bool> sidebar; };
    const Size sizes[] = {
        {920, 540, 4, 18, true, {}}, {920, 540, 4, 18, true, true},
        {920, 540, 2, 13, false, {}}, {920, 540, 1, 18, true, {}},
        {1060, 600, 2, 18, true, {}}, {1280, 800, 4, 15, false, {}},
        {1280, 800, 2, 15, false, {}}, {1600, 900, 4, 15, true, false}
    };
    for (const auto& s : sizes) {
        app.widthDip = (float)s.width;
        app.heightDip = (float)s.height;
        app.showPreview = s.preview;
        app.sidebarOverride = s.sidebar;
        app.SetLayout(s.layout);
        app.SetTextSize(s.font);
        for (int i = 0; i < s.layout; ++i) {
            if (i) app.NavigatePane(i, fixtures.root.wstring(), false);
            app.SetTiles(i, i == 2);
        }
        app.WaitForSnapshot();
        app.Paint();
        Check(app.rt != nullptr, "workspace render target");
        auto corner = app.HitTestAt(app.widthDip - 1, 1);
        Check(corner >= 0 && app.hits[corner].kind == HitKind::WinClose, "top-right window close target");
        Check(!app.sideRect.empty() == s.sidebar.value_or(!s.preview || s.width >= 1060 || s.layout == 1),
              "responsive sidebar");
        if (!app.sideRect.empty()) {
            Check(app.sideLimit > 0, "pinned locations are scrollable");
            app.sideOffset = app.sideLimit;
            app.Paint();
            Check(Control(app, HitKind::DarkToggle).rect.y >= app.sideRect.bottom(), "fixed footer");
            app.sideOffset = 0;
            if (s.width == 920 && s.layout == 4) {
                app.FocusControl(Control(app, HitKind::SidebarToggle));
                const size_t links = app.quickLinks.size() + app.pins.size() + app.drives.size();
                for (size_t j = 1; j <= links; ++j) {
                    app.StepFocus(false);
                    app.Paint();
                    auto focused = std::find_if(app.hits.begin(), app.hits.end(),
                        [&](const auto& h) { return app.IsFocused(h); });
                    Check(focused != app.hits.end() && focused->b == (int)j &&
                          focused->rect.h >= 28, "keyboard reveals offscreen sidebar rows");
                }
                app.StepFocus(false);
                Check(app.keyFocus && app.keyFocus->kind == HitKind::FontDec, "keyboard exits sidebar");
                app.StepFocus(true);
                Check(app.keyFocus && app.keyFocus->b == (int)links, "keyboard returns to last link");
                app.keyFocus.reset();
            }
        }
        for (int i = 0; i < s.layout; ++i) {
            const auto& p = app.panes[i];
            Check(p.pathBoxRect.w >= 72 && p.filterBoxRect.w >= 170, "usable edit fields at minimum size");
            Check(p.listRect.h >= app.RowHeight(p), "at least one complete row");
            Check(std::any_of(app.hits.begin(), app.hits.end(), [&](const HitZone& hit) {
                return hit.kind == HitKind::PaneTab && hit.a == i && hit.b == p.currentTab;
            }), "current tab stays visible");
            if (p.tiles && s.height == 800) Check(app.RowHeight(p) * 2 + 10 <= p.listRect.h, "two complete gallery rows");
        }
        for (size_t i = 0; i < app.hits.size(); ++i) {
            const auto& h = app.hits[i];
            const auto& r = h.rect;
            Check(!r.empty() && r.x >= 0 && r.y >= 0 && r.right() <= app.widthDip + 0.01f &&
                  r.bottom() <= app.heightDip + 0.01f, "hit stays on screen");
            if (h.kind == HitKind::PaneCrumbBlank || h.kind == HitKind::SplitterV) continue;
            Check(app.HitTestAt(r.x + r.w / 2, r.y + r.h / 2) == (int)i, "control center is clickable");
        }
    }
}

void TestReflow(App& app) {
    app.SetLayout(1);
    app.SetTheme(false, 0);
    app.SetTiles(0, false);
    app.SetTextSize(15);
    app.showPreview = false;
    app.sidebarOverride = true;
    app.widthDip = 1280;
    app.heightDip = 800;
    DirectoryView view;
    auto entries = std::make_shared<Entries>();
    for (int i = 0; i < 200; ++i) {
        Entry e;
        e.name = L"文件 " + std::to_wstring(i);
        entries->push_back(std::move(e));
    }
    view.source = entries;
    Check(FilterAndSort(view, L"", {}), "reflow fixture");
    auto& pane = app.panes[0];
    pane.tab().ReplaceView(std::move(view));
    app.Paint();
    pane.tab().Select(158);
    app.RevealFocus(0);
    Check(std::fmod(pane.tab().scrollY, pane.renderedRowHeight) < 0.01f, "focus reveal starts at row boundary");
    auto verifyFocus = [&] {
        app.Paint();
        const auto row = std::find_if(app.hits.begin(), app.hits.end(), [](const auto& hit) {
            return hit.kind == HitKind::PaneItem && hit.a == 0 && hit.b == 158;
        });
        Check(row != app.hits.end() && row->rect.h >= pane.renderedRowHeight - (pane.tiles ? 8.f : 2.f),
              "selected file stays visible across reflow");
    };
    verifyFocus();
    app.SetTiles(0, true);
    verifyFocus();
    int previous = pane.renderedColumns;
    app.ToggleSidebar();
    verifyFocus();
    Check(pane.renderedColumns > previous, "more columns with hidden sidebar");
    app.showPreview = true;
    verifyFocus();
    app.SetTextSize(18);
    app.SetTiles(0, false);
    verifyFocus();
    pane.tab().scrollY = 0;
    app.ToggleSidebar();
    // A selection deliberately scrolled out of view must not pull the viewport back.
    app.Paint();
    Check(pane.tab().scrollY == 0, "offscreen selection does not pull the viewport back");
}

void TestEditFrames(App& app) {
    // Test the same Direct2D outlines used by the search and address bars at
    // fractional origins and non-integral display scales.
    auto old = app.brush;
    for (UINT dpi : {96u, 120u, 144u, 192u}) {
        constexpr UINT width = 440, height = 116;
        ComPtr<IWICBitmap> image;
        ComPtr<ID2D1RenderTarget> target;
        auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), (float)dpi, (float)dpi);
        Check(SUCCEEDED(app.wicFactory->CreateBitmap(width, height, GUID_WICPixelFormat32bppPBGRA,
                        WICBitmapCacheOnDemand, &image)) &&
              SUCCEEDED(app.d2dFactory->CreateWicBitmapRenderTarget(image.Get(), props, &target)) &&
              SUCCEEDED(target->CreateSolidColorBrush(app.pal.ink, app.brush.ReleaseAndGetAddressOf())),
              "offscreen edit surface");
        const RectF field{10.25f, 8.25f, 192, 40};
        target->BeginDraw();
        target->Clear(app.pal.card);
        app.EditFrame(target.Get(), field, 12, true);
        Check(SUCCEEDED(target->EndDraw()), "draw focused search field");
        std::vector<uint32_t> pixels(width * height);
        Check(SUCCEEDED(image->CopyPixels(nullptr, width * 4, width * height * 4, (BYTE*)pixels.data())), "read edit field");
        auto px = [dpi](float n) { return int(std::round(n * dpi / 96)); };
        const int x = px(field.x), y = px(field.y);
        const auto bg = pixels[0], line = pixels[y * width + x + 50];
        Check(bg != line && pixels[(y - 1) * width + x + 50] == bg &&
              pixels[(y + px(1.5f)) * width + x + 50] == bg, "pixel aligned focus stroke");
        int blended = 0;
        for (int j = 0; j < px(12); ++j) for (int i = 0; i < px(12); ++i) {
            auto color = pixels[(y + j) * width + x + i];
            if (color != bg && color != line) ++blended;
        }
        Check(blended > 10, "smooth search corners");
    }
    app.brush = old;
}

void TestNamePrompt(App& app) {
    for (bool rename : {false, true}) {
        const int size = rename ? 18 : 13;
        const auto kind = rename ? NamePrompt::Action::Rename : NamePrompt::Action::NewFolder;
        NamePrompt prompt(kind, MakePalette(rename, 0), rename, size);
        HWND window = prompt.Create(app.hwnd, L"示例.txt");
        Check(window && !IsWindowVisible(window), "create native prompt");
        HWND label = GetDlgItem(window, 100);
        HWND edit = GetDlgItem(window, 101);
        HWND cancel = GetDlgItem(window, IDCANCEL);
        HWND submit = GetDlgItem(window, IDOK);
        Check(label && edit && submit && cancel, "name prompt controls");
        // Render the owner-drawn button off screen and inspect its curved edge.
        HDC screen = GetDC(window);
        HDC dc = CreateCompatibleDC(screen);
        HBITMAP bitmap = CreateCompatibleBitmap(screen, 180, 48);
        ReleaseDC(window, screen);
        auto old = SelectObject(dc, bitmap);
        DRAWITEMSTRUCT item{};
        item.hDC = dc;
        item.hwndItem = submit;
        item.CtlID = IDOK;
        item.rcItem = {0, 0, 180, 48};
        SendMessageW(window, WM_DRAWITEM, IDOK, (LPARAM)&item);
        const auto bg = GetPixel(dc, 0, 0), face = GetPixel(dc, 30, 24);
        int blended = 0;
        for (int y = 0; y < 24; ++y) for (int x = 0; x < 24; ++x) {
            auto pixel = GetPixel(dc, x, y);
            if (pixel != bg && pixel != face && pixel != CLR_INVALID) ++blended;
        }
        SelectObject(dc, old);
        DeleteObject(bitmap);
        DeleteDC(dc);
        Check(bg != face && blended > 5, "antialiased prompt corners");
        Check(GetWindowTextLengthW(label) && GetWindowTextLengthW(submit) &&
              GetWindowTextLengthW(cancel), "prompt labels");
        Check(SendMessageW(edit, EM_GETLIMITTEXT, 0, 0) == 255, "name field limit");
        Check(GetNextDlgTabItem(window, edit, FALSE) == cancel &&
              GetNextDlgTabItem(window, cancel, FALSE) == submit, "prompt keyboard order");
        LOGFONTW font{};
        auto handle = (HFONT)SendMessageW(edit, WM_GETFONT, 0, 0);
        Check(GetObjectW(handle, sizeof(font), &font) &&
              -font.lfHeight == MulDiv(size, GetDpiForWindow(window), 96), "prompt font follows zoom");
        RECT rc{};
        GetClientRect(window, &rc);
        for (HWND child : {label, edit, submit, cancel}) {
            RECT bounds{};
            GetWindowRect(child, &bounds);
            MapWindowPoints(nullptr, window, (POINT*)&bounds, 2);
            Check(bounds.left >= 0 && bounds.right <= rc.right && bounds.top >= 0 && bounds.bottom <= rc.bottom,
                  "prompt controls fit");
        }
        // Inspect the actual field rather than inferring its quality from a button.
        for (int dpi : {96, 120, 144, 192}) {
            auto px = [dpi](int v) { return MulDiv(v, dpi, 96); };
            RECT bounds{0, 0, px(440), px(210)};
            SendMessageW(window, WM_DPICHANGED, MAKEWPARAM(dpi, dpi), (LPARAM)&bounds);
            HDC frame = GetDC(window);
            HDC canvas = CreateCompatibleDC(frame);
            auto surface = CreateCompatibleBitmap(frame, bounds.right, bounds.bottom);
            ReleaseDC(window, frame);
            auto prev = SelectObject(canvas, surface);
            SendMessageW(window, WM_PRINTCLIENT, (WPARAM)canvas, PRF_CLIENT);
            const auto background = GetPixel(canvas, 0, 0);
            const auto border = GetPixel(canvas, px(80), px(49));
            int shades = 0;
            bool symmetric = true;
            for (int y = 0; y < px(11); ++y) for (int x = 0; x < px(11); ++x) {
                const auto c = GetPixel(canvas, px(22) + x, px(49) + y);
                symmetric &= c == GetPixel(canvas, px(398) - 1 - x, px(49) + y);
                if (c != border && c != background) ++shades;
            }
            SelectObject(canvas, prev);
            DeleteObject(surface);
            DeleteDC(canvas);
            Check(border != background && symmetric && shades > 10, "smooth symmetric name field");
        }
        SendMessageW(window, WM_COMMAND, rename ? IDOK : IDCANCEL, 0);
        Check(!IsWindow(window), "close native prompt without filesystem changes");
    }
}

// One process per query. Only names and metadata are enumerated. No paths
// or contents are logged, and rendering/thumbnail costs are excluded.
int BenchmarkSearch(const std::wstring& folder, const std::wstring& query) {
    using Clock = std::chrono::steady_clock;
    auto memory = [] {
        PROCESS_MEMORY_COUNTERS_EX m{};
        GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&m, sizeof(m));
        return m;
    };
    const double mib = 1024. * 1024.;
    DirectoryEngine engine;
    HWND sink = CreateWindowW(L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    Check(sink != nullptr, "benchmark message sink");
    engine.Start(sink);
    const auto base = memory().PrivateUsage;
    const auto start = Clock::now();
    auto elapsed = [&] { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); };
    double first = 0;
    size_t peak = base;
    DirectoryView view;
    bool complete = false;
    engine.Request(0, folder, {}, query, {}, true);
    for (;;) {
        peak = std::max(peak, memory().PrivateUsage);
        if (auto reply = engine.Take(0)) {
            if (!reply->error.empty()) break;
            view = std::move(reply->view);
            if (!first && !view.empty()) first = elapsed();
            if (!view.partial) { complete = true; break; }
        }
        if (elapsed() > 180000 || (peak - base) / mib > 320) break;
        Sleep(5);
    }
    const auto duration = elapsed();
    const auto last = memory();
    printf("search complete=%d matches=%zu first=%.1f ms total=%.1f ms private delta peak=%.2f MiB final=%.2f MiB process peak WS=%.2f MiB skipped=%d\n",
           complete, view.size(), first, duration, (std::max(peak, last.PrivateUsage) - base) / mib,
           (double(last.PrivateUsage) - base) / mib, last.PeakWorkingSetSize / mib, view.skipped);
    engine.Stop();
    DestroyWindow(sink);
    return complete ? 0 : 1;
}

// Optional read-only benchmark for an image/video folder. Use a separate
// process per folder so the working set and peak measure a single workload.
void BenchmarkGallery(App& app, const fs::path& dir) {
    using Clock = std::chrono::steady_clock;
    auto ms = [](Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); };
    Check(fs::is_directory(dir), "benchmark folder");
    app.SetLayout(1);
    app.SetTiles(0, true);
    auto start = Clock::now();
    app.NavigatePane(0, fs::absolute(dir).wstring(), false);
    app.WaitForSnapshot();
    const auto loaded = Clock::now();
    auto& pane = app.panes[0];
    Check(!pane.tab().loading && !pane.tab().view.empty(), "load gallery");
    app.Paint();
    const auto firstPaint = Clock::now();
    const size_t initial = app.missing.size();
    const auto tiles = [&] {
        return (size_t)std::count_if(app.hits.begin(), app.hits.end(),
                                     [](const auto& h) { return h.kind == HitKind::PaneItem; });
    };
    Check(initial > 0 && initial <= tiles(), "only visible tiles requested");
    const auto firstKey = app.missing.front().key;
    auto settle = [&] {
        for (int i = 0; i < 5 && !app.missing.empty(); ++i) {
            app.WaitForSnapshot();
            app.Paint();
        }
        Check(app.missing.empty(), "all visible thumbnails decoded");
        Check(app.thumbBitmaps.Bytes() <= ThumbEngine::BitmapBudget, "bitmap cache budget");
    };
    settle();
    const auto ready = Clock::now();
    const auto firstBytes = app.thumbBitmaps.Bytes();
    const float limit = std::max(0.f, pane.contentHeight - pane.listRect.h);
    size_t most = initial;
    if (limit > pane.renderedRowHeight && firstKey.path == pane.tab().PathFor(pane.tab().view[0])) {
        // Leave just the filename of the first row above the fold. No new
        // decode should occur even when that tile has left the bitmap cache.
        app.thumbBitmaps.Erase(firstKey);
        pane.tab().scrollY = pane.renderedRowHeight - 18;
        app.Paint();
        Check(std::none_of(app.missing.begin(), app.missing.end(),
                           [&](const auto& job) { return job.key == firstKey; }),
              "partially visible label does not request an invisible image");
    }
    if (limit > 0) {
        // Alternate between rapid jumps and settled pages. A jump should not
        // queue the images of intermediate rows or evict the current screen.
        for (int page = 1; page <= 36; ++page) {
            pane.tab().scrollY = limit * page / 36;
            app.thumbs.DeferScroll();
            app.Paint();
            Check(app.missing.size() <= tiles(), "scroll requests stay in viewport");
            most = std::max(most, app.missing.size());
            if (page % 6 == 0) settle();
        }
    }
    auto repeated = Clock::now();
    for (int i = 0; i < 30; ++i) {
        app.Paint();
        Check(app.missing.empty(), "no cached image decoded again on repaint");
    }
    const double cached = ms(Clock::now() - repeated) / 30;
    PROCESS_MEMORY_COUNTERS memory{};
    Check(GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)), "process memory counters");
    constexpr double mib = 1024. * 1024;
    printf("Gallery %.0fx%.0f: %zu entries, %zu initial requests, %zu max visible requests\n"
           "scan %.1f ms, first paint %.1f ms, visible ready %.1f ms, cached paint mean %.2f ms\n"
           "bitmap cache first %.2f MiB, final %.2f MiB, working set peak %.2f MiB\n",
           app.widthDip, app.heightDip, pane.tab().view.size(), initial, most, ms(loaded - start),
           ms(firstPaint - loaded), ms(ready - start), cached, firstBytes / mib,
           app.thumbBitmaps.Bytes() / mib, memory.PeakWorkingSetSize / mib);
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    App app;
    try {
        if (argc == 4 && wcscmp(argv[1], L"--search-bench") == 0)
            return BenchmarkSearch(argv[2], SearchText(argv[3]));
        if (argc == 3 && wcscmp(argv[1], L"--gallery-bench") == 0) {
            SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            Check(app.Init(GetModuleHandleW(nullptr), L"", false), "benchmark window");
            BenchmarkGallery(app, argv[2]);
            app.Shutdown();
            return 0;
        }
        TestView();
        TestSearchPages();
        TestCache();
        Fixtures fixture;
        std::ofstream(fixture.Add(L"A.txt")) << "first";
        std::ofstream(fixture.Add(L"B.txt")) << "second";
        auto image = fixture.Bitmap(L"Image.bmp");
        TestQueue(image.wstring());
        Check(app.Init(GetModuleHandleW(nullptr), L"", false), "window creation");
        TestOrientation(app.wicFactory.Get());
        TestIconFrames(app.wicFactory.Get());
        TestZip(app);
        TestSearchInput(app);
        TestSearchAndGif(app);
        TestApp(app, fixture);
        TestAccessibleControls(app);
        TestWorkspace(app, fixture);
        TestReflow(app);
        TestEditFrames(app);
        TestNamePrompt(app);
        app.Shutdown();
        puts("PASS: view, selection, queue, caches, EXIF, preview, navigation, minimize/restore, keyboard, UI Automation, themes, responsive layouts, reflow, prompts, recursive search, packed results, ZIP extraction, GIF playback");
        return 0;
    } catch (const std::exception& e) {
        fprintf(stderr, "FAIL: %s\n", e.what());
        app.Shutdown();
        return 1;
    }
}
