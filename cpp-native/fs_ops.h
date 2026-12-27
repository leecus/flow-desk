#pragma once
#define NOMINMAX
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <string>
#include <vector>
#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <list>
#include <deque>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <atomic>
#include <fstream>
#include <cwctype>

namespace fd {

using Microsoft::WRL::ComPtr;

constexpr UINT WM_APP_THUMB_READY = WM_APP + 101;
constexpr UINT WM_APP_PREVIEW_READY = WM_APP + 102;

inline std::wstring ToLower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

inline bool ContainsICase(const std::wstring& hay, const std::wstring& needle) {
    if (needle.empty()) return true;
    auto h = ToLower(hay);
    auto n = ToLower(needle);
    return h.find(n) != std::wstring::npos;
}

inline bool EqualsICase(const std::wstring& a, const std::wstring& b) {
    return _wcsicmp(a.c_str(), b.c_str()) == 0;
}

inline std::wstring TrimTrailingSlash(std::wstring p) {
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    if (p.size() == 2 && p[1] == L':') p.push_back(L'\\');
    return p;
}

inline std::wstring ShortName(const std::wstring& path) {
    auto p = path;
    while (p.size() > 1 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    auto pos = p.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return path;
    auto tail = p.substr(pos + 1);
    return tail.empty() ? path : tail;
}

inline std::wstring ParentPath(const std::wstring& path) {
    auto p = TrimTrailingSlash(path);
    if (p.size() <= 3 && p.size() >= 2 && p[1] == L':') return L"";
    auto pos = p.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return L"";
    if (pos <= 2 && p[1] == L':') return p.substr(0, 3);
    if (pos == 1 && p[0] == L'\\' && p[1] == L'\\') return L"";
    return p.substr(0, pos);
}

inline std::wstring JoinPath(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    if (a.back() == L'\\' || a.back() == L'/') return a + b;
    return a + L"\\" + b;
}

inline std::wstring GetExtLower(const std::wstring& name) {
    auto dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos || dot == 0) return L"";
    return ToLower(name.substr(dot));
}

inline std::wstring FormatSize(uint64_t bytes) {
    static const wchar_t* units[] = { L"B", L"KB", L"MB", L"GB", L"TB" };
    double v = (double)bytes;
    int u = 0;
    while (v >= 1024.0 && u < 4) { v /= 1024.0; ++u; }
    wchar_t buf[64];
    if (u == 0 || v >= 100.0) swprintf_s(buf, L"%.0f %s", v, units[u]);
    else swprintf_s(buf, L"%.1f %s", v, units[u]);
    return buf;
}

inline std::wstring FormatFileTime(const FILETIME& ft) {
    FILETIME local{};
    SYSTEMTIME st{};
    if (!FileTimeToLocalFileTime(&ft, &local) || !FileTimeToSystemTime(&local, &st)) return L"";
    wchar_t buf[32];
    swprintf_s(buf, L"%04d-%02d-%02d %02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    return buf;
}

inline bool IsImageExt(const std::wstring& ext) {
    return ext == L".jpg" || ext == L".jpeg" || ext == L".png" || ext == L".gif" ||
           ext == L".bmp" || ext == L".tif" || ext == L".tiff" || ext == L".webp" ||
           ext == L".ico" || ext == L".heic";
}

inline bool IsVideoExt(const std::wstring& ext) {
    return ext == L".mp4" || ext == L".m4v" || ext == L".avi" || ext == L".mov" ||
           ext == L".wmv" || ext == L".mkv" || ext == L".webm" || ext == L".mpg" ||
           ext == L".mpeg" || ext == L".3gp" || ext == L".m2ts";
}

inline bool IsTextExt(const std::wstring& ext) {
    return ext == L".txt" || ext == L".md" || ext == L".json" || ext == L".csv" ||
           ext == L".xml" || ext == L".yaml" || ext == L".yml" || ext == L".log" ||
           ext == L".ini" || ext == L".cs" || ext == L".cpp" || ext == L".c" ||
           ext == L".h" || ext == L".hpp" || ext == L".py" || ext == L".js" ||
           ext == L".ts" || ext == L".html" || ext == L".css" || ext == L".ps1" ||
           ext == L".xaml" || ext == L".sql" || ext == L".toml" || ext == L".nsi" ||
           ext == L".csproj" || ext == L".gitignore" || ext == L".bat";
}

inline const wchar_t* GlyphFor(bool folder, const std::wstring& ext) {
    if (folder) return L"\uE8B7";
    if (IsImageExt(ext)) return L"\uEB9F";
    if (IsVideoExt(ext)) return L"\uE714";
    if (ext == L".mp3" || ext == L".wav" || ext == L".flac" || ext == L".aac" || ext == L".m4a") return L"\uE8D6";
    if (ext == L".zip" || ext == L".7z" || ext == L".rar" || ext == L".tar" || ext == L".gz") return L"\uF012";
    if (ext == L".exe" || ext == L".msi") return L"\uECAA";
    if (ext == L".xlsx" || ext == L".xls" || ext == L".csv") return L"\uE80A";
    if (ext == L".pptx" || ext == L".ppt") return L"\uE7F4";
    if (ext == L".cs" || ext == L".cpp" || ext == L".c" || ext == L".h" || ext == L".hpp" ||
        ext == L".js" || ext == L".ts" || ext == L".py" || ext == L".html" || ext == L".json") return L"\uE943";
    return L"\uE8A5";
}

struct Entry {
    std::wstring name;
    std::wstring path;
    std::wstring ext;
    bool folder = false;
    uint64_t bytes = 0;
    uint64_t modKey = 0;
    std::wstring sizeStr;
    std::wstring modStr;
    const wchar_t* glyph = L"\uE8A5";
};

inline bool ReadDirectory(const std::wstring& dir, std::vector<Entry>& out, std::wstring& err) {
    out.clear();
    err.clear();
    std::wstring pattern = JoinPath(dir, L"*");
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND) return true;
        err = (e == ERROR_ACCESS_DENIED) ? L"没有权限访问此目录" : L"无法读取目录";
        return false;
    }
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
        Entry e;
        e.name = fd.cFileName;
        e.path = JoinPath(dir, e.name);
        e.folder = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        e.ext = e.folder ? L"" : GetExtLower(e.name);
        e.bytes = e.folder ? 0 : (((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow);
        e.modKey = (((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime);
        e.sizeStr = e.folder ? L"—" : FormatSize(e.bytes);
        e.modStr = FormatFileTime(fd.ftLastWriteTime);
        e.glyph = GlyphFor(e.folder, e.ext);
        out.push_back(std::move(e));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return true;
}

inline void FilterAndSort(const std::vector<Entry>& src, const std::wstring& query, int sortCol, bool desc, std::vector<Entry>& dst) {
    dst.clear();
    dst.reserve(src.size());
    for (const auto& e : src) {
        if (ContainsICase(e.name, query)) dst.push_back(e);
    }
    std::sort(dst.begin(), dst.end(), [&](const Entry& a, const Entry& b) {
        if (a.folder != b.folder) return a.folder;
        int cmp = 0;
        if (sortCol == 1) cmp = (a.modKey < b.modKey) ? -1 : (a.modKey > b.modKey ? 1 : 0);
        else if (sortCol == 2) cmp = (a.bytes < b.bytes) ? -1 : (a.bytes > b.bytes ? 1 : 0);
        if (cmp == 0) cmp = StrCmpLogicalW(a.name.c_str(), b.name.c_str());
        return desc ? (cmp > 0) : (cmp < 0);
    });
}

struct DriveItem {
    std::wstring root;
    std::wstring label;
    std::wstring freeStr;
    float usedRatio = 0.0f;
};

inline std::vector<DriveItem> GetDrives() {
    std::vector<DriveItem> list;
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(mask & (1u << i))) continue;
        wchar_t root[4] = { (wchar_t)(L'A' + i), L':', L'\\', 0 };
        UINT type = GetDriveTypeW(root);
        if (type == DRIVE_UNKNOWN || type == DRIVE_NO_ROOT_DIR) continue;
        DriveItem d;
        d.root = root;
        d.label = std::wstring(L"磁盘 ") + (wchar_t)(L'A' + i) + L":";
        ULARGE_INTEGER avail{}, total{}, freeB{};
        if (GetDiskFreeSpaceExW(root, &avail, &total, &freeB) && total.QuadPart > 0) {
            d.freeStr = FormatSize(avail.QuadPart);
            d.usedRatio = std::clamp(1.0f - (float)((double)avail.QuadPart / (double)total.QuadPart), 0.02f, 1.0f);
        }
        list.push_back(std::move(d));
    }
    return list;
}

inline std::wstring GetKnownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) {
        std::wstring s(p);
        CoTaskMemFree(p);
        return TrimTrailingSlash(s);
    }
    return L"";
}

