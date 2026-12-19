#include <gtest/gtest.h>
#include <mutex>
#include "indexing/filesystem_scanner.h"
#include "indexing/usn_journal.h"
#include "platform/windows/volumes.h"
#include "platform/windows/win_util.h"
#include "test_util.h"
using namespace a2;
using namespace a2::test;

static std::set<std::string> scanNames(const std::string& root, ScanOptions o, ScanStats* st = nullptr) {
    std::set<std::string> s;
    const auto r = scanTree(root, 1, o, [&](const RecordBatch& b) { for (std::size_t i = 0; i < b.size(); ++i) s.emplace(b[i].name); });
    if (st) *st = r;
    return s;
}
TEST(Scanner, SeesTheSameFilesAsTheStandardLibrary) {
    TempDir d;
    for (int i = 0; i < 300; ++i) writeFile(d / (L"d" + std::to_wstring(i % 17)) / L"sub" / (L"ملف " + std::to_wstring(i) + L".txt"));
    std::set<std::string> want;
    for (const auto& e : std::filesystem::recursive_directory_iterator(d.path())) want.insert(toUtf8(e.path().filename().wstring()));
    ScanStats st;
    EXPECT_EQ(scanNames(d.utf8(), {}, &st), want);
    EXPECT_EQ(st.files, 300u);
    EXPECT_TRUE(st.complete());
    ScanOptions synth; synth.syntheticIds = true;
    EXPECT_EQ(scanNames(d.utf8(), synth), want);
}
TEST(Scanner, VeryLongAndUnusualNames) {
    TempDir d;
    std::wstring p = L"\\\\?\\" + d.path().wstring();
    for (int i = 0; i < 12; ++i) { p += L"\\" + std::wstring(60, static_cast<wchar_t>(L'a' + i)); ASSERT_TRUE(CreateDirectoryW(p.c_str(), nullptr)); }
    for (const std::wstring& n : {std::wstring(L"trailing dot."), std::wstring(L" lead"), std::wstring(200, L'\u0645'), std::wstring{L'x', wchar_t(0xD800), L'y'}}) {
        const HANDLE h = CreateFileW((p + L"\\" + n).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
        ASSERT_NE(h, INVALID_HANDLE_VALUE);
        CloseHandle(h);
    }
    const auto s = scanNames(d.utf8(), {});
    EXPECT_TRUE(s.contains("trailing dot."));
    EXPECT_TRUE(s.contains(" lead"));
    EXPECT_TRUE(s.contains(toUtf8(std::wstring(200, L'\u0645'))));
    EXPECT_TRUE(s.contains(toUtf8(std::wstring{L'x', wchar_t(0xD800), L'y'})));
    EXPECT_EQ(s.size(), 16u);
}
TEST(Scanner, JunctionLoopsAreNotFollowed) {
    TempDir d;
    writeFile(d / L"real" / L"f.txt");
    ASSERT_EQ(_wsystem((L"mklink /J \"" + (d / L"real" / L"loop").wstring() + L"\" \"" + d.path().wstring() + L"\" >nul").c_str()), 0);
    ScanStats st;
    scanNames(d.utf8(), {}, &st);
    EXPECT_EQ(st.files, 1u);
    EXPECT_EQ(st.directories, 2u);
    RemoveDirectoryW((d / L"real" / L"loop").c_str());
}
TEST(Scanner, FoldersWithoutPermissionAreCountedNotShown) {
    TempDir d;
    writeFile(d / L"open" / L"a.txt");
    writeFile(d / L"locked" / L"secret.txt");
    const std::wstring locked = (d / L"locked").wstring();
    ASSERT_EQ(_wsystem((L"icacls \"" + locked + L"\" /deny *S-1-1-0:(RD) >nul").c_str()), 0);
    ScanStats st;
    const auto s = scanNames(d.utf8(), {}, &st);
    _wsystem((L"icacls \"" + locked + L"\" /remove:d *S-1-1-0 >nul").c_str());
    EXPECT_TRUE(s.contains("a.txt"));
    EXPECT_TRUE(s.contains("locked"));
    EXPECT_FALSE(s.contains("secret.txt"));
    EXPECT_EQ(st.denied, 1u);
}
TEST(Scanner, CancelAndMissingRoot) {
    const std::atomic<bool> stop{true};
    ScanOptions o; o.cancel = &stop;
    ScanStats st;
    scanNames("C:", o, &st);
    EXPECT_TRUE(st.cancelled);
    scanNames("C:\\this folder does not exist 123", {}, &st);
    EXPECT_FALSE(st.complete());
}
TEST(Volumes, SystemDriveIsDescribed) {
    const auto all = win::enumerateVolumes();
    const auto it = std::find_if(all.begin(), all.end(), [](const auto& v) { return v.root == "C:"; });
    ASSERT_NE(it, all.end());
    EXPECT_FALSE(it->fileSystem.empty());
    EXPECT_NE(it->key.find("Volume{"), std::string::npos);
    EXPECT_NE(it->rootId, 0u);
    EXPECT_GT(it->totalBytes, 0u);
    EXPECT_FALSE(win::describeRoot("Q:\\nope"));
}
TEST(UsnJournal, ReportsRealChangesWithoutAdministratorRights) {
    TempDir d;
    const auto v = win::describeRoot(d.utf8());
    ASSERT_TRUE(v);
    if (!v->ntfs()) GTEST_SKIP() << "temp folder is not on NTFS";
    UsnJournal j;
    ASSERT_TRUE(j.open(d.utf8()));
    UsnJournal::Info info;
    const auto st = j.query(info);
    if (st == UsnJournal::Status::NotSupported) GTEST_SKIP() << "no journal on this volume";
    ASSERT_EQ(st, UsnJournal::Status::Ok);
    writeFile(d / L"new.txt", "12345");
    std::vector<UsnJournal::Event> ev;
    std::int64_t at = info.next;
    bool found = false, more = true;
    while (more) { more = false; ASSERT_EQ(j.read(info.journalId, at, ev, more), UsnJournal::Status::Ok); }
    for (const auto& e : ev) if (e.parentId == v->rootId) { const auto f = resolveFileId(j.handle(), e.id); found |= f.name == "new.txt" && f.record.size == 5; }
    EXPECT_TRUE(found);
    at = info.next;
    EXPECT_EQ(j.read(info.journalId + 1, at, ev, more), UsnJournal::Status::Gap);
    if (info.first > 0) { at = 1; EXPECT_EQ(j.read(info.journalId, at, ev, more), UsnJournal::Status::Gap); }
}
