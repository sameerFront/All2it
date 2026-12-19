#include "platform/volumes.h"

#include <sys/stat.h>
#include <sys/statvfs.h>

#include <algorithm>
#include <array>
#include <climits>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

#include "platform/posix/mounts.h"
#ifdef __APPLE__
#include <sys/attr.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <unistd.h>
#else
#include <sys/sysmacros.h>
#endif

namespace a2::posix {

#ifdef __linux__
// Fields: id parent major:minor root mountpoint options... - type source superoptions. Spaces are written as \040.
static std::string unescape(const std::string& s) {
    std::string r;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 3 < s.size()) { r += static_cast<char>(std::strtol(s.substr(i + 1, 3).c_str(), nullptr, 8)); i += 3; }
        else r += s[i];
    }
    return r;
}
std::vector<Mount> parseMountInfo(std::istream& in) {
    std::vector<Mount> out;
    for (std::string line; std::getline(in, line);) {
        std::istringstream f(line);
        std::string id, parent, device, root, point, word;
        f >> id >> parent >> device >> root >> point;
        while (f >> word && word != "-") {}
        Mount m;
        std::string source;
        if (!(f >> m.type >> source)) continue;
        m.device = device;
        m.subtree = unescape(root);
        m.point = unescape(point);
        m.source = unescape(source);
        out.push_back(std::move(m));
    }
    return out;
}
std::vector<Mount> mounts() {
    std::ifstream f("/proc/self/mountinfo");
    return parseMountInfo(f);
}
#else
std::vector<Mount> mounts() {
    std::vector<Mount> out;
    struct statfs* list = nullptr;
    const int n = getmntinfo_r_np(&list, MNT_NOWAIT);  // MNT_NOWAIT: never waits for an unreachable server
    for (int i = 0; i < n; ++i) {
        Mount m;
        m.type = list[i].f_fstypename;
        m.source = list[i].f_mntfromname;
        m.point = list[i].f_mntonname;
        m.device = m.source;
        m.subtree = "/";
        m.hidden = (list[i].f_flags & MNT_DONTBROWSE) != 0;
        out.push_back(std::move(m));
    }
    free(list);
    return out;
}
#endif

static bool isNetwork(const std::string& t) {
    static constexpr std::array k{"nfs", "nfs4", "cifs", "smb3", "smbfs", "afpfs", "webdav", "fuse.sshfs", "fuse.rclone", "9p", "afs", "ceph", "glusterfs"};
    return std::find(k.begin(), k.end(), t) != k.end();
}
static bool below(const std::string& p, std::string_view dir) { return p.size() > dir.size() && p.compare(0, dir.size(), dir) == 0 && p[dir.size()] == '/'; }

std::vector<Mount> userMounts(std::vector<Mount> all) {
    static constexpr std::array types{"ext2", "ext3", "ext4", "xfs", "btrfs", "f2fs", "jfs", "reiserfs", "bcachefs", "zfs", "nilfs2", "vfat", "exfat", "ntfs", "ntfs3", "fuseblk", "hfsplus", "apfs", "hfs", "msdos", "ufs", "virtiofs"};
    std::vector<Mount> out;
    for (auto& m : all) {
        const bool root = m.point == "/";
        if (!root && !isNetwork(m.type) && std::find(types.begin(), types.end(), m.type) == types.end()) continue;  // proc, tmpfs, squashfs...
#ifdef __APPLE__
        if (!root && (m.hidden || !below(m.point, "/Volumes"))) continue;  // "/" shows the data volume through firmlinks
#else
        if (m.point == "/boot" || below(m.point, "/boot") || below(m.point, "/var/lib/docker") || below(m.point, "/var/snap") || below(m.point, "/snap")) continue;
        if (!root && !isNetwork(m.type)) {
            // A bind mount shows files that are already indexed elsewhere. Subvolumes of btrfs look the same but are separate trees.
            const bool bind = m.type != "btrfs" && std::any_of(out.begin(), out.end(), [&](const Mount& o) { return o.device == m.device && (o.subtree == "/" || o.subtree == m.subtree || below(m.subtree, o.subtree)); });
            const bool again = std::any_of(out.begin(), out.end(), [&](const Mount& o) { return o.device == m.device && o.subtree == m.subtree; });
            if (bind || again) continue;
        }
#endif
        // Only the latest mount on a point is visible.
        std::erase_if(out, [&](const Mount& o) { return o.point == m.point; });
        out.push_back(std::move(m));
    }
    return out;
}

