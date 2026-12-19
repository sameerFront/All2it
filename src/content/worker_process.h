#pragma once
#include <atomic>
#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

#include "content/worker_protocol.h"
#ifdef _WIN32
#include "platform/windows/win_util.h"
#endif

namespace a2 {

// Runs All2itWorker and talks to it. The child is started on first use and replaced after a crash or timeout.
// Not thread-safe: one instance per thread.
class WorkerProcess {
public:
    struct Limits { int cpuPercent = 100; int memoryMB = 512; bool background = true; };
    struct Reply { worker::Response head; std::string payload; };

    explicit WorkerProcess(Limits limits, std::filesystem::path executable = {}) : limits_(limits), exe_(std::move(executable)) {}
    // Another program beside this one that speaks the same protocol, with one extra argument.
    WorkerProcess(Limits limits, std::string program, std::filesystem::path argument) : limits_(limits), program_(std::move(program)), argument_(std::move(argument)) {}
    ~WorkerProcess() { stop(); }
    WorkerProcess(const WorkerProcess&) = delete;
    WorkerProcess& operator=(const WorkerProcess&) = delete;

    Reply call(worker::Request request, const std::string& path, std::chrono::milliseconds timeout, const std::atomic<bool>* cancel = nullptr);
    void stop();
    bool running() const { return pid_ != 0; }
    bool sandboxed() const { return sandboxed_; }  // cannot write files; known after the first answer on Linux and macOS
    unsigned long processId() const { return pid_; }

private:
    bool start();
    Limits limits_;
    std::filesystem::path exe_;
    std::string program_ = "All2itWorker";
    std::filesystem::path argument_;
#ifdef _WIN32
    win::UniqueHandle process_, job_, in_, out_;
#else
    int in_ = -1, out_ = -1;
#endif
    unsigned long pid_ = 0;
    bool sandboxed_ = false;
};

}  // namespace a2
