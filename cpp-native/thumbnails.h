#pragma once
#include "fs_ops.h"
#include "gif_preview.h"
#include <array>
#include <chrono>
#include <optional>
#include <utility>

namespace fd {

struct ThumbKey {
    std::wstring path;
    uint64_t modified, bytes;
    int edge;
    bool operator==(const ThumbKey&) const = default;
};

struct ThumbHash {
    size_t operator()(const ThumbKey& k) const noexcept {
        return std::hash<std::wstring>{}(k.path) ^ (k.modified * 31 + k.bytes) ^ (size_t)k.edge;
    }
};

// The list owns each key exactly once. The index always points at its current node.
template<typename T>
class ThumbCache {
    struct Node { ThumbKey key; T value; size_t bytes; };
    using List = std::list<Node>;
    List recent_;
    std::unordered_map<ThumbKey, typename List::iterator, ThumbHash> index_;
    size_t bytes_ = 0;
    const size_t budget_, maxCount_;
public:
    ThumbCache(size_t budget, size_t maxCount) : budget_(budget), maxCount_(maxCount) {}
    size_t Bytes() const { return bytes_; }
    size_t Size() const { return index_.size(); }
    T* Find(const ThumbKey& key) {
        auto it = index_.find(key);
        if (it == index_.end()) return nullptr;
        recent_.splice(recent_.begin(), recent_, it->second);
        // WRL::ComPtr overloads operator& for output parameters. Calling that
        // operator here would release the cached bitmap on a successful hit.
        return std::addressof(it->second->value);
    }
    void Erase(const ThumbKey& key) {
        auto it = index_.find(key);
        if (it == index_.end()) return;
        bytes_ -= it->second->bytes;
        recent_.erase(it->second);
        index_.erase(it);
    }
    void Put(const ThumbKey& key, T value, size_t bytes) {
        Erase(key);
        if (bytes > budget_) return;
        while (!recent_.empty() && (bytes_ + bytes > budget_ || recent_.size() >= maxCount_))
            Erase(recent_.back().key);
        recent_.push_front({key, std::move(value), bytes});
        index_.emplace(key, recent_.begin());
        bytes_ += bytes;
    }
    void Clear() {
        index_.clear();
        recent_.clear();
        bytes_ = 0;
    }
};

struct ThumbRequest {
    ThumbKey key;
    bool video;
};

struct PreviewResult {
    UINT delay = 0;
    DecodedImage image;
    std::wstring text;
    bool ok = false;
};

class ThumbEngine {
    using Clock = std::chrono::steady_clock;
    using KeySet = std::unordered_set<ThumbKey, ThumbHash>;
    enum Lane { Images, Video, Preview };
    struct PreviewJob {
        std::wstring path;
        bool video, text, gif;
        uint64_t seq;
    };

public:
    static constexpr size_t CpuBudget = 12 * 1024 * 1024;
    static constexpr size_t BitmapBudget = 24 * 1024 * 1024;
    void Start(HWND hwnd) {
        hwnd_ = hwnd;
        imageWorkers_[0] = std::thread([this] { Loop(Images); });
        imageWorkers_[1] = std::thread([this] { Loop(Images, true); });
        videoWorker_ = std::thread([this] { Loop(Video); });
        previewWorker_ = std::thread([this] { Loop(Preview); });
    }
    ~ThumbEngine() { Stop(); }
    void Stop() {
        {
            std::lock_guard lock(mutex_);
            if (stop_) return;
            stop_ = true;
            DropQueue();
            preview_.reset();
        }
        cv_.notify_all();
        auto join = [](std::thread& t) {
            if (!t.joinable()) return;
            CancelSynchronousIo(t.native_handle());
            t.join();
        };
        for (auto& t : imageWorkers_) join(t);
        join(videoWorker_);
        join(previewWorker_);
    }

