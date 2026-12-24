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

// A folder as a person writes it ("C:/Data//Work/") in the form the engine uses ("C:\Data\Work"). A backslash is an ordinary
// character outside Windows.
inline std::string cleanFolder(std::string_view given) {
    std::string r;
    for (char c : given) {
        if (kSep == '\\' && c == '/') c = kSep;
        if (c == kSep && r.size() > (kSep == '\\' ? 1u : 0u) && r.back() == kSep) continue;  // "\\server" keeps both
        r += c;
    }
    while (r.size() > 1 && r.back() == kSep) r.pop_back();
    return r;
}

inline std::string joinPath(std::string_view folder, std::string_view name) {
    std::string r(folder);
    if (r.empty() || r.back() != kSep) r += kSep;
    return r += name;
}

}  // namespace a2
