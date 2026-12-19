#include <gtest/gtest.h>
#include <random>
#include "storage/index_store.h"
#include "test_util.h"
using namespace a2;
using namespace a2::test;

static std::vector<std::string> dump(const FileIndex& ix) {
    const auto l = ix.read();
    std::vector<std::string> v;
    for (EntryRef e = 0; e < ix.slots(); ++e) if (ix.alive(e)) v.push_back(ix.path(e) + "|" + std::to_string(ix.size(e)) + "|" + std::to_string(ix.modified(e)) + "|" + std::to_string(ix.attributes(e)));
    std::sort(v.begin(), v.end());
    return v;
}
static void fill(Tree& t) {
    const auto d = t.dir(1, "مجلد"), k = t.dir(d, "Kids");
    for (int i = 0; i < 500; ++i) t.file(i % 2 ? d : k, "File " + std::to_string(i) + ".TXT", i % 7 ? static_cast<std::uint64_t>(i) : 6'000'000'000ULL, static_cast<Seconds32>(1000 + i));
    auto w = t.ix.write();
    w.volume(t.vol).nextUsn = 777; w.volume(t.vol).journalId = 5; w.volume(t.vol).scanComplete = true;
    w.removeId(t.vol, 110);
}
TEST(IndexStore, RoundTrip) {
    TempDir dir;
    Tree t; fill(t);
    t.ix.refreshRanks(runner(), true);
    IndexStore s(dir / L"x.a2index");
    ASSERT_TRUE(s.save(t.ix));
    FileIndex b;
    ASSERT_EQ(s.load(b), IndexStore::LoadResult::Loaded);
    EXPECT_EQ(dump(b), dump(t.ix));
    EXPECT_EQ(b.volumeInfo(0).nextUsn, 777);
    EXPECT_EQ(b.volumeInfo(0).root, "C:");
    EXPECT_EQ(names(b, "file 1*"), names(t.ix, "file 1*"));
    Tree more;  // the loaded index keeps accepting changes
    FileRecord r; r.id = 9999; r.parentId = 1; r.name = "added.new";
    b.write().upsert(0, r);
    EXPECT_EQ(names(b, "added").size(), 1u);
}
TEST(IndexStore, MissingFile) { TempDir d; FileIndex ix; EXPECT_EQ(IndexStore(d / L"none").load(ix), IndexStore::LoadResult::Missing); }
TEST(IndexStore, EveryKindOfDamageIsDetected) {
    TempDir dir;
    Tree t; fill(t);
    const auto file = dir / L"x.a2index";
    IndexStore s(file);
    ASSERT_TRUE(s.save(t.ix));
    std::string good;
    { std::ifstream f(file, std::ios::binary); good.assign(std::istreambuf_iterator<char>(f), {}); }
    std::mt19937 rng(1);
    for (int i = 0; i < 300; ++i) {
        std::string bad = good;
        if (i % 3 == 0) bad.resize(rng() % good.size());
        else bad[rng() % bad.size()] ^= static_cast<char>(1 + rng() % 255);
        if (bad == good) continue;
        { std::ofstream f(file, std::ios::binary); f << bad; }
        FileIndex b;
        const auto r = s.load(b);
        ASSERT_NE(r, IndexStore::LoadResult::Loaded) << "mutation " << i;
        ASSERT_EQ(b.slots(), 0u);
        FileRecord root; root.id = 1; root.name = "C:"; root.attributes = attr::Directory;  // and it is usable afterwards
        VolumeInfo v; v.key = "k"; v.rootId = 1;
        auto w = b.write(); w.upsert(w.addVolume(v), root);
    }
}
TEST(IndexStore, FailedSaveKeepsThePreviousSnapshot) {
    TempDir dir;
    Tree t; fill(t);
    IndexStore s(dir / L"x.a2index");
    ASSERT_TRUE(s.save(t.ix));
    const auto size = s.fileSize();
    // Holding the temporary file open makes the next save fail the way a full or write-protected disk does.
    const HANDLE h = CreateFileW((dir / L"x.a2index.tmp").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    ASSERT_NE(h, INVALID_HANDLE_VALUE);
    std::string err;
    EXPECT_FALSE(s.save(t.ix, &err));
    EXPECT_FALSE(err.empty());
    CloseHandle(h);
    EXPECT_EQ(s.fileSize(), size);
    FileIndex b;
    EXPECT_EQ(s.load(b), IndexStore::LoadResult::Loaded);
}
