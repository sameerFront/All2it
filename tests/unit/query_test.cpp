#include <gtest/gtest.h>
#include <ctime>
#include <random>
#include "core/query.h"
#include "test_util.h"
using namespace a2;
using test::P;
using T = QueryNode::Type;

static std::string show(const QueryNode& n) {
    auto kids = [&] { std::string s; for (const auto& k : n.kids) s += (s.empty() ? "" : " ") + show(*k); return s; };
    switch (n.type) {
        case T::All: return "all";
        case T::And: return "(and " + kids() + ")";
        case T::Or: return "(or " + kids() + ")";
        case T::Not: return "(not " + kids() + ")";
        case T::Name: return n.text;
        case T::Wildcard: return "wild:" + n.text;
        case T::Path: return "path:" + n.text;
        case T::Regex: return "re:" + n.text;
        case T::Ext: { std::string s = "ext:"; for (const auto& e : n.list) s += e + ";"; return s; }
        case T::KindIs: return "kind:" + std::string(kindName(n.kind));
        case T::Size: return "size:" + std::to_string(n.lo) + "-" + std::to_string(n.hi);
        case T::Time: return "time";
        case T::Attribute: return "attr:" + std::to_string(n.mask);
        case T::File: return "file";
        case T::Folder: return "folder";
        case T::Under: return "under:" + n.text;
        case T::Content: return (n.mask ? "phrase:" : "content:") + n.text;
    }
    return "?";
}
static std::string p(std::string_view q, ParseOptions o = {}) { return show(*parseQuery(q, o).root); }

