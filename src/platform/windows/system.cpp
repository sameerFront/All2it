#include "platform/system.h"

#include "common/unicode.h"
#include "indexing/usn_journal.h"
#include "platform/windows/win_util.h"

namespace a2::sys {

std::filesystem::path toPath(std::string_view p) { return win::extendedPath(toWide(p)); }
std::string fromPath(const std::filesystem::path& p) { return toUtf8(p.wstring()); }
unsigned lastError() { return GetLastError(); }
std::string errorText(unsigned code) { return win::errorText(code); }
bool isVolumeGoneError(unsigned code) { return win::isVolumeGoneError(code); }

void setThreadName(const char* name) { SetThreadDescription(GetCurrentThread(), toWide(name).c_str()); }
void lowerThreadPriority() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); }
void keepThreadFast() { win::keepThreadFast(); }
FullSpeed::FullSpeed() { win::beginFullSpeed(); }
FullSpeed::~FullSpeed() { win::endFullSpeed(); }

static HANDLE handle(std::intptr_t h) { return reinterpret_cast<HANDLE>(h); }
File File::openRead(const std::filesystem::path& p) {
    File f;
    f.h_ = reinterpret_cast<std::intptr_t>(CreateFileW(p.c_str(), GENERIC_READ, win::kShareAll, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (!f.isOpen()) f.error_ = GetLastError();
    return f;
}
File File::create(const std::filesystem::path& p) {
    File f;
    f.h_ = reinterpret_cast<std::intptr_t>(CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (!f.isOpen()) f.error_ = GetLastError();
    return f;
}
std::uint64_t File::size() const {
    LARGE_INTEGER s{};
    return isOpen() && GetFileSizeEx(handle(h_), &s) ? static_cast<std::uint64_t>(s.QuadPart) : 0;
}
bool File::seek(std::uint64_t position) {
    LARGE_INTEGER p;
    p.QuadPart = static_cast<LONGLONG>(position);
    return SetFilePointerEx(handle(h_), p, nullptr, FILE_BEGIN) != 0;
}
std::ptrdiff_t File::read(void* data, std::size_t n) {
    DWORD r = 0;
    if (!ReadFile(handle(h_), data, static_cast<DWORD>(std::min<std::size_t>(n, 16u << 20)), &r, nullptr)) { error_ = GetLastError(); return -1; }
    return static_cast<std::ptrdiff_t>(r);
}
bool File::write(const void* data, std::size_t n) {
    const auto* p = static_cast<const char*>(data);
    while (n) {
        const auto part = static_cast<DWORD>(std::min<std::size_t>(n, 16u << 20));
        DWORD w = 0;
        if (!WriteFile(handle(h_), p, part, &w, nullptr) || w != part) { error_ = GetLastError(); return false; }
        p += part;
        n -= part;
    }
    return true;
}
bool File::flushToDisk() { if (FlushFileBuffers(handle(h_))) return true; error_ = GetLastError(); return false; }
void File::close() { if (isOpen()) CloseHandle(handle(std::exchange(h_, kNone))); }

bool replaceFile(const std::filesystem::path& from, const std::filesystem::path& to) {
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

ResolvedFile resolvePath(const std::string& path) {
    const std::wstring wide = toWide(path);
    ResolvedFile r = a2::resolvePath(wide);
    const std::string asked = path.substr(path.find_last_of('\\') + 1);
    if (r.status != ResolvedFile::Status::Found || asked.empty() || (foldText(r.name) == foldText(asked) && asked.find('~') == std::string::npos)) return r;
    // Either a short name (PROGRA~1) was asked for, or the file moved elsewhere after it was opened and this is its name there.
    // Only the folder knows what is stored under the name asked for.
    WIN32_FIND_DATAW fd;
    const HANDLE h = FindFirstFileW(win::extendedPath(wide).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return {};  // gone from here
    FindClose(h);
    r.name = toUtf8(std::wstring_view(fd.cFileName));
    return r;
}
bool exists(const std::string& path) { return GetFileAttributesW(toPath(path).c_str()) != INVALID_FILE_ATTRIBUTES; }

}  // namespace a2::sys
