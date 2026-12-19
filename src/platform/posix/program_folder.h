#pragma once
#include <climits>
#include <cstdlib>
#include <filesystem>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace a2::posix {

// Folder of the running program, links resolved.
inline std::filesystem::path programFolder() {
    std::error_code ec;
#ifdef __APPLE__
    char buf[PATH_MAX];
    std::uint32_t n = sizeof buf;
    if (_NSGetExecutablePath(buf, &n) != 0) return {};
    return std::filesystem::canonical(buf, ec).parent_path();
#else
    return std::filesystem::canonical("/proc/self/exe", ec).parent_path();
#endif
}

}  // namespace a2::posix