    // Replace, never append, the missing tiles from ALL visible panes. An item that
    // leaves the viewport cannot hold up the next screen. In-flight work stays
    // deduplicated until its decoder returns, even if the list changes meanwhile.
    void SetVisible(const std::vector<ThumbRequest>& missing) {
        std::lock_guard lock(mutex_);
        if (missing.empty() && wanted_.empty()) return;
        DropQueue();
        const auto now = Clock::now();
        for (const auto& r : missing) {
            if (!wanted_.insert(r.key).second || running_.contains(r.key) || ready_.Find(r.key)) continue;
            if (auto expiry = failed_.Find(r.key)) {
                if (*expiry > now) continue;
                failed_.Erase(r.key);
            }
            queues_[r.video ? Video : Images].push_back(r);
        }
        if (!queues_[Images].empty() || !queues_[Video].empty()) cv_.notify_all();
    }
    void DeferScroll() {
        std::lock_guard lock(mutex_);
        DropQueue();
        resume_ = Clock::now() + std::chrono::milliseconds(65);
    }
    void ClearAll() {
        std::lock_guard lock(mutex_);
        DropQueue();
        ready_.Clear();
        failed_.Clear();
        resume_ = {};
        notified_ = false;
        preview_.reset();
        result_.reset();
        ++previewSeq_;
        cv_.notify_all();
    }
    bool PendingTiles() {
        std::lock_guard lock(mutex_);
        return !queues_[Images].empty() || !queues_[Video].empty() || !running_.empty();
    }
    void Acknowledge() {
        std::lock_guard lock(mutex_);
        notified_ = false;
    }
    // Transfer the pixel buffer instead of copying it or retaining a second copy
    // after upload to the Direct2D cache.
    bool TakeThumb(const ThumbKey& key, DecodedImage& out) {
        std::lock_guard lock(mutex_);
        auto* pixels = ready_.Find(key);
        if (!pixels) return false;
        out = std::move(*pixels);
        ready_.Erase(key);
        return true;
    }
    void RetryFailures() {
        std::lock_guard lock(mutex_);
        failed_.Clear();
    }
    void SetPreview(uint64_t seq, std::wstring path = {}, const std::wstring& ext = {}) {
        std::lock_guard lock(mutex_);
        previewSeq_ = seq;
        preview_.reset();
        result_.reset();
        if (!path.empty()) preview_ = PreviewJob{std::move(path), IsVideoExt(ext), IsTextExt(ext), ext == L".gif", seq};
        cv_.notify_all();
    }
    std::optional<PreviewResult> TakePreview(uint64_t seq) {
        std::lock_guard lock(mutex_);
        if (seq != previewSeq_) return {};
        return std::exchange(result_, std::nullopt);
    }

private:
    void DropQueue() {
        queues_[Images].clear();
        queues_[Video].clear();
        wanted_.clear();
    }
    void DecodePreview(IWICImagingFactory* wic, const PreviewJob& job, std::unique_ptr<GifPreview>& gif) {
        PreviewResult result;
        try {
            if (job.gif && wic) {
                if (!gif) {
                    gif = std::make_unique<GifPreview>();
                    if (!gif->Open(wic, job.path)) gif.reset();
                }
                result.ok = gif && gif->Next(wic, result.image, result.delay);
                if (!result.ok) {
                    gif.reset();
                    result.ok = DecodeWithWIC(wic, job.path, 1024, result.image);
                }
            } else if (job.text) {
                result.text = ReadTextPreview(job.path);
                result.ok = true;
            } else {
                result.ok = job.video ? DecodeWithShellThumb(job.path, 512, result.image)
                                      : (wic && DecodeWithWIC(wic, job.path, 1280, result.image));
            }
        } catch (const std::exception&) { result.ok = false; }

        if (!result.ok || !result.delay) gif.reset();
        std::lock_guard lock(mutex_);
        previewBusy_ = false;
        if (queues_[Video].size() > 1) cv_.notify_all();
        if (stop_ || job.seq != previewSeq_) return;
        result_ = std::move(result);
        PostMessageW(hwnd_, WM_APP_PREVIEW_READY, (WPARAM)job.seq, 0);
    }
    void DecodeThumb(IWICImagingFactory* wic, const ThumbRequest& request) {
        const auto& key = request.key;
        DecodedImage image;
        bool ok = false;
        try {
            ok = request.video ? DecodeWithShellThumb(key.path, key.edge, image)
                               : (wic && DecodeWithWIC(wic, key.path, key.edge, image));
        } catch (const std::exception&) { ok = false; }

        std::lock_guard lock(mutex_);
        running_.erase(key);
        if (stop_ || !wanted_.contains(key)) return;
        if (!ok) {
            failed_.Put(key, Clock::now() + std::chrono::seconds(30), 1);
            return;
        }
        const auto bytes = image.bgra.size();
        ready_.Put(key, std::move(image), bytes);
        if (!notified_ && hwnd_) notified_ = PostMessageW(hwnd_, WM_APP_THUMB_READY, 0, 0) != FALSE;
    }
    void Loop(Lane lane, bool canAssistVideo = false) {
        // One image worker can also call Shell handlers in an STA. It always
        // takes images first. The preview worker never consumes gallery jobs.
        const HRESULT com = CoInitializeEx(nullptr, lane == Images && !canAssistVideo
            ? COINIT_MULTITHREADED : COINIT_APARTMENTTHREADED);
        SetThreadErrorMode(SEM_FAILCRITICALERRORS, nullptr);
        if (lane != Preview) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        ComPtr<IWICImagingFactory> wic;
        if (lane != Video) CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
        std::unique_ptr<GifPreview> gif;
        uint64_t gifSeq = 0;
        for (;;) {
            std::unique_lock lock(mutex_);
            cv_.wait(lock, [&] {
                if (stop_) return true;
                if (lane == Preview) return preview_.has_value() || (gif && gifSeq != previewSeq_);
                if (!queues_[lane].empty()) return true;
                return canAssistVideo && queues_[Video].size() > 1 && !previewBusy_ && !preview_;
            });
            if (stop_) break;
            if (lane == Preview) {
                if (gif && gifSeq != previewSeq_) {
                    lock.unlock();
                    gif.reset();
                    continue;
                }
                gifSeq = previewSeq_;
                previewBusy_ = true;
                auto job = std::move(*preview_);
                preview_.reset();
                lock.unlock();
                DecodePreview(wic.Get(), job, gif);
            } else {
                const auto deadline = resume_;
                if (Clock::now() < deadline) {
                    cv_.wait_until(lock, deadline);
                    continue;
                }
                auto& queue = queues_[canAssistVideo && queues_[Images].empty() ? Video : lane];
                auto job = std::move(queue.front());
                queue.pop_front();
                running_.insert(job.key);
                lock.unlock();
                DecodeThumb(wic.Get(), job);
            }
        }
        gif.reset();
        wic.Reset();
        if (SUCCEEDED(com)) CoUninitialize();
    }

    HWND hwnd_ = nullptr;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool stop_ = false, notified_ = false, previewBusy_ = false;
    Clock::time_point resume_{};
    std::array<std::thread, 2> imageWorkers_;
    std::thread videoWorker_, previewWorker_;
    std::array<std::deque<ThumbRequest>, 2> queues_;
    KeySet wanted_, running_;
    ThumbCache<DecodedImage> ready_{CpuBudget, 1024};
    ThumbCache<Clock::time_point> failed_{256, 256};
    uint64_t previewSeq_ = 0;
    std::optional<PreviewJob> preview_;
    std::optional<PreviewResult> result_;
};

} // namespace fd
