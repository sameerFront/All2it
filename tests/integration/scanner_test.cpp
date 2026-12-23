#include <gtest/gtest.h>
#include <mutex>
#ifdef _WIN32
#include <windows.h>
#include "indexing/usn_journal.h"
#else
#include <unistd.h>
#include "platform/posix/mounts.h"
#endif
#include "indexing/filesystem_scanner.h"
#include "platform/volumes.h"
#include "test_util.h"
using namespace a2;
using namespace a2::test;

[[maybe_unused]] static std::set<std::string> scanNames(const std::string& root, ScanOptions o, ScanStats* st = nullptr) {
    std::set<std::string> s;
    const auto r = scanTree(root, 1, o, [&](const RecordBatch& b) { for (std::size_t i = 0; i < b.size(); ++i) s.emplace(b[i].name); });
    if (st) *st = r;
    return s;
}
TEST(Scanner, SeesTheSameFilesAsTheStandardLibrary) {
    TempDir d;
    for (int i = 0; i < 300; ++i) writeFile(d / (L"d" + std::to_wstring(i % 17)) / L"sub" / (L"ملف " + std::to_wstring(i) + L".txt"));
    std::set<std::string> want;
    for (const auto& e : std::filesystem::recursive_directory_iterator(d.path())) want.insert(utf8(e.path().filename()));
    ScanStats st;
    EXPECT_EQ(scanNames(d.utf8(), {}, &st), want);
    EXPECT_EQ(st.files, 300u);
    EXPECT_TRUE(st.complete());
    ScanOptions synth; synth.syntheticIds = true;
    EXPECT_EQ(scanNames(d.utf8(), synth), want);
}
#ifdef _WIN32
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
#else
TEST(Scanner, LongUnusualAndInvalidNames) {
    TempDir d;
    const auto cwd = std::filesystem::current_path();
    std::filesystem::current_path(d.path());  // the complete path gets longer than PATH_MAX allows in one call
    std::string deep = d.utf8();
    for (int i = 0; i < 12; ++i) { const std::string n(60, static_cast<char>('a' + i)); ASSERT_TRUE(std::filesystem::create_directory(n)); std::filesystem::current_path(n); deep += '/' + n; }
    std::filesystem::current_path(cwd);
    std::vector<std::string> made{"trailing dot.", " lead", "back\\slash", "new\nline", std::string(100, 'm')};
    for (const auto& n : made) writeFile(std::filesystem::path(deep) / n);
#ifdef __linux__
    { std::ofstream f(deep + "/bad \xFF\xFE name"); if (f) made.push_back("bad \xFF\xFE name"); }  // not UTF-8, which Linux allows
#endif
    const auto s = scanNames(d.utf8(), {});
    for (const auto& n : made) EXPECT_TRUE(s.contains(n)) << n;
    EXPECT_EQ(s.size(), 12 + made.size());
}
TEST(Scanner, LinkLoopsAreNotFollowed) {
    TempDir d;
    writeFile(d / L"real" / L"f.txt");
    std::filesystem::create_directory_symlink(d.path(), d / L"real" / L"loop");
    ScanStats st;
    const auto s = scanNames(d.utf8(), {}, &st);
    EXPECT_EQ(s, (Set{"real", "f.txt", "loop"}));
    EXPECT_EQ(st.directories, 1u);
}
#endif
TEST(Scanner, FoldersWithoutPermissionAreCountedNotShown) {
    TempDir d;
    writeFile(d / L"open" / L"a.txt");
    writeFile(d / L"locked" / L"secret.txt");
    ASSERT_TRUE(setListable(d / L"locked", false));
    ScanStats st;
    const auto s = scanNames(d.utf8(), {}, &st);
    setListable(d / L"locked", true);
    EXPECT_TRUE(s.contains("a.txt"));
    EXPECT_TRUE(s.contains("locked"));
    EXPECT_FALSE(s.contains("secret.txt"));
    EXPECT_EQ(st.denied, 1u);
}
TEST(Scanner, CancelAndMissingRoot) {
    const std::atomic<bool> stop{true};
    ScanOptions o; o.cancel = &stop;
    ScanStats st;
    scanNames(kWindows ? "C:" : "/", o, &st);
    EXPECT_TRUE(st.cancelled);
    scanNames(kWindows ? "C:\\this folder does not exist 123" : "/this folder does not exist 123", {}, &st);
    EXPECT_FALSE(st.complete());
}
TEST(Volumes, SystemDriveIsDescribed) {
    const auto all = sys::enumerateVolumes();
    const auto it = std::find_if(all.begin(), all.end(), [](const auto& v) { return v.root == (kWindows ? "C:" : "/"); });
    ASSERT_NE(it, all.end());
    EXPECT_FALSE(it->fileSystem.empty());
    EXPECT_FALSE(it->key.empty());
    EXPECT_TRUE(it->whole);
    EXPECT_TRUE(sys::isVolumeRoot(it->key, it->root));
    EXPECT_NE(it->rootId, 0u);
    EXPECT_GT(it->totalBytes, 0u);
    EXPECT_FALSE(sys::describeRoot(kWindows ? "Q:\\nope" : "/nope 123"));
}
#ifdef _WIN32
TEST(UsnJournal, ReportsRealChangesWithoutAdministratorRights) {
    TempDir d;
    const auto v = sys::describeRoot(d.utf8());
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
#elif defined(__linux__)
TEST(Volumes, MountTable) {
    std::istringstream in(
        "22 1 8:2 / / rw,relatime shared:1 - ext4 /dev/sda2 rw\n"
        "23 22 0:21 / /proc rw - proc proc rw\n"
        "24 22 8:1 / /boot/efi rw - vfat /dev/sda1 rw\n"
        "25 22 8:3 / /home rw - xfs /dev/sda3 rw\n"
        "26 22 8:3 /user/x /srv/bind rw - xfs /dev/sda3 rw\n"
        "27 22 7:0 / /snap/core/1 ro - squashfs /dev/loop0 ro\n"
        "28 22 8:17 / /media/me/USB\\040Stick rw - exfat /dev/sdb1 rw\n"
        "29 22 0:40 /@data /data rw - btrfs /dev/sdc1 rw\n"
        "30 22 0:40 /@old /old rw - btrfs /dev/sdc1 rw\n"
        "31 22 0:50 / /mnt/nas rw - nfs4 nas:/export rw\n");
    const auto all = posix::parseMountInfo(in);
    EXPECT_EQ(all.size(), 10u);
    std::vector<std::string> points;
    for (const auto& m : posix::userMounts(all)) points.push_back(m.point);
    EXPECT_EQ(points, (std::vector<std::string>{"/", "/home", "/media/me/USB Stick", "/data", "/old", "/mnt/nas"}));
    EXPECT_EQ(posix::mountOf(all, "/home/x/y")->type, "xfs");
    EXPECT_EQ(posix::mountOf(all, "/homes")->point, "/");
}
#endif
