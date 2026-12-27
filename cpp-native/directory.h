#pragma once
#include "fs_ops.h"
#include <array>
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
    SortSpec sort;
    std::wstring query;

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
    if (!query.empty()) {
        auto matches = std::make_shared<Order>();
        matches->reserve(view.order->size());
        for (EntryId i : *view.order) {
            if (cancel.stop_requested()) return false;
            if (ContainsICase(source[i].name, query)) matches->push_back(i);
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
                 const std::wstring& query, SortSpec sort) {
        std::lock_guard lock(mutex_);
        if (stopping_) return;
        Reset(pane);
        auto& slot = slots_[pane];
        slot.stop = std::stop_source{};
        pending_.push_back({pane, path, query, sort, view, slot.stop.get_token()});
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
                    if (!job.view.source) {
                        auto entries = std::make_shared<Entries>();
                        if (ReadDirectory(job.path, *entries, result.error, job.cancel))
                            job.view.source = std::move(entries);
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
