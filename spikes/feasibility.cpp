// Phase 0 feasibility experiments. Read-only: touches nothing but directory metadata and the USN journal.
#include <windows.h>
#include <winioctl.h>
#include <winsqlite/winsqlite3.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
using Clock = std::chrono::steady_clock;
static double ms(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

static void volumeHandle(wchar_t d) {
    wchar_t p[] = {L'\\', L'\\', L'.', L'\\', d, L':', 0};
    for (DWORD access : {DWORD(GENERIC_READ), DWORD(FILE_READ_ATTRIBUTES), DWORD(0)}) {
        HANDLE h = CreateFileW(p, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        printf("  open \\\\.\\%c: access=%08lx -> %s err=%lu\n", (char)d, access, h == INVALID_HANDLE_VALUE ? "FAIL" : "ok", h == INVALID_HANDLE_VALUE ? GetLastError() : 0);
        if (h == INVALID_HANDLE_VALUE) continue;
        MFT_ENUM_DATA_V0 med{0, 0, MAXLONGLONG}; std::vector<char> buf(1 << 16); DWORD got = 0;
        BOOL ok = DeviceIoControl(h, FSCTL_ENUM_USN_DATA, &med, sizeof med, buf.data(), (DWORD)buf.size(), &got, nullptr);
        printf("    FSCTL_ENUM_USN_DATA ok=%d err=%lu\n", ok, ok ? 0 : GetLastError());
        CloseHandle(h);
    }
}

static void usnUnprivileged(wchar_t d) {
    std::wstring root = std::wstring(1, d) + L":\\";
    HANDLE h = CreateFileW(root.c_str(), FILE_READ_ATTRIBUTES | FILE_TRAVERSE | SYNCHRONIZE, 7, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) { printf("  root open err=%lu\n", GetLastError()); return; }
    USN_JOURNAL_DATA_V0 jd{}; DWORD got = 0;
    if (!DeviceIoControl(h, FSCTL_QUERY_USN_JOURNAL, nullptr, 0, &jd, sizeof jd, &got, nullptr)) { printf("  query journal err=%lu\n", GetLastError()); CloseHandle(h); return; }
    printf("  journal id=%llx first=%lld next=%lld max=%llu MB\n", jd.UsnJournalID, jd.FirstUsn, jd.NextUsn, jd.MaximumSize >> 20);
    // create, rename and delete a file, then see whether an unprivileged read reports it
    wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
    bool sameVol = towupper(tmp[0]) == d;
    if (sameVol) {
        std::wstring a = std::wstring(tmp) + L"a2_spike_\u0645\u0644\u0641.txt", b = a + L".renamed";
        HANDLE f = CreateFileW(a.c_str(), GENERIC_WRITE, 7, nullptr, CREATE_ALWAYS, 0, nullptr); DWORD w; WriteFile(f, "x", 1, &w, nullptr); CloseHandle(f);
        MoveFileW(a.c_str(), b.c_str()); DeleteFileW(b.c_str());
    }
    READ_USN_JOURNAL_DATA_V0 rd{}; rd.StartUsn = sameVol ? jd.NextUsn : jd.FirstUsn; rd.ReasonMask = 0xFFFFFFFF; rd.UsnJournalID = jd.UsnJournalID;
    std::vector<char> buf(1 << 20); long n = 0, named = 0, mine = 0; auto t = Clock::now(); int rounds = 0;
    while (rounds++ < 400) {
        if (!DeviceIoControl(h, FSCTL_READ_UNPRIVILEGED_USN_JOURNAL, &rd, sizeof rd, buf.data(), (DWORD)buf.size(), &got, nullptr)) { printf("  read err=%lu\n", GetLastError()); break; }
        if (got <= sizeof(USN)) break;
        for (DWORD off = sizeof(USN); off < got;) {
            auto* r = reinterpret_cast<USN_RECORD_V2*>(buf.data() + off); ++n; if (r->FileNameLength) ++named;
            std::wstring nm((wchar_t*)((char*)r + r->FileNameOffset), r->FileNameLength / 2);
            if (nm.rfind(L"a2_spike_", 0) == 0) { ++mine; printf("    event reason=%08lx len=%u\n", r->Reason, (unsigned)nm.size()); }
            off += r->RecordLength;
        }
        rd.StartUsn = *reinterpret_cast<USN*>(buf.data());
    }
    printf("  unprivileged read: %ld records, %ld with names, %ld ours, %.1f ms\n", n, named, mine, ms(t));
    CloseHandle(h);
}

struct Scan { std::mutex m; std::condition_variable cv; std::deque<std::wstring> q; int busy = 0; std::atomic<long> files{0}, dirs{0}, denied{0}, nameUnits{0}; };
static void scanVolume(wchar_t d, int threads) {
    Scan s; s.q.push_back(std::wstring(L"\\\\?\\") + d + L":\\"); auto t = Clock::now();
    auto work = [&] {
        std::vector<char> buf(1 << 16);
        for (;;) {
            std::wstring dir;
            { std::unique_lock l(s.m); s.cv.wait(l, [&] { return !s.q.empty() || s.busy == 0; }); if (s.q.empty()) return; dir = std::move(s.q.back()); s.q.pop_back(); ++s.busy; }
            std::vector<std::wstring> subs;
            HANDLE h = CreateFileW(dir.c_str(), FILE_LIST_DIRECTORY, 7, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
            if (h == INVALID_HANDLE_VALUE) ++s.denied;
            else {
                while (GetFileInformationByHandleEx(h, FileIdBothDirectoryInfo, buf.data(), (DWORD)buf.size())) {
                    for (char* p = buf.data();;) {
                        auto* e = reinterpret_cast<FILE_ID_BOTH_DIR_INFO*>(p); std::wstring_view nm(e->FileName, e->FileNameLength / 2);
                        if (nm != L"." && nm != L"..") {
                            s.nameUnits += (long)nm.size();
                            if (e->FileAttributes & FILE_ATTRIBUTE_DIRECTORY) { ++s.dirs; if (!(e->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) { std::wstring c = dir; if (c.back() != L'\\') c += L'\\'; c += nm; subs.push_back(std::move(c)); } }
                            else ++s.files;
                        }
                        if (!e->NextEntryOffset) break; p += e->NextEntryOffset;
                    }
                }
                CloseHandle(h);
            }
            { std::lock_guard l(s.m); for (auto& x : subs) s.q.push_back(std::move(x)); --s.busy; }
            s.cv.notify_all();
        }
    };
    std::vector<std::thread> ts; for (int i = 0; i < threads; ++i) ts.emplace_back(work); for (auto& x : ts) x.join();
    long n = s.files + s.dirs;
    printf("  %c: threads=%d files=%ld dirs=%ld denied=%ld avgName=%.1f in %.0f ms (%.0f/s)\n", (char)d, threads, s.files.load(), s.dirs.load(), s.denied.load(), double(s.nameUnits) / n, ms(t), n / ms(t) * 1000);
}

static void sqliteProbe() {
    sqlite3* db; sqlite3_open(":memory:", &db); printf("  winsqlite3 %s\n", sqlite3_libversion());
    auto run = [&](const char* q) { char* e = nullptr; int rc = sqlite3_exec(db, q, [](void*, int n, char** v, char**) { for (int i = 0; i < n; ++i) printf("    %s\n", v[i]); return 0; }, nullptr, &e); if (rc) printf("    rc=%d %s\n", rc, e); };
    printf("   compile options (fts):\n"); run("select * from pragma_compile_options where compile_options like '%FTS%' or compile_options like '%THREADSAFE%'");
    run("create virtual table t using fts5(body, tokenize='unicode61 remove_diacritics 2')");
    run("insert into t values('the quarterly invoice \xD9\x81\xD8\xA7\xD8\xAA\xD9\x88\xD8\xB1\xD8\xA9 attached')");
    run("select 'fts5 arabic: '||snippet(t,0,'[',']','...',8) from t where t match '\xD9\x81\xD8\xA7\xD8\xAA*'");
    run("create virtual table g using fts5(body, tokenize='trigram')");
    sqlite3_close(db);
}

int main() {
    wchar_t drives[] = {L'C', L'D'};
    for (wchar_t d : drives) { printf("[MFT access %c]\n", (char)d); volumeHandle(d); printf("[USN %c]\n", (char)d); usnUnprivileged(d); }
    printf("[sqlite]\n"); sqliteProbe();
    printf("[scan]\n"); for (int t : {4, 8, 16}) for (wchar_t d : drives) scanVolume(d, t);
}
