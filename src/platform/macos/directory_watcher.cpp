#include "platform/directory_watcher.h"

#include <CoreServices/CoreServices.h>
#include <sys/stat.h>

#include <condition_variable>
#include <mutex>

#include "platform/system.h"

namespace a2 {
namespace {
// FSEvents reports complete paths for a whole tree and keeps a history per volume, so changes made while the program was
// closed are replayed from the saved event number. It may also answer "look at the whole tree again" (dropped events).
class Watcher final : public DirectoryWatcher {
public:
    explicit Watcher(const sys::Volume& v) : root_(v.root == "/" ? std::string() : v.root), queue_(dispatch_queue_create("a2.fsevents", DISPATCH_QUEUE_SERIAL)) {
        struct stat s{};
        if (stat(root_.empty() ? "/System/Volumes/Data" : root_.c_str(), &s) != 0 && stat("/", &s) != 0) return;
        if (const CFUUIDRef u = FSEventsCopyUUIDForDevice(s.st_dev)) {
            const CFUUIDBytes b = CFUUIDGetUUIDBytes(u);
            std::uint64_t h = 0xCBF29CE484222325ULL;
            for (std::size_t i = 0; i < sizeof b; ++i) h = (h ^ reinterpret_cast<const unsigned char*>(&b)[i]) * 0x100000001B3ULL;
            journal_ = h ? h : 1;
            CFRelease(u);
        }
        next_ = delivered_ = static_cast<std::int64_t>(FSEventsGetCurrentEventId());
        start(static_cast<FSEventStreamEventId>(next_));
    }
    ~Watcher() override { halt(); dispatch_release(queue_); }
    bool ok() const { return stream_ != nullptr; }

    Checkpoint checkpoint() override { std::lock_guard l(m_); return {journal_, delivered_}; }  // only events that were handed over count as seen
    bool resume(const Checkpoint& c) override {
        if (!journal_ || c.journal != journal_ || c.next <= 0 || static_cast<FSEventStreamEventId>(c.next) > FSEventsGetCurrentEventId()) return false;
        halt();
        { std::lock_guard l(m_); pending_.clear(); lost_ = false; next_ = delivered_ = c.next; }
        return start(static_cast<FSEventStreamEventId>(c.next));
    }

    Event wait(std::chrono::milliseconds timeout, std::vector<Change>& out) override {
        bool idle;
        {
            std::unique_lock l(m_);
            cv_.wait_for(l, timeout, [&] { return lost_ || !pending_.empty(); });
            if (std::exchange(lost_, false)) { pending_.clear(); delivered_ = next_; return Event::Lost; }
            idle = pending_.empty();
            out.insert(out.end(), std::make_move_iterator(pending_.begin()), std::make_move_iterator(pending_.end()));
            pending_.clear();
            delivered_ = next_;
        }
        if (!idle) return Event::Changes;
        return sys::exists(root_) ? Event::None : Event::Gone;
    }

private:
    bool start(FSEventStreamEventId since) {
        const CFStringRef path = CFStringCreateWithFileSystemRepresentation(nullptr, root_.empty() ? "/" : root_.c_str());
        if (!path) return false;
        const CFArrayRef paths = CFArrayCreate(nullptr, reinterpret_cast<const void**>(const_cast<CFStringRef*>(&path)), 1, &kCFTypeArrayCallBacks);
        FSEventStreamContext context{0, this, nullptr, nullptr, nullptr};
        stream_ = FSEventStreamCreate(nullptr, &Watcher::callback, &context, paths, since, 0.2, kFSEventStreamCreateFlagFileEvents | kFSEventStreamCreateFlagWatchRoot);
        CFRelease(paths);
        CFRelease(path);
        if (!stream_) return false;
        FSEventStreamSetDispatchQueue(stream_, queue_);
        if (FSEventStreamStart(stream_)) return true;
        halt();
        return false;
    }
    void halt() {
        if (!stream_) return;
        FSEventStreamStop(stream_);
        FSEventStreamInvalidate(stream_);
        FSEventStreamRelease(stream_);
        stream_ = nullptr;
        dispatch_sync(queue_, ^{});  // a callback that is already running must end first
    }
    static void callback(ConstFSEventStreamRef, void* self, size_t n, void* paths, const FSEventStreamEventFlags* flags, const FSEventStreamEventId* ids) {
        static_cast<Watcher*>(self)->received(n, static_cast<char**>(paths), flags, ids);
    }
    void received(size_t n, char** paths, const FSEventStreamEventFlags* flags, const FSEventStreamEventId* ids) {
        {
            std::lock_guard l(m_);
            for (size_t i = 0; i < n; ++i) {
                const auto f = flags[i];
                if (f & (kFSEventStreamEventFlagMustScanSubDirs | kFSEventStreamEventFlagUserDropped | kFSEventStreamEventFlagKernelDropped | kFSEventStreamEventFlagEventIdsWrapped)) lost_ = true;
                if (ids[i] && !(f & kFSEventStreamEventFlagRootChanged)) next_ = std::max(next_, static_cast<std::int64_t>(ids[i]));
                if (f & (kFSEventStreamEventFlagHistoryDone | kFSEventStreamEventFlagRootChanged | kFSEventStreamEventFlagMount | kFSEventStreamEventFlagUnmount)) continue;
                std::string p = paths[i];
                while (p.size() > 1 && p.back() == '/') p.pop_back();
                if (p.size() <= root_.size() + 1 || p.compare(0, root_.size(), root_) != 0 || p[root_.size()] != '/') continue;
                const bool appeared = (f & kFSEventStreamEventFlagItemIsDir) && (f & (kFSEventStreamEventFlagItemCreated | kFSEventStreamEventFlagItemRenamed));
                if (pending_.size() >= kMostPending) { lost_ = true; break; }
                pending_.push_back({0, p.substr(root_.size() + 1), appeared});
            }
        }
        cv_.notify_all();
    }

    static constexpr std::size_t kMostPending = 500'000;
    std::string root_;
    dispatch_queue_t queue_;
    FSEventStreamRef stream_ = nullptr;
    std::mutex m_;
    std::condition_variable cv_;
    std::vector<Change> pending_;
    std::uint64_t journal_ = 0;
    std::int64_t next_ = 0, delivered_ = 0;
    bool lost_ = false;
};
}  // namespace

std::unique_ptr<DirectoryWatcher> DirectoryWatcher::create(const sys::Volume& v) {
    auto w = std::make_unique<Watcher>(v);
    if (!w->ok()) return nullptr;
    return w;
}

}  // namespace a2
