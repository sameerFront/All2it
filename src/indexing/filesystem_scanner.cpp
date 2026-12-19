#include "indexing/filesystem_scanner.h"

#include <algorithm>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <vector>

#include "common/unicode.h"
#include "platform/system.h"

#ifdef _WIN32
#include "platform/windows/win_util.h"
#else
#include <dirent.h>
#include <unistd.h>

#include <cerrno>

#include "platform/posix/mounts.h"
#include "platform/posix/stat_record.h"
#endif

namespace a2 {
namespace {
// ---------------------------------------------------------------- reading one directory
using Native = std::filesystem::path::string_type;
using NativeView = std::basic_string_view<Native::value_type>;
constexpr auto kNativeSep = std::filesystem::path::preferred_separator;

#ifdef _WIN32
bool isDenied(unsigned e) { return e == ERROR_ACCESS_DENIED; }
bool isMissing(unsigned e) { return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND || e == ERROR_DELETE_PENDING; }
void appendName(NativeView n, std::string& out) { appendWtf8(n, out); }
Native nativePath(const std::string& p) { return win::extendedPath(toWide(p)); }
std::string displayPath(const Native& p) {
    std::wstring_view v = p;
    std::wstring unc;
    if (v.starts_with(L"\\\\?\\UNC\\")) { unc = L"\\" + std::wstring(v.substr(7)); v = unc; }
    else if (v.starts_with(L"\\\\?\\")) v.remove_prefix(4);
    while (!v.empty() && v.back() == L'\\') v.remove_suffix(1);
    return toUtf8(v);
}

// Calls entry(record, name, descend) for everything in `dir`. Returns 0 or the error code of the system.
template <class F> unsigned listDirectory(const Native& dir, std::vector<char>& buffer, F&& entry, const std::atomic<bool>* cancel) {
    const win::UniqueHandle h(CreateFileW(dir.c_str(), FILE_LIST_DIRECTORY, win::kShareAll, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (!h) return GetLastError();
    while (GetFileInformationByHandleEx(h.get(), FileIdBothDirectoryInfo, buffer.data(), static_cast<DWORD>(buffer.size()))) {
        for (const char* p = buffer.data();;) {
            const auto& e = *reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(p);
            const std::wstring_view name(e.FileName, e.FileNameLength / sizeof(wchar_t));
            if (name != L"." && name != L"..") {
                FileRecord r;
                r.attributes = static_cast<std::uint16_t>(e.FileAttributes & 0xFFFF);
                r.id = static_cast<std::uint64_t>(e.FileId.QuadPart);
                r.size = static_cast<std::uint64_t>(e.EndOfFile.QuadPart);
                r.created = fileTimeToSeconds(static_cast<std::uint64_t>(e.CreationTime.QuadPart));
                r.modified = fileTimeToSeconds(static_cast<std::uint64_t>(e.LastWriteTime.QuadPart));
                r.accessed = fileTimeToSeconds(static_cast<std::uint64_t>(e.LastAccessTime.QuadPart));
                // Cloud placeholders (OneDrive) also carry the reparse bit but are ordinary folders; only name surrogates redirect.
                entry(r, name, !((e.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(e.EaSize)));
            }
            if (!e.NextEntryOffset) break;
            p += e.NextEntryOffset;
        }
        if (cancel && cancel->load(std::memory_order_relaxed)) return 0;
    }
    const DWORD err = GetLastError();
    return err == ERROR_NO_MORE_FILES ? 0 : err;
}
#else
bool isDenied(unsigned e) { return e == EACCES || e == EPERM; }
bool isMissing(unsigned e) { return e == ENOENT || e == ENOTDIR || e == ELOOP; }
void appendName(NativeView n, std::string& out) { out += n; }
Native nativePath(const std::string& p) { return p == "/" ? std::string() : p; }
std::string displayPath(const Native& p) { return p; }

template <class F> unsigned listDirectory(const Native& dir, std::vector<char>&, F&& entry, const std::atomic<bool>* cancel) {
    const int fd = ::open(dir.empty() ? "/" : dir.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return static_cast<unsigned>(errno);
    DIR* d = fdopendir(fd);
    if (!d) { const int e = errno; ::close(fd); return static_cast<unsigned>(e); }
    unsigned err = 0;
    for (;;) {
        errno = 0;
        const dirent* e = readdir(d);
        if (!e) { err = static_cast<unsigned>(errno); break; }
        const std::string_view name = e->d_name;
        if (name == "." || name == "..") continue;
        FileRecord r;
        if (!posix::describe(fd, e->d_name, name, r)) {
            if (errno == ENOENT) continue;
            r = {};  // listed but not readable: still worth finding by name
            if (e->d_type == DT_DIR) r.attributes = attr::Directory;
            if (name.front() == '.') r.attributes |= attr::Hidden;
        }
        entry(r, name, true);  // links are not directories here, so they are never followed
        if (cancel && cancel->load(std::memory_order_relaxed)) break;
    }
    closedir(d);
    return err;
}
#endif

// ---------------------------------------------------------------- the walk
struct Work { Native path; std::uint64_t id; };
constexpr std::size_t kBatch = 4096;

struct Shared {
    std::mutex m;
    std::condition_variable cv;
    std::vector<Work> stack;  // depth-first keeps the queue short
    unsigned busy = 0;
    bool stop = false;
    std::mutex sinkMutex;
    ScanStats stats;
    std::unordered_set<Native> mountPoints;  // Linux and macOS
};

class Worker {
public:
    Worker(Shared& s, const ScanOptions& o, const RecordSink& sink) : s_(s), o_(o), sink_(sink), buffer_(1 << 16) {}

    void operator()() {
        sys::lowerThreadPriority();
        Work w;
        while (take(w)) {
            subdirs_.clear();
            list(w);
            {
                std::lock_guard l(s_.m);
                for (auto& d : subdirs_) s_.stack.push_back(std::move(d));
                --s_.busy;
            }
            s_.cv.notify_all();
        }
        flush();
        std::lock_guard l(s_.m);
        s_.stats.files += stats_.files;
        s_.stats.directories += stats_.directories;
        s_.stats.denied += stats_.denied;
        s_.stats.errors += stats_.errors;
    }

private:
    bool take(Work& w) {
        std::unique_lock l(s_.m);
        s_.cv.wait(l, [&] { return s_.stop || !s_.stack.empty() || s_.busy == 0; });
        if (o_.cancel && o_.cancel->load(std::memory_order_relaxed)) { s_.stop = true; s_.stats.cancelled = true; s_.cv.notify_all(); }
        if (s_.stop || s_.stack.empty()) return false;
        w = std::move(s_.stack.back());
        s_.stack.pop_back();
        ++s_.busy;
        return true;
    }

    void failed(unsigned code) {
        if (isDenied(code)) { ++stats_.denied; return; }
        if (isMissing(code)) return;  // vanished meanwhile
        ++stats_.errors;
        if (sys::isVolumeGoneError(code)) {
            std::lock_guard l(s_.m);
            s_.stop = true;
            s_.stats.volumeGone = true;
        }
    }

    void list(const Work& w) {
        const bool rules = o_.exclusions && !o_.exclusions->empty();
        const std::string parent = rules || o_.onDirectory ? displayPath(w.path) : std::string();
        if (o_.onDirectory) o_.onDirectory(parent, w.id);  // before listing, so that nothing can change unnoticed in between
        const unsigned err = listDirectory(w.path, buffer_, [&](FileRecord& r, NativeView native, bool descend) {
            name_.clear();
            appendName(native, name_);
            r.name = name_;
            if (rules && o_.exclusions->excludes(parent, name_, r.attributes)) return;
            if (o_.syntheticIds) r.id = syntheticId(w.id, name_);
            r.parentId = w.id;
            batch_.add(r);
            if (r.isDirectory()) {
                ++stats_.directories;
                if (descend) {
                    Native path;
                    path.reserve(w.path.size() + native.size() + 1);
                    path = w.path;
                    if (path.empty() || path.back() != kNativeSep) path += kNativeSep;
                    path += native;
                    if (!s_.mountPoints.contains(path)) subdirs_.push_back({std::move(path), r.id});  // other file systems are volumes of their own
                }
            } else {
                ++stats_.files;
            }
            if (batch_.size() >= kBatch) flush();
        }, o_.cancel);
        if (err) failed(err);
    }

    void flush() {
        if (batch_.empty()) return;
        if (o_.progress) o_.progress->fetch_add(batch_.size(), std::memory_order_relaxed);
        {
            std::lock_guard l(s_.sinkMutex);
            sink_(batch_);
        }
        batch_.clear();
    }

    Shared& s_;
    const ScanOptions& o_;
    const RecordSink& sink_;
    std::vector<char> buffer_;
    std::vector<Work> subdirs_;
    std::string name_;
    RecordBatch batch_;
    ScanStats stats_;
};
}  // namespace

std::uint64_t syntheticId(std::uint64_t parentId, std::string_view name) {
    std::uint64_t h = 0xCBF29CE484222325ULL ^ parentId;
    #ifdef _WIN32
    const std::string key = foldText(name);
#else
    const std::string_view key = name;  // names that differ only in case are different files
#endif
    for (const char ch : key) { const auto c = static_cast<unsigned char>(ch); h = (h ^ c) * 0x100000001B3ULL; }
    h ^= h >> 29;
    return h ? h : 1;
}

ScanStats scanTree(const std::string& rootPath, std::uint64_t rootId, const ScanOptions& options, const RecordSink& sink) {
    Shared s;
    s.stack.push_back({nativePath(rootPath), rootId});
#ifndef _WIN32
    for (auto& m : posix::mounts()) if (m.point != rootPath) s.mountPoints.insert(std::move(m.point));
#endif
    unsigned n = options.threads;
    if (n == 0) n = std::clamp(std::thread::hardware_concurrency() / 2, 1u, 8u);
    std::vector<std::thread> pool;
    for (unsigned i = 0; i < n; ++i) pool.emplace_back(Worker(s, options, sink));
    for (auto& t : pool) t.join();
    // A vanished drive can also look like an endless run of "path not found", so check the root itself.
    if (!sys::exists(rootPath)) s.stats.volumeGone = true;
    return s.stats;
}

}  // namespace a2
