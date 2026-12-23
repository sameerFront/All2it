#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace a2::sys {

struct Volume {
    std::string key;   // identifies the file system across restarts and changed drive letters or mount points (plus the folder for folder roots)
    std::string root;  // "C:", "/", "/home" or a folder path; no trailing separator except for "/"
    std::string label;
    std::string fileSystem;
    std::uint64_t rootId = 0;   // file number of the root directory
    std::uint64_t totalBytes = 0, freeBytes = 0;
    bool removable = false;
    bool network = false;
    bool whole = false;         // a drive or mounted file system, not just a folder on one
    bool ntfs() const { return fileSystem == "NTFS"; }
};

// Mounted drives with files of the user on them. Network and optical drives are reported but flagged or left out.
std::vector<Volume> enumerateVolumes();
// Describes any existing folder as an index root (extra locations, network shares, test fixtures).
std::optional<Volume> describeRoot(const std::string& path);
// Changes whenever a drive is connected, mounted or removed. Cheap enough to ask every second.
std::uint64_t mountSignature();
// Roots of whole volumes have this shape; used for drives that are not connected at the moment.
bool isVolumeRoot(const std::string& key, const std::string& root);
// Name of the root entry in the index. "/" is stored as an empty name, so that joining with "/" gives correct paths.
inline std::string rootName(const std::string& root) { return root == "/" ? std::string() : root; }

}  // namespace a2::sys
