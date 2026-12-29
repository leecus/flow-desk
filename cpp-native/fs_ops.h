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
#include <string_view>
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
#include <stop_token>
#include <memory>
#include <cwctype>
#include <cmath>

namespace fd {

using Microsoft::WRL::ComPtr;

constexpr UINT WM_APP_THUMB_READY = WM_APP + 101;
constexpr UINT WM_APP_PREVIEW_READY = WM_APP + 102;

inline std::wstring ToLower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

inline bool ContainsICase(std::wstring_view hay, std::wstring_view needle) {
    if (needle.empty()) return true;
    if (needle.size() > hay.size()) return false;
    return FindStringOrdinal(FIND_FROMSTART, hay.data(), (int)hay.size(),
                             needle.data(), (int)needle.size(), TRUE) >= 0;
}

// Normalise the query, never the file name or the native EDIT's in-progress IME text.
inline std::wstring SearchText(std::wstring_view text) {
    constexpr wchar_t spaces[] = L" \t\r\n\u3000";
    auto first = text.find_first_not_of(spaces);
    if (first == text.npos) return {};
    text = text.substr(first, text.find_last_not_of(spaces) - first + 1);
    if (text.size() >= 2 && text.front() == L'"' && text.back() == L'"')
        text = text.substr(1, text.size() - 2);
    std::wstring result(text);
    const bool glob = text.find_first_of(L"*?＊？") != text.npos;
    for (auto& c : result) {
        if (c == L'＊') c = L'*';
        else if (c == L'？') c = L'?';
        else if (glob && (c == L'．' || c == L'。')) c = L'.';
    }
    return result;
}

// Plain text is a substring. Wildcards match the whole leaf name.
// Only the last star needs a retry position. No recursion or per-name allocation.
class NameFilter {
    std::wstring pattern;
    bool wildcard, suffix;
    static size_t Next(std::wstring_view s, size_t i) {
        return i + (IS_HIGH_SURROGATE(s[i]) && i + 1 < s.size() && IS_LOW_SURROGATE(s[i+1]) ? 2 : 1);
    }
public:
    explicit NameFilter(const std::wstring& query)
        : pattern(query == L"*.*" ? L"*" : query),
          wildcard(pattern.find_first_of(L"*?") != std::wstring::npos),
          suffix(pattern.starts_with(L'*') && pattern.find_first_of(L"*?", 1) == std::wstring::npos) {}

