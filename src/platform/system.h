#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

#include "common/types.h"

// The small set of operating-system services the engine needs. One implementation per system in windows/ and posix/.
namespace a2::sys {

std::filesystem::path toPath(std::string_view path);   // engine path -> native path, on Windows in the "\\?\" form
std::string fromPath(const std::filesystem::path& p);  // native path -> engine path

unsigned lastError();
std::string errorText(unsigned code);   // message of the system, UTF-8
bool isVolumeGoneError(unsigned code);  // the whole drive went away, rather than one file being unreadable

void setThreadName(const char* name);   // for debuggers; at most 15 characters are kept on Linux
void lowerThreadPriority();             // for indexing work
void keepThreadFast();                  // Windows: exempts the calling thread from power throttling
// While one exists, the process asks for normal speed even without a visible window.
class FullSpeed {
public:
    FullSpeed();
    ~FullSpeed();
    FullSpeed(const FullSpeed&) = delete;
    FullSpeed& operator=(const FullSpeed&) = delete;
};

// Unbuffered file for large sequential transfers. Errors are available through error().
class File {
public:
    File() = default;
    File(File&& o) noexcept : h_(std::exchange(o.h_, kNone)), error_(o.error_) {}
    File& operator=(File&& o) noexcept { if (this != &o) { close(); h_ = std::exchange(o.h_, kNone); error_ = o.error_; } return *this; }
    ~File() { close(); }
    static File openRead(const std::filesystem::path& p);  // others may go on writing, renaming and deleting
    static File create(const std::filesystem::path& p);
    bool isOpen() const { return h_ != kNone; }
    std::uint64_t size() const;
    bool seek(std::uint64_t position);
    std::ptrdiff_t read(void* data, std::size_t n);  // like POSIX read: 0 at the end, -1 on error
    bool write(const void* data, std::size_t n);
    bool flushToDisk();
    void close();
    unsigned error() const { return error_; }

private:
    static constexpr std::intptr_t kNone = -1;
    std::intptr_t h_ = kNone;
    unsigned error_ = 0;
};
bool replaceFile(const std::filesystem::path& from, const std::filesystem::path& to);  // atomic, durable

// Present state of a file or folder. Links are described, not followed.
struct ResolvedFile {
    enum class Status { Found, Gone, Unreadable, VolumeGone } status = Status::Gone;
    std::string name;       // last path component as stored on disk
    std::wstring path;      // Windows: relative to the volume, starts with '\'
    FileRecord record;      // name not set
    unsigned links = 1;
};
ResolvedFile resolvePath(const std::string& path);
bool exists(const std::string& path);

}  // namespace a2::sys
