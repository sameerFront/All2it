#include "platform/directory_watcher.h"

#include "common/unicode.h"
#include "platform/windows/win_util.h"

namespace a2 {
namespace {
class Watcher final : public DirectoryWatcher {
public:
    explicit Watcher(const sys::Volume& v)
        : root_(win::extendedPath(toWide(v.root))), buf_(v.network ? 16 << 10 : 64 << 10),  // SMB rejects buffers above 64 KB
          dir_(CreateFileW(root_.c_str(), FILE_LIST_DIRECTORY, win::kShareAll, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr)),
          event_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
        ov_.hEvent = event_.get();
        armed_ = dir_ && arm();
    }
    ~Watcher() override {
        DWORD n = 0;
        if (armed_ && (CancelIoEx(dir_.get(), &ov_) || GetLastError() != ERROR_NOT_FOUND)) GetOverlappedResult(dir_.get(), &ov_, &n, TRUE);
    }
    bool ok() const { return armed_; }

    Event wait(std::chrono::milliseconds timeout, std::vector<Change>& out) override {
        if (!armed_) { Sleep(static_cast<DWORD>(timeout.count())); return alive() ? Event::Lost : Event::Gone; }
        if (WaitForSingleObject(event_.get(), static_cast<DWORD>(timeout.count())) != WAIT_OBJECT_0) return alive() ? Event::None : Event::Gone;
        DWORD bytes = 0;
        armed_ = false;
        if (!GetOverlappedResult(dir_.get(), &ov_, &bytes, FALSE)) return alive() ? Event::Lost : Event::Gone;
        for (const char* p = reinterpret_cast<const char*>(buf_.data()); bytes;) {
            const auto& n = *reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(p);
            // Only the folder itself is reported when one is moved here, so its contents have to be read. Files ignore the flag.
            const bool appeared = n.Action == FILE_ACTION_ADDED || n.Action == FILE_ACTION_RENAMED_NEW_NAME;
            out.push_back({0, toUtf8(std::wstring_view(n.FileName, n.FileNameLength / sizeof(wchar_t))), appeared});
            if (!n.NextEntryOffset) break;
            p += n.NextEntryOffset;
        }
        armed_ = arm();
        if (!armed_) return alive() ? Event::Lost : Event::Gone;
        return bytes ? Event::Changes : Event::Lost;  // zero bytes: too many changes at once
    }

private:
    bool arm() {
        constexpr DWORD filter = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_ATTRIBUTES | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE;
        ResetEvent(event_.get());
        return ReadDirectoryChangesW(dir_.get(), buf_.data(), static_cast<DWORD>(buf_.size() * sizeof(DWORD)), TRUE, filter, nullptr, &ov_, nullptr) != 0;
    }
    bool alive() {  // asked at most every two seconds
        const auto now = std::chrono::steady_clock::now();
        if (now - checked_ > std::chrono::seconds(2)) { checked_ = now; alive_ = GetFileAttributesW(root_.c_str()) != INVALID_FILE_ATTRIBUTES; }
        return alive_;
    }
    std::wstring root_;
    std::vector<DWORD> buf_;
    win::UniqueHandle dir_, event_;
    OVERLAPPED ov_{};
    bool armed_ = false, alive_ = true;
    std::chrono::steady_clock::time_point checked_ = std::chrono::steady_clock::now();
};
}  // namespace

std::unique_ptr<DirectoryWatcher> DirectoryWatcher::create(const sys::Volume& v) {
    auto w = std::make_unique<Watcher>(v);
    if (!w->ok()) return nullptr;
    return w;
}

}  // namespace a2
