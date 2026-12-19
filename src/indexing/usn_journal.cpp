#include "indexing/usn_journal.h"

#include <winioctl.h>

#include "common/unicode.h"

namespace a2 {

bool UsnJournal::open(const std::string& root) {
    h_ = win::UniqueHandle(CreateFileW(win::extendedPath(toWide(root)).c_str(), FILE_READ_ATTRIBUTES | FILE_TRAVERSE | SYNCHRONIZE, win::kShareAll, nullptr, OPEN_EXISTING,
                                       FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    return isOpen();
}

static UsnJournal::Status classify(DWORD code) {
    switch (code) {
        case ERROR_JOURNAL_NOT_ACTIVE: case ERROR_JOURNAL_DELETE_IN_PROGRESS: case ERROR_INVALID_FUNCTION: case ERROR_NOT_SUPPORTED: return UsnJournal::Status::NotSupported;
        case ERROR_JOURNAL_ENTRY_DELETED: case ERROR_INVALID_PARAMETER: return UsnJournal::Status::Gap;  // position overwritten / other journal id
        default: return win::isVolumeGoneError(code) ? UsnJournal::Status::VolumeGone : UsnJournal::Status::Error;
    }
}

UsnJournal::Status UsnJournal::query(Info& out) const {
    USN_JOURNAL_DATA_V0 d{};
    DWORD got = 0;
    if (!h_) return Status::Error;
    if (!DeviceIoControl(h_.get(), FSCTL_QUERY_USN_JOURNAL, nullptr, 0, &d, sizeof d, &got, nullptr)) return classify(GetLastError());
    out = {d.UsnJournalID, d.FirstUsn, d.NextUsn};
    return Status::Ok;
}

UsnJournal::Status UsnJournal::read(std::uint64_t journalId, std::int64_t& from, std::vector<Event>& out, bool& more) {
    more = false;
    if (!h_) return Status::Error;
    if (buf_.empty()) buf_.resize(256 << 10);
    READ_USN_JOURNAL_DATA_V0 rd{};
    rd.StartUsn = from;
    rd.ReasonMask = 0xFFFFFFFF;
    rd.UsnJournalID = journalId;
    DWORD got = 0;
    if (!DeviceIoControl(h_.get(), FSCTL_READ_UNPRIVILEGED_USN_JOURNAL, &rd, sizeof rd, buf_.data(), static_cast<DWORD>(buf_.size()), &got, nullptr)) return classify(GetLastError());
    if (got < sizeof(USN)) return Status::Error;
    USN next;
    memcpy(&next, buf_.data(), sizeof next);
    for (DWORD at = sizeof(USN); at + sizeof(USN_RECORD_COMMON_HEADER) <= got;) {
        const auto* r = reinterpret_cast<const USN_RECORD_V2*>(buf_.data() + at);
        if (r->RecordLength < sizeof(USN_RECORD_COMMON_HEADER) || at + r->RecordLength > got) break;
        if (r->MajorVersion == 2) out.push_back({r->FileReferenceNumber, r->ParentFileReferenceNumber, r->Reason});
        at += r->RecordLength;
    }
    more = got > sizeof(USN) && next > from;
    from = next;
    return Status::Ok;
}

static ResolvedFile describe(const win::UniqueHandle& h) {
    ResolvedFile r;
    BY_HANDLE_FILE_INFORMATION bi{};
    if (!GetFileInformationByHandle(h.get(), &bi)) { r.status = ResolvedFile::Status::Unreadable; return r; }
    std::vector<char> buf(1024);
    while (!GetFileInformationByHandleEx(h.get(), FileNameInfo, buf.data(), static_cast<DWORD>(buf.size()))) {
        if (GetLastError() != ERROR_MORE_DATA || buf.size() > (1u << 18)) { r.status = ResolvedFile::Status::Unreadable; return r; }
        buf.resize(buf.size() * 4);
    }
    const auto* n = reinterpret_cast<const FILE_NAME_INFO*>(buf.data());
    r.path.assign(n->FileName, n->FileNameLength / sizeof(wchar_t));
    r.name = toUtf8(std::wstring_view(r.path).substr(r.path.find_last_of(L'\\') + 1));
    r.record.id = std::uint64_t{bi.nFileIndexHigh} << 32 | bi.nFileIndexLow;
    r.record.size = std::uint64_t{bi.nFileSizeHigh} << 32 | bi.nFileSizeLow;
    r.record.attributes = static_cast<std::uint16_t>(bi.dwFileAttributes & 0xFFFF);
    r.record.created = fileTimeToSeconds(win::fileTime(bi.ftCreationTime));
    r.record.modified = fileTimeToSeconds(win::fileTime(bi.ftLastWriteTime));
    r.record.accessed = fileTimeToSeconds(win::fileTime(bi.ftLastAccessTime));
    r.links = bi.nNumberOfLinks;
    r.status = ResolvedFile::Status::Found;
    return r;
}

static ResolvedFile failure(DWORD code) {
    ResolvedFile r;
    const bool gone = code == ERROR_INVALID_PARAMETER || code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND || code == ERROR_DELETE_PENDING;
    r.status = gone ? ResolvedFile::Status::Gone : win::isVolumeGoneError(code) ? ResolvedFile::Status::VolumeGone : ResolvedFile::Status::Unreadable;
    return r;
}

ResolvedFile resolveFileId(HANDLE volumeHint, std::uint64_t id) {
    FILE_ID_DESCRIPTOR fd{};
    fd.dwSize = sizeof fd;
    fd.Type = FileIdType;
    fd.FileId.QuadPart = static_cast<LONGLONG>(id);
    const win::UniqueHandle h(OpenFileById(volumeHint, &fd, FILE_READ_ATTRIBUTES, win::kShareAll, nullptr, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT));
    return h ? describe(h) : failure(GetLastError());
}

ResolvedFile resolvePath(const std::wstring& path) {
    const win::UniqueHandle h(CreateFileW(win::extendedPath(path).c_str(), FILE_READ_ATTRIBUTES, win::kShareAll, nullptr, OPEN_EXISTING,
                                          FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    return h ? describe(h) : failure(GetLastError());
}

}  // namespace a2
