#include "common/crc32.h"

#if defined(_M_X64) || defined(__x86_64__)
#include <nmmintrin.h>
#ifdef _MSC_VER
#include <intrin.h>
#define A2_SSE42
#else
#define A2_SSE42 __attribute__((target("sse4.2")))
#endif
#define A2_CRC 1
#elif defined(__ARM_FEATURE_CRC32)
#include <arm_acle.h>
#define A2_SSE42
#define A2_CRC 1
#endif

#include <array>
#include <cstring>

namespace a2 {
#if A2_CRC
static bool hardwareCrc() {
#if defined(_MSC_VER) && defined(_M_X64)
    int r[4];
    __cpuid(r, 1);
    return (r[2] & (1 << 20)) != 0;
#elif defined(__x86_64__)
    return __builtin_cpu_supports("sse4.2");
#else
    return true;
#endif
}
A2_SSE42 static std::uint32_t crcFast(const unsigned char* p, std::size_t size, std::uint32_t crc) {
#if defined(__ARM_FEATURE_CRC32)
    for (; size >= 8; p += 8, size -= 8) { std::uint64_t v; std::memcpy(&v, p, 8); crc = __crc32cd(crc, v); }
    for (; size; ++p, --size) crc = __crc32cb(crc, *p);
    return crc;
#else
    std::uint64_t c = crc;
    for (; size >= 8; p += 8, size -= 8) { std::uint64_t v; std::memcpy(&v, p, 8); c = _mm_crc32_u64(c, v); }
    crc = static_cast<std::uint32_t>(c);
    for (; size; ++p, --size) crc = _mm_crc32_u8(crc, *p);
    return crc;
#endif
}
#endif

std::uint32_t crc32c(const void* data, std::size_t size, std::uint32_t seed) {
    const auto* p = static_cast<const unsigned char*>(data);
    std::uint32_t crc = ~seed;
#if A2_CRC
    static const bool fast = hardwareCrc();
    if (fast) return ~crcFast(p, size, crc);
#endif
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0x82F63B78u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    for (; size; ++p, --size) crc = table[(crc ^ *p) & 0xFF] ^ (crc >> 8);
    return ~crc;
}
}  // namespace a2
