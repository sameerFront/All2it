#pragma once
#include <bit>
#include <cstddef>
#include <string>
#include <string_view>

#include "core/simd.h"

namespace a2 {

// Substring finder with ASCII case folding applied to the haystack on the fly. Picks AVX2 at run time when the CPU has it.
class SubstringFinder {
public:
    static constexpr std::size_t npos = static_cast<std::size_t>(-1);
    // `needle` must already be folded (foldText) when caseSensitive is false.
    explicit SubstringFinder(std::string needle, bool caseSensitive = false);

    std::size_t find(const char* hay, std::size_t n) const { return impl_(*this, hay, n); }
    std::size_t find(std::string_view hay) const { return find(hay.data(), hay.size()); }
    bool contains(std::string_view hay) const { return find(hay) != npos; }
    // Compares left to right and stops at the first difference, so a zero-terminated text is never read past its end.
    bool equalsAt(const char* hay) const {
        for (std::size_t i = 0; i < needle_.size(); ++i)
            if ((caseSensitive_ ? hay[i] : lower(hay[i])) != needle_[i]) return false;
        return true;
    }
    // Calls onHit(position) for every match in order; onHit returns the position from which to go on.
    template <class F> void scan(const char* hay, std::size_t n, F&& onHit) const {
        const std::size_t m = needle_.size();
        if (m == 0 || n < m) return;
        const auto mask = [this](char c) { return static_cast<char>(!caseSensitive_ && c >= 'a' && c <= 'z' ? 0x20 : 0); };
        const PairMatcher pair(needle_[0], mask(needle_[0]), needle_[m - 1], mask(needle_[m - 1]));
        std::size_t from = 0, i = 0;
        for (; i + m - 1 + 16 <= n; i += 16) {
            for (unsigned bits = pair.bits(hay + i, hay + i + m - 1); bits; bits &= bits - 1) {
                const std::size_t p = i + static_cast<std::size_t>(std::countr_zero(bits));
                if (p >= from && equalsAt(hay + p)) from = onHit(p);
            }
        }
        for (; i + m <= n; ++i) if (i >= from && equalsAt(hay + i)) from = onHit(i);
    }
    const std::string& needle() const { return needle_; }
    bool caseSensitive() const { return caseSensitive_; }

private:
    static constexpr char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c | 0x20) : c; }
    using Impl = std::size_t (*)(const SubstringFinder&, const char*, std::size_t);
    static std::size_t findScalar(const SubstringFinder&, const char*, std::size_t);
    static std::size_t find16(const SubstringFinder&, const char*, std::size_t);
#if A2_X86
    static std::size_t findAvx2(const SubstringFinder&, const char*, std::size_t);
#endif

    std::string needle_;
    bool caseSensitive_;
    Impl impl_;
};

}  // namespace a2
