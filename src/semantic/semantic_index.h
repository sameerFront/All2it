#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "content/content_store.h"
#include "content/worker_process.h"
#include "semantic/model.h"

struct sqlite3;

namespace a2 {

struct SemanticConfig {
    bool enabled = false;
    int cpuPercent = 20;
    bool operator==(const SemanticConfig&) const = default;
};
struct SemanticStatus {
    bool modelReady = false, working = false;
    std::uint64_t documents = 0, pending = 0;
    std::uintmax_t databaseBytes = 0;
    std::string error;
};

// Search by meaning over the documents that content search has read. Keeps vectors in a database of its own and computes
// them in All2itEmbed. Nothing is loaded and no thread runs until the feature is switched on and the model is present.
class SemanticIndex {
public:
    SemanticIndex(ContentStore& content, std::filesystem::path database, std::filesystem::path modelFolder);
    ~SemanticIndex();
    void setConfig(const SemanticConfig& c);  // also call after the model was installed or removed
    void setPaused(bool p);
    void clear();
    SemanticStatus status() const;
    bool modelPresent() const;  // files exist with the expected size
    const std::filesystem::path& modelFolder() const { return model_; }

    struct Hit { std::string volumeKey; std::uint64_t fileId; double score; };
    // Best matches first. Empty when the feature is off. Takes a moment the first time, while the model loads.
    std::vector<Hit> search(const std::string& question, const std::atomic<bool>& cancel, std::size_t limit = 100);

    // Passages of at most about `size` bytes, cut at paragraph, sentence or word ends. Exposed for tests.
    static std::vector<std::string> passages(std::string_view text, std::size_t size = 1100, std::size_t most = 48);

private:
    using Vector = std::array<std::int8_t, semantic::kDimensions>;
    struct Row { std::uint32_t document; Vector v; };
    struct Document { std::string volumeKey; std::uint64_t fileId; std::uint32_t modified; bool live; };
    bool openDatabase();
    void load();
    void run();
    bool embed(WorkerProcess& p, const std::string& text, bool question, Vector& out, const std::atomic<bool>* cancel);

    ContentStore& content_;
    std::filesystem::path file_, model_;
    mutable std::mutex m_;
    std::condition_variable cv_;
    SemanticConfig config_;
    sqlite3* db_ = nullptr;  // worker thread only, after load()
    std::vector<Document> documents_;
    std::vector<Row> rows_;
    std::uint64_t pending_ = 0;
    bool loaded_ = false, stop_ = false, paused_ = false, working_ = false, clearRequested_ = false;
    std::string error_;
    std::atomic<bool> abort_{false};
    std::thread thread_;
    std::mutex askMutex_;
    std::unique_ptr<WorkerProcess> ask_;
    std::chrono::steady_clock::time_point lastAsked_{};
};

}  // namespace a2
