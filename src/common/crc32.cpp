#include "common/crc32.h"

#include <intrin.h>
#include <nmmintrin.h>

#include <array>
#include <cstring>

namespace a2 {
std::uint32_t crc32c(const void* data, std::size_t size, std::uint32_t seed) {
    static const bool hw = [] { int r[4]; __cpuid(r, 1); return (r[2] & (1 << 20)) != 0; }();
    const auto* p = static_cast<const unsigned char*>(data);
    std::uint32_t crc = ~seed;
    if (hw) {
        std::uint64_t c = crc;
        for (; size >= 8; p += 8, size -= 8) {
            std::uint64_t v;
            std::memcpy(&v, p, 8);
            c = _mm_crc32_u64(c, v);
        }
        crc = static_cast<std::uint32_t>(c);
        for (; size; ++p, --size) crc = _mm_crc32_u8(crc, *p);
        return ~crc;
    }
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
