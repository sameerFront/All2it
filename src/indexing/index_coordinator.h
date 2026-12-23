#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <thread>
#include <vector>

#include "common/thread_pool.h"
#include "core/file_index.h"
#include "indexing/exclusions.h"
#include "indexing/filesystem_scanner.h"
#include "platform/directory_watcher.h"
#include "platform/volumes.h"
#include "storage/index_store.h"
#ifdef _WIN32
#include "indexing/usn_journal.h"
#endif

namespace a2 {

struct IndexingConfig {
    bool indexFixedDrives = true;
    bool indexRemovableDrives = true;
    std::vector<std::string> disabledVolumes;  // volume keys the user switched off
    std::vector<std::string> extraFolders;     // additional roots, e.g. a network share
    ExclusionRules::Config exclusions;
    unsigned scanThreads = 0;
    std::chrono::milliseconds pollInterval{400};
    std::chrono::minutes saveInterval{30};
    bool discoverDrives = true;                // off in tests: only extraFolders are indexed
};

struct VolumeStatus {
    std::uint8_t slot = 0;
    std::string key, root, label, fileSystem;
    VolumeState state = VolumeState::Unknown;
    ProviderKind provider = ProviderKind::None;
    bool removable = false, journal = false;
    std::uint64_t entries = 0, scanned = 0;  // scanned: progress of a running scan
    std::uint64_t denied = 0;                // folders skipped for lack of permission in the last scan
    std::uint64_t totalBytes = 0, freeBytes = 0;
    std::string message;                     // why the volume is in this state, empty when all is well
    double lastScanSeconds = 0;
};
struct IndexingStatus {
    enum class Phase { Loading, Running, Stopped } phase = Phase::Loading;
    bool paused = false;
    bool recovered = false;                  // the saved index was damaged and is being rebuilt
    std::string saveError;                   // last snapshot failure, e.g. disk full
    std::vector<VolumeStatus> volumes;
    bool indexing() const {
        for (const auto& v : volumes) if (v.state == VolumeState::Indexing) return true;
        return phase == Phase::Loading;
    }
};

// Owns the life cycle of the index: load the snapshot, find volumes, scan or replay each one on its own thread, follow
// changes, recover from journal gaps and removed drives, and save checkpoints. One volume failing never stops the others.
class IndexCoordinator {
public:
    struct EntryChange { std::uint8_t volume; std::uint64_t id; bool removed; };
    using ChangeListener = std::function<void(const std::vector<EntryChange>&)>;

    IndexCoordinator(FileIndex& index, std::filesystem::path snapshotFile, IndexingConfig config);
    ~IndexCoordinator();
    IndexCoordinator(const IndexCoordinator&) = delete;
    IndexCoordinator& operator=(const IndexCoordinator&) = delete;

    void start();                  // returns at once; loading happens on the maintenance thread
    void stop(bool save = true);   // stops all threads, saves a final snapshot
    void setPaused(bool paused);   // the journal keeps recording, so nothing is lost while paused
    void setConfig(IndexingConfig config);  // volumes whose rules changed are rescanned
    IndexingConfig config() const;
    void rescan(const std::string& volumeKey, bool useMft = false);
    bool saveNow();
    IndexingStatus status() const;
    std::uintmax_t snapshotBytes() const { return store_.fileSize(); }
    // Called on indexing threads after changes were applied. Set before start().
    void setChangeListener(ChangeListener l) { listener_ = std::move(l); }

private:
    struct Worker;
    void maintenance();
    void refreshVolumes();
    void workerMain(Worker& w);
    bool scan(Worker& w, bool useMft);
    // Both return false when the volume is gone and true when it has to be scanned again or the worker should stop.
#ifdef _WIN32
    bool followJournal(Worker& w);
    void applyJournal(Worker& w, std::vector<UsnJournal::Event>& events, std::int64_t next);
#endif
    bool followDirectory(Worker& w);
    void applyChanges(Worker& w, const std::vector<DirectoryWatcher::Change>& reports);
    void removeStale(Worker& w, const std::vector<std::uint64_t>& folders, std::vector<EntryChange>& changes);
    void indexSubtree(Worker& w, const std::string& path, std::uint64_t id, std::vector<EntryChange>& changes);
    bool waitFor(Worker& w, std::chrono::milliseconds t);  // false: time to stop
    void setState(Worker& w, VolumeState s, std::string message = {});
    std::shared_ptr<const ExclusionRules> rules() const;

    FileIndex& index_;
    IndexStore store_;
    ChangeListener listener_;
    ParallelRunner rankRunner_;

    mutable std::mutex m_;  // guards everything below
    std::condition_variable cv_;
    IndexingConfig config_;
    std::shared_ptr<const ExclusionRules> rules_;
    std::vector<std::unique_ptr<Worker>> workers_;
    IndexingStatus::Phase phase_ = IndexingStatus::Phase::Loading;
    bool recovered_ = false, configChanged_ = false;
    std::string saveError_;
    std::atomic<bool> stopping_{false}, paused_{false};
    std::thread maintenance_;
    std::atomic<std::uint64_t> savedVersion_{0};
    std::shared_mutex renumbering_;  // scans hold it shared: they remember entry numbers, so compaction must wait
};

}  // namespace a2