TEST(Query, WordsAndOperators) {
    EXPECT_EQ(p(""), "all");
    EXPECT_EQ(p("invoice"), "invoice");
    EXPECT_EQ(p("Invoice 2024"), "(and invoice 2024)");
    EXPECT_EQ(p("\"two words\""), "two words");
    EXPECT_EQ(p("a OR b c"), "(or a (and b c))");
    EXPECT_EQ(p("(a | b) c"), "(and (or a b) c)");
    EXPECT_EQ(p("a AND NOT b"), "(and a (not b))");
    EXPECT_EQ(p("!b"), "(not b)");
    EXPECT_EQ(p("NOT NOT b"), "b");
    EXPECT_EQ(p("ORder NOTe and or"), "(and order note and or)");
}
TEST(Query, SpecExamples) {
    EXPECT_EQ(p("*.pdf"), "wild:*.pdf");
    EXPECT_EQ(p("ext:pdf"), "ext:pdf;");
    EXPECT_EQ(p("size:>100MB"), "size:104857601-18446744073709551615");
    EXPECT_EQ(p("path:\"D:\\Projects\""), P("path:d:\\projects"));
    EXPECT_EQ(p("kind:image"), "kind:image");
    EXPECT_EQ(p("NOT temp"), "(not temp)");
    EXPECT_EQ(p("ext:pdf OR ext:docx"), "(or ext:pdf; ext:docx;)");
    EXPECT_EQ(p("modified:today"), "time");
}
TEST(Query, Fields) {
    EXPECT_EQ(p("ext:.JPG;png,gif"), "ext:jpg;png;gif;");
    EXPECT_EQ(p("size:1kb..2kb"), "size:1024-2048");
    EXPECT_EQ(p("size:<=10"), "size:0-10");
    EXPECT_EQ(p("size:2mb"), "size:1572864-2621440");
    EXPECT_EQ(p("size:empty"), "size:0-0");
    EXPECT_EQ(p("is:hidden"), "attr:2");
    EXPECT_EQ(p("type:folder"), "folder");
    EXPECT_EQ(p("in:\"C:\\My Files\\\""), P("under:C:\\My Files"));
    EXPECT_EQ(p("drive:d"), kSep == '\\' ? "under:d:" : "under:d");
    EXPECT_EQ(p("src\\main"), P("path:src\\main"));
    EXPECT_EQ(p("C:\\Windows"), P("path:c:\\windows"));
    EXPECT_EQ(p("note:1"), "note:1");
    EXPECT_EQ(p("copy(1)"), "copy(1)");
    EXPECT_EQ(p("content:\"net total\""), "phrase:net total");
    EXPECT_EQ(p("regex:^a\\d+$"), "re:^a\\d+$");
}
TEST(Query, Modes) {
    ParseOptions o;
    o.matchPath = true;
    EXPECT_EQ(p("abc", o), "path:abc");
    o = {}; o.regexMode = true;
    EXPECT_EQ(p("a b|c", o), "re:a b|c");
    o = {}; o.contentMode = true;
    EXPECT_EQ(p("hello ext:txt", o), "(and content:hello ext:txt;)");
}
TEST(Query, DiagnosticsInsteadOfFailure) {
    for (const char* q : {"size:", "size:abc", "size:>", "modified:someday", "modified:2024-13", "kind:zzz", "regex:(", "a OR", "(a", "a)", "NOT", "\"open", "is:purple", "ext:", "size:5mb..1mb"}) {
        const auto r = parseQuery(q);
        EXPECT_TRUE(r.root) << q;
        EXPECT_FALSE(r.diagnostics.empty()) << q;
    }
    EXPECT_TRUE(parseQuery("a (b OR c) !d ext:x").diagnostics.empty());
}
TEST(Query, RelativeDatesUseLocalDays) {
    std::tm t{}; t.tm_year = 124; t.tm_mon = 4; t.tm_mday = 15; t.tm_hour = 13; t.tm_isdst = -1;  // Wed 2024-05-15 13:00 local
    ParseOptions o;
    o.now = static_cast<Seconds32>(std::mktime(&t));
    const auto at = [](int y, int m, int d) { std::tm x{}; x.tm_year = y - 1900; x.tm_mon = m - 1; x.tm_mday = d; x.tm_isdst = -1; return static_cast<std::uint64_t>(std::mktime(&x)); };
    const auto range = [&](const char* q) { const auto r = parseQuery(q, o); return std::pair(r.root->lo, r.root->hi); };
    EXPECT_EQ(range("modified:today"), std::pair(at(2024, 5, 15), at(2024, 5, 16) - 1));
    EXPECT_EQ(range("modified:yesterday"), std::pair(at(2024, 5, 14), at(2024, 5, 15) - 1));
    EXPECT_EQ(range("modified:thisweek"), std::pair(at(2024, 5, 12), at(2024, 5, 19) - 1));
    EXPECT_EQ(range("created:lastmonth"), std::pair(at(2024, 4, 1), at(2024, 5, 1) - 1));
    EXPECT_EQ(range("accessed:2023"), std::pair(at(2023, 1, 1), at(2024, 1, 1) - 1));
    EXPECT_EQ(range("modified:2024-01-01..2024-02"), std::pair(at(2024, 1, 1), at(2024, 3, 1) - 1));
    EXPECT_EQ(range("modified:7d").first, std::uint64_t{o.now} - 7 * 86400);
    EXPECT_EQ(range("modified:<2024-05-01"), std::pair(std::uint64_t{1}, at(2024, 5, 1) - 1));
}
TEST(Query, FuzzNeverCrashesOrHangs) {
    std::mt19937 rng(3);
    const std::vector<std::string> bits = {"(", ")", "\"", "!", "|", "&", " ", "AND ", "OR ", "NOT ", "size:", "modified:", "regex:", "ext:", "in:", ">", "<", "..", "1", "9999999999999999999999", "mb", "*", "?", "\\", "[", "{", "a", "\xD9", "\x80", "\xFF", "path:", ":", "-", "content:", "case:", std::string(1, '\0')};
    for (int i = 0; i < 30000; ++i) {
        std::string q;
        for (unsigned n = rng() % 14; n--;) q += bits[rng() % bits.size()];
        ParseOptions o;
        o.regexMode = rng() % 8 == 0; o.contentMode = rng() % 8 == 0; o.matchPath = rng() % 8 == 0;
        const auto r = parseQuery(q, o);
        ASSERT_TRUE(r.root);
        ASSERT_EQ(show(*cloneQuery(*r.root)), show(*r.root));
    }
    EXPECT_FALSE(parseQuery(std::string(100000, '(')).diagnostics.empty());
    EXPECT_FALSE(parseQuery(std::string(100000, 'a')).diagnostics.empty());
    std::string many; for (int i = 0; i < 2000; ++i) many += "a ";
    EXPECT_TRUE(parseQuery(many).root);
}
