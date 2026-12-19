// Phase 0 spike: can unprivileged USN records (blank names) be resolved to current names through OpenFileById?
// Usage: usn_by_id <existing scratch directory>
#include <windows.h>
#include <winioctl.h>
#include <chrono>
#include <cstdio>
#include <string>
#include <unordered_set>
#include <vector>
using Clock = std::chrono::steady_clock;
static double ms(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }
static HANDLE openId(HANDLE vol, DWORDLONG id) {
    FILE_ID_DESCRIPTOR fd{sizeof fd, FileIdType}; fd.FileId.QuadPart = (LONGLONG)id;
    return OpenFileById(vol, &fd, FILE_READ_ATTRIBUTES, 7, nullptr, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT);
}
int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return 1;
    std::wstring dir = argv[1]; std::wstring root = dir.substr(0, 3);
    HANDLE h = CreateFileW(root.c_str(), FILE_READ_ATTRIBUTES | FILE_TRAVERSE | SYNCHRONIZE, 7, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    USN_JOURNAL_DATA_V0 jd{}; DWORD got; DeviceIoControl(h, FSCTL_QUERY_USN_JOURNAL, nullptr, 0, &jd, sizeof jd, &got, nullptr);
    std::wstring a = dir + L"\\a.txt", b = dir + L"\\b\u0645.txt", l = dir + L"\\link.txt", gone = dir + L"\\gone.txt";
    auto mk = [](const std::wstring& p) { HANDLE f = CreateFileW(p.c_str(), GENERIC_WRITE, 7, nullptr, CREATE_ALWAYS, 0, nullptr); DWORD w; WriteFile(f, "xy", 2, &w, nullptr); CloseHandle(f); };
    mk(a); mk(gone); MoveFileExW(a.c_str(), b.c_str(), MOVEFILE_REPLACE_EXISTING); CreateHardLinkW(l.c_str(), b.c_str(), nullptr); DeleteFileW(gone.c_str());
    auto readAll = [&](USN start, auto&& fn) {
        READ_USN_JOURNAL_DATA_V0 rd{}; rd.StartUsn = start; rd.ReasonMask = 0xFFFFFFFF; rd.UsnJournalID = jd.UsnJournalID; std::vector<char> buf(1 << 20);
        for (;;) { if (!DeviceIoControl(h, FSCTL_READ_UNPRIVILEGED_USN_JOURNAL, &rd, sizeof rd, buf.data(), (DWORD)buf.size(), &got, nullptr)) { printf("read err %lu\n", GetLastError()); return; } if (got <= 8) return;
            for (DWORD o = 8; o < got;) { auto* r = (USN_RECORD_V2*)(buf.data() + o); fn(r); o += r->RecordLength; } rd.StartUsn = *(USN*)buf.data(); } };
    int shown = 0;
    readAll(jd.NextUsn, [&](USN_RECORD_V2* r) {
        if (shown++ > 25) return;
        HANDLE f = openId(h, r->FileReferenceNumber); DWORD e = f == INVALID_HANDLE_VALUE ? GetLastError() : 0; BY_HANDLE_FILE_INFORMATION bi{}; wchar_t p[2048]; DWORD pl = 0;
        if (!e) { pl = GetFinalPathNameByHandleW(f, p, 2048, 0); GetFileInformationByHandle(f, &bi); CloseHandle(f); }
        printf("v%d frn=%llx parent=%llx reason=%08lx attr=%lx nameLen=%u openErr=%lu links=%lu pathLen=%lu\n", r->MajorVersion, r->FileReferenceNumber, r->ParentFileReferenceNumber, r->Reason, r->FileAttributes, r->FileNameLength, e, bi.nNumberOfLinks, pl); });
    for (wchar_t d : {L'C', L'D'}) {
        wchar_t r[] = {d, L':', L'\\', 0}; CloseHandle(h);
        h = CreateFileW(r, FILE_READ_ATTRIBUTES | FILE_TRAVERSE | SYNCHRONIZE, 7, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        DeviceIoControl(h, FSCTL_QUERY_USN_JOURNAL, nullptr, 0, &jd, sizeof jd, &got, nullptr);
        std::unordered_set<DWORDLONG> ids; long n = 0; readAll(jd.FirstUsn, [&](USN_RECORD_V2* x) { ids.insert(x->FileReferenceNumber); ++n; });
        auto t = Clock::now(); long ok = 0, inval = 0, denied = 0, other = 0, multi = 0;
        for (auto id : ids) { HANDLE f = openId(h, id); if (f == INVALID_HANDLE_VALUE) { DWORD e = GetLastError(); if (e == 87) ++inval; else if (e == 5) ++denied; else { if (other++ < 3) printf("other err %lu\n", e); } continue; }
            wchar_t p[2048]; BY_HANDLE_FILE_INFORMATION bi{}; GetFinalPathNameByHandleW(f, p, 2048, 0); GetFileInformationByHandle(f, &bi); if (bi.nNumberOfLinks > 1) ++multi; CloseHandle(f); ++ok; }
        printf("%c: %ld records, %zu unique files; resolve ok=%ld deleted=%ld denied=%ld other=%ld multilink=%ld in %.0f ms (single thread)\n", (char)d, n, ids.size(), ok, inval, denied, other, multi, ms(t));
    }
}
