#pragma once
#include <windows.h>

#include <string>
#include <string_view>
#include <utility>

namespace a2::win {

class UniqueHandle {
public:
    UniqueHandle() = default;
    explicit UniqueHandle(HANDLE h) : h_(h == INVALID_HANDLE_VALUE ? nullptr : h) {}
    UniqueHandle(UniqueHandle&& o) noexcept : h_(std::exchange(o.h_, nullptr)) {}
    UniqueHandle& operator=(UniqueHandle&& o) noexcept {
        if (this != &o) { reset(); h_ = std::exchange(o.h_, nullptr); }
        return *this;
    }
    ~UniqueHandle() { reset(); }
    void reset() { if (h_) CloseHandle(std::exchange(h_, nullptr)); }
    HANDLE get() const { return h_; }
    explicit operator bool() const { return h_ != nullptr; }

private:
    HANDLE h_ = nullptr;
};

inline constexpr DWORD kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

// "\\?\" form, so paths beyond MAX_PATH and names with trailing dots or spaces work.
std::wstring extendedPath(std::wstring_view path);
std::string errorText(DWORD code);      // system message, UTF-8, no trailing newline
bool isElevated();
// Windows runs programs without a visible window on slow cores at low clock speed. While one of these objects exists the
// process asks for normal speed; used for scans, so the first index is not five times slower when started in the background.
class FullSpeed {
public:
    FullSpeed();
    ~FullSpeed();
    FullSpeed(const FullSpeed&) = delete;
    FullSpeed& operator=(const FullSpeed&) = delete;
};
void keepThreadFast();  // the same, permanently, for the calling thread
std::uint64_t fileTime(const FILETIME& t);
// Errors that mean the whole volume went away rather than one file being unreadable.
bool isVolumeGoneError(DWORD code);

}  // namespace a2::win
