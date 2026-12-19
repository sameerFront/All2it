#pragma once
#include <istream>
#include <string>
#include <vector>

namespace a2::posix {

struct Mount {
    std::string point, type, source;
    std::string device;   // Linux "major:minor"
    std::string subtree;  // Linux: the part of the file system that is mounted ("/" unless bind mount or subvolume)
    bool hidden = false;  // macOS: not meant to be shown to users
};
std::vector<Mount> mounts();                          // everything, in mount order
std::vector<Mount> userMounts(std::vector<Mount> all);  // file systems that hold files of the user, each tree once
const Mount* mountOf(const std::vector<Mount>& all, const std::string& path);
#ifdef __linux__
std::vector<Mount> parseMountInfo(std::istream& in);
#endif

}  // namespace a2::posix
