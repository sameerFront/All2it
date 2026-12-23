#include "semantic/semantic_index.h"

#ifdef _WIN32
#undef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000010  // see content_store.cpp
#include <windows.h>
#include <winsqlite/winsqlite3.h>
#else
#include <sqlite3.h>
#endif

#include <algorithm>
#include <climits>
#include <unordered_map>

#include "common/log.h"
#include "platform/system.h"

namespace a2 {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
namespace {
std::string keyOf(const std::string& volume, std::uint64_t file) { return std::to_string(file) + "|" + volume; }
bool exec(sqlite3* db, const char* sql) { return sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK; }
int dot(const std::int8_t* a, const std::int8_t* b) {  // simple enough for every compiler to vectorise
    int s = 0;
    for (int i = 0; i < semantic::kDimensions; ++i) s += int{a[i]} * int{b[i]};
    return s;
}
}  // namespace

SemanticIndex::SemanticIndex(ContentStore& content, std::filesystem::path database, std::filesystem::path model)
    : content_(content), file_(std::move(database)), model_(std::move(model)) {}

SemanticIndex::~SemanticIndex() {
    { std::lock_guard l(m_); stop_ = true; abort_ = true; }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
    sqlite3_close(db_);
}

bool SemanticIndex::modelPresent() const {
    for (const auto& f : semantic::kModelFiles) {
        std::error_code ec;
        if (std::filesystem::file_size(model_ / f.name, ec) != f.bytes || ec) return false;
    }
    return true;
}

void SemanticIndex::setConfig(const SemanticConfig& c) {
    const bool ready = modelPresent();
    {
        std::lock_guard l(m_);
        config_ = c;
        abort_ = !c.enabled;
        error_.clear();
        if (c.enabled && ready && !thread_.joinable()) thread_ = std::thread([this] { run(); });
    }
    if (!c.enabled || !ready) { std::lock_guard l(askMutex_); ask_.reset(); }
    cv_.notify_all();
}
void SemanticIndex::setPaused(bool p) { { std::lock_guard l(m_); paused_ = p; } cv_.notify_all(); }
void SemanticIndex::clear() {
    {
        std::lock_guard l(m_);
        if (thread_.joinable()) { clearRequested_ = true; abort_ = true; }
        else { std::error_code ec; std::filesystem::remove(file_, ec); }
    }
    cv_.notify_all();
}

SemanticStatus SemanticIndex::status() const {
    SemanticStatus s;
    s.modelReady = modelPresent();
    std::error_code ec;
    const auto n = std::filesystem::file_size(file_, ec);
    s.databaseBytes = ec ? 0 : n;
    std::lock_guard l(m_);
    s.working = working_;
    s.pending = pending_;
    s.error = error_;
    s.documents = static_cast<std::uint64_t>(std::count_if(documents_.begin(), documents_.end(), [](const Document& d) { return d.live; }));
    return s;
}

std::vector<std::string> SemanticIndex::passages(std::string_view t, std::size_t size, std::size_t most) {
    std::vector<std::string> out;
    while (!t.empty() && out.size() < most) {
        std::size_t cut = t.size();
        if (t.size() > size) {
            cut = std::string_view::npos;
            const std::string_view head = t.substr(0, size);
            for (const std::string_view end : {"\n\n", "\f", "\n", ". ", "؟ ", "。", " "})
                if (const auto p = head.rfind(end); p != std::string_view::npos && p >= size / 2) { cut = p + end.size(); break; }
            if (cut == std::string_view::npos) { cut = size; while (cut > 1 && (static_cast<unsigned char>(t[cut]) & 0xC0) == 0x80) --cut; }  // never inside a character
        }
        std::string p(t.substr(0, cut));
        const auto letters = std::count_if(p.begin(), p.end(), [](char c) { return static_cast<unsigned char>(c) > ' '; });
        if (letters >= 12 || (out.empty() && cut == t.size() && letters > 0)) out.push_back(std::move(p));
        t.remove_prefix(cut);
    }
    return out;
}

bool SemanticIndex::openDatabase() {
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (sqlite3_open_v2(sys::fromPath(file_).c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) == SQLITE_OK) {
            sqlite3_busy_timeout(db_, 3000);
            bool same = false, fresh = true;
            exec(db_, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA journal_size_limit=16777216;");
            sqlite3_stmt* s = nullptr;
            if (sqlite3_prepare_v2(db_, "SELECT id FROM model", -1, &s, nullptr) == SQLITE_OK) {
                fresh = false;
                same = sqlite3_step(s) == SQLITE_ROW && reinterpret_cast<const char*>(sqlite3_column_text(s, 0)) == std::string(semantic::kModelId);
            }
            sqlite3_finalize(s);
            if (same) return true;
            if (fresh && exec(db_, ("CREATE TABLE model(id TEXT); INSERT INTO model VALUES('" + std::string(semantic::kModelId) +
                                   "'); CREATE TABLE docs(id INTEGER PRIMARY KEY, volume TEXT NOT NULL, file INTEGER NOT NULL, modified INTEGER NOT NULL, vectors BLOB NOT NULL, UNIQUE(volume, file));").c_str()))
                return true;
        }
        // Damaged, or made with another model: the vectors are computed again.
        sqlite3_close(db_);
        db_ = nullptr;
        for (const char* suffix : {"", "-wal", "-shm"}) { auto p = file_; p += suffix; std::error_code ec; std::filesystem::remove(p, ec); }
    }
    return false;
}

void SemanticIndex::load() {
    std::vector<Document> documents;
    std::vector<Row> rows;
    sqlite3_stmt* s = nullptr;
    if (db_ && sqlite3_prepare_v2(db_, "SELECT volume,file,modified,vectors FROM docs", -1, &s, nullptr) == SQLITE_OK)
        while (sqlite3_step(s) == SQLITE_ROW) {
            const auto id = static_cast<std::uint32_t>(documents.size());
            documents.push_back({reinterpret_cast<const char*>(sqlite3_column_text(s, 0)), static_cast<std::uint64_t>(sqlite3_column_int64(s, 1)), static_cast<std::uint32_t>(sqlite3_column_int64(s, 2)), true});
            const auto* p = static_cast<const std::int8_t*>(sqlite3_column_blob(s, 3));
            for (int n = sqlite3_column_bytes(s, 3); p && n >= semantic::kDimensions; n -= semantic::kDimensions, p += semantic::kDimensions) {
                rows.push_back({id, {}});
                std::copy_n(p, semantic::kDimensions, rows.back().v.begin());
            }
        }
    sqlite3_finalize(s);
    std::lock_guard l(m_);
    documents_ = std::move(documents);
    rows_ = std::move(rows);
    loaded_ = true;
}

bool SemanticIndex::embed(WorkerProcess& p, const std::string& text, bool question, Vector& out, const std::atomic<bool>* cancel) {
    worker::Request q;
    q.task = worker::Task::Embed;
    q.flags = question ? worker::kQuestion : 0;
    const auto r = p.call(q, text.substr(0, worker::kMaxRequestText), p.running() ? 30s : 90s, cancel);  // loading the model takes a while on a slow disk
    if (r.head.status != worker::Status::Ok || r.payload.size() != out.size()) return false;
    std::copy_n(reinterpret_cast<const std::int8_t*>(r.payload.data()), out.size(), out.begin());
    return true;
}

void SemanticIndex::run() {
    sys::setThreadName("a2 meaning");
    sys::lowerThreadPriority();
    if (!openDatabase()) { std::lock_guard l(m_); error_ = "The database for search by meaning could not be opened"; return; }
    load();
    std::unique_ptr<WorkerProcess> process;
    int cpu = 0, failures = 0;
    std::uint64_t seen = ~0ULL;
    while (true) {
        if (std::unique_lock l(askMutex_, std::try_to_lock); l && ask_ && Clock::now() - lastAsked_ > 2min) ask_.reset();  // gives the model's memory back
        bool reset = false;
        SemanticConfig cfg;
        {
            std::unique_lock l(m_);
            working_ = false;
            cv_.wait_for(l, 3s, [&] { return stop_ || clearRequested_; });
            if (stop_) return;
            reset = std::exchange(clearRequested_, false);
            cfg = config_;
            if (reset) { documents_.clear(); rows_.clear(); rows_.shrink_to_fit(); }
            abort_ = !cfg.enabled;
            if ((!cfg.enabled || paused_) && !reset) { process.reset(); continue; }
        }
        if (reset) { process.reset(); exec(db_, "DELETE FROM docs; VACUUM;"); seen = ~0ULL; }
        if (!cfg.enabled || failures >= 5 || !modelPresent()) { process.reset(); continue; }

        // What has content search read that has no vectors yet, or has changed, or is gone?
        const std::uint64_t version = content_.version();
        if (version == seen) { process.reset(); continue; }
        std::unordered_map<std::string, std::uint32_t> have;
        { std::lock_guard l(m_); for (std::uint32_t i = 0; i < documents_.size(); ++i) if (documents_[i].live) have[keyOf(documents_[i].volumeKey, documents_[i].fileId)] = i; }
        std::vector<ContentStore::Document> todo;
        content_.forEach([&](const ContentStore::Document& d) {
            if (d.state != ContentStore::State::Indexed) return;
            const auto it = have.find(keyOf(d.volumeKey, d.fileId));
            bool current = false;
            if (it != have.end()) { std::lock_guard l(m_); current = documents_[it->second].modified == d.modified; }
            if (it != have.end() && current) have.erase(it);
            else todo.push_back(d);
        });
        exec(db_, "BEGIN");
        sqlite3_stmt* drop = nullptr;
        sqlite3_prepare_v2(db_, "DELETE FROM docs WHERE volume=?1 AND file=?2", -1, &drop, nullptr);
        for (const auto& [key, i] : have) {  // what is left is gone or outdated
            std::lock_guard l(m_);
            documents_[i].live = false;
            sqlite3_bind_text(drop, 1, documents_[i].volumeKey.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(drop, 2, static_cast<sqlite3_int64>(documents_[i].fileId));
            sqlite3_step(drop);
            sqlite3_reset(drop);
        }
        sqlite3_finalize(drop);
        exec(db_, "COMMIT");
        if (have.size() > 200) load();  // drops the dead rows from memory
        { std::lock_guard l(m_); pending_ = todo.size(); working_ = !todo.empty(); }

        if (!process || cpu != cfg.cpuPercent) { process = std::make_unique<WorkerProcess>(WorkerProcess::Limits{cfg.cpuPercent, 1024, true}, "All2itEmbed", model_); cpu = cfg.cpuPercent; }
        sqlite3_stmt* put = nullptr;
        sqlite3_prepare_v2(db_, "INSERT OR REPLACE INTO docs(volume,file,modified,vectors) VALUES(?1,?2,?3,?4)", -1, &put, nullptr);
        bool complete = true;
        for (const auto& d : todo) {
            { std::unique_lock l(m_); if (stop_ || paused_ || clearRequested_ || !config_.enabled) { complete = false; break; } }
            std::vector<Vector> vectors;
            bool ok = true;
            for (const auto& text : passages(content_.documentText(d.volumeKey, d.fileId))) {
                Vector v;
                ok = embed(*process, text, false, v, &abort_);
                if (!ok) break;
                vectors.push_back(v);
            }
            if (!ok) {
                if (abort_) { complete = false; break; }
                complete = false;
                if (++failures >= 5) {
                    log::error("semantic.failed");
                    std::lock_guard l(m_);
                    error_ = "The language model does not work on this computer";
                    break;
                }
                continue;
            }
            failures = 0;
            sqlite3_bind_text(put, 1, d.volumeKey.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(put, 2, static_cast<sqlite3_int64>(d.fileId));
            sqlite3_bind_int64(put, 3, d.modified);
            sqlite3_bind_blob(put, 4, vectors.empty() ? "" : reinterpret_cast<const char*>(vectors.data()), static_cast<int>(vectors.size() * sizeof(Vector)), SQLITE_TRANSIENT);
            sqlite3_step(put);
            sqlite3_reset(put);
            std::lock_guard l(m_);
            const auto id = static_cast<std::uint32_t>(documents_.size());
            documents_.push_back({d.volumeKey, d.fileId, d.modified, true});
            for (const auto& v : vectors) rows_.push_back({id, v});
            if (pending_) --pending_;
        }
        sqlite3_finalize(put);
        if (complete) seen = version;
    }
}

std::vector<SemanticIndex::Hit> SemanticIndex::search(const std::string& question, const std::atomic<bool>& cancel, std::size_t limit) {
    { std::lock_guard l(m_); if (!config_.enabled || !loaded_) return {}; }
    Vector q;
    {
        std::lock_guard l(askMutex_);
        if (!ask_) {
            if (!modelPresent()) return {};
            ask_ = std::make_unique<WorkerProcess>(WorkerProcess::Limits{100, 1024, false}, "All2itEmbed", model_);
        }
        lastAsked_ = Clock::now();
        if (!embed(*ask_, question, true, q, &cancel)) return {};
    }
    std::lock_guard l(m_);
    std::vector<int> best(documents_.size(), INT_MIN);
    for (const Row& r : rows_) if (documents_[r.document].live) best[r.document] = std::max(best[r.document], dot(q.data(), r.v.data()));
    std::vector<std::uint32_t> order;
    for (std::uint32_t i = 0; i < best.size(); ++i) if (best[i] != INT_MIN) order.push_back(i);
    std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) { return best[a] > best[b]; });
    std::vector<Hit> out;
    for (std::uint32_t i : order) {
        const double score = best[i] / (semantic::kScale * semantic::kScale);
        // This model gives unrelated texts about 0.75 and related ones 0.8 to 0.9, so the distance to the best counts as well.
        if (out.size() >= limit || score < 0.76 || (!out.empty() && score < out.front().score - 0.06)) break;
        out.push_back({documents_[i].volumeKey, documents_[i].fileId, score});
    }
    return out;
}

}  // namespace a2