inline void OpenWithShell(HWND hwnd, const std::wstring& path) {
    ShellExecuteW(hwnd, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

inline bool RunShellOp(HWND hwnd, UINT func, const std::vector<std::wstring>& paths, const std::wstring& dest) {
    if (paths.empty()) return false;
    std::wstring from;
    for (const auto& p : paths) { from += p; from.push_back(L'\0'); }
    from.push_back(L'\0');
    std::wstring to = dest;
    if (!to.empty()) { to.push_back(L'\0'); to.push_back(L'\0'); }
    SHFILEOPSTRUCTW op{};
    op.hwnd = hwnd;
    op.wFunc = func;
    op.pFrom = from.c_str();
    op.pTo = to.empty() ? nullptr : to.c_str();
    op.fFlags = FOF_ALLOWUNDO;
    return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
}

inline void ClipboardSetFiles(HWND hwnd, const std::vector<std::wstring>& paths, bool cut) {
    if (paths.empty()) return;
    size_t chars = 1;
    for (const auto& p : paths) chars += p.size() + 1;
    size_t bytes = sizeof(DROPFILES) + chars * sizeof(wchar_t);
    HGLOBAL hDrop = GlobalAlloc(GHND | GMEM_SHARE, bytes);
    if (!hDrop) return;
    auto* df = (DROPFILES*)GlobalLock(hDrop);
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    wchar_t* dst = (wchar_t*)((uint8_t*)df + sizeof(DROPFILES));
    for (const auto& p : paths) {
        memcpy(dst, p.c_str(), (p.size() + 1) * sizeof(wchar_t));
        dst += p.size() + 1;
    }
    *dst = L'\0';
    GlobalUnlock(hDrop);

    HGLOBAL hEffect = GlobalAlloc(GHND | GMEM_SHARE, sizeof(DWORD));
    if (hEffect) {
        *(DWORD*)GlobalLock(hEffect) = cut ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
        GlobalUnlock(hEffect);
    }

    if (OpenClipboard(hwnd)) {
        EmptyClipboard();
        SetClipboardData(CF_HDROP, hDrop);
        UINT cfEffect = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
        if (hEffect) SetClipboardData(cfEffect, hEffect);
        CloseClipboard();
    } else {
        GlobalFree(hDrop);
        if (hEffect) GlobalFree(hEffect);
    }
}

inline void ClipboardSetText(HWND hwnd, const std::wstring& text) {
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL h = GlobalAlloc(GHND | GMEM_SHARE, bytes);
    if (!h) return;
    memcpy(GlobalLock(h), text.c_str(), bytes);
    GlobalUnlock(h);
    if (OpenClipboard(hwnd)) {
        EmptyClipboard();
        SetClipboardData(CF_UNICODETEXT, h);
        CloseClipboard();
    } else GlobalFree(h);
}

inline bool ClipboardPasteFiles(HWND hwnd, const std::wstring& destDir) {
    if (!OpenClipboard(hwnd)) return false;
    std::vector<std::wstring> paths;
    bool cut = false;
    if (HANDLE hDrop = GetClipboardData(CF_HDROP)) {
        HDROP drop = (HDROP)hDrop;
        UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < n; ++i) {
            UINT len = DragQueryFileW(drop, i, nullptr, 0);
            std::wstring s(len, L'\0');
            DragQueryFileW(drop, i, s.data(), len + 1);
            paths.push_back(std::move(s));
        }
    }
    UINT cfEffect = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    if (HANDLE hEff = GetClipboardData(cfEffect)) {
        if (auto* p = (DWORD*)GlobalLock(hEff)) {
            cut = (*p & DROPEFFECT_MOVE) != 0;
            GlobalUnlock(hEff);
        }
    }
    CloseClipboard();
    if (paths.empty()) return false;
    return RunShellOp(hwnd, cut ? FO_MOVE : FO_COPY, paths, destDir);
}

inline std::wstring ReadTextPreview(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return L"无法读取文件内容";
    std::vector<uint8_t> buf(16384);
    DWORD read = 0;
    ReadFile(h, buf.data(), (DWORD)buf.size(), &read, nullptr);
    LARGE_INTEGER total{};
    GetFileSizeEx(h, &total);
    CloseHandle(h);
    if (read == 0) return L"（空文件）";

    std::wstring out;
    if (read >= 2 && buf[0] == 0xFF && buf[1] == 0xFE) {
        out.assign((const wchar_t*)(buf.data() + 2), (read - 2) / 2);
    } else {
        size_t off = (read >= 3 && buf[0] == 0xEF && buf[1] == 0xBB && buf[2] == 0xBF) ? 3 : 0;
        int n = MultiByteToWideChar(CP_UTF8, 0, (const char*)buf.data() + off, (int)(read - off), nullptr, 0);
        if (n > 0) {
            out.resize(n);
            MultiByteToWideChar(CP_UTF8, 0, (const char*)buf.data() + off, (int)(read - off), out.data(), n);
        }
    }
    if (total.QuadPart > (LONGLONG)read) out += L"\n… 仅显示前 16 KB";
    return out;
}

struct DecodedImage {
    int width = 0, height = 0;
    int origW = 0, origH = 0;
    std::vector<uint8_t> bgra;
};

inline bool DecodeWithWIC(IWICImagingFactory* wic, const std::wstring& path, int maxEdge, DecodedImage& out) {
    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)))
        return false;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame))) return false;
    UINT ow = 0, oh = 0;
    if (FAILED(frame->GetSize(&ow, &oh)) || ow == 0 || oh == 0 || (uint64_t)ow * oh > 80000000ULL) return false;
    out.origW = (int)ow;
    out.origH = (int)oh;
    double scale = (maxEdge > 0 && (int)std::max(ow, oh) > maxEdge) ? ((double)maxEdge / std::max(ow, oh)) : 1.0;
    UINT dw = std::max(1u, (UINT)(ow * scale));
    UINT dh = std::max(1u, (UINT)(oh * scale));

    ComPtr<IWICBitmapSource> src = frame;
    if (dw != ow || dh != oh) {
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) &&
            SUCCEEDED(scaler->Initialize(frame.Get(), dw, dh, WICBitmapInterpolationModeFant))) {
            src = scaler;
        }
    }
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv))) return false;
    if (FAILED(conv->Initialize(src.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        return false;

    out.width = (int)dw;
    out.height = (int)dh;
    out.bgra.resize((size_t)dw * dh * 4);
    if (FAILED(conv->CopyPixels(nullptr, dw * 4, (UINT)out.bgra.size(), out.bgra.data()))) return false;
    return true;
}

inline bool DecodeWithShellThumb(const std::wstring& path, int size, DecodedImage& out) {
    ComPtr<IShellItemImageFactory> factory;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&factory)))) return false;
    HBITMAP hbmp = nullptr;
    SIZE sz{ size, size };
    if (FAILED(factory->GetImage(sz, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK, &hbmp)) || !hbmp) return false;
    BITMAP bm{};
    GetObjectW(hbmp, sizeof(bm), &bm);
    if (bm.bmWidth <= 0 || bm.bmHeight <= 0) { DeleteObject(hbmp); return false; }

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = bm.bmWidth;
    bi.bmiHeader.biHeight = -bm.bmHeight;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    out.width = out.origW = bm.bmWidth;
    out.height = out.origH = bm.bmHeight;
    out.bgra.resize((size_t)bm.bmWidth * bm.bmHeight * 4);
    HDC hdc = GetDC(nullptr);
    int ok = GetDIBits(hdc, hbmp, 0, bm.bmHeight, out.bgra.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);
    DeleteObject(hbmp);
    if (!ok) return false;
    // Ensure opaque alpha if shell returned 0-alpha BGR
    bool hasAlpha = false;
    for (size_t i = 3; i < out.bgra.size(); i += 4) if (out.bgra[i] != 0) { hasAlpha = true; break; }
    if (!hasAlpha) for (size_t i = 3; i < out.bgra.size(); i += 4) out.bgra[i] = 255;
    return true;
}

