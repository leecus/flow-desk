#pragma once
#include "fs_ops.h"
#include <array>
#include <chrono>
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
    std::shared_ptr<const std::vector<std::wstring>> parents;
    bool recursive() const { return parents != nullptr; }
    bool partial = false;
    bool skipped = false;

    size_t size() const { return visible ? visible->size() : 0; }
    bool empty() const { return size() == 0; }
    EntryId Id(size_t row) const { return (*visible)[row]; }
    const Entry& operator[](size_t row) const { return (*source)[Id(row)]; }
    int FindRow(EntryId id) const {
        if (!visible) return -1;
        auto it = std::find(visible->begin(), visible->end(), id);
        return it == visible->end() ? -1 : (int)(it - visible->begin());
    }
};

inline bool FilterAndSort(DirectoryView& view, const std::wstring& query, SortSpec sort,
                          std::stop_token cancel = {}) {
    if (!view.source || cancel.stop_requested()) return false;
    const auto& source = *view.source;
    if (!view.order || view.sort != sort) {
        auto order = std::make_shared<Order>(source.size());
        std::iota(order->begin(), order->end(), EntryId{0});
        // A cancelled sort can discard its private index without disturbing the displayed one.
        struct Cancelled {};
        size_t comparisons = 0;
        auto less = [&](EntryId a, EntryId b) {
            if ((++comparisons & 1023) == 0 && cancel.stop_requested()) throw Cancelled{};
            const auto& x = source[a];
            const auto& y = source[b];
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
            if (!std::is_sorted(order->begin(), order->end(), less))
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
            if (filter.Matches(source[i].name)) matches->push_back(i);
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
    void Request(int pane, const std::wstring& path, const DirectoryView& view,
                 const std::wstring& query, SortSpec sort, bool descend = false) {
        std::lock_guard lock(mutex_);
        if (stopping_) return;
        Reset(pane);
        auto& slot = slots_[pane];
        slot.stop = std::stop_source{};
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
        auto matches = std::make_shared<Entries>();
        auto parents = std::make_shared<std::vector<std::wstring>>();
        const NameFilter filter(job.query);
        Entries batch;
        auto next = Clock::now() + std::chrono::milliseconds(180);
        constexpr size_t previewLimit = 4096;
        size_t reported = 0;
        while (!pending.empty() && !job.cancel.stop_requested()) {
            // Visit the nearest directories first. Cap the breadth of the queue on large drives.
            const bool wide = pending.size() > 4096;
            auto path = std::move(wide ? pending.back() : pending.front());
            if (wide) pending.pop_back(); else pending.pop_front();
            std::wstring error;
            if (!ReadDirectory(path, batch, error, job.cancel, &filter, &pending)) {
                if (path == job.path) { result.error = std::move(error); return; }
                job.view.skipped = true;
                continue;
            }
            if (!batch.empty() && path != job.path) {
                parents->push_back(std::move(path));
                for (auto& file : batch) file.parentIndex = (uint32_t)parents->size();
            }
            matches->insert(matches->end(), std::make_move_iterator(batch.begin()), std::make_move_iterator(batch.end()));
            // Publish bounded immutable snapshots; never share a growing vector with the UI.
            const size_t count = std::min(matches->size(), previewLimit);
            if (!pending.empty() && count > reported &&
                (count == previewLimit || Clock::now() >= next || parents->empty())) {
                DirectoryResult interim;
                interim.view.source = std::make_shared<Entries>(matches->begin(), matches->begin() + count);
                const auto parentCount = (*matches)[count - 1].parentIndex;
                interim.view.parents = std::make_shared<std::vector<std::wstring>>(parents->begin(), parents->begin() + parentCount);
                interim.view.partial = true;
                if (!FilterAndSort(interim.view, job.query, job.sort, job.cancel)) return;
                std::lock_guard lock(mutex_);
                if (job.cancel.stop_requested()) return;
                slots_[job.pane].ready = std::move(interim);
                PostMessageW(window_, WM_APP_DIRECTORY_READY, job.pane, 0);
                reported = count;
                next = Clock::now() + std::chrono::milliseconds(600);
            }
        }
        job.view.source = std::move(matches);
        job.view.parents = std::move(parents);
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
                    if (!job.view.source && job.deep) SearchTree(job, result);
                    else if (!job.deep && (!job.view.source || job.view.query != job.query)) {
                        const auto stamp = DirectoryStamp(job.path);
                        if (!job.view.source || !stamp || job.view.directoryStamp != stamp) {
                            job.view = {};
                            job.view.directoryStamp = stamp;
                            auto entries = std::make_shared<Entries>();
                            if (ReadDirectory(job.path, *entries, result.error, job.cancel))
                                job.view.source = std::move(entries);
                        }
                    }
                    if (job.view.source && FilterAndSort(job.view, job.query, job.sort, job.cancel))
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
