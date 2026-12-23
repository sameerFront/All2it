#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct sqlite3;

namespace a2 {

// Full-text index of document contents, kept apart from the name index in its own SQLite database (the FTS5 engine that
// ships with Windows). Transactions and a write-ahead log keep it intact through crashes and power loss.
class ContentStore {
public:
    enum class State : std::uint8_t { Indexed = 0, Failed = 1, Retry = 2 };
    struct Document {
        std::string volumeKey;
        std::uint64_t fileId = 0;
        std::uint32_t modified = 0;
        std::uint64_t size = 0;
        State state = State::Indexed;
        std::uint32_t reason = 0;    // worker::Status of the last failure
        std::uint32_t attempts = 0;
        bool truncated = false;
        std::string text;            // only for writing
    };
    struct Stats { std::uint64_t indexed = 0, failed = 0, textBytes = 0; };
    struct Snippet { std::string text; bool found = false; };  // matches enclosed in \x02 ... \x03
    static constexpr int kSchemaVersion = 1;

    static std::unique_ptr<ContentStore> open(const std::filesystem::path& file, std::string* error = nullptr);  // rebuilds a damaged file
    ~ContentStore();

    // Writer side, one thread.
    bool write(const std::vector<Document>& batch);
    bool remove(const std::vector<std::pair<std::string, std::uint64_t>>& files);
    bool clear();
    void forEach(const std::function<void(const Document&)>& f);  // without text

    // Reader side, any thread.
    struct Hit { std::string volumeKey; std::uint64_t fileId; };
    std::vector<Hit> search(const std::string& words, bool phrase, const std::atomic<bool>& cancel, std::size_t limit = 200'000);
    Snippet snippet(const std::string& volumeKey, std::uint64_t fileId, const std::string& words, bool phrase);
    std::string documentText(const std::string& volumeKey, std::uint64_t fileId);
    Stats stats();
    std::uintmax_t fileBytes() const;
    std::uint64_t version() const { return version_; }  // grows with every change

    // FTS5 expression for user text: every word must occur; the last one may be unfinished. Empty when nothing is searchable.
    static std::string matchExpression(const std::string& words, bool phrase);

private:
    explicit ContentStore(std::filesystem::path f) : file_(std::move(f)) {}
    bool connect(std::string* error);
    std::filesystem::path file_;
    sqlite3* write_ = nullptr;
    sqlite3* read_ = nullptr;
    std::mutex writeMutex_, readMutex_;
    std::atomic<std::uint64_t> version_{1};
};

}  // namespace a2
