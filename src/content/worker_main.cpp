// All2itWorker: reads documents and pictures on behalf of the application. Windows: started with low integrity inside a job
// that caps memory and CPU and forbids child processes. Linux and macOS: it restricts itself, see sandbox.cpp.
#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#else
#include <sys/resource.h>
#include <unistd.h>

#include "platform/posix/sandbox.h"
#endif

#include <QCoreApplication>
#include <QString>
#include <chrono>
#include <cstring>
#include <thread>

#include "content/extractors.h"

using namespace a2;

#ifdef _WIN32
static bool readAll(void* d, std::uint32_t n) {
    auto* p = static_cast<char*>(d);
    while (n) { DWORD r = 0; if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), p, n, &r, nullptr) || r == 0) return false; p += r; n -= r; }
    return true;
}
static bool writeAll(const void* d, std::uint32_t n) {
    const auto* p = static_cast<const char*>(d);
    while (n) { DWORD w = 0; if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), p, n, &w, nullptr)) return false; p += w; n -= w; }
    return true;
}
#else
static bool readAll(void* d, std::uint32_t n) {
    auto* p = static_cast<char*>(d);
    while (n) { const ssize_t r = read(STDIN_FILENO, p, n); if (r <= 0) return false; p += r; n -= static_cast<std::uint32_t>(r); }
    return true;
}
static bool writeAll(const void* d, std::uint32_t n) {
    const auto* p = static_cast<const char*>(d);
    while (n) { const ssize_t w = write(STDOUT_FILENO, p, n); if (w <= 0) return false; p += w; n -= static_cast<std::uint32_t>(w); }
    return true;
}
static double cpuSeconds() {
    rusage u{};
    getrusage(RUSAGE_SELF, &u);
    return static_cast<double>(u.ru_utime.tv_sec + u.ru_stime.tv_sec) + static_cast<double>(u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1e6;
}
static int option(int argc, char** argv, const char* name, int fallback) {
    for (int i = 1; i < argc; ++i) if (std::strncmp(argv[i], name, std::strlen(name)) == 0) return std::atoi(argv[i] + std::strlen(name));
    return fallback;
}
#endif

int main(int argc, char** argv) {
    const auto has = [&](const char* name) { for (int i = 1; i < argc; ++i) if (std::strcmp(argv[i], name) == 0) return true; return false; };
    const bool background = has("--background");
#ifdef _WIN32
    const bool sandboxed = true;  // set up by the application before this process runs
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
#else
    const bool sandboxed = posix::enterSandbox(option(argc, argv, "--memory=", 512));
    const int cpuPercent = background ? std::max(1, option(argc, argv, "--cpu=", 100)) : 100;
    if (background) setpriority(PRIO_PROCESS, 0, 15);
#endif
    QCoreApplication app(argc, argv);
    // Background mode lowers CPU, disk and memory priority together; previews run at normal priority.
#ifdef _WIN32
    if (background) SetPriorityClass(GetCurrentProcess(), PROCESS_MODE_BACKGROUND_BEGIN);
#endif
    worker::Request q;
    while (readAll(&q, sizeof q)) {
        if (q.magic != worker::kMagic || q.pathBytes > (256u << 10)) return 2;
        QByteArray path(static_cast<qsizetype>(q.pathBytes), '\0');
        if (!readAll(path.data(), q.pathBytes)) return 2;
        worker::Response a;
#ifndef _WIN32
        const double before = cpuSeconds();
#endif
        QByteArray payload;
        try {
            if (q.task == worker::Task::ExtractText) {
                extract::Limits l;
                l.maxText = std::min<std::uint32_t>(q.maxTextBytes, worker::kMaxPayload / 2);
                l.maxPages = static_cast<int>(std::min<std::uint32_t>(q.maxPages, 100000));
                l.ocr = (q.flags & worker::kOcrImages) != 0;
                const auto r = extract::text(QString::fromUtf8(path), l);
                a.status = r.status;
                a.truncated = r.truncated;
                a.pages = static_cast<std::uint32_t>(r.pages);
                if (r.status == worker::Status::Ok) payload = r.text.toUtf8();
            } else {
                auto p = extract::image(QString::fromUtf8(path), static_cast<int>(q.width), static_cast<int>(q.height), static_cast<int>(q.page));
                a.status = p.status;
                a.width = static_cast<std::uint32_t>(p.width);
                a.height = static_cast<std::uint32_t>(p.height);
                a.pages = static_cast<std::uint32_t>(p.pages);
                payload = std::move(p.pixels);
            }
        } catch (const std::bad_alloc&) {
            a = {};
            a.status = worker::Status::TooLarge;
            payload.clear();
        }
        if (payload.size() > worker::kMaxPayload) { a.status = worker::Status::TooLarge; payload.clear(); }
        a.sandboxed = sandboxed;
        a.payloadBytes = static_cast<std::uint32_t>(payload.size());
        if (!writeAll(&a, sizeof a) || !writeAll(payload.constData(), a.payloadBytes)) return 3;
#ifndef _WIN32
        // Keeps the average load at the chosen share; Windows does this through the job object.
        if (cpuPercent < 100) std::this_thread::sleep_for(std::chrono::duration<double>(std::min(5.0, (cpuSeconds() - before) * (100.0 / cpuPercent - 1.0))));
#endif
    }
    return 0;
}
