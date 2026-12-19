#pragma once
#include <algorithm>
#include <vector>

#include "common/thread_pool.h"

namespace a2 {

// Sorts blocks in parallel, then merges neighbours in parallel.
template <class T, class Less> void parallelSort(ParallelRunner& runner, std::vector<T>& v, const Less& less) {
    std::size_t parts = 1;
    while (parts < runner.width() * 2u && v.size() / parts > 8192) parts *= 2;
    if (parts == 1) {
        std::sort(v.begin(), v.end(), less);
        return;
    }
    std::vector<T> other(v.size());
    const auto cut = [&](std::size_t i) { return static_cast<std::ptrdiff_t>(v.size() * i / parts); };
    runner.run(parts, [&](std::size_t i, unsigned) { std::sort(v.begin() + cut(i), v.begin() + cut(i + 1), less); });
    for (std::size_t w = 1; w < parts; w *= 2) {
        runner.run(parts / (2 * w), [&](std::size_t i, unsigned) {
            const std::size_t a = i * 2 * w;
            std::merge(v.begin() + cut(a), v.begin() + cut(a + w), v.begin() + cut(a + w), v.begin() + cut(a + 2 * w), other.begin() + cut(a), less);
        });
        v.swap(other);
    }
}

}  // namespace a2
