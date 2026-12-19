#pragma once
#include <cstddef>
#include <cstdint>

namespace a2 {
// CRC-32C. Uses the SSE4.2 instruction when available, a table otherwise.
std::uint32_t crc32c(const void* data, std::size_t size, std::uint32_t seed = 0);
}
