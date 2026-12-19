#include <gtest/gtest.h>
#include <chrono>
#include <random>
#include <regex>
#include "core/regex.h"
using namespace a2;

static bool match(std::string_view p, std::string_view t, bool cs = false) {
    std::string err;
    const auto r = Regex::compile(p, cs, &err);
    EXPECT_TRUE(r) << p << ": " << err;
    if (!r) return false;
    Regex::Matcher m(*r);
    const bool first = m.matches(t);
    EXPECT_EQ(first, m.matches(t)) << "cached states must give the same answer";
    return first;
}
TEST(Regex, Syntax) {
    EXPECT_TRUE(match("^img_\\d{4}\\.jpe?g$", "IMG_2041.JPG"));
    EXPECT_FALSE(match("^img_\\d{4}\\.jpe?g$", "IMG_204.JPG"));
    EXPECT_TRUE(match("(foo|bar)+baz", "xfoobarbaz"));
    EXPECT_TRUE(match("a.c", "a\xD9\x85" "c"));  // '.' takes a whole code point
    EXPECT_FALSE(match("^a.c$", "a\xD9\x85\xD9\x85" "c"));
    EXPECT_TRUE(match("[^a-z]", "abc1"));
    EXPECT_FALSE(match("[^a-z]", "abc"));
    EXPECT_TRUE(match("[\\d.]+x", "1.2x"));
    EXPECT_TRUE(match("ملف", "ملف 3.txt"));
    EXPECT_TRUE(match("a{b", "xa{b"));
    EXPECT_TRUE(match("^$", ""));
    EXPECT_FALSE(match("report", "REPORT", true));
    EXPECT_TRUE(match("\\w+\\s\\w+", "hello world"));
    EXPECT_TRUE(match("a{0}b", "b"));
}
TEST(Regex, RejectsWithMessage) {
    for (const char* p : {"", "(", ")", "a)", "[", "[b-a]", "*a", "a{3,1}", "a{999}", "(?=x)", "(?<n>x)", "\\1", "\\", "\\q", "^*", "((((a{200}){200}){200}){200})"}) {
        std::string err;
        EXPECT_FALSE(Regex::compile(p, false, &err)) << p;
        EXPECT_FALSE(err.empty()) << p;
    }
    EXPECT_FALSE(Regex::compile(std::string(5000, 'a'), false, nullptr));
    EXPECT_FALSE(Regex::compile(std::string(500, '(') + "a" + std::string(500, ')'), false, nullptr));
}
TEST(Regex, FindReturnsLongestAtLeftmost) {
    const auto r = Regex::compile("\\d+", false, nullptr);
    Regex::Matcher m(*r);
    const auto f = m.find("ab123c45");
    ASSERT_TRUE(f);
    EXPECT_EQ(f->first, 2u);
    EXPECT_EQ(f->second, 3u);
    EXPECT_EQ(m.find("ab123c45", 5)->first, 6u);
    EXPECT_FALSE(m.find("abc"));
}
TEST(Regex, CatastrophicPatternsStayLinear) {
    const std::string text(250, 'a');
    const auto t0 = std::chrono::steady_clock::now();
    for (const char* p : {"(a+)+b", "(a|aa)+b", "(a*)*b", "(.*)(.*)(.*)(.*)b", "a?a?a?a?a?a?a?a?a?a?a?a?a?a?a?a?aaaaaaaaaaaaaaaab"}) EXPECT_FALSE(match(p, text));
    EXPECT_LT(std::chrono::steady_clock::now() - t0, std::chrono::seconds(2));
}
TEST(Regex, AgreesWithStdRegex) {
    std::mt19937 rng(11);
    const std::vector<std::string> atoms = {"a", "b", "c", ".", "[ab]", "[^a]", "(a|b)", "(ab|c)", "(a|bc)"};
    const std::vector<std::string> quant = {"", "", "", "*", "+", "?", "{2}", "{1,2}"};
    for (int i = 0; i < 4000; ++i) {
        std::string p = rng() % 4 ? "" : "^";
        for (unsigned k = 0, n = 1 + rng() % 4; k < n; ++k) p += atoms[rng() % atoms.size()] + quant[rng() % quant.size()];
        if (rng() % 4 == 0) p += "$";
        const std::regex ref(p);
        const auto mine = Regex::compile(p, true, nullptr);
        ASSERT_TRUE(mine) << p;
        Regex::Matcher m(*mine);
        for (int j = 0; j < 8; ++j) {
            std::string t(rng() % 8, ' ');
            for (char& c : t) c = "abcd"[rng() % 4];
            ASSERT_EQ(m.matches(t), std::regex_search(t, ref)) << p << " on " << t;
        }
    }
}
TEST(Regex, RequiredLiteral) {
    const auto lit = [](const char* p, bool cs = false) { return Regex::compile(p, cs, nullptr)->requiredLiteral(); };
    EXPECT_EQ(lit("^IMG_\\d{4}\\.jpeg$"), ".jpeg");
    EXPECT_EQ(lit("abc"), "abc");
    EXPECT_EQ(lit("abc?d"), "ab");
    EXPECT_EQ(lit("(abc)+x"), "x");
    EXPECT_EQ(lit("(abc)def"), "abcdef");
    EXPECT_EQ(lit("abc|def"), "");
    EXPECT_EQ(lit("[ab]c"), "c");
    EXPECT_EQ(lit("Abc", true), "abc");
}
