#include "core/string_search.h"

#include <bit>
#include <cstring>

#include "common/unicode.h"

#if A2_X86
#include <immintrin.h>
#ifdef _MSC_VER
#include <intrin.h>
#define A2_AVX2
#else
#define A2_AVX2 __attribute__((target("avx2")))
#endif
#endif

namespace a2 {
namespace {
#if A2_X86
bool cpuHasAvx2() {
#ifndef _MSC_VER
    return __builtin_cpu_supports("avx2");
#else
    static const bool has = [] {
        int r[4];
        __cpuid(r, 0);
        if (r[0] < 7) return false;
        __cpuid(r, 1);
        const bool osxsave = (r[2] & (1 << 27)) != 0, avx = (r[2] & (1 << 28)) != 0;
        if (!osxsave || !avx || (_xgetbv(0) & 6) != 6) return false;
        __cpuidex(r, 7, 0);
        return (r[1] & (1 << 5)) != 0;
    }();
    return has;
#endif
}
#endif
// 0x20 for lower-case letters so `(byte | mask) == letter` matches both cases; 0 for everything else.
char foldMask(char c, bool caseSensitive) { return (!caseSensitive && c >= 'a' && c <= 'z') ? 0x20 : 0; }
}  // namespace

SubstringFinder::SubstringFinder(std::string needle, bool caseSensitive)
    : needle_(std::move(needle)), caseSensitive_(caseSensitive), impl_(&find16) {
#if A2_X86
    if (cpuHasAvx2()) impl_ = &findAvx2;
#endif
}

std::size_t SubstringFinder::findScalar(const SubstringFinder& f, const char* hay, std::size_t n) {
    const std::size_t m = f.needle_.size();
    if (m == 0) return 0;
    if (n < m) return npos;
    const char first = f.needle_[0], mask = foldMask(first, f.caseSensitive_);
    for (std::size_t i = 0; i + m <= n; ++i)
        if (static_cast<char>(hay[i] | mask) == first && f.equalsAt(hay + i)) return i;
    return npos;
}

std::size_t SubstringFinder::find16(const SubstringFinder& f, const char* hay, std::size_t n) {
    const std::size_t m = f.needle_.size();
    if (m == 0) return 0;
    if (n < m) return npos;
    const char c0 = f.needle_[0], c1 = f.needle_[m - 1];
    const PairMatcher pair(c0, foldMask(c0, f.caseSensitive_), c1, foldMask(c1, f.caseSensitive_));
    std::size_t i = 0;
    for (; i + m - 1 + 16 <= n; i += 16) {
        unsigned bits = pair.bits(hay + i, hay + i + m - 1);
        while (bits) {
            const std::size_t p = i + static_cast<std::size_t>(std::countr_zero(bits));
            if (f.equalsAt(hay + p)) return p;
            bits &= bits - 1;
        }
    }
    if (i + m > n) return npos;
    if (n < m + 15) {
        const std::size_t r = findScalar(f, hay + i, n - i);
        return r == npos ? npos : i + r;
    }
    // Last partial block: step back so that it ends exactly at the end, and ignore positions already tested.
    const std::size_t last = n - m - 15;
    unsigned bits = pair.bits(hay + last, hay + last + m - 1) & (0xFFFFu << (i - last));
    while (bits & 0xFFFFu) {
        const std::size_t p = last + static_cast<std::size_t>(std::countr_zero(bits));
        if (f.equalsAt(hay + p)) return p;
        bits &= bits - 1;
    }
    return npos;
}

#if A2_X86
A2_AVX2 std::size_t SubstringFinder::findAvx2(const SubstringFinder& f, const char* hay, std::size_t n) {
    const std::size_t m = f.needle_.size();
    if (m == 0) return 0;
    if (n < m) return npos;
    if (n < m + 31) return find16(f, hay, n);
    const char c0 = f.needle_[0], c1 = f.needle_[m - 1];
    const __m256i v0 = _mm256_set1_epi8(c0), v1 = _mm256_set1_epi8(c1);
    const __m256i k0 = _mm256_set1_epi8(foldMask(c0, f.caseSensitive_)), k1 = _mm256_set1_epi8(foldMask(c1, f.caseSensitive_));
    std::size_t i = 0;
    for (; i + m - 1 + 32 <= n; i += 32) {
        const __m256i a = _mm256_or_si256(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(hay + i)), k0);
        const __m256i b = _mm256_or_si256(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(hay + i + m - 1)), k1);
        auto bits = static_cast<unsigned>(_mm256_movemask_epi8(_mm256_and_si256(_mm256_cmpeq_epi8(a, v0), _mm256_cmpeq_epi8(b, v1))));
        while (bits) {
            const std::size_t p = i + static_cast<std::size_t>(std::countr_zero(bits));
            if (f.equalsAt(hay + p)) { _mm256_zeroupper(); return p; }
            bits &= bits - 1;
        }
    }
    _mm256_zeroupper();
    const std::size_t r = find16(f, hay + i, n - i);
    return r == npos ? npos : i + r;
}
#endif

}  // namespace a2
