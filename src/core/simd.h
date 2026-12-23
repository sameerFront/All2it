#pragma once
#if defined(_M_X64) || defined(__x86_64__)
#define A2_X86 1
#include <emmintrin.h>
#elif defined(__aarch64__) || defined(_M_ARM64)
#define A2_NEON 1
#include <arm_neon.h>
#endif

namespace a2 {

// Tests 16 positions at once for a first and a last character, each OR-ed with a case mask before comparing.
// SSE2 and NEON are part of their base architectures, so no run-time check is needed.
class PairMatcher {
public:
    PairMatcher(char first, char firstMask, char last, char lastMask)
#if A2_X86
        : v0_(_mm_set1_epi8(first)), k0_(_mm_set1_epi8(firstMask)), v1_(_mm_set1_epi8(last)), k1_(_mm_set1_epi8(lastMask)) {}
    unsigned bits(const char* a, const char* b) const {  // bit i: position i matches
        const __m128i x = _mm_or_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a)), k0_);
        const __m128i y = _mm_or_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(b)), k1_);
        return static_cast<unsigned>(_mm_movemask_epi8(_mm_and_si128(_mm_cmpeq_epi8(x, v0_), _mm_cmpeq_epi8(y, v1_))));
    }

private:
    __m128i v0_, k0_, v1_, k1_;
#elif A2_NEON
        : v0_(vdupq_n_u8(static_cast<unsigned char>(first))), k0_(vdupq_n_u8(static_cast<unsigned char>(firstMask))),
          v1_(vdupq_n_u8(static_cast<unsigned char>(last))), k1_(vdupq_n_u8(static_cast<unsigned char>(lastMask))) {}
    unsigned bits(const char* a, const char* b) const {
        const uint8x16_t x = vceqq_u8(vorrq_u8(vld1q_u8(reinterpret_cast<const unsigned char*>(a)), k0_), v0_);
        const uint8x16_t y = vceqq_u8(vorrq_u8(vld1q_u8(reinterpret_cast<const unsigned char*>(b)), k1_), v1_);
        const uint8x16_t m = vandq_u8(x, y);
        if (vmaxvq_u8(m) == 0) return 0;
        static const unsigned char weights[16] = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
        const uint8x16_t w = vandq_u8(m, vld1q_u8(weights));
        return static_cast<unsigned>(vaddv_u8(vget_low_u8(w))) | static_cast<unsigned>(vaddv_u8(vget_high_u8(w))) << 8;
    }

private:
    uint8x16_t v0_, k0_, v1_, k1_;
#else
#error "Only x86-64 and 64-bit ARM are supported"
#endif
};

}  // namespace a2