    bool Matches(std::wstring_view name) const {
        if (!wildcard) return ContainsICase(name, pattern);
        if (suffix) {
            const size_t length = pattern.size() - 1;
            return !length || (name.size() >= length &&
                CompareStringOrdinal(name.data() + name.size() - length, (int)length,
                                     pattern.data() + 1, (int)length, TRUE) == CSTR_EQUAL);
        }
        size_t i = 0, j = 0, resume = std::wstring::npos, retry = 0;
        while (i < name.size()) {
            if (j < pattern.size()) {
                if (pattern[j] == L'*') {
                    resume = ++j;
                    retry = i;
                    if (j == pattern.size()) return true;
                    continue;
                }
                const size_t ni = Next(name, i), nj = Next(pattern, j);
                if (pattern[j] == L'?' || CompareStringOrdinal(name.data() + i, int(ni - i),
                        pattern.data() + j, int(nj - j), TRUE) == CSTR_EQUAL) {
                    i = ni;
                    j = nj;
                    continue;
                }
            }
            if (resume == std::wstring::npos) return false;
            i = retry = Next(name, retry);
            j = resume;
        }
        return pattern.find_first_not_of(L'*', j) == std::wstring::npos;
    }
};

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
    std::wstring result;
    result.reserve(a.size() + b.size() + 1);
    result += a;
    if (a.back() != L'\\' && a.back() != L'/') result += L'\\';
    result += b;
    return result;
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

enum class FileKind : uint8_t {
    Generic, Folder, Document, Image, Video, Music, Archive, Application, Sheet, Presentation, Code
};

inline FileKind KindFor(bool folder, const std::wstring& ext) {
    if (folder) return FileKind::Folder;
    if (IsImageExt(ext)) return FileKind::Image;
    if (IsVideoExt(ext)) return FileKind::Video;
    if (ext == L".mp3" || ext == L".wav" || ext == L".flac" || ext == L".aac" || ext == L".m4a") return FileKind::Music;
    if (ext == L".zip" || ext == L".7z" || ext == L".rar" || ext == L".tar" || ext == L".gz") return FileKind::Archive;
    if (ext == L".exe" || ext == L".msi") return FileKind::Application;
    if (ext == L".xlsx" || ext == L".xls" || ext == L".csv") return FileKind::Sheet;
    if (ext == L".pptx" || ext == L".ppt") return FileKind::Presentation;
    if (ext == L".cs" || ext == L".cpp" || ext == L".c" || ext == L".h" || ext == L".hpp" ||
        ext == L".js" || ext == L".ts" || ext == L".py" || ext == L".html" || ext == L".json" ||
        ext == L".ps1" || ext == L".css" || ext == L".xml") return FileKind::Code;
    if (ext == L".doc" || ext == L".docx" || ext == L".md" || ext == L".txt" ||
        ext == L".pdf" || ext == L".rtf") return FileKind::Document;
    return FileKind::Generic;
}

struct Entry {
    // A directory can have hundreds of thousands of children. Keep only
    // the leaf names and materialize full paths for visible files or actions.
    std::wstring name;
    std::wstring ext;
    bool folder = false;
    FileKind kind = FileKind::Generic;
    uint32_t parentIndex = 0; // Zero denotes the pane's own directory.
    uint64_t bytes = 0;
    uint64_t modKey = 0;
    std::wstring SizeText() const { return folder ? L"—" : FormatSize(bytes); }
    std::wstring ModifiedText() const {
        return FormatFileTime(FILETIME{ (DWORD)modKey, (DWORD)(modKey >> 32) });
    }
};

inline std::wstring FindPath(std::wstring path) {
    if (path.size() >= MAX_PATH && !path.starts_with(L"\\\\?\\") && !path.starts_with(L"\\\\.\\")) {
        if (path.starts_with(L"\\\\")) return L"\\\\?\\UNC\\" + path.substr(2);
        if (path[1] == L':' && path[2] == L'\\') return L"\\\\?\\" + path;
    }
    return path;
}

inline bool ReadDirectory(const std::wstring& dir, std::vector<Entry>& out, std::wstring& err, std::stop_token cancel = {},
                          const NameFilter* query = nullptr, std::deque<std::wstring>* pending = nullptr) {
    out.clear();
    err.clear();
    std::wstring pattern = FindPath(JoinPath(dir, L"*"));
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND) return true;
        err = (e == ERROR_ACCESS_DENIED) ? L"没有权限访问此目录" : L"无法读取目录";
        return false;
    }
    struct CloseFind {
        HANDLE handle;
        ~CloseFind() { FindClose(handle); }
    } closer{ h };
    do {
        if (cancel.stop_requested()) return false;
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
        const bool folder = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        // Cloud placeholders can be directories too. Never descend through a junction or symlink.
        const bool link = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(fd.dwReserved0);
        if (pending && folder && !link) pending->push_back(JoinPath(dir, fd.cFileName));
        if (query && !query->Matches(fd.cFileName)) continue;
        Entry e;
        e.name = fd.cFileName;
        e.folder = folder;
        e.ext = e.folder ? L"" : GetExtLower(e.name);
        e.bytes = e.folder ? 0 : (((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow);
        e.modKey = (((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime);
        e.kind = KindFor(e.folder, e.ext);
        out.push_back(std::move(e));
    } while (FindNextFileW(h, &fd));
    if (GetLastError() != ERROR_NO_MORE_FILES) {
        err = L"目录读取中断，请刷新";
        out.clear();
        return false;
    }
    return true;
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
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &p)) && p) {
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
    if (!df) { GlobalFree(hDrop); return; }
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    wchar_t* dst = (wchar_t*)((uint8_t*)df + sizeof(DROPFILES));
    for (const auto& p : paths) {
        memcpy(dst, p.c_str(), (p.size() + 1) * sizeof(wchar_t));
        dst += p.size() + 1;
    }
    *dst = L'\0';
    GlobalUnlock(hDrop);

    HGLOBAL hEffect = GlobalAlloc(GHND, sizeof(DWORD));
    if (hEffect) {
        if (auto* effect = (DWORD*)GlobalLock(hEffect)) {
            *effect = cut ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
            GlobalUnlock(hEffect);
        } else {
            GlobalFree(hEffect);
            hEffect = nullptr;
        }
    }
    // Clipboard ownership transfers only if SetClipboardData succeeds.
    if (OpenClipboard(hwnd)) {
        if (EmptyClipboard() && SetClipboardData(CF_HDROP, hDrop)) {
            hDrop = nullptr;
            UINT format = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
            if (format && hEffect && SetClipboardData(format, hEffect)) hEffect = nullptr;
        }
        CloseClipboard();
    }
    if (hDrop) GlobalFree(hDrop);
    if (hEffect) GlobalFree(hEffect);
}

inline void ClipboardSetText(HWND hwnd, const std::wstring& text) {
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL h = GlobalAlloc(GHND, bytes);
    if (!h) return;
    void* data = GlobalLock(h);
    if (!data) { GlobalFree(h); return; }
    memcpy(data, text.c_str(), bytes);
    GlobalUnlock(h);
    if (OpenClipboard(hwnd)) {
        if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, h)) h = nullptr;
        CloseClipboard();
    }
    if (h) GlobalFree(h);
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
            cut = GlobalSize(hEff) >= sizeof(DWORD) && (*p & DROPEFFECT_MOVE) != 0;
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
    BOOL ok = ReadFile(h, buf.data(), (DWORD)buf.size(), &read, nullptr);
    LARGE_INTEGER total{};
    GetFileSizeEx(h, &total);
    CloseHandle(h);
    if (!ok) return L"无法读取文件内容";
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

