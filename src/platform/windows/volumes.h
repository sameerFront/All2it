#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace a2::win {

struct Volume {
    std::string key;   // volume GUID path + serial number (+ folder id for folder roots): survives drive-letter changes
    std::string root;  // "C:" or a folder path, no trailing separator
    std::string label;
    std::string fileSystem;
    std::uint64_t rootId = 0;   // NTFS file reference number of the root directory
    std::uint64_t totalBytes = 0, freeBytes = 0;
    bool removable = false;
    bool network = false;
    bool ntfs() const { return fileSystem == "NTFS"; }
};

// Mounted drive letters with a readable file system. Network and optical drives are reported but flagged.
std::vector<Volume> enumerateVolumes();
// Describes any existing folder as an index root (extra locations, network shares, test fixtures).
std::optional<Volume> describeRoot(const std::string& path);
unsigned long logicalDriveMask();

}  // namespace a2::win
