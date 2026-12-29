#pragma once
#include "fs_ops.h"
#include <limits>
#include <stdexcept>

namespace fd {

// Copying a search snapshot copies only page pointers and its end offsets.
// A single writer appends to previously unused cells. Published rows, path
// prefixes and NUL-terminated names never move and are never modified.
class SearchResults {
    template<class T, size_t PageSize>
    struct Pages {
        std::vector<std::shared_ptr<T[]>> pages;
        size_t used = 0;

        uint32_t Allocate(size_t count) {
            if (count > PageSize) throw std::length_error("oversized search record");
            size_t remaining = PageSize - used % PageSize;
            if (count > remaining) used += remaining;
            if (used + count > UINT32_MAX) throw std::length_error("search index overflow");
            if (used % PageSize == 0) pages.push_back(std::make_shared_for_overwrite<T[]>(PageSize));
            used += count;
            return static_cast<uint32_t>(used - count);
        }
        const T& operator[](size_t id) const { return pages[id / PageSize][id % PageSize]; }
        T& operator[](size_t id) { return pages[id / PageSize][id % PageSize]; }
        uint32_t Push(T value) {
            auto id = Allocate(1);
            (*this)[id] = value;
            return id;
        }
    };

    static constexpr uint32_t FolderBit = 1u << 31;
    struct Row {
        uint64_t bytes, modified;
        uint32_t name, parent;
    };
    struct Directory {
        uint32_t suffix, prefixLength;
    };
    static constexpr size_t Group = 16;
    Pages<Row, 2048> rows;
    Pages<Directory, 1024> directories;
    Pages<wchar_t, 32768> strings;

    uint32_t Store(std::wstring_view s) {
        auto start = strings.Allocate(s.size() + 1);
        std::copy_n(s.data(), s.size(), &strings[start]);
        strings[start + s.size()] = 0;
        return start;
    }

public:
    size_t size() const { return rows.used; }

    // Neighbouring hits typically share long path prefixes. Every 16th
    // directory is an anchor, so reconstructing a path takes one lookup.
    uint32_t AddParent(std::wstring_view path) {
        const auto index = directories.used;
        if (index >= FolderBit - 1) throw std::length_error("search parent overflow");
        uint32_t keep = 0;
        if (index % Group) {
            auto base = &strings[directories[index - index % Group].suffix];
            while (keep < path.size() && path[keep] == base[keep]) ++keep;
        }
        return directories.Push({Store(path.substr(keep)), keep}) + 1;
    }

    std::wstring Parent(uint32_t parent) const {
        const auto index = parent - 1;
        const auto& dir = directories[index];
        std::wstring value(&strings[directories[index - index % Group].suffix], dir.prefixLength);
        value += &strings[dir.suffix];
        return value;
    }

    void Append(const WIN32_FIND_DATAW& file, uint32_t parent) {
        const bool folder = (file.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        uint64_t bytes = folder ? 0 : (uint64_t(file.nFileSizeHigh) << 32) | file.nFileSizeLow;
        uint64_t time = (uint64_t(file.ftLastWriteTime.dwHighDateTime) << 32) | file.ftLastWriteTime.dwLowDateTime;
        rows.Push({bytes, time, Store(file.cFileName), parent | (folder ? FolderBit : 0)});
    }

    Entry Get(uint32_t id) const {
        const auto& row = rows[id];
        Entry file;
        file.name = &strings[row.name];
        file.folder = (row.parent & FolderBit) != 0;
        file.parentIndex = row.parent & ~FolderBit;
        file.bytes = row.bytes;
        file.modKey = row.modified;
        if (!file.folder) file.ext = GetExtLower(file.name);
        file.kind = KindFor(file.folder, file.ext);
        return file;
    }

    bool Less(uint32_t a, uint32_t b, int column, bool descending) const {
        const auto& x = rows[a];
        const auto& y = rows[b];
        if ((x.parent ^ y.parent) & FolderBit) return (x.parent & FolderBit) != 0;
        if (column == 1 && x.modified != y.modified)
            return descending ? x.modified > y.modified : x.modified < y.modified;
        if (column == 2 && x.bytes != y.bytes)
            return descending ? x.bytes > y.bytes : x.bytes < y.bytes;
        int cmp = StrCmpLogicalW(&strings[x.name], &strings[y.name]);
        if (!cmp) return a < b;
        return descending ? cmp > 0 : cmp < 0;
    }
};

} // namespace fd
