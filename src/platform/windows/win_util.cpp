#include "platform/windows/win_util.h"

#include <atomic>

#include "common/unicode.h"

namespace a2::win {

std::wstring extendedPath(std::wstring_view p) {
    if (p.starts_with(L"\\\\?\\") || p.starts_with(L"\\\\.\\")) return std::wstring(p);
    if (p.starts_with(L"\\\\")) return L"\\\\?\\UNC" + std::wstring(p.substr(1));
    std::wstring r = L"\\\\?\\" + std::wstring(p);
    if (r.back() == L':') r += L'\\';
    return r;
}

std::string errorText(DWORD code) {
    wchar_t* buf = nullptr;
    const DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0,
                                   reinterpret_cast<wchar_t*>(&buf), 0, nullptr);
    std::wstring s(buf ? buf : L"", n);
    LocalFree(buf);
    while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r' || s.back() == L' ')) s.pop_back();
    return s.empty() ? "Error " + std::to_string(code) : toUtf8(s);
}

bool isElevated() {
    HANDLE t = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) return false;
    const UniqueHandle token(t);
    TOKEN_ELEVATION e{};
    DWORD n = 0;
    return GetTokenInformation(token.get(), TokenElevation, &e, sizeof e, &n) && e.TokenIsElevated;
}

static std::atomic<int> g_fullSpeed{0};
static void throttleProcess(bool optOut) {
    PROCESS_POWER_THROTTLING_STATE s{PROCESS_POWER_THROTTLING_CURRENT_VERSION, 0, 0};
    if (optOut) s.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;  // StateMask 0: never throttle
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &s, sizeof s);
}
FullSpeed::FullSpeed() { if (g_fullSpeed++ == 0) throttleProcess(true); }
FullSpeed::~FullSpeed() { if (--g_fullSpeed == 0) throttleProcess(false); }
void keepThreadFast() {
    THREAD_POWER_THROTTLING_STATE s{THREAD_POWER_THROTTLING_CURRENT_VERSION, THREAD_POWER_THROTTLING_EXECUTION_SPEED, 0};
    SetThreadInformation(GetCurrentThread(), ThreadPowerThrottling, &s, sizeof s);
}

std::uint64_t fileTime(const FILETIME& t) { return std::uint64_t{t.dwHighDateTime} << 32 | t.dwLowDateTime; }

bool isVolumeGoneError(DWORD c) {
    switch (c) {
        case ERROR_NOT_READY: case ERROR_DEVICE_NOT_CONNECTED: case ERROR_NO_SUCH_DEVICE: case ERROR_WRONG_DISK: case ERROR_DEV_NOT_EXIST:
        case ERROR_FILE_INVALID: case ERROR_MEDIA_CHANGED: case ERROR_NO_MEDIA_IN_DRIVE: case ERROR_DEVICE_REMOVED: case ERROR_BAD_NETPATH:
        case ERROR_NETNAME_DELETED: case ERROR_UNEXP_NET_ERR: case ERROR_INVALID_DRIVE: return true;
        default: return false;
    }
}

}  // namespace a2::win
