#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "common/thread_pool.h"
#include "content/content_store.h"
#include "core/search.h"

namespace a2 {

struct ContentConfig {
    bool enabled = false;
    std::vector<std::string> folders, extensions;
    std::uint64_t maxFileBytes = 20u << 20;
    int maxPages = 300, timeoutSeconds = 30, workers = 1, cpuPercent = 20, memoryMB = 512;
    bool ocrImages = false;
    bool operator==(const ContentConfig&) const = default;
};
struct ContentStatus {
    bool enabled = false, paused = false, working = false;
    std::uint64_t indexed = 0, failed = 0, pending = 0, textBytes = 0;
    std::uintmax_t databaseBytes = 0;
    std::string error;
};

// Keeps the content index in step with the name index. It asks the name index which files qualify, compares that with
// what is stored, and sends only new or changed files to worker processes. It never takes part in a name search.
class ContentIndexer {
public:
    ContentIndexer(const FileIndex& index, ContentStore& store, ContentConfig config);
    ~ContentIndexer();
    void setConfig(ContentConfig c);
    ContentConfig config() const;
    void setPaused(bool p);
    void notifyChanged();   // the name index changed; cheap, callable from any thread
    void retryFailed();
    void clear();
    ContentStatus status() const;
    struct Failure { std::uint8_t volume; std::uint64_t fileId; std::uint32_t reason; };
    std::vector<Failure> failures(std::size_t max) const;

private:
    struct Key { std::string volume; std::uint64_t id; bool operator==(const Key&) const = default; };
    struct KeyHash { std::size_t operator()(const Key& k) const { return std::hash<std::string>()(k.volume) ^ std::hash<std::uint64_t>()(k.id); } };
    struct Known { std::uint32_t modified; std::uint64_t size; ContentStore::State state; std::uint32_t reason, attempts; };
    struct Job { Key key; std::string path; std::uint32_t modified; std::uint64_t size; std::uint32_t attempts; };

    void planner();
    void plan();
    void workerLoop(unsigned number);
    void store(ContentStore::Document d);
    void flush(bool force);
    bool active() const { return config_.enabled && !paused_ && !stop_; }

    const FileIndex& index_;
    ContentStore& store_;
    ParallelRunner runner_{1};
    mutable std::mutex m_;
    std::condition_variable cv_;
    ContentConfig config_;
    std::unordered_map<Key, Known, KeyHash> known_;
    std::deque<Job> jobs_;
    std::vector<ContentStore::Document> finished_;
    std::chrono::steady_clock::time_point lastFlush_{};
    std::size_t running_ = 0;
    std::uint64_t generation_ = 0;  // bumped by config changes and clear(); results of older jobs are dropped
    std::uint64_t textBytes_ = 0;
    bool dirty_ = true, stop_ = false, paused_ = false, clearRequested_ = false;
    std::atomic<bool> abort_{false};
    std::string error_;
    std::vector<std::thread> threads_;
};

}  // namespace a2
