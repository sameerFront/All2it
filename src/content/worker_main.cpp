// All2itWorker.exe: reads documents and pictures on behalf of the application. Started with low integrity, inside a job
// that caps memory and CPU, forbids child processes and ends it together with the application.
#include <windows.h>
#include <objbase.h>

#include <QCoreApplication>
#include <QString>

#include "content/extractors.h"

using namespace a2;

static bool readAll(void* d, DWORD n) {
    auto* p = static_cast<char*>(d);
    while (n) { DWORD r = 0; if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), p, n, &r, nullptr) || r == 0) return false; p += r; n -= r; }
    return true;
}
static bool writeAll(const void* d, DWORD n) {
    const auto* p = static_cast<const char*>(d);
    while (n) { DWORD w = 0; if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), p, n, &w, nullptr)) return false; p += w; n -= w; }
    return true;
}

int main(int argc, char** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    QCoreApplication app(argc, argv);
    // Background mode lowers CPU, disk and memory priority together; previews run at normal priority.
    if (argc > 1 && std::strcmp(argv[1], "--background") == 0) SetPriorityClass(GetCurrentProcess(), PROCESS_MODE_BACKGROUND_BEGIN);
    worker::Request q;
    while (readAll(&q, sizeof q)) {
        if (q.magic != worker::kMagic || q.pathBytes > (256u << 10)) return 2;
        QByteArray path(static_cast<qsizetype>(q.pathBytes), '\0');
        if (!readAll(path.data(), q.pathBytes)) return 2;
        worker::Response a;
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
        a.payloadBytes = static_cast<std::uint32_t>(payload.size());
        if (!writeAll(&a, sizeof a) || !writeAll(payload.constData(), a.payloadBytes)) return 3;
    }
    return 0;
}
