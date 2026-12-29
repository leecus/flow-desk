#pragma once
#include "fs_ops.h"
#include "third_party/miniz/miniz.h"
#include <filesystem>
#include <malloc.h>

namespace fd {

struct ZipProgress {
    std::atomic<uint64_t> written{0}, total{0};
};

struct ZipResult {
    std::wstring folder, error;
    bool cancelled = false;
};

namespace unzip {

struct File {
    HANDLE handle = INVALID_HANDLE_VALUE;
    File() = default;
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    ~File() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
    explicit operator bool() const { return handle != INVALID_HANDLE_VALUE; }
};

inline std::wstring NativePath(const std::wstring& path) {
    if (path.starts_with(L"\\\\?\\")) return path;
    if (path.starts_with(L"\\\\")) return L"\\\\?\\UNC\\" + path.substr(2);
    return L"\\\\?\\" + path;
}

inline bool ValidPart(std::wstring_view part) {
    if (part.empty() || part.size() > 255 || part.back() == L'.' || part.back() == L' ' ||
        part.find_first_of(L"\\/:*?\"<>|") != part.npos ||
        std::any_of(part.begin(), part.end(), [](wchar_t c) { return c < 32; })) return false;
    auto stem = part.substr(0, part.find(L'.'));
    while (!stem.empty() && stem.back() == L' ') stem.remove_suffix(1);
    if (stem.size() > 7) return true;
    const auto dev = ToLower(std::wstring(stem));
    if (dev == L"con" || dev == L"prn" || dev == L"aux" || dev == L"nul" ||
        dev == L"conin$" || dev == L"conout$") return false;
    return !(dev.size() == 4 && (dev.starts_with(L"com") || dev.starts_with(L"lpt")) &&
             std::wstring_view(L"0123456789¹²³").find(dev.back()) != std::wstring_view::npos);
}

inline std::wstring FolderName(const std::wstring& zipName) {
    auto stem = zipName.substr(0, zipName.find_last_of(L'.'));
    while (!stem.empty() && (stem.back() == L' ' || stem.back() == L'.')) stem.pop_back();
    return ValidPart(stem) ? stem : L"解压文件";
}

inline std::wstring DecodeName(std::string_view raw, bool utf8) {
    if (raw.empty() || raw.find('\0') != raw.npos) return {};
    auto decode = [&](UINT page) -> std::wstring {
        int len = MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, raw.data(), (int)raw.size(), nullptr, 0);
        if (len <= 0) return {};
        std::wstring value(len, L'\0');
        MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, raw.data(), (int)raw.size(), value.data(), len);
        return value;
    };
    auto name = decode(CP_UTF8);
    if (!utf8 && name.empty()) name = decode(CP_ACP);
    if (!utf8 && name.empty()) name = decode(437);
    std::replace(name.begin(), name.end(), L'/', L'\\');
    return name;
}

class Reader {
    File source;
    size_t allocated = 0;
    std::stop_token stop;
    // Cap the entire index + inflater, including size requests from untrusted headers.
    static constexpr size_t Budget = 32ull << 20;
    static void* Resize(void* opaque, void* block, size_t count, size_t width) {
        auto& used = static_cast<Reader*>(opaque)->allocated;
        size_t previous = block ? _msize(block) : 0;
        if (!width || !count || used - previous >= Budget || count > (Budget - (used - previous)) / width)
            return nullptr;
        auto ptr = realloc(block, count * width);
        if (ptr) used = used - previous + _msize(ptr);
        return ptr;
    }
    static void* Allocate(void* opaque, size_t n, size_t size) { return Resize(opaque, nullptr, n, size); }
    static void Free(void* opaque, void* block) {
        if (!block) return;
        static_cast<Reader*>(opaque)->allocated -= _msize(block);
        free(block);
    }
    static size_t Read(void* opaque, mz_uint64 offset, void* buffer, size_t n) {
        auto& self = *static_cast<Reader*>(opaque);
        auto h = self.source.handle;
        LARGE_INTEGER position{};
        position.QuadPart = (LONGLONG)offset;
        DWORD got = 0;
        if (self.stop.stop_requested() || n > MAXDWORD ||
            !SetFilePointerEx(h, position, nullptr, FILE_BEGIN) ||
            !ReadFile(h, buffer, (DWORD)n, &got, nullptr)) return 0;
        return got;
    }
public:
    mz_zip_archive zip{};
    explicit Reader(std::stop_token token) : stop(token) {}
    ~Reader() { if (zip.m_pState) mz_zip_reader_end(&zip); }

