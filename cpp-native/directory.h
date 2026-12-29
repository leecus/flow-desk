#pragma once
#include "fs_ops.h"
#include "search_results.h"
#include <array>
#include <chrono>
#include <future>
#include <numeric>
#include <optional>
#include <utility>

namespace fd {

constexpr UINT WM_APP_DIRECTORY_READY = WM_APP + 103;
using EntryId = uint32_t;
using Entries = std::vector<Entry>;
using Order = std::vector<EntryId>;

struct SortSpec {
    int column = 0;
    bool descending = false;
    bool operator==(const SortSpec&) const = default;
};

// A file's ID is its position in one immutable directory snapshot, never a screen row.
// A filter shares the sorted index. Clearing it just restores the original index.
struct DirectoryView {
    std::shared_ptr<const Entries> source;
    std::shared_ptr<const Order> order;
    std::shared_ptr<const Order> visible;
    uint64_t directoryStamp = 0;
    SortSpec sort;
    std::wstring query;
    std::shared_ptr<const SearchResults> results;
    bool recursive() const { return results != nullptr; }
    bool loaded() const { return source || results; }
    size_t total() const { return results ? results->size() : source ? source->size() : 0; }
    bool partial = false;
    bool skipped = false;

    size_t size() const { return visible ? visible->size() : partial ? total() : 0; }
    bool empty() const { return size() == 0; }
    EntryId Id(size_t row) const { return visible ? (*visible)[row] : (EntryId)row; }
    Entry ById(EntryId id) const { return results ? results->Get(id) : (*source)[id]; }
    Entry operator[](size_t row) const { return ById(Id(row)); }
    const Entry& RenderEntry(size_t row, Entry& scratch) const {
        if (!results) return (*source)[Id(row)];
        scratch = results->Get(Id(row));
        return scratch;
    }
    int FindRow(EntryId id) const {
        if (!visible) return partial && id < total() ? (int)id : -1;
        auto it = std::find(visible->begin(), visible->end(), id);
        return it == visible->end() ? -1 : (int)(it - visible->begin());
    }
};

inline bool FilterAndSort(DirectoryView& view, const std::wstring& query, SortSpec sort,
                          std::stop_token cancel = {}) {
    if (!view.loaded() || cancel.stop_requested()) return false;
    if (!view.order || view.sort != sort) {
        auto order = std::make_shared<Order>(view.total());
        std::iota(order->begin(), order->end(), EntryId{0});
        // A cancelled sort can discard its private index without disturbing the displayed one.
        struct Cancelled {};
        auto less = [&](EntryId a, EntryId b) {
            static thread_local unsigned comparisons = 0;
            if ((++comparisons & 1023) == 0 && cancel.stop_requested()) throw Cancelled{};
            if (view.results) return view.results->Less(a, b, sort.column, sort.descending);
            const auto& x = (*view.source)[a];
            const auto& y = (*view.source)[b];
            if (x.folder != y.folder) return x.folder;
            if (sort.column == 1 && x.modKey != y.modKey)
                return sort.descending ? x.modKey > y.modKey : x.modKey < y.modKey;
            if (sort.column == 2 && x.bytes != y.bytes)
                return sort.descending ? x.bytes > y.bytes : x.bytes < y.bytes;
            int cmp = StrCmpLogicalW(x.name.c_str(), y.name.c_str());
            if (!cmp) return a < b;
            return sort.descending ? cmp > 0 : cmp < 0;
        };
        try {
            if (view.recursive() && order->size() >= 65536) {
                // The drive readers have finished. Sort two disjoint ID ranges
                // in parallel without copying names or the result pages.
                auto middle = order->begin() + order->size() / 2;
                auto first = std::async(std::launch::async, [&] { std::sort(order->begin(), middle, less); });
                std::sort(middle, order->end(), less);
                first.get();
                std::inplace_merge(order->begin(), middle, order->end(), less);
            } else if (!std::is_sorted(order->begin(), order->end(), less))
                std::sort(order->begin(), order->end(), less);
        } catch (Cancelled&) { return false; }
        view.order = std::move(order);
        view.sort = sort;
    }
    view.visible = view.order;
    if (!query.empty() && !view.recursive()) {
        auto matches = std::make_shared<Order>();
        const NameFilter filter(query);
        matches->reserve(view.order->size());
        for (EntryId i : *view.order) {
            if (cancel.stop_requested()) return false;
            if (filter.Matches((*view.source)[i].name)) matches->push_back(i);
        }
        view.visible = std::move(matches);
    }
    view.query = query;
    return !cancel.stop_requested();
}

struct DirectoryResult {
    DirectoryView view;
    std::wstring error;
    std::vector<DriveItem> drives;
};

// Each pane has at most one pending job and one completed result. Messages carry only
// a slot number, so a destroyed window or a replaced tab cannot leak a posted pointer.
class DirectoryEngine {
public:
    static constexpr int Drives = 4;
    void Start(HWND hwnd) {
        window_ = hwnd;
        for (auto& worker : workers_) worker = std::thread([this] { Loop(); });
    }
    ~DirectoryEngine() { Stop(); }
    void Stop() {
        {
            std::lock_guard lock(mutex_);
            if (stopping_) return;
            stopping_ = true;
            for (auto& slot : slots_) slot.stop.request_stop();
            pending_.clear();
        }
        cv_.notify_all();
        for (auto& worker : workers_) if (worker.joinable()) {
            CancelSynchronousIo(worker.native_handle());
            worker.join();
        }
    }
    void Cancel(int pane) {
        std::lock_guard lock(mutex_);
        Reset(pane);
    }
    void UpdateSearchSort(int pane, SortSpec sort) {
        std::lock_guard lock(mutex_);
        slots_[pane].sort = sort;
    }
    void Request(int pane, const std::wstring& path, const DirectoryView& view,
                 const std::wstring& query, SortSpec sort, bool descend = false) {
        std::lock_guard lock(mutex_);
        if (stopping_) return;
        Reset(pane);
        auto& slot = slots_[pane];
        slot.stop = std::stop_source{};
        slot.sort = sort;
        bool deep = descend && !query.empty();
        bool reuse = view.recursive() == deep && (!deep || (view.query == query && !view.partial));
        pending_.push_back({pane, path, query, sort, reuse ? view : DirectoryView{}, slot.stop.get_token(), deep});
        cv_.notify_one();
    }
    void RefreshDrives() { Request(Drives, {}, {}, {}, {}); }
    std::optional<DirectoryResult> Take(int pane) {
        std::lock_guard lock(mutex_);
        return std::exchange(slots_[pane].ready, std::nullopt);
    }

private:
    struct Job {
        int pane;
        std::wstring path, query;
        SortSpec sort;
        DirectoryView view;
        std::stop_token cancel;
        bool deep;
    };
    struct Slot {
        std::stop_source stop;
        SortSpec sort;
        std::optional<DirectoryResult> ready;
    };
    void Reset(int pane) {
        auto& slot = slots_[pane];
        slot.stop.request_stop();
        slot.ready.reset();
        std::erase_if(pending_, [pane](const Job& j) { return j.pane == pane; });
    }
    void SearchTree(Job& job, DirectoryResult& result) {
        using Clock = std::chrono::steady_clock;
        std::deque<std::wstring> pending{job.path};
        auto matches = std::make_shared<SearchResults>();
        const NameFilter filter(job.query);
        std::mutex guard;
        std::condition_variable work;
        size_t busy = 0;
        bool failed = false;
        auto next = Clock::now();
        size_t reported = 0;

        // Call under guard. The UI gets append-only snapshots during the scan
        // and one sorted order at the end, even for very broad queries.
        auto publish = [&](bool last) {
            if (matches->size() == reported || (!last && Clock::now() < next)) return;
            DirectoryResult interim;
            interim.view.results = std::make_shared<SearchResults>(*matches);
            interim.view.query = job.query;
            interim.view.partial = true;
            std::lock_guard lock(mutex_);
            if (job.cancel.stop_requested()) return;
            slots_[job.pane].ready = std::move(interim);
            PostMessageW(window_, WM_APP_DIRECTORY_READY, job.pane, 0);
            reported = matches->size();
            next = Clock::now() + std::chrono::milliseconds(600);
        };

        auto scan = [&] {
            SetThreadErrorMode(SEM_FAILCRITICALERRORS, nullptr);
            try {
                std::array<WIN32_FIND_DATAW, 32> batch;
                std::vector<std::wstring> children;
                for (;;) {
                    std::wstring path;
                    {
                        std::unique_lock lock(guard);
                        work.wait(lock, [&] { return failed || !pending.empty() || !busy || job.cancel.stop_requested(); });
                        if (failed || pending.empty() || job.cancel.stop_requested()) return;
                        // Prefer shallow directories. Switch to stack order on a wide tree.
                        const bool wide = pending.size() > 4096;
                        path = std::move(wide ? pending.back() : pending.front());
                        if (wide) pending.pop_back(); else pending.pop_front();
                        ++busy;
                    }
                    const bool root = path == job.path;
                    uint32_t parent = 0;
                    size_t count = 0;
                    auto append = [&] {
                        if (count && !root && !parent) parent = matches->AddParent(path);
                        for (size_t i = 0; i < count; ++i) matches->Append(batch[i], parent);
                        count = 0;
                    };
                    // Never hold the queue or UI mutex while waiting for disk.
                    std::wstring error;
                    bool ok = EnumerateDirectory(path, error, job.cancel, [&](const WIN32_FIND_DATAW& file) {
                        const bool link = (file.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                                          IsReparseTagNameSurrogate(file.dwReserved0);
                        if ((file.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !link)
                            children.push_back(JoinPath(path, file.cFileName));
                        if (!filter.Matches(file.cFileName)) return;
                        batch[count++] = file;
                        if (count == batch.size()) {
                            std::lock_guard lock(guard);
                            append();
                            publish(false);
                        }
                    });
                    {
                        std::lock_guard lock(guard);
                        --busy;
                        if (!ok && root) result.error = std::move(error);
                        else if (!ok) job.view.skipped = true;
                        if (!job.cancel.stop_requested()) {
                            append();
                            for (auto& child : children) pending.push_back(std::move(child));
                            publish(!busy && pending.empty());
                        }
                    }
                    children.clear();
                    work.notify_all();
                }
            } catch (...) {
                std::lock_guard lock(guard);
                failed = true;
                work.notify_all();
            }
        };
        // Only a local fixed drive root borrows extra readers. Ordinary folders,
        // removable media and network shares keep a single sequential reader.
        {
            std::jthread helper1, helper2;
            if (PathIsRootW(job.path.c_str()) && GetDriveTypeW(job.path.c_str()) == DRIVE_FIXED) {
                helper1 = std::jthread(scan);
                helper2 = std::jthread(scan);
            }
            scan();
        }
        if (failed) { result.error = L"无法加载目录"; return; }
        if (result.error.empty()) job.view.results = std::move(matches);
    }
    // A plain filter can share the current list, unless an external operation
    // added, removed or renamed files since the snapshot was taken.
    static uint64_t DirectoryStamp(const std::wstring& path) {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (!GetFileAttributesExW(FindPath(path).c_str(), GetFileExInfoStandard, &data)) return 0;
        return (uint64_t(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
    }
    void Loop() {
        SetThreadErrorMode(SEM_FAILCRITICALERRORS, nullptr);
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex_);
                cv_.wait(lock, [&] { return stopping_ || !pending_.empty(); });
                if (stopping_) return;
                job = std::move(pending_.front());
                pending_.pop_front();
            }
            DirectoryResult result;
            try {
                if (job.pane == Drives) {
                    result.drives = GetDrives();
                } else {
                    if (job.deep) {
                        if (!job.view.loaded()) SearchTree(job, result);
                        std::lock_guard lock(mutex_);
                        if (job.cancel.stop_requested()) continue;
                        job.sort = slots_[job.pane].sort;
                    } else if (!job.view.source || job.view.query != job.query) {
                        const auto stamp = DirectoryStamp(job.path);
                        if (!job.view.source || !stamp || job.view.directoryStamp != stamp) {
                            job.view = {};
                            job.view.directoryStamp = stamp;
                            auto entries = std::make_shared<Entries>();
                            if (ReadDirectory(job.path, *entries, result.error, job.cancel))
                                job.view.source = std::move(entries);
                        }
                    }
                    if (job.view.loaded() && FilterAndSort(job.view, job.query, job.sort, job.cancel))
                        result.view = std::move(job.view);
                }
            } catch (const std::exception&) {
                result.error = L"无法加载目录";
            }
            std::lock_guard lock(mutex_);
            if (stopping_ || job.cancel.stop_requested()) continue;
            slots_[job.pane].ready = std::move(result);
            PostMessageW(window_, WM_APP_DIRECTORY_READY, job.pane, 0);
        }
    }
    HWND window_ = nullptr;
    bool stopping_ = false;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::array<Slot, Drives + 1> slots_;
    std::deque<Job> pending_;
    std::array<std::thread, 2> workers_;
};

} // namespace fd
