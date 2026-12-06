#pragma once

#include "core/Common.h"
#include "core/ImageCodec.h"
#include <mutex>
#include <thread>
#include <condition_variable>
#include <vector>

namespace lite {

enum class SortOrder {
    NameNatural,
    ModifiedDesc,
    SizeDesc,
    TypeAsc
};

struct FolderEntry {
    std::wstring path;
    std::wstring name;
    std::wstring extLower;
    uint64_t size = 0;
    uint64_t modifiedTicks = 0;
};

class FolderScanner {
public:
    FolderScanner();
    ~FolderScanner();

    bool ScanFromPath(const std::wstring& path, SortOrder order = SortOrder::NameNatural);
    void Resort(SortOrder order);
    SortOrder CurrentOrder() const noexcept { return order_; }

    int Count() const noexcept { return static_cast<int>(entries_.size()); }
    int CurrentIndex() const noexcept { return currentIndex_; }
    bool Empty() const noexcept { return entries_.empty(); }
    const FolderEntry* EntryAt(int idx) const noexcept;
    const FolderEntry* CurrentEntry() const noexcept { return EntryAt(currentIndex_); }
    const std::vector<FolderEntry>& Entries() const noexcept { return entries_; }

    void SetCurrentIndex(int idx);
    bool RemoveEntryAt(int idx);

    // Loads current image (using compressed-byte prefetcher if ready) and asynchronously prefetches next file bytes
    // Keeps RAM ultra-low by prefetching compressed disk bytes (~0.2MB) instead of uncompressed RGBA bitmaps (~8-48MB)!
    std::shared_ptr<DecodedImage> LoadCurrentAndPreload(int maxDimForHuge = 8192);
    std::shared_ptr<DecodedImage> LoadIndex(int idx, int maxDimForHuge = 8192);

    void ClearCache();
    void Shutdown();

private:
    void StartWorker();
    void StopWorker();
    void WorkerLoop();
    void SchedulePrefetchNext(int idx);

    std::vector<FolderEntry> entries_;
    int currentIndex_ = -1;
    SortOrder order_ = SortOrder::NameNatural;

    std::mutex mutex_;
    std::condition_variable cv_;
    std::wstring pendingPrefetchPath_;
    std::wstring prefetchedPath_;
    std::vector<uint8_t> prefetchedBytes_; // compressed file bytes only (tiny RAM!)
    bool stopWorker_ = false;
    std::thread worker_;
};

} // namespace lite
