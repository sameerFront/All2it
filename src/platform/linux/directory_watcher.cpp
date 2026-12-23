#include "platform/directory_watcher.h"

#include <poll.h>
#include <sys/inotify.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <mutex>

#include "platform/system.h"

namespace a2 {
namespace {
// inotify: one watch per directory. The kernel numbers watches upwards, so a plain vector maps them to directory ids.
// A directory that moves keeps its watch; re-reading it at its new place announces it again and updates the id.
class Watcher final : public DirectoryWatcher {
public:
    explicit Watcher(const sys::Volume& v) : fd_(inotify_init1(IN_NONBLOCK | IN_CLOEXEC)), root_(v.root) {}
    ~Watcher() override { if (fd_ >= 0) ::close(fd_); }
    bool ok() const { return fd_ >= 0; }

    void addDirectory(const std::string& path, std::uint64_t id) override {
        constexpr std::uint32_t mask = IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE | IN_ATTRIB | IN_ONLYDIR | IN_DONT_FOLLOW | IN_EXCL_UNLINK;
        if (full_.load(std::memory_order_relaxed)) return;
        // The lock also covers the call, or an event could arrive before its watch is known.
        std::lock_guard l(m_);
        const int wd = inotify_add_watch(fd_, path.empty() ? "/" : path.c_str(), mask);
        if (wd < 0) {
            if (errno == ENOSPC || errno == ENOMEM) full_ = true;
            return;
        }
        if (static_cast<std::size_t>(wd) >= ids_.size()) ids_.resize(static_cast<std::size_t>(wd) + 1024);
        ids_[static_cast<std::size_t>(wd)] = id;
    }

    Event wait(std::chrono::milliseconds timeout, std::vector<Change>& out) override {
        pollfd p{fd_, POLLIN, 0};
        if (poll(&p, 1, static_cast<int>(timeout.count())) <= 0) return sys::exists(root_) ? Event::None : Event::Gone;
        alignas(inotify_event) char buf[64 << 10];
        bool lost = false, gone = false;
        // One pass over what has queued up; the rest follows with the next call.
        const ssize_t n = ::read(fd_, buf, sizeof buf);
        std::lock_guard l(m_);
        for (ssize_t at = 0; at + static_cast<ssize_t>(sizeof(inotify_event)) <= n;) {
            const auto& e = *reinterpret_cast<const inotify_event*>(buf + at);
            at += static_cast<ssize_t>(sizeof(inotify_event) + e.len);
            if (e.mask & IN_Q_OVERFLOW) { lost = true; continue; }
            if (e.mask & IN_UNMOUNT) gone = true;
            const auto wd = static_cast<std::size_t>(e.wd);
            if (wd >= ids_.size()) continue;
            if (e.mask & IN_IGNORED) { ids_[wd] = 0; continue; }
            if (e.len == 0 || ids_[wd] == 0) continue;  // about the watched directory itself; its parent reports that too
            out.push_back({ids_[wd], e.name, (e.mask & IN_ISDIR) && (e.mask & (IN_CREATE | IN_MOVED_TO))});
        }
        return gone ? Event::Gone : lost ? Event::Lost : out.empty() ? Event::None : Event::Changes;
    }

    std::string limitation() const override {
        return full_ ? "Linux limits how many folders can be watched, so some changes appear only after the next scan. Raise fs.inotify.max_user_watches to fix this" : std::string();
    }

private:
    int fd_;
    std::string root_;
    std::mutex m_;
    std::vector<std::uint64_t> ids_;
    std::atomic<bool> full_{false};
};
}  // namespace

std::unique_ptr<DirectoryWatcher> DirectoryWatcher::create(const sys::Volume& v) {
    auto w = std::make_unique<Watcher>(v);
    if (!w->ok()) return nullptr;
    return w;
}

}  // namespace a2
