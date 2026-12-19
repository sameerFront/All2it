#pragma once
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

namespace a2 {

// Index of an entry inside FileIndex. Only valid for the index epoch it was obtained in.
using EntryRef = std::uint32_t;
inline constexpr EntryRef kNoEntry = std::numeric_limits<EntryRef>::max();

// Seconds since 1970-01-01 UTC, 0 = unknown. 32 bits keep the index compact and last until 2106.
using Seconds32 = std::uint32_t;

inline constexpr std::uint64_t kFileTimeUnixEpoch = 116444736000000000ULL;

constexpr Seconds32 fileTimeToSeconds(std::uint64_t ft) {
    if (ft <= kFileTimeUnixEpoch) return 0;
    const std::uint64_t s = (ft - kFileTimeUnixEpoch) / 10'000'000ULL;
    return s > 0xFFFFFFFFULL ? 0xFFFFFFFFu : static_cast<Seconds32>(s);
}
constexpr std::uint64_t secondsToFileTime(Seconds32 s) { return kFileTimeUnixEpoch + std::uint64_t{s} * 10'000'000ULL; }

// Subset of FILE_ATTRIBUTE_* that fits 16 bits; the values are identical to the Win32 ones.
namespace attr {
inline constexpr std::uint16_t ReadOnly = 0x1, Hidden = 0x2, System = 0x4, Directory = 0x10, Archive = 0x20,
                               Reparse = 0x400, Compressed = 0x800, Offline = 0x1000, Encrypted = 0x4000;
}

// One file or directory as reported by an indexing provider. `name` is WTF-8 (UTF-8 that can carry lone surrogates).
struct FileRecord {
    std::uint64_t id = 0;
    std::uint64_t parentId = 0;
    std::string_view name;
    std::uint64_t size = 0;
    Seconds32 created = 0, modified = 0, accessed = 0;
    std::uint16_t attributes = 0;
    bool isDirectory() const { return (attributes & attr::Directory) != 0; }
};

}  // namespace a2
