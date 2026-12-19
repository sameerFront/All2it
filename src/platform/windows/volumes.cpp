#include "platform/volumes.h"

#include "common/unicode.h"
#include "platform/windows/win_util.h"

namespace a2::sys {

using namespace win;

std::uint64_t mountSignature() { return GetLogicalDrives(); }
bool isVolumeRoot(const std::string&, const std::string& root) { return root.size() == 2 && root[1] == ':'; }

std::optional<Volume> describeRoot(const std::string& given) {
    Volume v;
    v.root = given;
    while (v.root.size() > 1 && (v.root.back() == '\\' || v.root.back() == '/')) v.root.pop_back();
    const bool isDrive = v.root.size() == 2 && v.root[1] == ':';
    const std::wstring ext = extendedPath(toWide(v.root));

    const UniqueHandle h(CreateFileW(ext.c_str(), FILE_READ_ATTRIBUTES, kShareAll, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (!h) return std::nullopt;
    BY_HANDLE_FILE_INFORMATION bi{};
    if (!GetFileInformationByHandle(h.get(), &bi) || !(bi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return std::nullopt;
    v.rootId = std::uint64_t{bi.nFileIndexHigh} << 32 | bi.nFileIndexLow;

    wchar_t label[MAX_PATH + 1] = L"", fs[MAX_PATH + 1] = L"";
    if (!GetVolumeInformationByHandleW(h.get(), label, MAX_PATH, nullptr, nullptr, nullptr, fs, MAX_PATH)) return std::nullopt;
    v.fileSystem = toUtf8(fs);

    wchar_t mount[MAX_PATH + 1] = L"", guid[64] = L"";
    const std::wstring plain = toWide(isDrive ? v.root + "\\" : v.root);
    if (!GetVolumePathNameW(plain.c_str(), mount, MAX_PATH)) wcscpy_s(mount, plain.substr(0, MAX_PATH).c_str());
    GetVolumeNameForVolumeMountPointW(mount, guid, 64);
    const UINT type = GetDriveTypeW(mount);
    v.network = type == DRIVE_REMOTE || plain.starts_with(L"\\\\");
    v.removable = type == DRIVE_REMOVABLE;
    char serial[16];
    snprintf(serial, sizeof serial, "%08lX", bi.dwVolumeSerialNumber);
    v.key = (guid[0] ? toUtf8(guid) : toUtf8(mount)) + "|" + serial;
    v.whole = isDrive;
    if (!isDrive) v.key += "|" + foldText(v.root);
    v.label = isDrive ? toUtf8(label) : v.root.substr(v.root.find_last_of('\\') + 1);

    ULARGE_INTEGER avail{}, total{};
    if (GetDiskFreeSpaceExW(ext.c_str(), &avail, &total, nullptr)) { v.totalBytes = total.QuadPart; v.freeBytes = avail.QuadPart; }
    return v;
}

std::vector<Volume> enumerateVolumes() {
    // Empty card readers would otherwise pop up "insert a disk".
    DWORD old = 0;
    SetThreadErrorMode(SEM_FAILCRITICALERRORS, &old);
    std::vector<Volume> out;
    const DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(mask & (1u << i))) continue;
        const std::string root{static_cast<char>('A' + i), ':'};
        const UINT type = GetDriveTypeW(toWide(root + "\\").c_str());
        if (type == DRIVE_CDROM || type == DRIVE_NO_ROOT_DIR || type == DRIVE_UNKNOWN) continue;
        if (type == DRIVE_REMOTE) {  // opening an unreachable share can block for many seconds; only describe it on request
            Volume v;
            v.root = root;
            v.key = "net|" + root;
            v.network = v.whole = true;
            out.push_back(std::move(v));
            continue;
        }
        if (auto v = describeRoot(root)) out.push_back(std::move(*v));
    }
    SetThreadErrorMode(old, nullptr);
    return out;
}

}  // namespace a2::sys
