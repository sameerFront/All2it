#include <gtest/gtest.h>
#include <map>
#include <random>
#include "test_util.h"
using namespace a2;
using namespace a2::test;

static EntryRef one(const Tree& t, std::uint64_t id) { const auto l = t.ix.read(); const auto v = t.ix.findAll(t.vol, id); return v.size() == 1 ? v[0] : kNoEntry; }

TEST(FileIndex, PathsMetadataAndLookup) {
    Tree t;
    const auto docs = t.dir(1, "Docs"), f = t.file(docs, "Plan.PDF", 5'000'000'000ULL, 42);
    const auto l = t.ix.read();
    const EntryRef e = t.ix.findAll(t.vol, f).at(0);
    EXPECT_EQ(t.ix.path(e), P("C:\\Docs\\Plan.PDF"));
    EXPECT_EQ(t.ix.parentPath(e), P("C:\\Docs"));
    EXPECT_EQ(t.ix.path(t.ix.findDirectory(t.vol, 1)), P("C:\\"));
    EXPECT_EQ(t.ix.size(e), 5'000'000'000ULL);
    EXPECT_EQ(t.ix.modified(e), 42u);
    EXPECT_EQ(t.ix.extensionText(t.ix.extension(e)), "pdf");
    EXPECT_EQ(t.ix.findPath(P("c:\\docs\\plan.pdf")), e);
    EXPECT_EQ(t.ix.findPath(P("C:\\Docs\\")), t.ix.findDirectory(t.vol, docs));
    EXPECT_EQ(t.ix.findPath(P("C:\\nope")), kNoEntry);
    EXPECT_EQ(t.ix.liveCount(), 3u);
}
TEST(FileIndex, RenameKeepsDirectoryChildren) {
    Tree t;
    const auto d = t.dir(1, "old"), f = t.file(d, "x.txt");
    FileRecord r;
    r.id = d; r.parentId = 1; r.name = "new"; r.attributes = attr::Directory;
    t.ix.write().upsert(t.vol, r);
    const auto l = t.ix.read();
    EXPECT_EQ(t.ix.path(t.ix.findAll(t.vol, f).at(0)), P("C:\\new\\x.txt"));
}
TEST(FileIndex, HardLinksAndSoleLinks) {
    Tree t;
    const auto a = t.dir(1, "a"), b = t.dir(1, "b"), f = t.file(a, "one.dll");
    FileRecord r;
    r.id = f; r.parentId = b; r.name = "two.dll";
    t.ix.write().upsert(t.vol, r, FileIndex::Links::Add);
    { const auto l = t.ix.read(); EXPECT_EQ(t.ix.findAll(t.vol, f).size(), 2u); }
    r.name = "three.dll";
    t.ix.write().upsert(t.vol, r, FileIndex::Links::Sole);
    const auto l = t.ix.read();
    ASSERT_EQ(t.ix.findAll(t.vol, f).size(), 1u);
    EXPECT_EQ(t.ix.path(t.ix.findAll(t.vol, f)[0]), P("C:\\b\\three.dll"));
}
TEST(FileIndex, RemovingDirectoryTakesSubtree) {
    Tree t;
    const auto a = t.dir(1, "a"), b = t.dir(a, "b"), keep = t.file(1, "keep");
    t.file(b, "deep"); t.file(a, "x");
    t.ix.write().removeId(t.vol, a);
    const auto l = t.ix.read();
    EXPECT_EQ(t.ix.liveCount(), 2u);
    EXPECT_EQ(t.ix.findAll(t.vol, keep).size(), 1u);
}
TEST(FileIndex, ChildBeforeParent) {
    Tree t;
    FileRecord f, d;
    f.id = 900; f.parentId = 800; f.name = "early.txt";
    d.id = 800; d.parentId = 1; d.name = "late"; d.attributes = attr::Directory;
    t.ix.write().upsert(t.vol, f);
    EXPECT_EQ(t.ix.liveCount(), 2u);  // the placeholder is not counted or shown
    t.ix.write().upsert(t.vol, d);
    const auto l = t.ix.read();
    EXPECT_EQ(t.ix.path(t.ix.findAll(t.vol, 900).at(0)), P("C:\\late\\early.txt"));
    EXPECT_EQ(t.ix.liveCount(), 3u);
}
TEST(FileIndex, NaturalOrder) {
    Tree t;
    const auto f2 = one(t, t.file(1, "file2.txt")), f10 = one(t, t.file(1, "File10.txt")), f02 = one(t, t.file(1, "file02b")), g = one(t, t.file(1, "file_1"));
    const auto l = t.ix.read();
    EXPECT_LT(t.ix.compareNames(f2, f10), 0);
    EXPECT_GT(t.ix.compareNames(f10, f02), 0);
    EXPECT_NE(t.ix.compareNames(g, f2), 0);
    EXPECT_EQ(t.ix.compareNames(f2, f2), 0);
}
TEST(FileIndex, SortPrefixNeverContradictsFullOrder) {
    Tree t;
    std::mt19937 rng(5);
    std::vector<EntryRef> es;
    for (int i = 0; i < 400; ++i) { std::string n(1 + rng() % 10, ' '); for (char& c : n) c = "aAb019 _.:"[rng() % 10]; es.push_back(one(t, t.file(1, n))); }
    const auto l = t.ix.read();
    for (auto a : es) for (auto b : es) if (sortPrefix(t.ix.searchName(a)) < sortPrefix(t.ix.searchName(b))) ASSERT_LT(t.ix.compareNames(a, b), 0) << t.ix.name(a) << " | " << t.ix.name(b);
}
// Random inserts, renames, moves and deletes compared with a plain map, including compaction and ranking in between.
TEST(FileIndex, RandomOperationsMatchModel) {
    Tree t;
    struct M { std::uint64_t parent; std::string name; bool dir; };
    std::map<std::uint64_t, M> model;
    std::mt19937 rng(99);
    std::vector<std::uint64_t> dirs{1};
    std::uint64_t next = 10'000;
    const auto randomName = [&] { static const char* w[] = {"Report", "ملف", "Éclair", "img", "x", "данные", "أحمد"}; return std::string(w[rng() % 7]) + std::to_string(rng() % 1000) + (rng() % 2 ? ".TXT" : ".pdf"); };
    for (int step = 0; step < 20000; ++step) {
        const int op = rng() % 10;
        if (op < 6 || model.empty()) {
            const bool dir = rng() % 10 == 0;
            FileRecord r; const std::string n = randomName();
            r.id = ++next; r.parentId = dirs[rng() % dirs.size()]; r.name = n; r.attributes = dir ? attr::Directory : 0; r.size = rng();
            t.ix.write().upsert(t.vol, r);
            model[r.id] = {r.parentId, n, dir};
            if (dir) dirs.push_back(r.id);
        } else {
            auto it = std::next(model.begin(), static_cast<std::ptrdiff_t>(rng() % std::min<std::size_t>(model.size(), 200)));
            if (it->second.dir) continue;
            if (op < 8) { it->second.name = randomName(); it->second.parent = dirs[rng() % dirs.size()]; FileRecord r; r.id = it->first; r.parentId = it->second.parent; r.name = it->second.name; t.ix.write().upsert(t.vol, r, FileIndex::Links::Sole); }
            else { t.ix.write().removeId(t.vol, it->first); model.erase(it); }
        }
        if (step % 5000 == 4999) { t.ix.refreshRanks(runner(), true); t.ix.compact(0.01); }
    }
    const auto l = t.ix.read();
    EXPECT_EQ(t.ix.liveCount(), model.size() + 1);
    for (const auto& [id, m] : model) {
        const auto v = t.ix.findAll(t.vol, id);
        ASSERT_EQ(v.size(), 1u);
        ASSERT_EQ(t.ix.name(v[0]), m.name);
        ASSERT_EQ(t.ix.id(t.ix.parent(v[0])), m.parent);
    }
}
TEST(FileIndex, CompactionRenumbersAndKeepsContent) {
    Tree t;
    std::vector<std::uint64_t> ids;
    for (int i = 0; i < 1000; ++i) ids.push_back(t.file(1, "f" + std::to_string(i)));
    { auto w = t.ix.write(); for (int i = 0; i < 900; ++i) w.removeId(t.vol, ids[static_cast<std::size_t>(i)]); }
    const auto epoch = t.ix.epoch();
    const EntryRef kept = t.ix.findAll(t.vol, ids[950]).at(0), gone = t.ix.slots() > 5 ? EntryRef{5} : kNoEntry;
    EXPECT_EQ(t.ix.renumbered(kept, epoch), kept);
    EXPECT_TRUE(t.ix.compact());
    EXPECT_EQ(t.ix.name(t.ix.renumbered(kept, epoch)), "f950");
    EXPECT_EQ(t.ix.renumbered(gone, epoch), kNoEntry);
    t.ix.forgetOldNumbers();
    EXPECT_EQ(t.ix.renumbered(kept, epoch), kNoEntry);
    EXPECT_NE(t.ix.epoch(), epoch);
    EXPECT_EQ(t.ix.slots(), 101u);
    EXPECT_EQ(names(t.ix, "f999"), std::vector<std::string>{"f999"});
    EXPECT_FALSE(t.ix.compact());
}
TEST(FileIndex, FolderNeverEndsUpInsideItself) {
    Tree t;
    const auto a = t.dir(1, "a"), b = t.dir(a, "b"), c = t.dir(b, "c");
    t.file(c, "f");
    FileRecord r;  // the same folder reported a second time, below its own child
    r.id = a; r.parentId = c; r.name = "a"; r.attributes = attr::Directory;
    t.ix.write().upsert(t.vol, r);
    EXPECT_EQ(nameSet(t.ix, "path:a\\b\\c\\f"), Set{"f"});
    const auto l = t.ix.read();
    EXPECT_EQ(t.ix.path(t.ix.findDirectory(t.vol, a)), P("C:\\a"));
}
