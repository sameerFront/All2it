#include <gtest/gtest.h>
#include "application/analysis.h"
#include "indexing/index_coordinator.h"
#include "test_util.h"
using namespace a2;
using namespace a2::test;
static const std::atomic<bool> never{false};

class Analysis : public ::testing::Test {
protected:
    void index() {
        IndexingConfig cfg; cfg.discoverDrives = false; cfg.extraFolders = {d.utf8()};
        c = std::make_unique<IndexCoordinator>(ix, store / L"i", cfg);
        c->start();
        ASSERT_TRUE(eventually([&] { const auto s = c->status(); return !s.volumes.empty() && s.volumes[0].state == VolumeState::Ready; }));
    }
    std::string in(const wchar_t* p) const { return toUtf8((d / p).wstring()); }
    ~Analysis() override { if (c) c->stop(false); }
    TempDir d, store;
    FileIndex ix;
    std::unique_ptr<IndexCoordinator> c;
};
TEST_F(Analysis, DuplicatesByContentNotByNameOrSize) {
    const std::string big(300'000, 'q');
    std::string almost = big; almost[150'000] = 'x';  // same size, same beginning and end
    writeFile(d / L"a" / L"one.bin", big); writeFile(d / L"b" / L"two.dat", big); writeFile(d / L"c.bin", almost);
    writeFile(d / L"s1", "small"); writeFile(d / L"s2", "small"); writeFile(d / L"s3", "other");
    std::filesystem::create_hard_link(d / L"a" / L"one.bin", d / L"hardlink.bin");
    index();
    const auto g = analysis::duplicates(ix, "", 1, never, {});
    ASSERT_EQ(g.size(), 2u);
    EXPECT_EQ(g[0].items.size(), 2u);
    EXPECT_EQ(g[0].wasted, 300'000u);
    EXPECT_EQ(g[1].wasted, 5u);
    EXPECT_EQ(analysis::duplicates(ix, in(L"a"), 1, never, {}).size(), 0u);
    const std::atomic<bool> stop{true};
    EXPECT_TRUE(analysis::duplicates(ix, "", 1, stop, {}).empty());
}
TEST_F(Analysis, EmptyFoldersSkipLockedOnes) {
    std::filesystem::create_directories(d / L"empty" / L"nested" / L"deep");
    writeFile(d / L"full" / L"f");
    writeFile(d / L"locked" / L"hidden file");
    ASSERT_EQ(_wsystem((L"icacls \"" + (d / L"locked").wstring() + L"\" /deny *S-1-1-0:(RD) >nul").c_str()), 0);
    index();
    const auto e = analysis::emptyFolders(ix, "", 100, never, {});
    _wsystem((L"icacls \"" + (d / L"locked").wstring() + L"\" /remove:d *S-1-1-0 >nul").c_str());
    ASSERT_EQ(e.size(), 1u);
    EXPECT_EQ(e[0].path, in(L"empty"));
}
TEST_F(Analysis, UsageLargeOldAndCategories) {
    writeFile(d / L"v" / L"x" / L"film.mp4", std::string(5000, 'v')); writeFile(d / L"v" / L"clip.mp4", std::string(1000, 'v')); writeFile(d / L"doc.txt", std::string(200, 't'));
    std::filesystem::last_write_time(d / L"doc.txt", std::filesystem::file_time_type::clock::now() - std::chrono::hours(24 * 800));
    index();
    const auto u = analysis::diskUsage(ix, d.utf8());
    ASSERT_EQ(u.size(), 2u);
    EXPECT_EQ(u[0].size, 6000u); EXPECT_EQ(u[0].files, 2u); EXPECT_TRUE(u[0].folder);
    EXPECT_EQ(analysis::largeFiles(ix, "", 1000, 10, runner()).at(0).size, 5000u);
    const auto old = analysis::oldFiles(ix, "", static_cast<Seconds32>(std::time(nullptr) - 365 * 86400), 10, runner());
    ASSERT_EQ(old.size(), 1u);
    EXPECT_EQ(old[0].path, in(L"doc.txt"));
    const auto k = analysis::categories(ix, "");
    EXPECT_EQ(k.at(0).path, "video"); EXPECT_EQ(k[0].files, 2u);
}
TEST_F(Analysis, SimilarNames) {
    for (const wchar_t* n : {L"Budget 2023.xlsx", L"Budget_final v2.xlsx", L"budget (1).xlsx", L"Other.xlsx"}) writeFile(d / n, "1");
    index();
    const auto g = analysis::similarNames(ix, "", 100, never);
    ASSERT_EQ(g.size(), 1u);
    EXPECT_EQ(g[0].items.size(), 3u);
}
TEST(AnalysisParts, StemAndPictureHash) {
    EXPECT_EQ(analysis::normalisedStem("Report (2) - Copy.docx"), "report");
    EXPECT_EQ(analysis::normalisedStem("تقرير نهائي v3.pdf"), "تقرير");
    std::vector<unsigned char> a(72), b(72);
    for (std::size_t i = 0; i < 72; ++i) { a[i] = static_cast<unsigned char>(i * 37 % 200); b[i] = static_cast<unsigned char>(a[i] + 20); }
    EXPECT_EQ(analysis::differenceHash(a), analysis::differenceHash(b)) << "brightness must not matter";
}
TEST_F(Analysis, SimilarPictures) {
    for (const wchar_t* n : {L"a.jpg", L"b.jpg", L"c.jpg"}) writeFile(d / n, std::string(5000, 'p'));
    index();
    const auto thumb = [](const std::string& p) { std::vector<unsigned char> g(72); const int k = p.ends_with("c.jpg") ? 91 : 37; for (std::size_t i = 0; i < 72; ++i) g[i] = static_cast<unsigned char>(i * static_cast<std::size_t>(k) % 200); return g; };
    const auto g = analysis::similarPictures(ix, "", 100, thumb, never, {});
    ASSERT_EQ(g.size(), 1u);
    EXPECT_EQ(g[0].items.size(), 2u);
}