inline unsigned ImageOrientation(IWICBitmapFrameDecode* frame, bool jpeg) {
    ComPtr<IWICMetadataQueryReader> metadata;
    if (FAILED(frame->GetMetadataQueryReader(&metadata))) return 1;
    PROPVARIANT tag{};
    unsigned orientation = 1;
    if (SUCCEEDED(metadata->GetMetadataByName(jpeg ? L"/app1/ifd/{ushort=274}" : L"/ifd/{ushort=274}", &tag))
        && tag.vt == VT_UI2 && tag.uiVal >= 1 && tag.uiVal <= 8) orientation = tag.uiVal;
    PropVariantClear(&tag);
    return orientation;
}

inline bool CopyScaledPixels(IWICImagingFactory* wic, IWICBitmapSource* source, UINT w, UINT h,
                             UINT maxEdge, unsigned orientation, DecodedImage& out) {
    if (!wic || !source || !w || !h || !maxEdge || orientation < 1 || orientation > 8) return false;
    ComPtr<IWICBitmapSource> src = source;
    UINT dw = w, dh = h;
    const auto longest = std::max(w, h);
    if (longest > maxEdge) {
        dw = std::max(1u, (UINT)((uint64_t)w * maxEdge / longest));
        dh = std::max(1u, (UINT)((uint64_t)h * maxEdge / longest));
        ComPtr<IWICBitmapScaler> scaler;
        if (FAILED(wic->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(src.Get(), dw, dh, WICBitmapInterpolationModeFant))) return false;
        src = scaler;
    }
    // Apply camera orientation after scaling so a sideways photo never needs
    // a second full-resolution pixel buffer.
    if (orientation != 1) {
        constexpr int transforms[] = {
            0, 0, WICBitmapTransformFlipHorizontal, WICBitmapTransformRotate180,
            WICBitmapTransformFlipVertical, WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal,
            WICBitmapTransformRotate90, WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal,
            WICBitmapTransformRotate270
        };
        // A flip rotator can pull scan lines in reverse order. Materialize the
        // scaled image once to avoid repeatedly restarting a streaming decoder.
        ComPtr<IWICBitmap> scaled;
        ComPtr<IWICBitmapFlipRotator> rotated;
        if (FAILED(wic->CreateBitmapFromSource(src.Get(), WICBitmapCacheOnLoad, &scaled)) ||
            FAILED(wic->CreateBitmapFlipRotator(&rotated)) ||
            FAILED(rotated->Initialize(scaled.Get(), (WICBitmapTransformOptions)transforms[orientation]))) return false;
        src = rotated;
        if (orientation >= 5) std::swap(dw, dh);
    }
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(src.Get(), GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) return false;
    out.bgra.resize((size_t)dw * dh * 4);
    if (FAILED(conv->CopyPixels(nullptr, dw * 4, (UINT)out.bgra.size(), out.bgra.data()))) return false;
    out.width = (int)dw;
    out.height = (int)dh;
    return true;
}