class ThumbEngine {
public:
    void Start(HWND notifyWnd) {
        hwnd_ = notifyWnd;
        stop_ = false;
        worker_ = std::thread([this] { Loop(); });
    }
    void Stop() {
        { std::lock_guard lk(mtx_); stop_ = true; queue_.clear(); }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
    }
    void ClearPending() {
        std::lock_guard lk(mtx_);
        queue_.clear();
    }
    void ClearAll() {
        std::lock_guard lk(mtx_);
        queue_.clear();
        cache_.clear();
        lru_.clear();
        failed_.clear();
    }
    bool TryGetThumb(const std::wstring& path, DecodedImage& out) {
        std::lock_guard lk(mtx_);
        auto it = cache_.find(path);
        if (it == cache_.end()) return false;
        lru_.splice(lru_.begin(), lru_, it->second.lruIt);
        out = it->second.img;
        return true;
    }
    bool IsFailed(const std::wstring& path) {
        std::lock_guard lk(mtx_);
        return failed_.find(path) != failed_.end();
    }
    void RequestThumb(const std::wstring& path, bool isVideo) {
        std::lock_guard lk(mtx_);
        if (cache_.count(path) || failed_.count(path) || pending_.count(path)) return;
        if (queue_.size() > 80) {
            pending_.erase(queue_.front().path);
            queue_.pop_front();
        }
        pending_.insert(path);
        queue_.push_back({ path, false, isVideo, 0 });
        cv_.notify_one();
    }
    void RequestPreview(const std::wstring& path, bool isVideo, uint64_t seq) {
        std::lock_guard lk(mtx_);
        previewSeq_ = seq;
        queue_.push_front({ path, true, isVideo, seq });
        cv_.notify_one();
    }
    bool TakePreview(uint64_t expectedSeq, DecodedImage& out, bool& ok) {
        std::lock_guard lk(mtx_);
        if (readyPreviewSeq_ != expectedSeq) return false;
        out = readyPreview_;
        ok = readyPreviewOk_;
        return true;
    }

private:
    struct Req { std::wstring path; bool isPreview; bool isVideo; uint64_t seq; };
    struct CacheNode { DecodedImage img; std::list<std::wstring>::iterator lruIt; };

