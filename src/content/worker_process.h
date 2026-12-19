#pragma once
#include <atomic>
#include <chrono>
#include <string>
#include <vector>

#include "content/worker_protocol.h"
#include "platform/windows/win_util.h"

namespace a2 {

// Runs All2itWorker.exe and talks to it. The child is started on first use and replaced after a crash or timeout.
// Not thread-safe: one instance per thread.
class WorkerProcess {
public:
    struct Limits { int cpuPercent = 100; int memoryMB = 512; bool background = true; };
    struct Reply { worker::Response head; std::string payload; };

    explicit WorkerProcess(Limits limits, std::wstring executable = {}) : limits_(limits), exe_(std::move(executable)) {}
    ~WorkerProcess() { stop(); }
    WorkerProcess(const WorkerProcess&) = delete;
    WorkerProcess& operator=(const WorkerProcess&) = delete;

    Reply call(worker::Request request, const std::string& path, std::chrono::milliseconds timeout, const std::atomic<bool>* cancel = nullptr);
    void stop();
    bool running() const { return static_cast<bool>(process_); }
    bool sandboxed() const { return sandboxed_; }  // started with low integrity
    unsigned long processId() const { return pid_; }

private:
    bool start();
    Limits limits_;
    std::wstring exe_;
    win::UniqueHandle process_, job_, in_, out_;
    unsigned long pid_ = 0;
    bool sandboxed_ = false;
};

}  // namespace a2
