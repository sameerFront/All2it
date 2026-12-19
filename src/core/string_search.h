#pragma once
#include <emmintrin.h>

#include <bit>
#include <cstddef>
#include <string>
#include <string_view>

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
        const __m128i v0 = _mm_set1_epi8(needle_[0]), v1 = _mm_set1_epi8(needle_[m - 1]), k0 = _mm_set1_epi8(mask(needle_[0])), k1 = _mm_set1_epi8(mask(needle_[m - 1]));
        std::size_t from = 0, i = 0;
        for (; i + m - 1 + 16 <= n; i += 16) {
            const __m128i a = _mm_or_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(hay + i)), k0);
            const __m128i b = _mm_or_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(hay + i + m - 1)), k1);
            auto bits = static_cast<unsigned>(_mm_movemask_epi8(_mm_and_si128(_mm_cmpeq_epi8(a, v0), _mm_cmpeq_epi8(b, v1))));
            for (; bits; bits &= bits - 1) {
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
    static std::size_t findSse2(const SubstringFinder&, const char*, std::size_t);
    static std::size_t findAvx2(const SubstringFinder&, const char*, std::size_t);

    std::string needle_;
    bool caseSensitive_;
    Impl impl_;
};

}  // namespace a2
