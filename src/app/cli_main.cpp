// Command-line front end of the engine: index drives, run queries, watch changes. Uses its own snapshot file.
#ifdef _WIN32
#include <windows.h>
#endif

#include <chrono>
#include <cstdio>
#include <thread>

#include "application/search_service.h"
#include "common/unicode.h"
#include "indexing/index_coordinator.h"
#include "platform/system.h"
#include "platform/volumes.h"

using namespace a2;

static const char* providerName(ProviderKind p) {
    switch (p) {
        case ProviderKind::NtfsMft: return "ntfs-mft";
        case ProviderKind::FileIdScan: return "file-id-scan";
        case ProviderKind::PathScan: return "path-scan";
        default: return "-";
    }
}

static void usage() {
    std::puts("usage: a2cli [--index FILE] [--root FOLDER]... [--mft] [--sort name|path|size|modified|type] [--desc] [--max N] [--count] [--watch] QUERY...\n"
              "  Without --root every local drive is indexed. The snapshot is reused on the next run.");
}

static int run(const std::vector<std::string>& args) {
    std::filesystem::path file = std::filesystem::temp_directory_path() / "a2cli.a2index";
    IndexingConfig cfg;
    SearchRequest req;
    std::size_t max = 20;
    bool watch = false, countOnly = false, mft = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        const auto value = [&] { return i + 1 < args.size() ? args[++i] : std::string(); };
        if (a == "--help" || a == "-h") { usage(); return 0; }
        else if (a == "--index") file = sys::toPath(value());
        else if (a == "--root") { cfg.extraFolders.push_back(value()); cfg.discoverDrives = false; }
        else if (a == "--mft") mft = true;
        else if (a == "--max") max = std::strtoul(value().c_str(), nullptr, 10);
        else if (a == "--desc") req.descending = true;
        else if (a == "--count") countOnly = true;
        else if (a == "--watch") watch = true;
        else if (a == "--sort") {
            const std::string s = value();
            req.sort = s == "name" ? SortKey::Name : s == "path" ? SortKey::Path : s == "size" ? SortKey::Size : s == "modified" ? SortKey::Modified : s == "type" ? SortKey::Type : SortKey::Relevance;
        } else {
            if (!req.text.empty()) req.text += ' ';
            req.text += a.find(' ') != std::string::npos && a.find('"') == std::string::npos && a.find(':') == std::string::npos ? '"' + a + '"' : a;
        }
    }
    for (const auto& f : cfg.extraFolders)
        if (!sys::describeRoot(f)) { std::fprintf(stderr, "cannot open the folder %s\n", f.c_str()); return 1; }
    FileIndex index;
    IndexCoordinator coordinator(index, file, cfg);
    const auto t0 = std::chrono::steady_clock::now();
    coordinator.start();
    while (coordinator.status().phase == IndexingStatus::Phase::Loading) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (mft) coordinator.rescan({}, true);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    while (coordinator.status().indexing()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const double ready = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    for (const auto& v : coordinator.status().volumes)
        std::fprintf(stderr, "%s [%s] %s %llu entries, scan %.2f s, %llu folders without access%s%s\n", v.root.c_str(), v.fileSystem.c_str(), providerName(v.provider),
                     static_cast<unsigned long long>(v.entries), v.lastScanSeconds, static_cast<unsigned long long>(v.denied), v.message.empty() ? "" : " - ", v.message.c_str());
    {
        const auto l = index.read();
        std::fprintf(stderr, "index ready after %.2f s, %zu entries, %.1f MB in memory\n", ready, index.liveCount(), static_cast<double>(index.memoryBytes()) / 1048576.0);
    }

    SearchService search(index, [](auto) {});
    std::uint64_t shown = 0;
    for (;;) {
        if (index.version() != shown) {
            const auto r = search.runNow(req);
            shown = r.result.version;
            for (const auto& d : r.query->diagnostics) std::fprintf(stderr, "note: %s\n", d.message.c_str());
            const auto l = index.read();
            if (!countOnly && index.epoch() == r.result.epoch)
                for (std::size_t i = 0; i < std::min(max, r.result.refs.size()); ++i) std::puts(index.path(r.result.refs[i]).c_str());
            std::fprintf(stderr, "%zu results in %.2f ms\n", r.result.refs.size(), r.result.milliseconds);
            std::fflush(stdout);  // a pipe or file would otherwise get nothing until much later while watching
        }
        if (!watch) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    coordinator.stop();
    return 0;
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.push_back(toUtf8(argv[i]));
    return run(args);
}
#else
int main(int argc, char** argv) { return run(std::vector<std::string>(argv + 1, argv + argc)); }
#endif