    void Loop() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ComPtr<IWICImagingFactory> wic;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
        for (;;) {
            Req req;
            {
                std::unique_lock lk(mtx_);
                cv_.wait(lk, [&] { return stop_ || !queue_.empty(); });
                if (stop_) break;
                req = std::move(queue_.front());
                queue_.pop_front();
                if (!req.isPreview) pending_.erase(req.path);
            }
            if (req.isPreview) {
                if (req.seq != previewSeq_.load()) continue;
                DecodedImage img;
                bool ok = req.isVideo ? DecodeWithShellThumb(req.path, 512, img)
                                      : (wic && DecodeWithWIC(wic.Get(), req.path, 1280, img));
                {
                    std::lock_guard lk(mtx_);
                    if (req.seq == previewSeq_.load()) {
                        readyPreview_ = std::move(img);
                        readyPreviewOk_ = ok;
                        readyPreviewSeq_ = req.seq;
                    }
                }
                if (hwnd_) PostMessageW(hwnd_, WM_APP_PREVIEW_READY, (WPARAM)req.seq, 0);
            } else {
                DecodedImage img;
                bool ok = req.isVideo ? DecodeWithShellThumb(req.path, 224, img)
                                      : (wic && DecodeWithWIC(wic.Get(), req.path, 224, img));
                {
                    std::lock_guard lk(mtx_);
                    if (ok) {
                        lru_.push_front(req.path);
                        cache_[req.path] = { std::move(img), lru_.begin() };
                        while (cache_.size() > 160) {
                            cache_.erase(lru_.back());
                            lru_.pop_back();
                        }
                    } else {
                        failed_.insert(req.path);
                    }
                }
                if (hwnd_) PostMessageW(hwnd_, WM_APP_THUMB_READY, 0, 0);
            }
        }
        wic.Reset();
        CoUninitialize();
    }

    HWND hwnd_ = nullptr;
    std::thread worker_;
    std::mutex mtx_;
    std::condition_variable cv_;
    bool stop_ = false;
    std::deque<Req> queue_;
    std::unordered_map<std::wstring, CacheNode> cache_;
    std::list<std::wstring> lru_;
    std::unordered_set<std::wstring> pending_, failed_;
    std::atomic<uint64_t> previewSeq_{ 0 };
    uint64_t readyPreviewSeq_ = 0;
    DecodedImage readyPreview_;
    bool readyPreviewOk_ = false;
};

} // namespace fd
