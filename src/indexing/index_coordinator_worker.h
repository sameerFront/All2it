#pragma once
#include "indexing/index_coordinator.h"
#include "platform/directory_watcher.h"
#ifdef _WIN32
#include "indexing/usn_journal.h"
#endif

namespace a2 {

struct IndexCoordinator::Worker {
    sys::Volume volume;
    std::uint8_t slot = 0;
    std::thread thread;
    std::atomic<bool> stop{false};
    std::atomic<std::uint64_t> progress{0};
    // guarded by IndexCoordinator::m_
    bool rescan = false, rescanWithMft = false, finished = false;
    std::uint64_t denied = 0;
    double scanSeconds = 0;
    std::string message;
    // used by the worker thread only
#ifdef _WIN32
    UsnJournal journal;
    bool hasJournal() const { return journal.isOpen(); }
#else
    static constexpr bool hasJournal() { return false; }
#endif
    std::unique_ptr<DirectoryWatcher> watcher;  // where there is no journal
    std::vector<DirectoryWatcher::Change> early;  // reported while a scan was running
};

}  // namespace a2
