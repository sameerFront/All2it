#include "indexing/filesystem_scanner.h"

#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include "common/unicode.h"
#include "platform/windows/win_util.h"

namespace a2 {
namespace {
struct Work { std::wstring path; std::uint64_t id; };
constexpr std::size_t kBatch = 4096;

struct Shared {
    std::mutex m;
    std::condition_variable cv;
    std::vector<Work> stack;  // depth-first keeps the queue short
    unsigned busy = 0;
    bool stop = false;
    std::mutex sinkMutex;
    ScanStats stats;
};

class Worker {
public:
    Worker(Shared& s, const ScanOptions& o, const RecordSink& sink) : s_(s), o_(o), sink_(sink), buffer_(1 << 16) {}

    void operator()() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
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

    void failed(DWORD code) {
        if (code == ERROR_ACCESS_DENIED) { ++stats_.denied; return; }
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND || code == ERROR_DELETE_PENDING) return;  // vanished meanwhile
        ++stats_.errors;
        if (win::isVolumeGoneError(code)) {
            std::lock_guard l(s_.m);
            s_.stop = true;
            s_.stats.volumeGone = true;
        }
    }

    void list(const Work& w) {
        const win::UniqueHandle h(CreateFileW(w.path.c_str(), FILE_LIST_DIRECTORY, win::kShareAll, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
        if (!h) { failed(GetLastError()); return; }
        const std::string parent = o_.exclusions && !o_.exclusions->empty() ? displayPath(w.path) : std::string();
        while (GetFileInformationByHandleEx(h.get(), FileIdBothDirectoryInfo, buffer_.data(), static_cast<DWORD>(buffer_.size()))) {
            for (const char* p = buffer_.data();;) {
                const auto& e = *reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(p);
                const std::wstring_view name(e.FileName, e.FileNameLength / sizeof(wchar_t));
                if (name != L"." && name != L"..") entry(w, parent, e, name);
                if (!e.NextEntryOffset) break;
                p += e.NextEntryOffset;
            }
            if (o_.cancel && o_.cancel->load(std::memory_order_relaxed)) return;
        }
        if (const DWORD err = GetLastError(); err != ERROR_NO_MORE_FILES) failed(err);
    }

    static std::string displayPath(const std::wstring& p) {
        std::wstring_view v = p;
        std::wstring unc;
        if (v.starts_with(L"\\\\?\\UNC\\")) { unc = L"\\" + std::wstring(v.substr(7)); v = unc; }
        else if (v.starts_with(L"\\\\?\\")) v.remove_prefix(4);
        while (!v.empty() && v.back() == L'\\') v.remove_suffix(1);
        return toUtf8(v);
    }

    void entry(const Work& w, const std::string& parent, const FILE_ID_BOTH_DIR_INFO& e, std::wstring_view wide) {
        name_.clear();
        appendWtf8(wide, name_);
        FileRecord r;
        r.name = name_;
        r.attributes = static_cast<std::uint16_t>(e.FileAttributes & 0xFFFF);
        if (o_.exclusions && o_.exclusions->excludes(parent, name_, r.attributes)) return;
        r.id = o_.syntheticIds ? syntheticId(w.id, name_) : static_cast<std::uint64_t>(e.FileId.QuadPart);
        r.parentId = w.id;
        r.size = static_cast<std::uint64_t>(e.EndOfFile.QuadPart);
        r.created = fileTimeToSeconds(static_cast<std::uint64_t>(e.CreationTime.QuadPart));
        r.modified = fileTimeToSeconds(static_cast<std::uint64_t>(e.LastWriteTime.QuadPart));
        r.accessed = fileTimeToSeconds(static_cast<std::uint64_t>(e.LastAccessTime.QuadPart));
        batch_.add(r);
        if (r.isDirectory()) {
            ++stats_.directories;
            // Cloud placeholders (OneDrive) also carry the reparse bit but are ordinary folders; only name surrogates redirect.
            const bool redirects = (e.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(e.EaSize);
            if (!redirects) {
                std::wstring path;
                path.reserve(w.path.size() + wide.size() + 1);
                path = w.path;
                if (path.back() != L'\\') path += L'\\';
                path += wide;
                subdirs_.push_back({std::move(path), r.id});
            }
        } else {
            ++stats_.files;
        }
        if (batch_.size() >= kBatch) flush();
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
    for (unsigned char c : foldText(name)) h = (h ^ c) * 0x100000001B3ULL;
    h ^= h >> 29;
    return h ? h : 1;
}

ScanStats scanTree(const std::string& rootPath, std::uint64_t rootId, const ScanOptions& options, const RecordSink& sink) {
    Shared s;
    s.stack.push_back({win::extendedPath(toWide(rootPath)), rootId});
    unsigned n = options.threads;
    if (n == 0) n = std::clamp(std::thread::hardware_concurrency() / 2, 1u, 8u);
    std::vector<std::thread> pool;
    for (unsigned i = 0; i < n; ++i) pool.emplace_back(Worker(s, options, sink));
    for (auto& t : pool) t.join();
    // A vanished drive can also look like an endless run of "path not found", so check the root itself.
    if (GetFileAttributesW(win::extendedPath(toWide(rootPath)).c_str()) == INVALID_FILE_ATTRIBUTES) s.stats.volumeGone = true;
    return s.stats;
}

}  // namespace a2
