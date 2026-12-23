#pragma once
#include <string>
#include <string_view>

namespace a2 {

// Paths inside the engine are UTF-8 (raw bytes on Linux and macOS) with the separator of the system.
#ifdef _WIN32
inline constexpr char kSep = '\\';
#else
inline constexpr char kSep = '/';
#endif
inline constexpr std::string_view kSepText{&kSep, 1};

constexpr bool isSeparator(char c) { return c == '/' || c == '\\'; }

inline std::string joinPath(std::string_view folder, std::string_view name) {
    std::string r(folder);
    if (r.empty() || r.back() != kSep) r += kSep;
    return r += name;
}

}  // namespace a2
