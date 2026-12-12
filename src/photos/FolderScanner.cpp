#include "photos/FolderScanner.h"
#include <shlwapi.h>
#include <fstream>
#include <algorithm>

namespace lite {

FolderScanner::FolderScanner() {
    StartWorker();
}

FolderScanner::~FolderScanner() {
    Shutdown();
}

void FolderScanner::StartWorker() {
    stopWorker_ = false;
    worker_ = std::thread(&FolderScanner::WorkerLoop, this);
}

void FolderScanner::Shutdown() {
    StopWorker();
}

void FolderScanner::StopWorker() {
    {
        std::lock_guard<std::mutex> lk(mutex_);
        stopWorker_ = true;
        pendingPrefetchPath_.clear();
    }
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
    ClearCache();
}

void FolderScanner::ClearCache() {
    std::lock_guard<std::mutex> lk(mutex_);
    pendingPrefetchPath_.clear();
    prefetchedPath_.clear();
    prefetchedBytes_.clear();
    prefetchedBytes_.shrink_to_fit();
}

bool FolderScanner::ScanFromPath(const std::wstring& path, SortOrder order) {
    entries_.clear();
    currentIndex_ = -1;
    order_ = order;
    ClearCache();

    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return false;

    std::wstring dir;
    std::wstring targetFile;
    if (attr & FILE_ATTRIBUTE_DIRECTORY) {
        dir = path;
        while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/')) dir.pop_back();
    } else {
        auto pos = path.find_last_of(L"\\/");
        dir = (pos == std::wstring::npos) ? L"." : path.substr(0, pos);
        targetFile = (pos == std::wstring::npos) ? path : path.substr(pos + 1);
    }

    std::wstring pattern = dir + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE hf = FindFirstFileW(pattern.c_str(), &fd);
    if (hf == INVALID_HANDLE_VALUE) return false;

    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring name = fd.cFileName;
        std::wstring ext = ImageCodec::GetExtensionLower(name);
        if (!ImageCodec::IsSupportedExtension(ext)) continue;

        FolderEntry e{};
        e.name = name;
        e.path = dir + L"\\" + name;
        e.extLower = ext;
        e.size = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
        e.modifiedTicks = (static_cast<uint64_t>(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
        entries_.push_back(std::move(e));
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);

    if (entries_.empty() && !targetFile.empty()) {
        FolderEntry e{};
        e.path = path;
        e.name = targetFile;
        e.extLower = ImageCodec::GetExtensionLower(targetFile);
        entries_.push_back(std::move(e));
    }

    Resort(order_);

    if (!targetFile.empty()) {
        for (int i = 0; i < static_cast<int>(entries_.size()); ++i) {
            if (_wcsicmp(entries_[i].name.c_str(), targetFile.c_str()) == 0) {
                currentIndex_ = i;
                break;
            }
        }
    }
    if (currentIndex_ < 0 && !entries_.empty()) currentIndex_ = 0;
    return !entries_.empty();
}

void FolderScanner::Resort(SortOrder order) {
    std::wstring currentPath;
    if (currentIndex_ >= 0 && currentIndex_ < static_cast<int>(entries_.size())) {
        currentPath = entries_[currentIndex_].path;
    }
    order_ = order;

    std::sort(entries_.begin(), entries_.end(), [&](const FolderEntry& a, const FolderEntry& b) {
        switch (order_) {
        case SortOrder::ModifiedDesc:
            if (a.modifiedTicks != b.modifiedTicks) return a.modifiedTicks > b.modifiedTicks;
            return StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
        case SortOrder::SizeDesc:
            if (a.size != b.size) return a.size > b.size;
            return StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
        case SortOrder::TypeAsc:
            if (a.extLower != b.extLower) return a.extLower < b.extLower;
            return StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
        case SortOrder::NameNatural:
        default:
            return StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
        }
    });

    if (!currentPath.empty()) {
        for (int i = 0; i < static_cast<int>(entries_.size()); ++i) {
            if (_wcsicmp(entries_[i].path.c_str(), currentPath.c_str()) == 0) {
                currentIndex_ = i;
                break;
            }
        }
    }
}

const FolderEntry* FolderScanner::EntryAt(int idx) const noexcept {
    if (idx < 0 || idx >= static_cast<int>(entries_.size())) return nullptr;
    return &entries_[idx];
}

void FolderScanner::SetCurrentIndex(int idx) {
    if (entries_.empty()) {
        currentIndex_ = -1;
        return;
    }
    int n = static_cast<int>(entries_.size());
    currentIndex_ = ((idx % n) + n) % n;
}

bool FolderScanner::RemoveEntryAt(int idx) {
    if (idx < 0 || idx >= static_cast<int>(entries_.size())) return false;
    entries_.erase(entries_.begin() + idx);
    ClearCache();
    if (entries_.empty()) {
        currentIndex_ = -1;
    } else if (currentIndex_ >= static_cast<int>(entries_.size())) {
        currentIndex_ = static_cast<int>(entries_.size()) - 1;
    }
    return true;
}

void FolderScanner::SchedulePrefetchNext(int idx) {
    if (Count() <= 1) return;
    int nextIdx = (idx + 1) % Count();
    const auto* e = EntryAt(nextIdx);
    if (!e || e->size > 12ULL * 1024 * 1024) return;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (prefetchedPath_ == e->path) return;
        pendingPrefetchPath_ = e->path;
    }
    cv_.notify_one();
}

std::shared_ptr<DecodedImage> FolderScanner::LoadIndex(int idx, int maxDimForHuge) {
    const FolderEntry* e = EntryAt(idx);
    if (!e) return nullptr;

    std::vector<uint8_t> memBytes;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (prefetchedPath_ == e->path && !prefetchedBytes_.empty()) {
            memBytes = std::move(prefetchedBytes_);
            prefetchedBytes_.clear();
            prefetchedBytes_.shrink_to_fit();
            prefetchedPath_.clear();
        }
    }

