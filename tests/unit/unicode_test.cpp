#include <gtest/gtest.h>
#include "common/unicode.h"
using namespace a2;

TEST(Unicode, RoundTripsEveryKindOfCodeUnit) {
    std::wstring w = L"plain \u00e9 \u0645\u0644\u0641 \u4e2d \U0001F600";
    EXPECT_EQ(toWide(toUtf8(w)), w);
}
TEST(Unicode, LoneSurrogatesSurvive) {
    const std::wstring w = {L'a', wchar_t(0xD800), L'b', wchar_t(0xDC00)};
    EXPECT_EQ(toWide(toUtf8(w)), w);
}
TEST(Unicode, InvalidBytesNeverHang) {
    for (int b = 0x80; b < 0x100; ++b) EXPECT_FALSE(toWide(std::string(3, char(b))).empty());
}
TEST(Unicode, FoldsCaseBeyondAscii) {
    EXPECT_EQ(foldText("ÉCOLE Привет"), "école привет");
    EXPECT_EQ(foldText("README.TXT"), "readme.txt");
}
TEST(Unicode, FoldsDecomposedToComposed) { EXPECT_EQ(foldText("cafe\xCC\x81"), "café"); }
TEST(Unicode, UnifiesArabicLetterForms) {
    EXPECT_EQ(foldText("أحمد"), foldText("احمد"));
    EXPECT_EQ(foldText("فاتورة"), foldText("فاتوره"));
    EXPECT_EQ(foldText("مُحَمَّد"), foldText("محمد"));
    EXPECT_EQ(foldText("مـــلف"), foldText("ملف"));
    EXPECT_NE(foldText("ملف"), foldText("علف"));
}
TEST(Unicode, NameOfOnlyMarksDoesNotVanish) { EXPECT_FALSE(foldText("\xD9\x80").empty()); }
