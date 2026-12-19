#include <gtest/gtest.h>
#include <cstring>
#include <random>
#include "common/unicode.h"
#include "indexing/mft_reader.h"
using namespace a2;

namespace {
// Builds FILE records byte by byte, following the on-disk layout the reader expects.
struct RecordBuilder {
    std::vector<std::uint8_t> b = std::vector<std::uint8_t>(1024, 0);
    std::size_t at = 0x38;
    template <class T> void put(std::size_t o, T v) { std::memcpy(b.data() + o, &v, sizeof v); }
    explicit RecordBuilder(std::uint16_t flags = 1, std::uint64_t base = 0) {
        std::memcpy(b.data(), "FILE", 4);
        put<std::uint16_t>(4, 0x30); put<std::uint16_t>(6, 3); put<std::uint16_t>(0x10, 7); put<std::uint16_t>(0x14, 0x38); put<std::uint16_t>(0x16, flags); put(0x20, base);
    }
    void attribute(std::uint32_t type, const std::vector<std::uint8_t>& value, bool nonResident = false) {
        const std::size_t head = nonResident ? 0 : 0x18, len = (head + value.size() + 7) & ~std::size_t{7};
        put(at, type); put(at + 4, static_cast<std::uint32_t>(len)); b[at + 8] = nonResident;
        if (!nonResident) { put(at + 0x10, static_cast<std::uint32_t>(value.size())); put<std::uint16_t>(at + 0x14, 0x18); std::memcpy(b.data() + at + 0x18, value.data(), value.size()); }
        else std::memcpy(b.data() + at + 0x10, value.data() + 0x10, value.size() - 0x10);
        at += len;
    }
    void name(std::uint64_t parent, std::wstring n, std::uint8_t ns = 1) {
        std::vector<std::uint8_t> v(0x42 + n.size() * 2);
        std::memcpy(v.data(), &parent, 8); v[0x40] = static_cast<std::uint8_t>(n.size()); v[0x41] = ns; std::memcpy(v.data() + 0x42, n.data(), n.size() * 2);
        attribute(0x30, v);
    }
    std::vector<std::uint8_t>& finish() {
        put(at, 0xFFFFFFFFu);
        // update sequence: the last two bytes of both sectors are swapped out
        put<std::uint16_t>(0x30, 0xABCD);
        for (int i = 1; i <= 2; ++i) { std::memcpy(b.data() + 0x30 + i * 2, b.data() + i * 512 - 2, 2); put<std::uint16_t>(static_cast<std::size_t>(i) * 512 - 2, 0xABCD); }
        return b;
    }
};
std::vector<std::uint8_t> standardInfo(std::uint32_t attributes) {
    std::vector<std::uint8_t> v(0x30);
    const std::uint64_t t = 133'000'000'000'000'000ULL;
    for (int o : {0, 8, 0x18}) std::memcpy(v.data() + o, &t, 8);
    std::memcpy(v.data() + 0x20, &attributes, 4);
    return v;
}
}  // namespace

TEST(Mft, ParsesNamesSizeAndHardLinks) {
    RecordBuilder r;
    r.attribute(0x10, standardInfo(0x22));
    r.name(0x0005000000000005, L"تقرير.txt"); r.name(0x0002000000000033, L"LINK~1.TXT", 2); r.name(0x0002000000000033, L"link.txt", 3);
    r.attribute(0x80, {1, 2, 3, 4, 5});
    mft::ParsedRecord p;
    ASSERT_TRUE(mft::parseRecord(r.finish(), 99, 512, p));
    EXPECT_TRUE(p.inUse); EXPECT_FALSE(p.directory);
    EXPECT_EQ(p.id, 99 | 7ULL << 48);
    EXPECT_EQ(p.size, 5u);
    EXPECT_EQ(p.attributes, 0x22u);
    ASSERT_EQ(p.names.size(), 2u);  // the 8.3 alias is skipped
    EXPECT_EQ(p.names[0].text, "تقرير.txt");
    EXPECT_EQ(p.names[1].parentId, 0x0002000000000033u);
}
TEST(Mft, NonResidentSizeAndTornSectors) {
    std::vector<std::uint8_t> data(0x48);
    const std::uint64_t size = 7'000'000'000ULL;
    std::memcpy(data.data() + 0x30, &size, 8);
    RecordBuilder r(3);
    r.attribute(0x80, data, true);
    auto b = r.finish();
    auto torn = b;
    mft::ParsedRecord p;
    ASSERT_TRUE(mft::parseRecord(b, 1, 512, p));
    EXPECT_TRUE(p.directory);
    EXPECT_EQ(p.size, size);
    torn[511] ^= 1;
    EXPECT_FALSE(mft::parseRecord(torn, 1, 512, p));
}
TEST(Mft, DataRuns) {
    std::vector<mft::Extent> x;
    // 0x18 clusters at 0x5634, then 0x10 clusters at -0x100 relative
    const std::uint8_t runs[] = {0x21, 0x18, 0x34, 0x56, 0x21, 0x10, 0x00, 0xFF, 0x00};
    ASSERT_TRUE(mft::parseDataRuns(runs, x));
    ASSERT_EQ(x.size(), 2u);
    EXPECT_EQ(x[0].lcn, 0x5634u); EXPECT_EQ(x[0].clusters, 0x18u);
    EXPECT_EQ(x[1].lcn, 0x5534u);
    x.clear();
    const std::uint8_t sparse[] = {0x01, 0x18, 0x00}, cut[] = {0x21, 0x18};
    EXPECT_FALSE(mft::parseDataRuns(sparse, x));
    EXPECT_FALSE(mft::parseDataRuns(cut, x));
}
TEST(Mft, RandomDamageNeverReadsOutOfBounds) {
    RecordBuilder r;
    r.attribute(0x10, standardInfo(0x20)); r.name(5, L"some file.txt"); r.attribute(0x80, {1, 2, 3});
    const auto good = r.finish();
    std::mt19937 rng(8);
    for (int i = 0; i < 50000; ++i) {
        auto b = good;
        for (unsigned k = 1 + rng() % 6; k--;) b[rng() % 200] = static_cast<std::uint8_t>(rng());
        mft::ParsedRecord p;
        mft::parseRecord(b, 1, 512, p);
        auto c = good;
        for (unsigned k = 1 + rng() % 6; k--;) c[rng() % 200] = static_cast<std::uint8_t>(rng());
        std::vector<mft::Extent> x;
        mft::mftExtents(c, 512, x);
    }
}
