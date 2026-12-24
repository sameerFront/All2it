#include <gtest/gtest.h>
#ifdef _WIN32
#include <windows.h>
#endif
#include <random>
#include "indexing/index_coordinator.h"
#include "test_util.h"
using namespace a2;
using namespace a2::test;
namespace fs = std::filesystem;

// Real files, the real USN journal (or directory watching) and real snapshots; nothing is mocked.
class CoordinatorTest : public ::testing::Test {
protected:
    struct App {
        FileIndex index;
        std::unique_ptr<IndexCoordinator> c;
        ~App() { if (c) c->stop(false); }
    };
    std::unique_ptr<App> launch(IndexingConfig cfg = {}) {
        auto a = std::make_unique<App>();
        cfg.discoverDrives = false;
        if (cfg.extraFolders.empty()) cfg.extraFolders = {root};
        cfg.pollInterval = std::chrono::milliseconds(30);
        a->c = std::make_unique<IndexCoordinator>(a->index, store / L"index.a2index", cfg);
        a->c->start();
        EXPECT_TRUE(eventually([&] { return ready(*a); }));
        return a;
    }
    static bool ready(const App& a) {
        const auto s = a.c->status();
        return s.phase == IndexingStatus::Phase::Running && !s.volumes.empty() && std::all_of(s.volumes.begin(), s.volumes.end(), [](const auto& v) { return v.state == VolumeState::Ready; });
    }
    static std::set<std::string> paths(const FileIndex& ix) {
        const auto l = ix.read();
        std::set<std::string> s;
        for (EntryRef e = 0; e < ix.slots(); ++e) if (ix.visible(e)) s.insert(ix.path(e));
        return s;
    }
    std::set<std::string> onDisk() const {
        std::set<std::string> s;
        for (const auto& e : fs::recursive_directory_iterator(data.path())) s.insert(utf8(e.path()));
        return s;
    }
    void expectInSync(const App& a) {
        if (eventually([&] { return paths(a.index) == onDisk(); })) return;
        const auto have = paths(a.index), want = onDisk();
        for (const auto& p : have) if (!want.contains(p)) ADD_FAILURE() << "in the index but not on disk: " << p;
        for (const auto& p : want) if (!have.contains(p)) ADD_FAILURE() << "on disk but not in the index: " << p;
    }
    // Random creating, moving, renaming and deleting.
    void churn(const FileIndex& index) {
        std::mt19937 rng(17);
        std::vector<fs::path> dirs{data.path()};
        std::vector<fs::path> files;
        for (int i = 0; i < 3000; ++i) {
            std::error_code ec;
            const int op = rng() % 10;
            const auto& d = dirs[rng() % dirs.size()];
            if (op < 1 && dirs.size() < 60) { auto p = d / (L"d" + std::to_wstring(i)); if (fs::create_directory(p, ec)) dirs.push_back(p); }
            else if (op < 6 || files.empty()) { auto p = d / (L"f" + std::to_wstring(i)); if (fs::exists(d, ec)) { writeFile(p); files.push_back(p); } }
            else {
                const std::size_t k = rng() % files.size();
                if (op < 8) { auto p = d / (L"r" + std::to_wstring(i)); fs::rename(files[k], p, ec); if (!ec) files[k] = p; }
                else { fs::remove(files[k], ec); files.erase(files.begin() + static_cast<std::ptrdiff_t>(k)); }
            }
            if (i % 500 == 0) names(index, "f1");  // searching at the same time
        }
    }
    TempDir data, store;
    std::string root = data.utf8();
};

