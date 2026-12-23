#include "content/content_store.h"

#ifdef _WIN32
// The SDK's SQLite header only compiles when targeting its newest version. Every function used here exists since Windows 10 1809.
#undef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000010
#include <windows.h>
#include <winsqlite/winsqlite3.h>
#else
#include <sqlite3.h>

#include <QChar>
#endif

#include <fstream>

#include "common/log.h"
#include "common/unicode.h"
#include "platform/system.h"

namespace a2 {
namespace {

// ---------------------------------------------------------------- tokenizer
// Splits text the same way names are folded: case, Arabic letter forms, composed characters. Ideographs have no spaces
// between words, so each one is its own token and a query of several becomes a phrase.
bool ideograph(char32_t c) { return (c >= 0x3040 && c <= 0x30FF) || (c >= 0x3400 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0x20000 && c <= 0x3FFFF); }
bool wordChar(char32_t c) {
    if (c < 0x80) return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
    if (c > 0xFFFF) return true;
#ifndef _WIN32
    return QChar::isLetterOrNumber(c) || QChar::isMark(c) || c == 0x0640;  // the last one is the Arabic tatweel
#else
    const auto w = static_cast<wchar_t>(c);
    WORD t1 = 0, t3 = 0;
    GetStringTypeW(CT_CTYPE1, &w, 1, &t1);
    if (t1 & (C1_ALPHA | C1_DIGIT)) return true;
    GetStringTypeW(CT_CTYPE3, &w, 1, &t3);
    return (t3 & (C3_NONSPACING | C3_DIACRITIC | C3_VOWELMARK | C3_KASHIDA)) != 0;
#endif
}
template <class F> int tokenize(const char* text, int n, F&& emit) {
    const char* const end = text + n;
    const char* p = text;
    std::string folded;
    while (p < end) {
        const char* start = p;
        char32_t c = nextCodePoint(p, end);
        if (!wordChar(c) && !ideograph(c)) continue;
        if (!ideograph(c)) {
            for (const char* q = p; q < end; p = q) {
                c = nextCodePoint(q, end);
                if (!wordChar(c) || ideograph(c)) break;
            }
        }
        folded = foldText(std::string_view(start, static_cast<std::size_t>(p - start)));
        if (folded.size() > 400) folded.resize(400);
        if (const int rc = emit(folded, static_cast<int>(start - text), static_cast<int>(p - text)); rc != SQLITE_OK) return rc;
    }
    return SQLITE_OK;
}
int tokCreate(void*, const char**, int, Fts5Tokenizer** out) { static int dummy; *out = reinterpret_cast<Fts5Tokenizer*>(&dummy); return SQLITE_OK; }
void tokDelete(Fts5Tokenizer*) {}
int tokRun(Fts5Tokenizer*, void* ctx, int, const char* text, int n, int (*token)(void*, int, const char*, int, int, int)) {
    try {
        return tokenize(text, n, [&](const std::string& t, int a, int b) { return token(ctx, 0, t.data(), static_cast<int>(t.size()), a, b); });
    } catch (const std::bad_alloc&) {
        return SQLITE_NOMEM;
    }
}
bool registerTokenizer(sqlite3* db) {
    fts5_api* api = nullptr;
    sqlite3_stmt* s = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT fts5(?1)", -1, &s, nullptr) == SQLITE_OK) { sqlite3_bind_pointer(s, 1, &api, "fts5_api_ptr", nullptr); sqlite3_step(s); }
    sqlite3_finalize(s);
    fts5_tokenizer t{&tokCreate, &tokDelete, &tokRun};
    return api && api->xCreateTokenizer(api, "a2", nullptr, &t, nullptr) == SQLITE_OK;
}

// ---------------------------------------------------------------- small RAII helpers
class Statement {
public:
    Statement(sqlite3* db, const char* sql) { sqlite3_prepare_v2(db, sql, -1, &s_, nullptr); }
    ~Statement() { sqlite3_finalize(s_); }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    Statement& bind(int i, const std::string& v) { sqlite3_bind_text(s_, i, v.data(), static_cast<int>(v.size()), SQLITE_TRANSIENT); return *this; }
    Statement& bind(int i, std::int64_t v) { sqlite3_bind_int64(s_, i, v); return *this; }
    int step() { return s_ ? sqlite3_step(s_) : SQLITE_ERROR; }
    bool row() { return step() == SQLITE_ROW; }
    bool done() { const bool ok = step() == SQLITE_DONE; sqlite3_reset(s_); return ok; }
    std::int64_t integer(int c) { return sqlite3_column_int64(s_, c); }
    std::string text(int c) {
        const auto* p = reinterpret_cast<const char*>(sqlite3_column_text(s_, c));
        return p ? std::string(p, static_cast<std::size_t>(sqlite3_column_bytes(s_, c))) : std::string();
    }

private:
    sqlite3_stmt* s_ = nullptr;
};
bool run(sqlite3* db, const char* sql) { return sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK; }
}  // namespace

ContentStore::~ContentStore() {
    sqlite3_close(read_);
    sqlite3_close(write_);
}

bool ContentStore::connect(std::string* error) {
    const std::string name = sys::fromPath(file_);
    const auto fail = [&](sqlite3* db) {
        if (error) *error = db ? sqlite3_errmsg(db) : "out of memory";
        sqlite3_close(read_);
        sqlite3_close(write_);
        read_ = write_ = nullptr;
        return false;
    };
    if (sqlite3_open_v2(name.c_str(), &write_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) != SQLITE_OK) return fail(write_);
    sqlite3_busy_timeout(write_, 5000);
    if (!run(write_, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA temp_store=MEMORY; PRAGMA cache_size=-16000; PRAGMA journal_size_limit=33554432;") || !registerTokenizer(write_)) return fail(write_);
    // A full check reads the whole file, so large databases rely on SQLite's own page checks plus the marker set on errors.
    if (fileBytes() < (32u << 20)) {
        Statement check(write_, "PRAGMA quick_check(1)");
        if (!check.row() || check.text(0) != "ok") return fail(write_);
    }
    int version = 0;
    { Statement v(write_, "PRAGMA user_version"); if (v.row()) version = static_cast<int>(v.integer(0)); }
    if (version != 0 && version != kSchemaVersion) return fail(write_);  // another version: rebuilt by open()
    if (!run(write_, "CREATE TABLE IF NOT EXISTS volumes(id INTEGER PRIMARY KEY, key TEXT NOT NULL UNIQUE);"
                     "CREATE TABLE IF NOT EXISTS docs(id INTEGER PRIMARY KEY, volume INTEGER NOT NULL, file INTEGER NOT NULL, modified INTEGER NOT NULL, size INTEGER NOT NULL, state INTEGER NOT NULL,"
                     " reason INTEGER NOT NULL, attempts INTEGER NOT NULL, truncated INTEGER NOT NULL, chars INTEGER NOT NULL, UNIQUE(volume, file));"
                     "CREATE VIRTUAL TABLE IF NOT EXISTS body USING fts5(text, tokenize='a2');"
                     "PRAGMA user_version=1;"))
        return fail(write_);
    if (sqlite3_open_v2(name.c_str(), &read_, SQLITE_OPEN_READWRITE, nullptr) != SQLITE_OK || !registerTokenizer(read_)) return fail(read_);
    sqlite3_busy_timeout(read_, 2000);
    run(read_, "PRAGMA query_only=1; PRAGMA cache_size=-8000;");
    return true;
}

std::unique_ptr<ContentStore> ContentStore::open(const std::filesystem::path& file, std::string* error) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::unique_ptr<ContentStore> s(new ContentStore(file));
    auto marker = file;
    marker += ".rebuild";
    const bool damaged = std::filesystem::remove(marker, ec);
    if (!damaged && s->connect(error)) return s;
    // The database only mirrors files on disk, so a damaged one is replaced and filled again.
    log::warn("content.rebuild");
    for (const char* suffix : {"", "-wal", "-shm"}) { auto p = file; p += suffix; std::filesystem::remove(p, ec); }
    if (s->connect(error)) return s;
    return nullptr;
}

bool ContentStore::write(const std::vector<Document>& batch) {
    std::lock_guard l(writeMutex_);
    if (batch.empty()) return true;
    if (!run(write_, "BEGIN IMMEDIATE")) return false;
    bool ok = true;
    {
        Statement vol(write_, "INSERT OR IGNORE INTO volumes(key) VALUES(?1)");
        Statement old(write_, "DELETE FROM body WHERE rowid=(SELECT id FROM docs WHERE volume=(SELECT id FROM volumes WHERE key=?1) AND file=?2)");
        Statement doc(write_, "INSERT INTO docs(volume,file,modified,size,state,reason,attempts,truncated,chars) VALUES((SELECT id FROM volumes WHERE key=?1),?2,?3,?4,?5,?6,?7,?8,?9)"
                              " ON CONFLICT(volume,file) DO UPDATE SET modified=?3,size=?4,state=?5,reason=?6,attempts=?7,truncated=?8,chars=?9");
        Statement body(write_, "INSERT INTO body(rowid,text) SELECT id,?3 FROM docs WHERE volume=(SELECT id FROM volumes WHERE key=?1) AND file=?2");
        for (const auto& d : batch) {
            const auto id = static_cast<std::int64_t>(d.fileId);
            ok = ok && vol.bind(1, d.volumeKey).done() && old.bind(1, d.volumeKey).bind(2, id).done() &&
                 doc.bind(1, d.volumeKey).bind(2, id).bind(3, std::int64_t{d.modified}).bind(4, static_cast<std::int64_t>(d.size)).bind(5, static_cast<std::int64_t>(d.state))
                     .bind(6, std::int64_t{d.reason}).bind(7, std::int64_t{d.attempts}).bind(8, std::int64_t{d.truncated}).bind(9, static_cast<std::int64_t>(d.text.size())).done();
            if (ok && d.state == State::Indexed) ok = body.bind(1, d.volumeKey).bind(2, id).bind(3, d.text).done();
        }
    }
    if (ok) ok = run(write_, "COMMIT");
    ++version_;
    if (!ok) {
        const int code = sqlite3_errcode(write_);
        log::error("content.write_failed", {{"code", code}});
        run(write_, "ROLLBACK");
        if (code == SQLITE_CORRUPT || code == SQLITE_NOTADB) {  // rebuilt at the next start
            auto marker = file_;
            marker += ".rebuild";
            std::ofstream(marker) << "1";
        }
    }
    return ok;
}

bool ContentStore::remove(const std::vector<std::pair<std::string, std::uint64_t>>& files) {
    std::lock_guard l(writeMutex_);
    if (files.empty()) return true;
    if (!run(write_, "BEGIN IMMEDIATE")) return false;
    bool ok = true;
    {
        Statement body(write_, "DELETE FROM body WHERE rowid=(SELECT id FROM docs WHERE volume=(SELECT id FROM volumes WHERE key=?1) AND file=?2)");
        Statement doc(write_, "DELETE FROM docs WHERE volume=(SELECT id FROM volumes WHERE key=?1) AND file=?2");
        for (const auto& [key, id] : files) {
            ok = ok && body.bind(1, key).bind(2, static_cast<std::int64_t>(id)).done();
            ok = ok && doc.bind(1, key).bind(2, static_cast<std::int64_t>(id)).done();
        }
    }
    if (ok) ok = run(write_, "COMMIT");
    ++version_;
    if (!ok) run(write_, "ROLLBACK");
    return ok;
}

bool ContentStore::clear() {
    std::scoped_lock l(writeMutex_, readMutex_);
    ++version_;
    return run(write_, "BEGIN; DROP TABLE body; DELETE FROM docs; DELETE FROM volumes; CREATE VIRTUAL TABLE body USING fts5(text, tokenize='a2'); COMMIT;") && run(write_, "VACUUM; PRAGMA wal_checkpoint(TRUNCATE);");
}

void ContentStore::forEach(const std::function<void(const Document&)>& f) {
    std::lock_guard l(writeMutex_);
    Statement s(write_, "SELECT v.key,d.file,d.modified,d.size,d.state,d.reason,d.attempts,d.truncated FROM docs d JOIN volumes v ON v.id=d.volume");
    Document d;
    while (s.row()) {
        d.volumeKey = s.text(0);
        d.fileId = static_cast<std::uint64_t>(s.integer(1));
        d.modified = static_cast<std::uint32_t>(s.integer(2));
        d.size = static_cast<std::uint64_t>(s.integer(3));
        d.state = static_cast<State>(s.integer(4));
        d.reason = static_cast<std::uint32_t>(s.integer(5));
        d.attempts = static_cast<std::uint32_t>(s.integer(6));
        d.truncated = s.integer(7) != 0;
        f(d);
    }
}

std::string ContentStore::matchExpression(const std::string& words, bool phrase) {
    std::vector<std::string> t;
    tokenize(words.data(), static_cast<int>(std::min<std::size_t>(words.size(), 4096)), [&](const std::string& w, int, int) { if (t.size() < 64) t.push_back(w); return SQLITE_OK; });
    std::string q;
    bool previousIdeograph = false;
    for (std::size_t i = 0; i < t.size(); ++i) {
        const char* p = t[i].data();
        const bool ideo = ideograph(nextCodePoint(p, p + t[i].size()));
        const bool joined = i && (phrase || (ideo && previousIdeograph));
        if (i) q += joined ? " + " : " AND ";
        q += '"' + t[i] + '"';  // tokens never contain quotes
        previousIdeograph = ideo;
    }
    if (!q.empty() && !phrase && !previousIdeograph) q += " *";
    return q;
}

std::vector<ContentStore::Hit> ContentStore::search(const std::string& words, bool phrase, const std::atomic<bool>& cancel, std::size_t limit) {
    std::vector<Hit> out;
    const std::string q = matchExpression(words, phrase);
    if (q.empty()) return out;
    std::lock_guard l(readMutex_);
    sqlite3_progress_handler(read_, 1000, [](void* c) { return static_cast<const std::atomic<bool>*>(c)->load() ? 1 : 0; }, const_cast<std::atomic<bool>*>(&cancel));
    {
        Statement s(read_, "SELECT v.key,d.file FROM body b JOIN docs d ON d.id=b.rowid JOIN volumes v ON v.id=d.volume WHERE body MATCH ?1 LIMIT ?2");
        s.bind(1, q).bind(2, static_cast<std::int64_t>(limit));
        while (s.row()) out.push_back({s.text(0), static_cast<std::uint64_t>(s.integer(1))});
    }
    sqlite3_progress_handler(read_, 0, nullptr, nullptr);
    return out;
}

ContentStore::Snippet ContentStore::snippet(const std::string& key, std::uint64_t id, const std::string& words, bool phrase) {
    Snippet r;
    const std::string q = matchExpression(words, phrase);
    if (q.empty()) return r;
    std::lock_guard l(readMutex_);
    Statement s(read_, "SELECT snippet(body,0,char(2),char(3),'…',24) FROM body WHERE body MATCH ?1 AND rowid=(SELECT d.id FROM docs d JOIN volumes v ON v.id=d.volume WHERE v.key=?2 AND d.file=?3)");
    s.bind(1, q).bind(2, key).bind(3, static_cast<std::int64_t>(id));
    if (s.row()) { r.text = s.text(0); r.found = true; }
    return r;
}

std::string ContentStore::documentText(const std::string& key, std::uint64_t id) {
    std::lock_guard l(readMutex_);
    Statement s(read_, "SELECT text FROM body WHERE rowid=(SELECT d.id FROM docs d JOIN volumes v ON v.id=d.volume WHERE v.key=?1 AND d.file=?2)");
    s.bind(1, key).bind(2, static_cast<std::int64_t>(id));
    return s.row() ? s.text(0) : std::string();
}

ContentStore::Stats ContentStore::stats() {
    std::lock_guard l(readMutex_);
    Stats r;
    Statement s(read_, "SELECT sum(state=0),sum(state!=0),sum(chars) FROM docs");
    if (s.row()) { r.indexed = static_cast<std::uint64_t>(s.integer(0)); r.failed = static_cast<std::uint64_t>(s.integer(1)); r.textBytes = static_cast<std::uint64_t>(s.integer(2)); }
    return r;
}

std::uintmax_t ContentStore::fileBytes() const {
    std::uintmax_t n = 0;
    for (const char* suffix : {"", "-wal"}) {
        auto p = file_;
        p += suffix;
        std::error_code ec;
        const auto s = std::filesystem::file_size(p, ec);
        if (!ec) n += s;
    }
    return n;
}

}  // namespace a2
