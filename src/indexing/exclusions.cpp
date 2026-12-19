#include "indexing/exclusions.h"

#include <algorithm>

#include "common/path.h"
#include "common/types.h"
#include "common/unicode.h"
#include "core/search.h"

namespace a2 {

ExclusionRules::ExclusionRules(const Config& c) : hidden_(c.skipHidden), system_(c.skipSystem) {
    for (std::string f : c.folders) {
        if constexpr (kSep == '\\') std::replace(f.begin(), f.end(), '/', kSep);
        while (f.size() > 1 && f.back() == kSep) f.pop_back();
        if (!f.empty()) folders_.insert(foldText(f));
    }
    for (const auto& e : c.extensions) {
        const std::string x = foldText(e.starts_with('.') ? e.substr(1) : e);
        if (!x.empty()) extensions_.insert(x);
    }
    for (const auto& p : c.namePatterns) if (!p.empty()) patterns_.push_back(foldText(p));
}

bool ExclusionRules::excludes(std::string_view parentPath, std::string_view name, std::uint16_t attributes) const {
    if (empty()) return false;
    if (hidden_ && (attributes & attr::Hidden)) return true;
    if (system_ && (attributes & attr::System)) return true;
    const bool dir = (attributes & attr::Directory) != 0;
    if (!dir && extensions_.empty() && patterns_.empty()) return false;
    const std::string low = foldText(name);
    for (const auto& p : patterns_) if (wildcardMatch(p, low)) return true;
    if (!dir) {
        const auto dot = low.rfind('.');
        return dot != std::string::npos && extensions_.contains(low.substr(dot + 1));
    }
    if (folders_.empty()) return false;
    return folders_.contains(foldText(joinPath(parentPath, name)));
}

}  // namespace a2
