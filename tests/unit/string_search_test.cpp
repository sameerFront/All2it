#include <gtest/gtest.h>
#include <random>
#include "common/unicode.h"
#include "core/string_search.h"
using namespace a2;

TEST(SubstringFinder, Basics) {
    EXPECT_EQ(SubstringFinder("report").find("Annual REPORT.pdf"), 7u);
    EXPECT_EQ(SubstringFinder("x").find(""), SubstringFinder::npos);
    EXPECT_EQ(SubstringFinder("").find("abc"), 0u);
    EXPECT_FALSE(SubstringFinder("report", true).contains("REPORT"));
    EXPECT_TRUE(SubstringFinder("REP", true).contains("REPORT"));
}
TEST(SubstringFinder, DoesNotConfuseSymbolsThatDifferByTheCaseBit) {
    EXPECT_FALSE(SubstringFinder("@").contains("`"));
    EXPECT_FALSE(SubstringFinder("[").contains("{"));
    EXPECT_FALSE(SubstringFinder("a{").contains("A["));
}
TEST(SubstringFinder, AgreesWithNaiveSearch) {
    std::mt19937 rng(7);
    const std::string alphabet = "aAbB.1\xD9\x85 ";
    for (int round = 0; round < 20000; ++round) {
        std::string hay(rng() % 200, ' '), needle(1 + rng() % 6, ' ');
        for (char& c : hay) c = alphabet[rng() % alphabet.size()];
        for (char& c : needle) c = asciiLower(alphabet[rng() % alphabet.size()]);
        ASSERT_EQ(SubstringFinder(needle).find(hay), asciiLowered(hay).find(needle)) << hay << " / " << needle;
    }
}