    bool Open(const std::wstring& path) {
        source.handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        LARGE_INTEGER length{};
        if (!source || !GetFileSizeEx(source.handle, &length) || length.QuadPart < 22) return false;
        zip.m_pIO_opaque = zip.m_pAlloc_opaque = this;
        zip.m_pRead = Read;
        zip.m_pAlloc = Allocate;
        zip.m_pFree = Free;
        zip.m_pRealloc = Resize;
        return mz_zip_reader_init(&zip, length.QuadPart, MZ_ZIP_FLAG_DO_NOT_SORT_CENTRAL_DIRECTORY) != 0;
    }

    std::wstring Name(const mz_zip_archive_file_stat& stat) {
        const auto len = mz_zip_reader_get_filename(&zip, stat.m_file_index, nullptr, 0);
        if (len <= 1) return {};
        if (len <= sizeof(stat.m_filename))
            return DecodeName({stat.m_filename, len - 1}, (stat.m_bit_flag & 0x800) != 0);
        std::string raw(len, 0);
        if (mz_zip_reader_get_filename(&zip, stat.m_file_index, raw.data(), len) != len) return {};
        raw.pop_back();
        return DecodeName(raw, (stat.m_bit_flag & 0x800) != 0);
    }
};

// Only a freshly created staging directory can be removed on failure. The
// final move never replaces an existing file or merges into another folder.
struct Staging {
    std::wstring root;
    ~Staging() {
        if (!root.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(root, ec);
        }
    }
    bool Create(const std::wstring& parent) {
        GUID id{};
        wchar_t buf[48]{};
        if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, buf, 48)) return false;
        auto path = JoinPath(NativePath(parent), std::wstring(L".FlowDesk-") + buf + L".tmp");
        if (!CreateDirectoryW(path.c_str(), nullptr)) return false;
        root = std::move(path);
        return true;
    }
    std::wstring Commit(const std::wstring& parent, const std::wstring& stem) {
        for (unsigned i = 1; i <= 10000; ++i) {
            auto suffix = i == 1 ? std::wstring() : L" (" + std::to_wstring(i) + L")";
            auto leaf = stem.substr(0, 255 - suffix.size()) + suffix;
            auto folder = JoinPath(parent, leaf);
            const auto target = NativePath(folder);
            if (MoveFileExW(root.c_str(), target.c_str(), 0)) {
                root.clear();
                return folder;
            }
            if (GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES) break;
        }
        return {};
    }
};

