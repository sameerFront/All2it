#include <gtest/gtest.h>
#include "application/search_service.h"
#include "test_util.h"
using namespace a2;
using namespace a2::test;

TEST(SearchService, OnlyTheLatestRequestIsAnswered) {
    Tree t;
    for (int i = 0; i < 50000; ++i) t.file(1, "file" + std::to_string(i));
    std::mutex m;
    std::vector<std::uint64_t> tickets;
    std::string last;
    SearchService s(t.ix, [&](auto r) { std::lock_guard l(m); tickets.push_back(r->ticket); last = r->request.text; });
    std::uint64_t t1 = 0;
    for (int i = 0; i < 200; ++i) { SearchRequest r; r.text = "file" + std::to_string(i); t1 = s.submit(r); }
    EXPECT_TRUE(eventually([&] { std::lock_guard l(m); return !tickets.empty() && tickets.back() == t1; }));
    std::lock_guard l(m);
    EXPECT_EQ(last, "file199");
    EXPECT_TRUE(std::is_sorted(tickets.begin(), tickets.end()));
}
TEST(SearchService, CacheIsInvalidatedByChanges) {
    Tree t;
    t.file(1, "one");
    SearchService s(t.ix, [](auto) {});
    SearchRequest r; r.text = "one";
    EXPECT_FALSE(s.runNow(r).fromCache);
    EXPECT_TRUE(s.runNow(r).fromCache);
    t.file(1, "one more");
    const auto again = s.runNow(r);
    EXPECT_FALSE(again.fromCache);
    EXPECT_EQ(again.result.refs.size(), 2u);
}
TEST(SearchService, ScopeHiddenAndContent) {
    Tree t;
    const auto d = t.dir(1, "in"), h = t.file(d, "a hidden", 1, 1, attr::Hidden), f = t.file(d, "a"); (void)h;
    t.file(1, "a outside");
    SearchService s(t.ix, [](auto) {});
    s.setContentLookup([&](const QueryNode& n, const std::atomic<bool>&) { EXPECT_EQ(n.text, "hello"); return std::vector<SearchService::FileKey>{{t.vol, f}, {t.vol, 123456}}; });
    SearchRequest r; r.text = "a"; r.scope = P("C:\\in"); r.hideHidden = true;
    EXPECT_EQ(s.runNow(r).result.refs.size(), 1u);
    r.text = "content:hello a";
    EXPECT_EQ(s.runNow(r).result.refs.size(), 1u);
    r.text = "NOT content:hello";
    r.scope.clear(); r.hideHidden = false;
    EXPECT_EQ(s.runNow(r).result.refs.size(), 3u);
}
