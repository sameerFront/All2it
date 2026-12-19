#pragma once
#include <string>
#include <string_view>

namespace a2 {

// Lossless UTF-16 <-> WTF-8. NTFS names are arbitrary 16-bit units, so lone surrogates must round-trip.
void appendWtf8(std::wstring_view in, std::string& out);
std::string toUtf8(std::wstring_view in);
std::wstring toWide(std::string_view in);

inline bool isAscii(std::string_view s) {
    for (unsigned char c : s) if (c & 0x80) return false;
    return true;
}
constexpr char asciiLower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c | 0x20) : c; }
std::string asciiLowered(std::string_view s);

// Case folding used for both index and query text: NFC, invariant lower-casing, and Arabic letter unification
// (hamza forms of alef -> bare alef, alef maksura -> yeh, teh marbuta -> heh, harakat and tatweel removed).
std::string foldText(std::string_view utf8);

// Decodes one code point and advances `p`. Invalid bytes are returned as-is, so it never gets stuck.
char32_t nextCodePoint(const char*& p, const char* end);

}  // namespace a2
