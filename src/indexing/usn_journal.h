#pragma once
#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "common/types.h"
#include "platform/system.h"
#include "platform/windows/win_util.h"

namespace a2 {

// Reads the NTFS change journal without administrator rights (FSCTL_READ_UNPRIVILEGED_USN_JOURNAL).
// Such records carry file ids but blank names, so the current state of each file is looked up by id afterwards.
class UsnJournal {
public:
    enum class Status { Ok, NotSupported, Gap, VolumeGone, Error };
    struct Info { std::uint64_t journalId = 0; std::int64_t first = 0, next = 0; };
    struct Event { std::uint64_t id, parentId; std::uint32_t reason; };

    static constexpr std::uint32_t kDelete = 0x200, kRenameNew = 0x2000, kCreate = 0x100, kHardLink = 0x10000;

    // `root` is any folder on the volume; the journal always covers the whole volume.
    bool open(const std::string& root);
    void close() { h_.reset(); }
    bool isOpen() const { return static_cast<bool>(h_); }
    Status query(Info& out) const;
    // Appends events from `from` and advances it. `more` is true when the buffer was full. Gap: the position was overwritten
    // or the journal was recreated, so the volume has to be rescanned.
    Status read(std::uint64_t journalId, std::int64_t& from, std::vector<Event>& out, bool& more);
    HANDLE handle() const { return h_.get(); }

private:
    win::UniqueHandle h_;
    std::vector<char> buf_;
};

using sys::ResolvedFile;
ResolvedFile resolveFileId(HANDLE volumeHint, std::uint64_t id);
ResolvedFile resolvePath(const std::wstring& path);

}  // namespace a2
