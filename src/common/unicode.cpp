#include "common/unicode.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <QString>
#endif

#include <vector>

namespace a2 {

static void appendCodePoint(char32_t c, std::string& out) {
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (c >> 18));
        out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
}

void appendWtf8(std::wstring_view in, std::string& out) {
    for (std::size_t i = 0; i < in.size(); ++i) {
        char32_t c = in[i];
        if (c < 0x80) { out += static_cast<char>(c); continue; }
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < in.size() && in[i + 1] >= 0xDC00 && in[i + 1] < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10) + (in[i + 1] - 0xDC00);
            ++i;
        }
        appendCodePoint(c, out);
    }
}

std::string toUtf8(std::wstring_view in) {
    std::string out;
    out.reserve(in.size() + in.size() / 4);
    appendWtf8(in, out);
    return out;
}

char32_t nextCodePoint(const char*& p, const char* end) {
    const auto b0 = static_cast<unsigned char>(*p++);
    if (b0 < 0x80) return b0;
    const int extra = b0 >= 0xF0 ? 3 : b0 >= 0xE0 ? 2 : b0 >= 0xC0 ? 1 : 0;
    if (extra == 0 || end - p < extra) return b0;
    char32_t c = b0 & (0x3F >> extra);
    for (int i = 0; i < extra; ++i) {
        const auto b = static_cast<unsigned char>(p[i]);
        if ((b & 0xC0) != 0x80) return b0;
        c = (c << 6) | (b & 0x3F);
    }
    p += extra;
    return c;
}

std::wstring toWide(std::string_view in) {
    std::wstring out;
    out.reserve(in.size());
    const char* p = in.data();
    const char* end = p + in.size();
    while (p < end) {
        const char32_t c = nextCodePoint(p, end);
        if constexpr (sizeof(wchar_t) == 4) {
            out += static_cast<wchar_t>(c > 0x10FFFF ? 0xFFFD : c);
        } else if (c >= 0x10000 && c <= 0x10FFFF) {
            out += static_cast<wchar_t>(0xD800 + ((c - 0x10000) >> 10));
            out += static_cast<wchar_t>(0xDC00 + ((c - 0x10000) & 0x3FF));
        } else {
            out += static_cast<wchar_t>(c > 0xFFFF ? 0xFFFD : c);
        }
    }
    return out;
}

std::string asciiLowered(std::string_view s) {
    std::string r(s);
    for (char& c : r) c = asciiLower(c);
    return r;
}

// Canonical composition and locale-independent lower case.
static void normalizeLower(std::wstring& w) {
#ifdef _WIN32
    // Fails on lone surrogates; the un-normalised text is then still searchable.
    if (!IsNormalizedString(NormalizationC, w.data(), static_cast<int>(w.size()))) {
        const int need = NormalizeString(NormalizationC, w.data(), static_cast<int>(w.size()), nullptr, 0);
        if (need > 0) {
            std::wstring n(static_cast<std::size_t>(need), L'\0');
            const int got = NormalizeString(NormalizationC, w.data(), static_cast<int>(w.size()), n.data(), need);
            if (got > 0) { n.resize(static_cast<std::size_t>(got)); w = std::move(n); }
        }
    }
    std::wstring lower(w.size(), L'\0');
    const int n = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, w.data(), static_cast<int>(w.size()), lower.data(),
                                static_cast<int>(lower.size()), nullptr, nullptr, 0);
    if (n > 0) { lower.resize(static_cast<std::size_t>(n)); w = std::move(lower); }
#else
    w = QString::fromStdWString(w).normalized(QString::NormalizationForm_C).toLower().toStdWString();
#endif
}

std::string foldText(std::string_view utf8) {
    if (isAscii(utf8)) return asciiLowered(utf8);
    std::wstring w = toWide(utf8);

    normalizeLower(w);

    std::wstring folded;
    folded.reserve(w.size());
    for (wchar_t c : w) {
        switch (c) {
            case 0x0622: case 0x0623: case 0x0625: case 0x0671: folded += static_cast<wchar_t>(0x0627); break;
            case 0x0649: folded += static_cast<wchar_t>(0x064A); break;
            case 0x0629: folded += static_cast<wchar_t>(0x0647); break;
            case 0x0640: break;
            default:
                if (c >= 0x064B && c <= 0x0652) break;
                folded += c;
        }
    }
    // A name made only of marks must not fold to nothing, or it could never be matched.
    return toUtf8(folded.empty() ? w : folded);
}

}  // namespace a2
