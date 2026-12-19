#include "common/thread_pool.h"

#include <algorithm>

namespace a2 {

unsigned ParallelRunner::defaultSearchWorkers() {
    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    return std::clamp(hw / 2, 1u, 8u) - 1;
}

ParallelRunner::ParallelRunner(unsigned workers) {
    threads_.reserve(workers);
    for (unsigned i = 0; i < workers; ++i) threads_.emplace_back([this, i] { workerLoop(i + 1); });
}

ParallelRunner::~ParallelRunner() {
    {
        std::lock_guard l(m_);
        stop_ = true;
    }
    start_.notify_all();
    for (auto& t : threads_) t.join();
}

void ParallelRunner::drain(unsigned id) {
    for (;;) {
        const std::size_t i = next_.fetch_add(1, std::memory_order_relaxed);
        if (i >= count_) return;
        try {
            (*fn_)(i, id);
        } catch (...) {
            std::lock_guard l(m_);
            if (!error_) error_ = std::current_exception();
            next_.store(count_, std::memory_order_relaxed);
            return;
        }
    }
}

void ParallelRunner::workerLoop(unsigned id) {
    std::uint64_t seen = 0;
    std::unique_lock l(m_);
    for (;;) {
        start_.wait(l, [&] { return stop_ || generation_ != seen; });
        if (stop_) return;
        seen = generation_;
        if (!fn_) continue;  // woke after the loop had already finished
        ++active_;
        l.unlock();
        drain(id);
        l.lock();
        if (--active_ == 0) done_.notify_all();
    }
}

void ParallelRunner::run(std::size_t count, const std::function<void(std::size_t, unsigned)>& fn) {
    if (count == 0) return;
    std::lock_guard serial(runMutex_);
    if (count == 1 || threads_.empty()) {
        for (std::size_t i = 0; i < count; ++i) fn(i, 0);
        return;
    }
    {
        std::lock_guard l(m_);
        fn_ = &fn;
        count_ = count;
        next_.store(0, std::memory_order_relaxed);
        error_ = nullptr;
        ++generation_;
    }
    start_.notify_all();
    drain(0);
    std::exception_ptr err;
    {
        std::unique_lock l(m_);
        done_.wait(l, [&] { return active_ == 0; });
        fn_ = nullptr;
        err = error_;
    }
    if (err) std::rethrow_exception(err);
}

}  // namespace a2