inline bool DecodeWithWIC(IWICImagingFactory* wic, const std::wstring& path, int maxEdge, DecodedImage& out) {
    if (!wic || maxEdge <= 0) return false;
    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)))
        return false;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame))) return false;
    UINT ow = 0, oh = 0;
    if (FAILED(frame->GetSize(&ow, &oh)) || !ow || !oh) return false;
    GUID format{};
    dec->GetContainerFormat(&format);
    if (format == GUID_ContainerFormatIco) {
        // The first ICO frame is often a 16px taskbar icon. Inspect only sizes
        // and decode the smallest frame that meets the requested resolution.
        UINT count = 0;
        dec->GetFrameCount(&count);
        const UINT target = std::min(256u, (UINT)maxEdge);
        for (UINT i = 1; i < std::min(count, 32u); ++i) {
            const UINT current = std::max(ow, oh);
            if (current == target) break;
            ComPtr<IWICBitmapFrameDecode> next;
            UINT w = 0, h = 0;
            if (FAILED(dec->GetFrame(i, &next)) || FAILED(next->GetSize(&w, &h)) ||
                !w || !h || w > 256 || h > 256) continue;
            const UINT edge = std::max(w, h);
            if (current < target ? edge > current : (edge >= target && edge < current)) {
                frame = std::move(next);
                ow = w;
                oh = h;
            }
        }
    }
    const bool jpeg = format == GUID_ContainerFormatJpeg;
    const bool camera = jpeg || format == GUID_ContainerFormatTiff;
    const unsigned orientation = camera ? ImageOrientation(frame.Get(), jpeg) : 1;
    out.origW = (int)(orientation >= 5 ? oh : ow);
    out.origH = (int)(orientation >= 5 ? ow : oh);

    // Camera JPEGs often contain a ready-made thumbnail. Skip tiny, cropped
    // or damaged thumbnails and always use the real image for the inspector.
    if (camera && maxEdge <= 256 && std::max(ow, oh) > (UINT)maxEdge) {
        ComPtr<IWICBitmapSource> embedded;
        UINT w = 0, h = 0;
        if (SUCCEEDED(frame->GetThumbnail(&embedded)) && embedded && SUCCEEDED(embedded->GetSize(&w, &h)) &&
            w && h && std::max(w, h) >= (UINT)std::min(160, maxEdge) && std::max(w, h) <= 1024 &&
            std::abs((double)w * oh / ((double)h * ow) - 1.) < .035 &&
            CopyScaledPixels(wic, embedded.Get(), w, h, maxEdge, orientation, out)) return true;
    }
    if ((uint64_t)ow * oh > 80000000ULL) return false;
    return CopyScaledPixels(wic, frame.Get(), ow, oh, maxEdge, orientation, out);
}

inline bool DecodeWithShellThumb(const std::wstring& path, int size, DecodedImage& out) {
    ComPtr<IShellItemImageFactory> factory;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&factory)))) return false;
    HBITMAP hbmp = nullptr;
    SIZE sz{ size, size };
    if (FAILED(factory->GetImage(sz, SIIGBF_THUMBNAILONLY, &hbmp)) || !hbmp) return false;
    struct ScopedBitmap {
        HBITMAP handle;
        ~ScopedBitmap() { DeleteObject(handle); }
    } release{ hbmp };
    BITMAP bm{};
    if (!GetObjectW(hbmp, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0 ||
        bm.bmWidth > size || bm.bmHeight > size) return false;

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
    if (ok != bm.bmHeight) return false;
    // Ensure opaque alpha if shell returned 0-alpha BGR
    bool hasAlpha = false;
    for (size_t i = 3; i < out.bgra.size(); i += 4) if (out.bgra[i] != 0) { hasAlpha = true; break; }
    if (!hasAlpha) for (size_t i = 3; i < out.bgra.size(); i += 4) out.bgra[i] = 255;
    return true;
}

} // namespace fd
