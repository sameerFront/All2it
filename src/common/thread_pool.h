#pragma once
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace a2 {

// Fixed-size pool that runs one data-parallel loop at a time. The calling thread takes part in the loop,
// so progress is guaranteed even when the pool has zero workers.
class ParallelRunner {
public:
    explicit ParallelRunner(unsigned workers);
    ~ParallelRunner();
    ParallelRunner(const ParallelRunner&) = delete;
    ParallelRunner& operator=(const ParallelRunner&) = delete;

    // Calls fn(taskIndex, workerIndex) for taskIndex in [0, count); workerIndex < width().
    // The first exception thrown by any worker stops the loop and is rethrown here.
    void run(std::size_t count, const std::function<void(std::size_t, unsigned)>& fn);
    unsigned width() const { return static_cast<unsigned>(threads_.size()) + 1; }

    static unsigned defaultSearchWorkers();

private:
    void workerLoop(unsigned id);
    void drain(unsigned id);

    std::mutex runMutex_;
    std::mutex m_;
    std::condition_variable start_, done_;
    std::vector<std::thread> threads_;
    const std::function<void(std::size_t, unsigned)>* fn_ = nullptr;
    std::size_t count_ = 0;
    std::atomic<std::size_t> next_{0};
    unsigned active_ = 0;
    std::uint64_t generation_ = 0;
    std::exception_ptr error_;
    bool stop_ = false;
};

}  // namespace a2
