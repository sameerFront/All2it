#include "platform/system.h"

#include <fcntl.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

#include "platform/posix/stat_record.h"
#ifdef __linux__
#include <sys/syscall.h>
#endif

namespace a2::sys {

std::filesystem::path toPath(std::string_view p) { return std::filesystem::path(std::string(p)); }
std::string fromPath(const std::filesystem::path& p) { return p.native(); }
unsigned lastError() { return static_cast<unsigned>(errno); }
std::string errorText(unsigned code) { return std::strerror(static_cast<int>(code)); }
bool isVolumeGoneError(unsigned c) {
    return c == ENODEV || c == ENXIO || c == ESTALE || c == EHOSTDOWN || c == EHOSTUNREACH || c == ENOTCONN || c == ETIMEDOUT;
}

void setThreadName(const char* name) {
#ifdef __APPLE__
    pthread_setname_np(name);
#else
    pthread_setname_np(pthread_self(), std::string(name).substr(0, 15).c_str());
#endif
}
void lowerThreadPriority() {
#ifdef __APPLE__
    pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
#else
    setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 5);  // Linux applies it to the one thread
#endif
}
void keepThreadFast() {}
FullSpeed::FullSpeed() = default;
FullSpeed::~FullSpeed() = default;

File File::openRead(const std::filesystem::path& p) {
    File f;
    f.h_ = ::open(p.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);  // never hang on a named pipe
    if (!f.isOpen()) f.error_ = lastError();
    return f;
}
File File::create(const std::filesystem::path& p) {
    File f;
    f.h_ = ::open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (!f.isOpen()) f.error_ = lastError();
    return f;
}
std::uint64_t File::size() const {
    struct stat s{};
    return isOpen() && fstat(static_cast<int>(h_), &s) == 0 && S_ISREG(s.st_mode) ? static_cast<std::uint64_t>(s.st_size) : 0;
}
bool File::seek(std::uint64_t position) { return lseek(static_cast<int>(h_), static_cast<off_t>(position), SEEK_SET) >= 0; }
std::ptrdiff_t File::read(void* data, std::size_t n) {
    for (;;) {
        const ssize_t r = ::read(static_cast<int>(h_), data, std::min<std::size_t>(n, 16u << 20));
        if (r >= 0) return r;
        if (errno != EINTR) { error_ = lastError(); return -1; }
    }
}
bool File::write(const void* data, std::size_t n) {
    const auto* p = static_cast<const char*>(data);
    while (n) {
        const ssize_t w = ::write(static_cast<int>(h_), p, std::min<std::size_t>(n, 16u << 20));
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) { error_ = w ? lastError() : ENOSPC; return false; }
        p += w;
        n -= static_cast<std::size_t>(w);
    }
    return true;
}
bool File::flushToDisk() { if (fsync(static_cast<int>(h_)) == 0) return true; error_ = lastError(); return false; }
void File::close() { if (isOpen()) ::close(static_cast<int>(std::exchange(h_, kNone))); }

bool replaceFile(const std::filesystem::path& from, const std::filesystem::path& to) { return ::rename(from.c_str(), to.c_str()) == 0; }

ResolvedFile resolvePath(const std::string& path) {
    ResolvedFile r;
    r.name = path.substr(path.rfind('/') + 1);
    if (!posix::describe(AT_FDCWD, path.c_str(), r.name, r.record, &r.links)) {
        const unsigned e = lastError();
        r.status = e == ENOENT || e == ENOTDIR ? ResolvedFile::Status::Gone : isVolumeGoneError(e) ? ResolvedFile::Status::VolumeGone : ResolvedFile::Status::Unreadable;
        return r;
    }
    r.status = ResolvedFile::Status::Found;
    return r;
}
bool exists(const std::string& path) { struct stat s; return lstat(path.empty() ? "/" : path.c_str(), &s) == 0; }

}  // namespace a2::sys
