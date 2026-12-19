#include "content/worker_process.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

#include "common/log.h"
#include "platform/posix/program_folder.h"

extern char** environ;

namespace a2 {

// The child restricts itself before it reads the first request (see sandbox.cpp) and reports whether that worked.
bool WorkerProcess::start() {
    static const auto ignored = signal(SIGPIPE, SIG_IGN);  // a worker that died shows as a failed write, not as a signal
    (void)ignored;
    stop();
    if (exe_.empty()) exe_ = posix::programFolder() / program_;
    int in[2], out[2];
    if (pipe(in) != 0) return false;
    if (pipe(out) != 0) { ::close(in[0]); ::close(in[1]); return false; }
    for (int fd : {in[0], in[1], out[0], out[1]}) fcntl(fd, F_SETFD, FD_CLOEXEC);

    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_adddup2(&files, in[0], STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&files, out[1], STDOUT_FILENO);
    const std::string exe = exe_.string(), memory = "--memory=" + std::to_string(limits_.memoryMB), cpu = "--cpu=" + std::to_string(limits_.cpuPercent);
    std::vector<char*> args{const_cast<char*>(exe.c_str()), const_cast<char*>(memory.c_str()), const_cast<char*>(cpu.c_str())};
    if (limits_.background) args.push_back(const_cast<char*>("--background"));
    const std::string argument = argument_.string();
    if (!argument.empty()) args.push_back(const_cast<char*>(argument.c_str()));
    args.push_back(nullptr);
    pid_t pid = 0;
    const int r = posix_spawn(&pid, exe.c_str(), &files, nullptr, args.data(), environ);
    posix_spawn_file_actions_destroy(&files);
    ::close(in[0]);
    ::close(out[1]);
    if (r != 0) {
        ::close(in[1]);
        ::close(out[0]);
        log::error("worker.start_failed", {{"code", r}});
        return false;
    }
    in_ = in[1];
    out_ = out[0];
    fcntl(in_, F_SETFL, O_NONBLOCK);
    fcntl(out_, F_SETFL, O_NONBLOCK);
    pid_ = static_cast<unsigned long>(pid);
    return true;
}

void WorkerProcess::stop() {
    if (in_ >= 0) ::close(in_);
    if (out_ >= 0) ::close(out_);
    in_ = out_ = -1;
    if (pid_) {
        kill(static_cast<pid_t>(pid_), SIGKILL);
        while (waitpid(static_cast<pid_t>(pid_), nullptr, 0) < 0 && errno == EINTR) {}
    }
    pid_ = 0;
}

WorkerProcess::Reply WorkerProcess::call(worker::Request q, const std::string& path, std::chrono::milliseconds timeout, const std::atomic<bool>* cancel) {
    Reply r;
    r.head.status = worker::Status::Crashed;
    if (!pid_ && !start()) return r;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    const auto io = [&](bool write, int fd, void* data, std::size_t n) {
        auto* p = static_cast<char*>(data);
        while (n) {
            if (std::chrono::steady_clock::now() > deadline || (cancel && *cancel)) { r.head.status = worker::Status::TimedOut; return false; }
            pollfd w{fd, static_cast<short>(write ? POLLOUT : POLLIN), 0};
            if (poll(&w, 1, 50) <= 0) continue;
            const ssize_t got = write ? ::write(fd, p, n) : ::read(fd, p, n);
            if (got < 0 && (errno == EAGAIN || errno == EINTR)) continue;
            if (got <= 0) return false;
            p += got;
            n -= static_cast<std::size_t>(got);
        }
        return true;
    };
    q.pathBytes = static_cast<std::uint32_t>(path.size());
    std::string message(reinterpret_cast<const char*>(&q), sizeof q);
    message += path;
    worker::Response head;
    if (io(true, in_, message.data(), message.size()) && io(false, out_, &head, sizeof head) && head.magic == worker::kMagic && head.payloadBytes <= worker::kMaxPayload) {
        sandboxed_ = head.sandboxed != 0;
        r.payload.resize(head.payloadBytes);
        if (io(false, out_, r.payload.data(), r.payload.size())) { r.head = head; return r; }
    }
    r.payload.clear();
    stop();  // the next call starts a fresh worker
    return r;
}

}  // namespace a2
