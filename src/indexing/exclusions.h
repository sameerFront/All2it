#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace a2 {

// What the user keeps out of the index. Immutable once built, so scanner threads share it without locks.
class ExclusionRules {
public:
    struct Config {
        std::vector<std::string> folders;       // absolute paths
        std::vector<std::string> extensions;    // without dot
        std::vector<std::string> namePatterns;  // wildcards matched against file and folder names, e.g. "node_modules", "~$*"
        bool skipHidden = false, skipSystem = false;
        bool operator==(const Config&) const = default;
    };
    ExclusionRules() = default;
    explicit ExclusionRules(const Config& c);

    bool empty() const { return folders_.empty() && extensions_.empty() && patterns_.empty() && !hidden_ && !system_; }
    // `parentPath` is the folder's display path without trailing separator.
    bool excludes(std::string_view parentPath, std::string_view name, std::uint16_t attributes) const;

private:
    std::unordered_set<std::string> folders_, extensions_;
    std::vector<std::string> patterns_;
    bool hidden_ = false, system_ = false;
};

}  // namespace a2
