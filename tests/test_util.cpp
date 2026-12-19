#include "test_util.h"

namespace a2::test {
bool setListable(const std::filesystem::path& folder, bool allowed) {
#ifdef _WIN32
    return _wsystem((L"icacls \"" + folder.wstring() + (allowed ? L"\" /remove:d *S-1-1-0 >nul" : L"\" /deny *S-1-1-0:(RD) >nul")).c_str()) == 0;
#else
    std::error_code ec;
    std::filesystem::permissions(folder, allowed ? std::filesystem::perms::owner_all : std::filesystem::perms::owner_write | std::filesystem::perms::owner_exec, ec);
    return !ec;
#endif
}
}  // namespace a2::test
