#pragma once
#include <fcntl.h>
#include <sys/stat.h>

#include <string_view>

#include "common/types.h"

namespace a2::posix {

inline Seconds32 seconds(std::int64_t t) { return t <= 0 ? 0 : t > 0xFFFFFFFFLL ? 0xFFFFFFFFu : static_cast<Seconds32>(t); }

// Fills sizes, dates and attributes of `file` (relative to `dir`) without following links. False: see errno.
// A leading dot counts as hidden, a symbolic link as "link" (Reparse), no write permission for anyone as read-only.
inline bool describe(int dir, const char* file, std::string_view name, FileRecord& r, unsigned* links = nullptr) {
    mode_t mode;
#ifdef __linux__
    struct statx s;
    if (statx(dir, file, AT_SYMLINK_NOFOLLOW | AT_NO_AUTOMOUNT, STATX_BASIC_STATS | STATX_BTIME, &s) != 0) return false;
    mode = s.stx_mode;
    r.id = s.stx_ino;
    r.size = s.stx_size;
    r.modified = seconds(s.stx_mtime.tv_sec);
    r.accessed = seconds(s.stx_atime.tv_sec);
    r.created = s.stx_mask & STATX_BTIME ? seconds(s.stx_btime.tv_sec) : 0;
    if (links) *links = s.stx_nlink;
    std::uint16_t a = 0;
    if (s.stx_attributes & STATX_ATTR_COMPRESSED) a |= attr::Compressed;
    if (s.stx_attributes & STATX_ATTR_ENCRYPTED) a |= attr::Encrypted;
#else
    struct stat s;
    if (fstatat(dir, file, &s, AT_SYMLINK_NOFOLLOW) != 0) return false;
    mode = s.st_mode;
    r.id = s.st_ino;
    r.size = static_cast<std::uint64_t>(s.st_size);
    r.modified = seconds(s.st_mtimespec.tv_sec);
    r.accessed = seconds(s.st_atimespec.tv_sec);
    r.created = seconds(s.st_birthtimespec.tv_sec);
    if (links) *links = s.st_nlink;
    std::uint16_t a = 0;
    if (s.st_flags & UF_HIDDEN) a |= attr::Hidden;
    if (s.st_flags & UF_COMPRESSED) a |= attr::Compressed;
    if (s.st_flags & SF_DATALESS) a |= attr::Offline;  // in iCloud only
#endif
    if (S_ISDIR(mode)) { a |= attr::Directory; r.size = 0; }
    if (S_ISLNK(mode)) a |= attr::Reparse;
    if (!(mode & 0222)) a |= attr::ReadOnly;
    if (!name.empty() && name.front() == '.') a |= attr::Hidden;
    r.attributes = a;
    return true;
}

}  // namespace a2::posix