const Mount* mountOf(const std::vector<Mount>& all, const std::string& path) {
    const Mount* best = nullptr;
    for (const auto& m : all)
        if ((m.point == "/" || m.point == path || below(path, m.point)) && (!best || m.point.size() >= best->point.size())) best = &m;
    return best;
}

}  // namespace a2::posix

namespace a2::sys {
namespace {
std::string volumeId([[maybe_unused]] const posix::Mount& m, [[maybe_unused]] dev_t device) {
#ifdef __APPLE__
    struct { std::uint32_t length; uuid_t id; } __attribute__((aligned(4), packed)) r{};
    attrlist want{};
    want.bitmapcount = ATTR_BIT_MAP_COUNT;
    want.volattr = ATTR_VOL_INFO | ATTR_VOL_UUID;
    if (getattrlist(m.point.c_str(), &want, &r, sizeof r, 0) == 0 && r.length == sizeof r) {
        char text[40];
        std::snprintf(text, sizeof text, "%02x%02x%02x%02x%02x%02x%02x%02x", r.id[0], r.id[1], r.id[2], r.id[3], r.id[4], r.id[5], r.id[6], r.id[7]);
        return text;
    }
#else
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator("/dev/disk/by-uuid", ec)) {
        struct stat s{}, own{};
        if (::stat(e.path().c_str(), &s) != 0) continue;
        if (s.st_rdev == device || (::stat(m.source.c_str(), &own) == 0 && S_ISBLK(own.st_mode) && own.st_rdev == s.st_rdev)) return e.path().filename().string();
    }
#endif
    return m.source;
}
bool isRemovable(const posix::Mount& m) {
#ifdef __APPLE__
    return m.point.starts_with("/Volumes/");
#else
    if (m.point.starts_with("/media/") || m.point.starts_with("/run/media/")) return true;
    std::error_code ec;  // a partition keeps the flag in the folder of its disk
    const auto dir = std::filesystem::canonical("/sys/dev/block/" + m.device, ec);
    for (const auto& d : {dir / "removable", dir.parent_path() / "removable"}) if (std::ifstream f(d); f.get() == '1') return true;
    return false;
#endif
}

std::optional<Volume> describe(const std::vector<posix::Mount>& all, std::string path) {
    struct stat s{};
    if (stat(path.c_str(), &s) != 0 || !S_ISDIR(s.st_mode)) return std::nullopt;
    const posix::Mount* m = posix::mountOf(all, path);
    if (!m) return std::nullopt;
    Volume v;
    v.root = path;
    v.rootId = s.st_ino;
    v.fileSystem = m->type;
    v.whole = m->point == path;
    v.network = posix::isNetwork(m->type);
    v.removable = !v.network && isRemovable(*m);
    v.key = volumeId(*m, s.st_dev) + "|" + m->subtree;
    if (!v.whole) v.key += "|dir|" + path;
    v.label = path == "/" ? "System" : path.substr(path.rfind('/') + 1);
    struct statvfs f{};
    if (!v.network && statvfs(path.c_str(), &f) == 0) {
        v.totalBytes = std::uint64_t{f.f_blocks} * f.f_frsize;
        v.freeBytes = std::uint64_t{f.f_bavail} * f.f_frsize;
    }
    return v;
}
}  // namespace

std::optional<Volume> describeRoot(const std::string& given) {
    char real[PATH_MAX];
    if (!realpath(given.c_str(), real)) return std::nullopt;
    return describe(posix::mounts(), real);
}

std::vector<Volume> enumerateVolumes() {
    const auto all = posix::mounts();
    std::vector<Volume> out;
    for (const auto& m : posix::userMounts(all)) {
        if (posix::isNetwork(m.type)) {  // asking an unreachable server can block for minutes
            Volume v;
            v.root = m.point;
            v.key = "net|" + m.source;
            v.label = m.source;
            v.fileSystem = m.type;
            v.network = v.whole = true;
            out.push_back(std::move(v));
        } else if (auto v = describe(all, m.point)) out.push_back(std::move(*v));
    }
    return out;
}

std::uint64_t mountSignature() {
    std::uint64_t h = 1469598103934665603ULL;
    for (const auto& m : posix::userMounts(posix::mounts()))
        for (char c : m.device + '|' + m.point + '\n') h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ULL;
    return h;
}

bool isVolumeRoot(const std::string& key, const std::string&) { return key.find("|dir|") == std::string::npos; }

}  // namespace a2::sys