inline bool IsSafeDirectory(const std::wstring& path) {
    if (CreateDirectoryW(path.c_str(), nullptr)) return true;
    if (GetLastError() != ERROR_ALREADY_EXISTS) return false;
    auto flags = GetFileAttributesW(path.c_str());
    return (flags & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_DIRECTORY;
}

// Accept ordinary "./file" members, but reject traversal, device names, ADS,
// absolute paths and symbolic links. Never follow a reparse point in the tree.
inline bool MemberPath(const std::wstring& root, std::wstring_view name, bool directory, std::wstring& dest) {
    if (name.empty() || name.front() == L'\\' || name.size() + root.size() + 2 >= 32767) return false;
    dest = root;
    while (!name.empty()) {
        size_t next = name.find(L'\\');
        auto part = name.substr(0, next);
        bool last = next == name.npos;
        if (last) name = {};
        else name.remove_prefix(next + 1);
        if ((part.empty() || part == L".") && (!last || directory)) continue;
        if (!ValidPart(part)) return false;
        dest += L'\\';
        dest += part;
        if ((directory || !last) && !IsSafeDirectory(dest)) return false;
    }
    return directory || dest.size() > root.size();
}

struct Output {
    File file;
    ZipProgress& progress;
    std::stop_token stop;
    uint64_t size, written = 0;
    bool failed = false;

    static size_t Write(void* opaque, mz_uint64 offset, const void* data, size_t n) {
        auto& dest = *static_cast<Output*>(opaque);
        if (dest.stop.stop_requested() || offset != dest.written || n > dest.size - dest.written || n > MAXDWORD)
            return 0;
        DWORD done = 0;
        if (!WriteFile(dest.file.handle, data, (DWORD)n, &done, nullptr) || done != n) {
            dest.failed = true;
            return 0;
        }
        dest.written += done;
        dest.progress.written.fetch_add(done, std::memory_order_relaxed);
        return done;
    }
};

inline std::vector<char> ReadZone(const std::wstring& path) {
    File stream;
    stream.handle = CreateFileW((path + L":Zone.Identifier").c_str(), GENERIC_READ, FILE_SHARE_READ,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (!stream) return {};
    std::vector<char> buf(65536);
    DWORD count = 0;
    if (!ReadFile(stream.handle, buf.data(), (DWORD)buf.size(), &count, nullptr)) return {};
    buf.resize(count);
    return buf;
}

inline bool CopyZone(const std::wstring& path, const std::vector<char>& zone) {
    if (zone.empty()) return true;
    File stream;
    stream.handle = CreateFileW((path + L":Zone.Identifier").c_str(), GENERIC_WRITE, 0, nullptr,
                                CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD written = 0;
    return stream && WriteFile(stream.handle, zone.data(), (DWORD)zone.size(), &written, nullptr) &&
           written == zone.size();
}

inline ZipResult Extract(const std::wstring& path, const std::wstring& parent,
                         ZipProgress& progress, std::stop_token stop = {}) {
    auto fail = [&](const wchar_t* reason) -> ZipResult {
        if (stop.stop_requested()) return {{}, {}, true};
        return {{}, reason};
    };
    if (stop.stop_requested()) return fail(L"");
    const auto source = NativePath(path);
    Reader reader(stop);
    auto& zip = reader.zip;
    if (!reader.Open(source))
        return fail(zip.m_last_error == MZ_ZIP_ALLOC_FAILED ? L"ZIP 文件目录过大。" : L"无法读取 ZIP，请检查文件是否完整。");
    uint64_t total = 0, available = zip.m_archive_size;
    mz_zip_archive_file_stat stat{};
    for (mz_uint i = 0; i < zip.m_total_files; ++i) {
        if (stop.stop_requested() || !mz_zip_reader_file_stat(&zip, i, &stat)) return fail(L"ZIP 文件目录损坏。");
        if (stat.m_is_encrypted) return fail(L"暂不支持加密 ZIP。");
        if (!stat.m_is_supported) return fail(L"暂不支持此 ZIP 的压缩方式。");
        const auto type = (stat.m_external_attr >> 16) & 0170000;
        if ((type && type != 0100000 && type != 0040000) || (stat.m_external_attr & FILE_ATTRIBUTE_REPARSE_POINT))
            return fail(L"ZIP 中包含链接或特殊文件，已停止解压。");
        if (stat.m_comp_size > available || stat.m_uncomp_size > UINT64_MAX - total ||
            (stat.m_is_directory && stat.m_uncomp_size))
            return fail(L"ZIP 文件大小异常。");
        available -= stat.m_comp_size;
        total += stat.m_uncomp_size;
    }
    ULARGE_INTEGER freeSpace{};
    if (GetDiskFreeSpaceExW(NativePath(parent).c_str(), &freeSpace, nullptr, nullptr) && total > freeSpace.QuadPart)
        return fail(L"磁盘空间不足。");
    progress.total = total;
    const auto zone = ReadZone(source);
    Staging stage;
    if (!stage.Create(parent)) return fail(L"无法创建解压目录，请检查写入权限。");
    for (mz_uint i = 0; i < zip.m_total_files; ++i) {
        if (stop.stop_requested() || !mz_zip_reader_file_stat(&zip, i, &stat)) return fail(L"ZIP 文件目录损坏。");
        std::wstring output;
        auto name = reader.Name(stat);
        bool directory = stat.m_is_directory || name.ends_with(L'\\');
        if (!MemberPath(stage.root, name, directory, output) || (directory && stat.m_uncomp_size))
            return fail(L"ZIP 中的路径无效或无法创建子目录。");
        if (directory) continue;
        {
            Output dest{{}, progress, stop, stat.m_uncomp_size};
            dest.file.handle = CreateFileW(output.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (!dest.file) return fail(L"文件名重复或无法写入解压目录。");
            if (!mz_zip_reader_extract_to_callback(&zip, i, Output::Write, &dest, 0) ||
                dest.written != stat.m_uncomp_size || (!stat.m_uncomp_size && stat.m_crc32))
                return fail(dest.failed ? L"写入失败，请检查磁盘空间。" : L"ZIP 文件损坏，解压校验失败。");
            if (stat.m_time > 0) {
                ULARGE_INTEGER ticks{};
                ticks.QuadPart = (uint64_t(stat.m_time) + 11644473600ULL) * 10000000ULL;
                FILETIME timestamp{ticks.LowPart, ticks.HighPart};
                SetFileTime(dest.file.handle, nullptr, nullptr, &timestamp);
            }
        }
        if (!CopyZone(output, zone)) return fail(L"无法保留下载文件的安全标记。");
    }
    if (stop.stop_requested()) return fail(L"");
    auto folder = stage.Commit(parent, FolderName(ShortName(path)));
    if (folder.empty()) return fail(L"无法保存解压文件夹。");
    return {std::move(folder), {}};
}

} // namespace unzip
} // namespace fd