TEST_F(CoordinatorTest, InitialScanAndLiveChanges) {
    writeFile(data / L"a" / L"one.txt", "123");
    writeFile(data / L"ملفات" / L"تقرير.pdf");
    auto app = launch();
    expectInSync(*app);
    const auto st = app->c->status();
#ifdef _WIN32
    EXPECT_EQ(st.volumes.at(0).journal, st.volumes.at(0).fileSystem == "NTFS") << "only NTFS has a USN journal";
#elif defined(__APPLE__)
    if (!std::getenv("A2_DISK_IMAGE")) EXPECT_TRUE(st.volumes.at(0).journal) << "expected a change history (FSEvents)";  // new disk images have none
#endif

    writeFile(data / L"b" / L"c" / L"two.txt");                    // create
    expectInSync(*app);
    fs::rename(data / L"a" / L"one.txt", data / L"b" / L"moved.txt");  // move between folders
    expectInSync(*app);
    fs::rename(data / L"b", data / L"renamed");                    // rename a folder with children
    expectInSync(*app);
    writeFile(data / L"renamed" / L"moved.txt", std::string(5000, 'x'));  // grow
    EXPECT_TRUE(eventually([&] { const auto l = app->index.read(); const auto e = app->index.findPath(utf8(data / L"renamed" / L"moved.txt")); return e != kNoEntry && app->index.size(e) == 5000; }));
    fs::remove_all(data / L"renamed");                             // delete a tree
    expectInSync(*app);
}
TEST_F(CoordinatorTest, HardLinksAppearAndDisappear) {
    writeFile(data / L"x" / L"orig.txt");
    fs::create_directories(data / L"y");
    auto app = launch();
    fs::create_hard_link(data / L"x" / L"orig.txt", data / L"y" / L"link.txt");
    expectInSync(*app);
    fs::remove(data / L"x" / L"orig.txt");
    expectInSync(*app);
}
TEST_F(CoordinatorTest, FolderMovedInFromOutsideBringsItsContents) {
    TempDir outside;
    writeFile(outside / L"box" / L"in" / L"deep.txt");
    auto app = launch();
    fs::rename(outside / L"box", data / L"box");
    expectInSync(*app);
    fs::rename(data / L"box", outside / L"box");
    expectInSync(*app);
}
TEST_F(CoordinatorTest, FolderReplacedByAnotherOfTheSameName) {
    TempDir outside;
    writeFile(data / L"box" / L"old.txt");
    writeFile(data / L"box" / L"both" / L"same.txt");
    writeFile(data / L"box" / L"only old" / L"deep" / L"x.txt");
    writeFile(data / L"box beside" / L"stays.txt");
    writeFile(outside / L"box" / L"new.txt");
    writeFile(outside / L"box" / L"both" / L"same.txt");
    auto app = launch();
    fs::rename(data / L"box", outside / L"away");
    fs::rename(outside / L"box", data / L"box");
    expectInSync(*app);
}
TEST_F(CoordinatorTest, ChangesWhileClosedAreReplayed) {
    for (int i = 0; i < 50; ++i) writeFile(data / (L"f" + std::to_wstring(i)));
    { auto app = launch(); expectInSync(*app); app->c->stop(true); }
    writeFile(data / L"offline" / L"new.txt");
    fs::remove(data / L"f7");
    fs::rename(data / L"f8", data / L"f8 renamed");
    auto app = launch();
    expectInSync(*app);
    if (app->c->status().volumes.at(0).journal) EXPECT_EQ(app->c->status().volumes.at(0).lastScanSeconds, 0.0) << "a journal replay, not a rescan, was expected";
}
TEST_F(CoordinatorTest, CrashLosesNothing) {
    writeFile(data / L"before");
    { auto app = launch(); expectInSync(*app); ASSERT_TRUE(app->c->saveNow()); writeFile(data / L"after"); expectInSync(*app); app->c->stop(false); }  // no final save: as if killed
    auto app = launch();
    expectInSync(*app);
}
TEST_F(CoordinatorTest, DamagedSnapshotIsRebuilt) {
    writeFile(data / L"k" / L"file");
    { auto app = launch(); app->c->stop(true); }
    { std::fstream f(store / L"index.a2index", std::ios::in | std::ios::out | std::ios::binary); f.seekp(300); f << "garbage"; }
    auto app = launch();
    expectInSync(*app);
    EXPECT_TRUE(app->c->status().recovered);
    EXPECT_TRUE(fs::exists(store / L"index.a2index.damaged"));
}
TEST_F(CoordinatorTest, JournalGapTriggersRescan) {
    writeFile(data / L"old");
    {
        auto app = launch();
        expectInSync(*app);
        app->c->stop(false);
        // Pretend the checkpoint belongs to a journal that was deleted and recreated.
        app->index.write().volume(0).journalId ^= 1;
        ASSERT_TRUE(IndexStore(store / L"index.a2index").save(app->index));
    }
    fs::remove(data / L"old");
    writeFile(data / L"new");
    auto app = launch();
    expectInSync(*app);
    EXPECT_GT(app->c->status().volumes.at(0).lastScanSeconds, 0.0);
}
TEST_F(CoordinatorTest, ExclusionsApplyToScanAndChanges) {
    writeFile(data / L"node_modules" / L"x" / L"y.js");
    writeFile(data / L"keep.txt");
    writeFile(data / L"a.tmp");
    IndexingConfig cfg;
    cfg.exclusions.namePatterns = {"node_modules"};
    cfg.exclusions.extensions = {"tmp"};
    auto app = launch(cfg);
    const std::set<std::string> want{utf8(data / L"keep.txt")};
    EXPECT_EQ(paths(app->index), want);
    writeFile(data / L"node_modules" / L"later.js");
    writeFile(data / L"b.tmp");
    writeFile(data / L"keep2.txt");
    EXPECT_TRUE(eventually([&] { return paths(app->index).size() == 2; }));
    fs::rename(data / L"keep2.txt", data / L"keep2.tmp");  // becomes excluded
    EXPECT_TRUE(eventually([&] { return paths(app->index) == want; }));
    cfg = app->c->config();
    cfg.exclusions = {};
    app->c->setConfig(cfg);  // lifting the rules finds everything again
    expectInSync(*app);
}
TEST_F(CoordinatorTest, PauseKeepsChangesForLater) {
    auto app = launch();
    app->c->setPaused(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    writeFile(data / L"while paused");
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    EXPECT_TRUE(paths(app->index).empty());
    app->c->setPaused(false);
    expectInSync(*app);
}
TEST_F(CoordinatorTest, SeveralRootsStayApartAndCanBeSwitchedOff) {
    TempDir other;
    writeFile(data / L"one");
    writeFile(other / L"two");
    IndexingConfig cfg;
    cfg.extraFolders = {root, other.utf8()};
    auto app = launch(cfg);
    EXPECT_EQ(nameSet(app->index, "is:file"), (Set{"one", "two"}));
    cfg = app->c->config();
    for (const auto& v : app->c->status().volumes) if (v.root == other.utf8()) cfg.disabledVolumes.push_back(v.key);
    app->c->setConfig(cfg);
    EXPECT_TRUE(eventually([&] { return nameSet(app->index, "is:file") == Set{"one"}; }));
}
#ifdef _WIN32
// People write folders with either slash, doubled or at the end, and may list one twice.
TEST_F(CoordinatorTest, FolderWrittenDifferentlyIsTheSameFolder) {
    writeFile(data / L"sub" / L"one.txt");
    std::string odd = root;
    std::replace(odd.begin(), odd.end(), '\\', '/');
    odd.insert(odd.rfind('/'), "/");
    odd += '/';
    IndexingConfig cfg;
    cfg.extraFolders = {odd, root};
    {
        auto app = launch(cfg);
        EXPECT_EQ(app->c->status().volumes.size(), 1u);
        expectInSync(*app);
        writeFile(data / L"sub" / L"two.txt");
        expectInSync(*app);
        app->c->stop();
    }
    cfg.extraFolders = {odd};
    auto app = launch(cfg);
    EXPECT_EQ(app->c->status().volumes.size(), 1u);
    expectInSync(*app);
}
TEST_F(CoordinatorTest, DriveDisconnectAndReconnect) {
    // A substituted drive letter behaves like a volume that can be removed and come back without administrator rights.
    writeFile(data / L"usb file.txt");
    wchar_t letter = 0;
    for (wchar_t c = L'Z'; c > L'E' && !letter; --c) if (!(GetLogicalDrives() & (1u << (c - L'A')))) letter = c;
    ASSERT_NE(letter, 0);
    const std::wstring dev = std::wstring(1, letter) + L":";
    ASSERT_TRUE(DefineDosDeviceW(0, dev.c_str(), data.path().c_str()));
    IndexingConfig cfg;
    cfg.extraFolders = {toUtf8(dev)};
    {
        auto app = launch(cfg);
        EXPECT_EQ(nameSet(app->index, "usb"), Set{"usb file.txt"});
        ASSERT_TRUE(DefineDosDeviceW(DDD_REMOVE_DEFINITION, dev.c_str(), nullptr));
        app->c->rescan({});  // touches the drive at once instead of waiting for the next access
        EXPECT_TRUE(eventually([&] { const auto s = app->c->status(); return s.volumes.at(0).state == VolumeState::Offline; }));
        EXPECT_EQ(nameSet(app->index, "usb"), Set{"usb file.txt"}) << "entries of an offline drive are kept";
        writeFile(data / L"usb second.txt");
        ASSERT_TRUE(DefineDosDeviceW(0, dev.c_str(), data.path().c_str()));
        EXPECT_TRUE(eventually([&] { return nameSet(app->index, "usb").size() == 2; }, std::chrono::seconds(30)));
        EXPECT_TRUE(ready(*app));
    }
    DefineDosDeviceW(DDD_REMOVE_DEFINITION, dev.c_str(), nullptr);
}
#else
TEST_F(CoordinatorTest, RootDisappearsAndReturns) {
    // The same steps as for an unplugged drive. Real mounting and unmounting is covered by tests/linux/filesystems.sh.
    TempDir away;
    writeFile(data / L"disk" / L"usb file.txt");
    IndexingConfig cfg;
    cfg.extraFolders = {utf8(data / L"disk")};
    auto app = launch(cfg);
    EXPECT_EQ(nameSet(app->index, "usb"), Set{"usb file.txt"});
    writeFile(data / L"disk" / L"usb file.txt", "changed");  // reported only after the folder is gone; must not count as deleted
    fs::rename(data / L"disk", away / L"disk");
    EXPECT_TRUE(eventually([&] { return app->c->status().volumes.at(0).state == VolumeState::Offline; }));
    EXPECT_EQ(nameSet(app->index, "usb"), Set{"usb file.txt"}) << "entries of an offline drive are kept";
    writeFile(away / L"disk" / L"usb second.txt");
    fs::rename(away / L"disk", data / L"disk");
    EXPECT_TRUE(eventually([&] { return nameSet(app->index, "usb").size() == 2; }, std::chrono::seconds(30)));
}
#endif
TEST_F(CoordinatorTest, ChurnStressStaysInSync) {
    auto app = launch();
    churn(app->index);
    expectInSync(*app);
}
TEST_F(CoordinatorTest, RepeatedStartAndStop) {
    for (int i = 0; i < 20; ++i) writeFile(data / (L"s" + std::to_wstring(i)));
    for (int i = 0; i < 15; ++i) {
        auto a = std::make_unique<App>();
        IndexingConfig cfg; cfg.discoverDrives = false; cfg.extraFolders = {root}; cfg.pollInterval = std::chrono::milliseconds(5);
        a->c = std::make_unique<IndexCoordinator>(a->index, store / L"index.a2index", cfg);
        a->c->start();
        std::this_thread::sleep_for(std::chrono::milliseconds(i * 7));  // also while still loading or scanning
        a->c->stop(i % 2 == 0);
    }
    auto app = launch();
    expectInSync(*app);
}

#ifdef _WIN32
// A file that moves to another folder while it is looked up must not be reported with its new name in the old folder.
TEST_F(CoordinatorTest, LookupIgnoresAMoveInBetween) {
    writeFile(data / L"a" / L"p");
    fs::create_directory(data / L"b");
    std::atomic<bool> done{false};
    std::thread mover([&] {
        std::error_code ec;
        while (!done) { fs::rename(data / L"a" / L"p", data / L"b" / L"q", ec); fs::rename(data / L"b" / L"q", data / L"a" / L"p", ec); }
    });
    int found = 0, wrong = 0;
    const std::string path = utf8(data / L"a" / L"p");
    for (const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2); std::chrono::steady_clock::now() < until;) {
        const auto r = sys::resolvePath(path);
        if (r.status != sys::ResolvedFile::Status::Found) continue;
        ++found;
        wrong += r.name != "p";
    }
    done = true;
    mover.join();
    EXPECT_GT(found, 0);
    EXPECT_EQ(wrong, 0) << "of " << found;
}
TEST_F(CoordinatorTest, LookupGivesTheLongName) {
    writeFile(data / L"a long file name.txt");
    wchar_t s[MAX_PATH * 2];
    if (!GetShortPathNameW((data / L"a long file name.txt").c_str(), s, MAX_PATH * 2) || std::wstring_view(s).find(L'~') == std::wstring_view::npos) GTEST_SKIP() << "no short names on this drive";
    EXPECT_EQ(sys::resolvePath(utf8(fs::path(s))).name, "a long file name.txt");
}
// The same without a journal, plus files that move to another folder while the report about their former place is being handled.
TEST_F(CoordinatorTest, NetworkPathChurnStaysInSync) {
    const std::string unc = "\\\\localhost\\" + root.substr(0, 1) + "$" + root.substr(2);
    if (GetFileAttributesW(toWide(unc).c_str()) == INVALID_FILE_ATTRIBUTES) GTEST_SKIP() << "administrative share not reachable";
    for (int i = 0; i < 8; ++i) writeFile(data / L"a" / (L"p" + std::to_wstring(i)));
    fs::create_directory(data / L"b");
    IndexingConfig cfg;
    cfg.extraFolders = {unc};
    auto app = launch(cfg);
    churn(app->index);
    for (const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3); std::chrono::steady_clock::now() < until;)
        for (const bool there : {true, false})
            for (int i = 0; i < 8; ++i) {
                const auto n = std::to_wstring(i);
                const fs::path a = data / L"a" / (L"p" + n), b = data / L"b" / (L"q" + n);
                std::error_code ec;
                fs::rename(there ? a : b, there ? b : a, ec);
            }
    std::set<std::string> have, want;
    for (const auto& p : onDisk()) want.insert(unc + p.substr(root.size()));
    if (eventually([&] { return (have = paths(app->index)) == want; })) return;
    for (const auto& p : have) if (!want.contains(p)) ADD_FAILURE() << "in the index but not on disk: " << p.substr(unc.size());
    for (const auto& p : want) if (!have.contains(p)) ADD_FAILURE() << "on disk but not in the index: " << p.substr(unc.size());
}
// The directory-watching path used for FAT, exFAT, ReFS and network folders, reached through this PC's loopback share if it exists.
TEST_F(CoordinatorTest, NetworkPathFallsBackToWatching) {
    const std::string unc = "\\\\localhost\\" + root.substr(0, 1) + "$" + root.substr(2);
    if (GetFileAttributesW(toWide(unc).c_str()) == INVALID_FILE_ATTRIBUTES) GTEST_SKIP() << "administrative share not reachable";
    writeFile(data / L"a" / L"one.txt");
    IndexingConfig cfg;
    cfg.extraFolders = {unc};
    auto app = launch(cfg);
    EXPECT_EQ(app->c->status().volumes.at(0).provider, ProviderKind::PathScan);
    const auto synced = [&] { std::set<std::string> want; for (const auto& p : onDisk()) want.insert(unc + p.substr(root.size())); return paths(app->index) == want; };
    EXPECT_TRUE(eventually(synced));
    writeFile(data / L"b" / L"two.txt");
    EXPECT_TRUE(eventually(synced));
    fs::rename(data / L"b", data / L"c");
    EXPECT_TRUE(eventually(synced));
    fs::remove_all(data / L"a");
    EXPECT_TRUE(eventually(synced));
}
#endif
