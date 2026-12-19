#include <gtest/gtest.h>
#include <random>
#include "test_util.h"
using namespace a2;
using namespace a2::test;

class SearchTest : public ::testing::Test {
protected:
    SearchTest() {
        projects = t.dir(1, "Projects"); src = t.dir(projects, "src"); hidden = t.dir(1, "Secret", attr::Hidden);
        t.file(projects, "Invoice 2024.pdf", 200'000'000, 1'710'000'000);
        t.file(projects, "invoice.docx", 1000, 1'600'000'000);
        t.file(src, "main.cpp", 3000, 1'711'000'000);
        t.file(src, "MyInvoiceParser.h", 10);
        t.file(hidden, "photo.JPG", 5'000'000'000ULL, 1'500'000'000, attr::Hidden);
        t.file(1, "فاتورة أحمد.txt", 7);
        t.file(1, "Ünicode Ärger.md", 0);
        t.file(1, "a[b]{c}.txt");
    }
    Tree t;
    std::uint64_t projects, src, hidden;
};
TEST_F(SearchTest, NamesAreSubstringsIgnoringCase) {
    EXPECT_EQ(nameSet(t.ix, "INVOICE"), (Set{"Invoice 2024.pdf", "invoice.docx", "MyInvoiceParser.h"}));
    EXPECT_EQ(nameSet(t.ix, "invoice 2024"), (Set{"Invoice 2024.pdf"}));
    EXPECT_EQ(nameSet(t.ix, "zzz"), Set{});
    EXPECT_EQ(nameSet(t.ix, "case:Invoice"), (Set{"Invoice 2024.pdf", "MyInvoiceParser.h"}));
    EXPECT_EQ(nameSet(t.ix, "[b]{"), (Set{"a[b]{c}.txt"}));
}
TEST_F(SearchTest, UnicodeAndArabic) {
    EXPECT_EQ(nameSet(t.ix, "ärger"), (Set{"Ünicode Ärger.md"}));
    EXPECT_EQ(nameSet(t.ix, "ÜNICODE"), (Set{"Ünicode Ärger.md"}));
    EXPECT_EQ(nameSet(t.ix, "احمد"), (Set{"فاتورة أحمد.txt"}));
    EXPECT_EQ(nameSet(t.ix, "فاتوره"), (Set{"فاتورة أحمد.txt"}));
    EXPECT_EQ(nameSet(t.ix, "case:أحمد"), (Set{"فاتورة أحمد.txt"}));
    EXPECT_EQ(nameSet(t.ix, "regex:^فاتور.\\s"), (Set{"فاتورة أحمد.txt"}));
    EXPECT_EQ(nameSet(t.ix, "*أحمد.txt"), (Set{"فاتورة أحمد.txt"}));
}
TEST_F(SearchTest, WildcardsCoverTheWholeName) {
    EXPECT_EQ(nameSet(t.ix, "*.pdf"), (Set{"Invoice 2024.pdf"}));
    EXPECT_EQ(nameSet(t.ix, "inv*"), (Set{"Invoice 2024.pdf", "invoice.docx"}));
    EXPECT_EQ(nameSet(t.ix, "*parser*"), (Set{"MyInvoiceParser.h"}));
    EXPECT_EQ(nameSet(t.ix, "ma?n.*"), (Set{"main.cpp"}));
    EXPECT_EQ(nameSet(t.ix, "?ünicode*"), Set{});
    EXPECT_EQ(nameSet(t.ix, "?nicode*"), (Set{"Ünicode Ärger.md"}));
    EXPECT_EQ(nameSet(t.ix, "startwith:main"), (Set{"main.cpp"}));
    EXPECT_EQ(nameSet(t.ix, "endwith:.h"), (Set{"MyInvoiceParser.h"}));
}
TEST_F(SearchTest, Filters) {
    EXPECT_EQ(nameSet(t.ix, "ext:pdf;docx"), (Set{"Invoice 2024.pdf", "invoice.docx"}));
    EXPECT_EQ(nameSet(t.ix, "kind:code"), (Set{"main.cpp", "MyInvoiceParser.h"}));
    EXPECT_EQ(nameSet(t.ix, "size:>100MB"), (Set{"Invoice 2024.pdf", "photo.JPG"}));
    EXPECT_EQ(nameSet(t.ix, "size:empty"), (Set{"Ünicode Ärger.md"}));
    EXPECT_EQ(nameSet(t.ix, "size:>4GB"), (Set{"photo.JPG"}));
    EXPECT_EQ(nameSet(t.ix, "modified:2017"), (Set{"photo.JPG"}));
    EXPECT_EQ(nameSet(t.ix, "is:hidden"), (Set{"Secret", "photo.JPG"}));
    EXPECT_EQ(nameSet(t.ix, "is:folder"), (Set{"Projects", "src", "Secret"}));
    EXPECT_EQ(nameSet(t.ix, "in:C:\\Projects"), (Set{"src", "Invoice 2024.pdf", "invoice.docx", "main.cpp", "MyInvoiceParser.h"}));
    EXPECT_EQ(nameSet(t.ix, "in:C:\\Projects\\src"), (Set{"main.cpp", "MyInvoiceParser.h"}));
    EXPECT_EQ(nameSet(t.ix, "in:C:\\Proj"), Set{});
    EXPECT_EQ(nameSet(t.ix, "in:C: is:file invoice"), (Set{"Invoice 2024.pdf", "invoice.docx", "MyInvoiceParser.h"}));
}
TEST_F(SearchTest, PathsMatchAcrossSeparators) {
    EXPECT_EQ(nameSet(t.ix, "cts\\sr"), (Set{"src", "main.cpp", "MyInvoiceParser.h"}));
    EXPECT_EQ(nameSet(t.ix, "src\\ma"), (Set{"main.cpp"}));
    EXPECT_EQ(nameSet(t.ix, "path:secret"), (Set{"Secret", "photo.JPG"}));
    EXPECT_EQ(nameSet(t.ix, "c:\\projects\\src\\main.cpp"), (Set{"main.cpp"}));
    EXPECT_EQ(nameSet(t.ix, "path:src NOT path:main"), (Set{"src", "MyInvoiceParser.h"}));
}
TEST_F(SearchTest, BooleanLogic) {
    EXPECT_EQ(nameSet(t.ix, "ext:pdf OR ext:md"), (Set{"Invoice 2024.pdf", "Ünicode Ärger.md"}));
    EXPECT_EQ(nameSet(t.ix, "invoice NOT ext:pdf"), (Set{"invoice.docx", "MyInvoiceParser.h"}));
    EXPECT_EQ(nameSet(t.ix, "(main | photo) !ext:jpg"), (Set{"main.cpp"}));
    EXPECT_EQ(names(t.ix, "").size(), t.ix.liveCount() - 1);
}
TEST_F(SearchTest, Ordering) {
    EXPECT_EQ(names(t.ix, "invoice").at(0), "invoice.docx");  // whole stem first
    EXPECT_EQ(names(t.ix, "invoice").at(2), "MyInvoiceParser.h");
    SearchOptions o;
    o.sort = SortKey::Size; o.descending = true;
    EXPECT_EQ(names(t.ix, "is:file", o).at(0), "photo.JPG");
    o = {}; o.sort = SortKey::Modified;
    EXPECT_EQ(names(t.ix, "invoice", o).at(0), "invoice.docx");
    o.sort = SortKey::Path;
    EXPECT_EQ(names(t.ix, "ext:cpp;h;jpg", o), (std::vector<std::string>{"main.cpp", "MyInvoiceParser.h", "photo.JPG"}));
    o.sort = SortKey::Type;
    EXPECT_EQ(names(t.ix, "ext:pdf;cpp", o), (std::vector<std::string>{"main.cpp", "Invoice 2024.pdf"}));
}
TEST_F(SearchTest, CancelledSearchReturnsNothing) {
    const std::atomic<bool> stop{true};
    SearchOptions o;
    o.cancel = &stop;
    const auto r = executeSearch(t.ix, *parseQuery("path:a").root, o, runner());
    EXPECT_TRUE(r.cancelled);
    EXPECT_TRUE(r.refs.empty());
}

// The optimised executor must agree with a direct evaluation over every entry, for every sort order, with ranked,
// unranked, renamed and deleted entries mixed together.
TEST(SearchProperty, MatchesBruteForceAndSortsTotally) {
    Tree t;
    std::mt19937 rng(21);
    const char* words[] = {"Report", "final", "IMG", "backup", "ملف", "تقرير", "Über", "v2", "data", "résumé"};
    const char* exts[] = {".txt", ".PDF", ".jpg", "", ".tar.gz"};
    const auto randomName = [&] { std::string n; for (unsigned k = 1 + rng() % 3; k--;) n += words[rng() % 10] + std::string(rng() % 2 ? "_" : " ") + std::to_string(rng() % 50); return n + exts[rng() % 5]; };
    std::vector<std::uint64_t> dirs{1}, files;
    for (int i = 0; i < 30000; ++i) {
        if (rng() % 20 == 0) dirs.push_back(t.dir(dirs[rng() % dirs.size()], randomName()));
        else files.push_back(t.file(dirs[rng() % dirs.size()], randomName(), rng() % 3 ? rng() % 100000 : 0x1'0000'0000ULL + rng(), 1'600'000'000 + rng() % 100'000'000));
        if (i == 20000) t.ix.refreshRanks(runner(), true);
    }
    {
        auto w = t.ix.write();
        for (int i = 0; i < 3000; ++i) {
            const auto id = files[rng() % files.size()];
            if (rng() % 2) { w.removeId(t.vol, id); continue; }
            FileRecord r; const std::string n = randomName();
            r.id = id; r.parentId = dirs[rng() % dirs.size()]; r.name = n; r.size = 1;
            w.upsert(t.vol, r, FileIndex::Links::Sole);
        }
    }
    const auto has = [](std::string_view hay, std::string_view needle) { return foldText(hay).find(foldText(needle)) != std::string::npos; };
    struct Case { const char* query; std::function<bool(const FileIndex&, EntryRef)> expect; };
    const std::vector<Case> cases = {
        {"report", [&](auto& ix, auto e) { return has(ix.name(e), "report"); }},
        {"final backup", [&](auto& ix, auto e) { return has(ix.name(e), "final") && has(ix.name(e), "backup"); }},
        {"ملف", [&](auto& ix, auto e) { return has(ix.name(e), "ملف"); }},
        {"RÉSUMÉ", [&](auto& ix, auto e) { return has(ix.name(e), "résumé"); }},
        {"über", [&](auto& ix, auto e) { return has(ix.name(e), "über"); }},
        {"report*.pdf", [&](auto& ix, auto e) { const auto n = foldText(ix.name(e)); return n.starts_with("report") && n.ends_with(".pdf"); }},
        {"path:img", [&](auto& ix, auto e) { return has(ix.path(e), "img"); }},
        {"2\\i", [&](auto& ix, auto e) { return has(ix.path(e), P("2\\i")); }},
        {"data OR v2", [&](auto& ix, auto e) { return has(ix.name(e), "data") || has(ix.name(e), "v2"); }},
        {"!_", [&](auto& ix, auto e) { return !has(ix.name(e), "_"); }},
        {"ext:jpg size:>4GB", [&](auto& ix, auto e) { return !ix.isDirectory(e) && foldText(ix.name(e)).ends_with(".jpg") && ix.size(e) > (4ULL << 30); }},
        {"regex:^data.\\d+\\.txt$", [&](auto& ix, auto e) { const auto n = foldText(ix.name(e)); if (!n.starts_with("data") || !n.ends_with(".txt") || n.size() < 10) return false; return n.substr(5, n.size() - 9).find_first_not_of("0123456789") == std::string::npos; }},
        {"", [](auto&, auto) { return true; }},
    };
    for (const auto& c : cases) {
        std::set<EntryRef> want;
        { const auto l = t.ix.read(); for (EntryRef e = 0; e < t.ix.slots(); ++e) if (t.ix.visible(e) && c.expect(t.ix, e)) want.insert(e); }
        for (const SortKey k : {SortKey::Relevance, SortKey::Name, SortKey::Path, SortKey::Size, SortKey::Modified, SortKey::Created, SortKey::Accessed, SortKey::Type}) {
            SearchOptions o;
            o.sort = k;
            const auto r = executeSearch(t.ix, *parseQuery(c.query).root, o, runner());
            ASSERT_EQ(std::set<EntryRef>(r.refs.begin(), r.refs.end()), want) << c.query;
            ASSERT_EQ(r.refs.size(), want.size()) << c.query;
            o.descending = true;
            auto d = executeSearch(t.ix, *parseQuery(c.query).root, o, runner()).refs;
            std::reverse(d.begin(), d.end());
            ASSERT_EQ(d, r.refs) << c.query;
            const auto l = t.ix.read();
            for (std::size_t i = 1; i < r.refs.size(); ++i) {
                const EntryRef a = r.refs[i - 1], b = r.refs[i];
                if (k == SortKey::Name) ASSERT_LT(t.ix.compareNames(a, b), 0);
                if (k == SortKey::Size) ASSERT_LE(t.ix.size(a), t.ix.size(b));
                if (k == SortKey::Modified) ASSERT_LE(t.ix.modified(a), t.ix.modified(b));
            }
        }
    }
}
// Large results take a different ordering path (rank table plus radix sort); it must give the same order.
TEST(SearchProperty, LargeResultsAreOrderedExactly) {
    Tree t;
    std::mt19937_64 rng(4);
    {
        auto w = t.ix.write();
        for (std::uint64_t i = 0; i < 400'000; ++i) {
            FileRecord r;
            const std::string n = "n" + std::to_string(rng() % 900'000) + (i % 3 ? ".a" : ".bb");
            r.id = 1000 + i; r.parentId = 1; r.name = n;
            r.size = i % 5 ? rng() % 1000 : (3ULL << 30) + rng() % 64;  // neighbours that share a compressed code
            r.modified = static_cast<Seconds32>(1 + rng() % 4'000'000'000);
            w.upsert(t.vol, r);
        }
    }
    t.ix.refreshRanks(runner(), true);
    for (int i = 0; i < 500; ++i) t.file(1, "n" + std::to_string(rng() % 900'000) + ".new", rng() % 1000);
    for (const SortKey k : {SortKey::Relevance, SortKey::Name, SortKey::Size, SortKey::Modified, SortKey::Type}) {
        SearchOptions o;
        o.sort = k;
        const auto r = executeSearch(t.ix, *parseQuery("n").root, o, runner()).refs;
        ASSERT_EQ(r.size(), 400'500u);
        const auto l = t.ix.read();
        const auto key = [&](EntryRef e) -> std::pair<std::uint64_t, std::string_view> {
            return {k == SortKey::Size ? t.ix.size(e) : k == SortKey::Modified ? t.ix.modified(e) : 0, k == SortKey::Type ? t.ix.extensionText(t.ix.extension(e)) : std::string_view()};
        };
        for (std::size_t i = 1; i < r.size(); ++i) {
            const auto a = key(r[i - 1]), b = key(r[i]);
            ASSERT_LE(a, b) << static_cast<int>(k);
            if (a == b) ASSERT_LT(t.ix.compareNames(r[i - 1], r[i]), 0) << static_cast<int>(k);
        }
    }
}