    auto img = std::make_shared<DecodedImage>();
    if (!memBytes.empty()) {
        if (ImageCodec::LoadImageFromMemory(memBytes.data(), memBytes.size(), e->path, *img, maxDimForHuge, true)) {
            return img;
        }
    }
    if (!ImageCodec::LoadImageFile(e->path, *img, maxDimForHuge, true)) return nullptr;
    return img;
}

std::shared_ptr<DecodedImage> FolderScanner::LoadCurrentAndPreload(int maxDimForHuge) {
    if (currentIndex_ < 0) return nullptr;
    auto img = LoadIndex(currentIndex_, maxDimForHuge);
    SchedulePrefetchNext(currentIndex_);
    return img;
}

void FolderScanner::WorkerLoop() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    for (;;) {
        std::wstring target;
        {
            std::unique_lock<std::mutex> lk(mutex_);
            cv_.wait(lk, [&]() { return stopWorker_ || !pendingPrefetchPath_.empty(); });
            if (stopWorker_) break;
            target = std::move(pendingPrefetchPath_);
            pendingPrefetchPath_.clear();
        }

        // Warm OS file cache + prefetch compressed bytes (<12 MB cap) for instant next-image switching
        std::ifstream ifs(target, std::ios::binary | std::ios::ate);
        if (!ifs) continue;
        auto sz = ifs.tellg();
        if (sz <= 0 || sz > 12 * 1024 * 1024) continue;
        std::vector<uint8_t> buf(static_cast<size_t>(sz));
        ifs.seekg(0);
        if (ifs.read(reinterpret_cast<char*>(buf.data()), sz)) {
            std::lock_guard<std::mutex> lk(mutex_);
            if (!stopWorker_) {
                prefetchedPath_ = std::move(target);
                prefetchedBytes_ = std::move(buf);
            }
        }
    }
}

} // namespace lite
