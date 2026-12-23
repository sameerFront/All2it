// All2itEmbed: computes meaning vectors for search by meaning. A separate process, so that the language model's memory is
// freed when it is not needed and a fault in it cannot affect the application. Restricted like All2itWorker; no network.
#include <QCoreApplication>
#include <QString>
#include <algorithm>
#include <chrono>
#include <thread>

#include "content/worker_protocol.h"
#include "content/worker_stdio.h"
#include "semantic/embedder.h"
#ifndef _WIN32
#include "platform/posix/sandbox.h"
#endif

using namespace a2;

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    if (argc < 2) return 1;
    const QStringList args = QCoreApplication::arguments();
    const bool background = args.contains("--background");
#ifdef _WIN32
    const bool sandboxed = true;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    if (background) SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
#else
    const bool sandboxed = posix::enterSandbox(option(argc, argv, "--memory=", 1024) + 1024);
    const int cpuPercent = background ? std::max(1, option(argc, argv, "--cpu=", 100)) : 100;
    if (background) setpriority(PRIO_PROCESS, 0, 15);
#endif
    QString error;
    const int cores = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    const auto model = semantic::Embedder::open(args.last(), background ? 1 : std::clamp(cores / 2, 1, 4), &error);
    worker::Request q;
    while (readAll(&q, sizeof q)) {
        if (q.magic != worker::kMagic || q.task != worker::Task::Embed || q.pathBytes > worker::kMaxRequestText) return 2;
        QByteArray text(static_cast<qsizetype>(q.pathBytes), '\0');
        if (!readAll(text.data(), q.pathBytes)) return 2;
        worker::Response a;
        a.sandboxed = sandboxed;
        semantic::Vector v{};
#ifndef _WIN32
        const double before = cpuSeconds();
#endif
        if (!model) a.status = worker::Status::Unreadable;
        else if (!model->embed(QString::fromUtf8(text), (q.flags & worker::kQuestion) != 0, v)) a.status = worker::Status::Unsupported;
        else a.payloadBytes = sizeof v;
        if (!writeAll(&a, sizeof a) || !writeAll(v.data(), a.payloadBytes)) return 3;
#ifndef _WIN32
        if (cpuPercent < 100) std::this_thread::sleep_for(std::chrono::duration<double>(std::min(5.0, (cpuSeconds() - before) * (100.0 / cpuPercent - 1.0))));
#endif
    }
    return 0;
}
