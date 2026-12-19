// Compares the MFT reader with the ordinary scanner on the real system drive. Needs an elevated prompt; skipped otherwise.
#include <gtest/gtest.h>
#include <unordered_map>
#include "indexing/fast_scan.h"
#include "platform/windows/volumes.h"
#include "platform/windows/win_util.h"
#include "test_util.h"
using namespace a2;

TEST(MftElevated, AgreesWithDirectoryScan) {
    if (!win::isElevated()) GTEST_SKIP() << "needs administrator rights";
    const auto v = win::describeRoot("C:");
    ASSERT_TRUE(v);
    struct Info { std::uint64_t size; std::uint16_t attributes; };
    const auto run = [&](bool mft) {
        std::unordered_map<std::string, Info> m;
        const RecordSink sink = [&](const RecordBatch& b) { for (std::size_t i = 0; i < b.size(); ++i) { const auto r = b[i]; m.emplace(std::to_string(r.parentId) + "/" + std::string(r.name), Info{r.size, r.attributes}); } };
        const auto t0 = std::chrono::steady_clock::now();
        if (mft) { const auto f = fastScan("C:", v->rootId, {}, sink); EXPECT_TRUE(f.ok) << f.error; }
        else EXPECT_TRUE(scanTree("C:", v->rootId, {}, sink).complete());
        std::printf("%s: %zu entries in %.2f s\n", mft ? "MFT" : "directory scan", m.size(), std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        std::fflush(stdout);
        return m;
    };
    const auto a = run(true), b = run(false);
    std::size_t missing = 0, extra = 0, size = 0;
    for (const auto& [k, x] : b) { const auto it = a.find(k); if (it == a.end()) { if (++missing <= 15) std::printf("missing: %s\n", k.c_str()); } else if (!(x.attributes & attr::Directory) && it->second.size != x.size) ++size; }
    for (const auto& [k, x] : a) if (!b.contains(k)) ++extra;
    std::printf("missing %zu, extra %zu, different size %zu\n", missing, extra, size);
    std::fflush(stdout);
    // The disk is in use between the two runs, so a small difference is expected.
    EXPECT_LT(missing, b.size() / 500);
    EXPECT_LT(extra, b.size() / 500);
    EXPECT_LT(size, b.size() / 100);
}
