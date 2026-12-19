// Reproducible engine benchmarks. Prints one Markdown table per dataset; see docs/PERFORMANCE.md.
//   a2bench synthetic 1000000     deterministic dataset built in memory
//   a2bench drives                real local drives, indexed with the normal scanner
//   a2bench everything 1000000    the same queries in All2it and in a running Everything, see scripts/compare_everything.ps1 (Windows)
//   a2bench export 1000000 f.efu  writes the same synthetic dataset as an Everything file list for comparison runs
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>

#include "common/log.h"
#include "common/thread_pool.h"
#include "common/unicode.h"
#include "core/search.h"
#include "indexing/filesystem_scanner.h"
#include "platform/volumes.h"
#include "storage/index_store.h"

using namespace a2;
using Clock = std::chrono::steady_clock;
static double ms(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }
static double mb(std::size_t b) { return static_cast<double>(b) / 1048576.0; }
struct Memory { std::size_t own, peak; };
#ifdef _WIN32
static Memory memory() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m);
    return {m.PrivateUsage, m.PeakWorkingSetSize};
}
static double cpuSeconds() {
    FILETIME c, e, k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    const auto v = [](FILETIME f) { return static_cast<double>((std::uint64_t{f.dwHighDateTime} << 32 | f.dwLowDateTime)) / 1e7; };
    return v(k) + v(u);
}
#else
static Memory memory() {
    rusage u{};
    getrusage(RUSAGE_SELF, &u);
    std::size_t own = 0;
#ifdef __APPLE__
    const std::size_t peak = static_cast<std::size_t>(u.ru_maxrss);
#else
    const std::size_t peak = static_cast<std::size_t>(u.ru_maxrss) * 1024;
    std::ifstream f("/proc/self/status");
    for (std::string line; std::getline(f, line);) if (line.starts_with("RssAnon:")) own = std::strtoull(line.c_str() + 8, nullptr, 10) * 1024;
#endif
    return {own, peak};
}
static double cpuSeconds() {
    rusage u{};
    getrusage(RUSAGE_SELF, &u);
    return static_cast<double>(u.ru_utime.tv_sec + u.ru_stime.tv_sec) + static_cast<double>(u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1e6;
}
#endif

// Names resembling a developer/office PC: word pairs, numbers, camera names, a share of Arabic, accented and long names.
template <class F> static void synthetic(std::size_t count, F&& emit) {
    static const char* words[] = {"report", "invoice", "Final", "backup", "module", "index", "config", "test", "IMG", "Screenshot", "data", "readme", "main", "helper", "service", "Budget", "meeting",
                                  "notes", "project", "design", "logo", "render", "cache", "update", "setup", "driver", "library", "user", "account", "payment", "contract", "summary", "archive", "photo",
                                  "video", "track", "lesson", "chapter", "draft", "review", "تقرير", "فاتورة", "مشروع", "صورة", "résumé", "Übersicht", "данные", "写真"};
    static const char* exts[] = {".txt", ".pdf", ".docx", ".xlsx", ".jpg", ".png", ".mp4", ".js", ".ts", ".cpp", ".h", ".json", ".xml", ".dll", ".exe", ".log", ".md", ".py", ".html", ".css"};
    std::mt19937_64 rng(42);
    struct Dir { std::uint64_t id; int depth; };
    std::vector<Dir> dirs{{1, 0}};
    for (std::size_t i = 0; i < count; ++i) {
        FileRecord r;
        r.id = i + 16;
        const bool dir = rng() % 8 == 0;
        // Half of all entries land in recent folders, which gives realistic clustering and depth.
        const Dir p = rng() % 2 ? dirs[rng() % dirs.size()] : dirs[dirs.size() - 1 - rng() % std::min<std::size_t>(dirs.size(), 64)];
        r.parentId = p.depth > 14 ? 1 : p.id;
        std::string n = words[rng() % std::size(words)];
        for (auto k = rng() % 3; k--;) { n += "_- "[rng() % 3]; n += words[rng() % std::size(words)]; }
        if (rng() % 4) { n += "_"; n += std::to_string(rng() % 1'000'000); }
        if (rng() % 500 == 0) n += std::string(120, 'x');
        if (!dir) n += exts[rng() % std::size(exts)];
        r.name = n;
        r.attributes = dir ? attr::Directory : attr::Archive;
        r.size = dir ? 0 : rng() % (rng() % 100 == 0 ? 8'000'000'000ULL : 2'000'000ULL);
        r.modified = r.created = r.accessed = static_cast<Seconds32>(1'400'000'000 + rng() % 380'000'000);
        if (dir) dirs.push_back({r.id, p.depth > 14 ? 1 : p.depth + 1});
        emit(r);
    }
}

static void addRoot(FileIndex& ix, const std::string& key, const std::string& root, std::uint64_t id) {
    auto w = ix.write();
    VolumeInfo v;
    v.key = key; v.root = root; v.rootId = id;
    FileRecord r;
    r.id = id; r.name = root; r.attributes = attr::Directory;
    w.upsert(w.addVolume(v), r);
}

static void queries(const FileIndex& ix, ParallelRunner& run) {
    struct Q { const char* label; const char* text; SortKey sort; };
    static const Q qs[] = {
        {"1 letter", "e", SortKey::Relevance}, {"2 letters", "re", SortKey::Relevance}, {"word", "report", SortKey::Relevance}, {"long word", "screenshot", SortKey::Relevance}, {"two words", "invoice final", SortKey::Relevance},
        {"no match", "zqxjkv", SortKey::Relevance}, {"Arabic", "تقرير", SortKey::Relevance}, {"accented", "RÉSUMÉ", SortKey::Relevance}, {"extension wildcard", "*.pdf", SortKey::Relevance}, {"general wildcard", "r*_1?.p*", SortKey::Relevance},
        {"ext + size", "ext:mp4 size:>1GB", SortKey::Relevance}, {"date filter", "modified:2023 report", SortKey::Relevance}, {"path", "path:project", SortKey::Relevance}, {"path fragment", "backup\\in", SortKey::Relevance}, {"OR / NOT", "(logo OR draft) NOT ext:png", SortKey::Relevance},
        {"regex", "regex:^img_\\d{4}\\.jpg$", SortKey::Relevance}, {"word by size", "report", SortKey::Size}, {"word by path", "report", SortKey::Path}, {"everything by name", "", SortKey::Name}, {"everything by date", "", SortKey::Modified}};
    std::printf("\n| Query | Results | p50 ms | p95 ms | p99 ms |\n|---|---:|---:|---:|---:|\n");
    std::vector<double> typical;
    for (const Q& q : qs) {
        const auto parsed = parseQuery(q.text);
        SearchOptions o;
        o.sort = q.sort;
        std::vector<double> t;
        std::size_t n = 0;
        for (int i = 0; i < 60; ++i) { const auto r = executeSearch(ix, *parsed.root, o, run); t.push_back(r.milliseconds); n = r.refs.size(); }
        std::sort(t.begin(), t.end());
        std::printf("| %s `%s` | %zu | %.2f | %.2f | %.2f |\n", q.label, q.text, n, t[30], t[56], t[59]);
        if (&q - qs < 9) typical.insert(typical.end(), t.begin(), t.end());
    }
    std::sort(typical.begin(), typical.end());
    const auto at = [&](double f) { return typical[static_cast<std::size_t>(f * static_cast<double>(typical.size() - 1))]; };
    std::printf("\nCommon name queries together (first nine rows): p50 %.2f ms, p95 %.2f ms, p99 %.2f ms\n", at(.5), at(.95), at(.99));
    // Typing a word letter by letter, each keystroke a complete search.
    std::vector<double> typing;
    const std::string word = "invoice 2024";
    for (int round = 0; round < 10; ++round)
        for (std::size_t k = 1; k <= word.size(); ++k) typing.push_back(executeSearch(ix, *parseQuery(word.substr(0, k)).root, {}, run).milliseconds);
    std::sort(typing.begin(), typing.end());
    std::printf("Typing \"%s\" letter by letter: p50 %.2f ms, p95 %.2f ms, worst %.2f ms\n", word.c_str(), typing[typing.size() / 2], typing[typing.size() * 95 / 100], typing.back());
}

static void report(FileIndex& ix, ParallelRunner& run, double buildMs, const char* how) {
    std::printf("\n| Measure | Value |\n|---|---:|\n| Entries | %zu |\n| %s | %.0f ms |\n", ix.liveCount(), how, buildMs);
    auto t = Clock::now();
    ix.refreshRanks(run, true);
    std::printf("| Sort order for all names (background) | %.0f ms |\n", ms(t));
    const auto file = std::filesystem::temp_directory_path() / "a2bench.a2index";
    IndexStore store(file);
    t = Clock::now();
    store.save(ix);
    std::printf("| Save snapshot | %.0f ms |\n| Snapshot size | %.1f MB |\n", ms(t), mb(store.fileSize()));
    {
        FileIndex again;
        t = Clock::now();
        const bool ok = store.load(again) == IndexStore::LoadResult::Loaded;
        std::printf("| Load snapshot | %.0f ms%s |\n", ms(t), ok ? "" : " FAILED");
    }
    std::filesystem::remove(file);
    const auto m = memory();
    std::printf("| Index memory | %.1f MB (%.0f bytes per entry) |\n| Process private memory | %.1f MB |\n| Peak working set | %.1f MB |\n", mb(ix.memoryBytes()),
                static_cast<double>(ix.memoryBytes()) / static_cast<double>(std::max<std::size_t>(1, ix.liveCount())), mb(m.own), mb(m.peak));
    // Incremental changes: the cost of one journal batch of 1,000 renames plus the search that follows.
    std::vector<EntryRef> sample;
    { const auto l = ix.read(); for (EntryRef e = 1; e < ix.slots() && sample.size() < 1000; e += std::max<EntryRef>(1, static_cast<EntryRef>(ix.slots() / 1001))) if (ix.visible(e) && !ix.isDirectory(e)) sample.push_back(e); }
    t = Clock::now();
    {
        auto w = ix.write();
        for (EntryRef e : sample) {
            FileRecord r;
            const std::string n = "renamed " + std::to_string(e) + ".txt";
            r.id = ix.id(e); r.parentId = ix.id(ix.parent(e)); r.name = n;
            w.upsert(ix.volume(e), r, FileIndex::Links::Sole);
        }
    }
    std::printf("| Apply %zu renames | %.2f ms |\n", sample.size(), ms(t));
}

#ifdef _WIN32
// Talks to Everything 1.4 through its documented window-message interface (the one its SDK uses).
class Everything {
public:
    explicit Everything(const std::wstring& instance) {
        WNDCLASSW c{};
        c.lpfnWndProc = &Everything::proc;
        c.lpszClassName = L"a2bench";
        c.hInstance = GetModuleHandleW(nullptr);
        RegisterClassW(&c);
        own_ = CreateWindowW(c.lpszClassName, L"", 0, 0, 0, 0, 0, nullptr, nullptr, c.hInstance, this);
        SetWindowLongPtrW(own_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        target_ = FindWindowW((L"EVERYTHING_TASKBAR_NOTIFICATION_(" + instance + L")").c_str(), nullptr);
    }
    bool running() const { return target_ != nullptr; }
    bool loaded() const { return SendMessageW(target_, WM_USER, 401, 0) != 0; }  // EVERYTHING_IPC_IS_DB_LOADED
    // Number of results; the first 50 are transferred, which is what a window shows. Returns the round-trip time.
    double query(const std::string& text, std::size_t& results) {
        const std::wstring w = toWide(text);
        std::vector<char> b(5 * sizeof(DWORD) + (w.size() + 1) * sizeof(wchar_t));
        const DWORD head[5] = {static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(own_)), 7, 0, 0, 50};  // reply window, reply id, flags, offset, count
        std::memcpy(b.data(), head, sizeof head);
        std::memcpy(b.data() + sizeof head, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
        COPYDATASTRUCT d{2, static_cast<DWORD>(b.size()), b.data()};  // EVERYTHING_IPC_COPYDATAQUERYW
        done_ = false;
        const auto t = Clock::now();
        if (!SendMessageW(target_, WM_COPYDATA, reinterpret_cast<WPARAM>(own_), reinterpret_cast<LPARAM>(&d))) return -1;
        for (MSG m; !done_;) {
            if (MsgWaitForMultipleObjects(0, nullptr, FALSE, 10'000, QS_ALLINPUT) == WAIT_TIMEOUT) return -1;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        }
        const double r = ms(t);
        results = total_;
        return r;
    }

private:
    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (auto* self = reinterpret_cast<Everything*>(GetWindowLongPtrW(h, GWLP_USERDATA)); self && m == WM_COPYDATA) {
            const auto* d = reinterpret_cast<const COPYDATASTRUCT*>(l);
            if (d->dwData == 7 && d->cbData >= 28) { self->total_ = static_cast<const DWORD*>(d->lpData)[2]; self->done_ = true; }  // folders, files, all
            return TRUE;
        }
        return DefWindowProcW(h, m, w, l);
    }
    HWND own_ = nullptr, target_ = nullptr;
    bool done_ = false;
    std::size_t total_ = 0;
};

static int compare(const FileIndex& ix, ParallelRunner& run) {
    Everything ev(L"a2cmp");
    if (!ev.running()) { std::puts("Everything (instance a2cmp) is not running; start it with scripts/compare_everything.ps1"); return 1; }
    for (int i = 0; !ev.loaded(); ++i) { if (i == 600) { std::puts("Everything did not finish loading the list"); return 1; } Sleep(200); }
    static const char* qs[] = {"e", "re", "report", "screenshot", "invoice final", "zqxjkv", "تقرير", "*.pdf", "ext:mp4", "ext:mp4 size:>1gb", "logo | draft", "report !.png", "regex:^img_\\d{4}\\.jpg$"};
    constexpr int rounds = 50;
    struct Row { std::vector<double> a, b; std::size_t na = 0, nb = 0; };
    std::vector<Row> rows(std::size(qs));
    for (int r = 0; r < rounds + 2; ++r)  // all queries in turn, so neither program can reuse its previous answer; two rounds to warm up
        for (std::size_t i = 0; i < std::size(qs); ++i) {
            const auto t = Clock::now();
            const auto found = executeSearch(ix, *parseQuery(qs[i]).root, {}, run);
            const double own = ms(t), other = ev.query(qs[i], rows[i].nb);
            rows[i].na = found.refs.size();
            if (r >= 2) { rows[i].a.push_back(own); rows[i].b.push_back(other); }
        }
    const auto at = [](std::vector<double>& v, double f) { std::sort(v.begin(), v.end()); return v[static_cast<std::size_t>(f * static_cast<double>(v.size() - 1))]; };
    std::printf("\n| Query | All2it results | Everything results | All2it p50 ms | p95 ms | Everything p50 ms | p95 ms |\n|---|---:|---:|---:|---:|---:|---:|\n");
    for (std::size_t i = 0; i < rows.size(); ++i) {
        std::string q = qs[i];
        for (std::size_t p = 0; (p = q.find('|', p)) != std::string::npos; p += 2) q.insert(p, "\\");
        std::printf("| `%s` | %zu | %zu | %.2f | %.2f | %.2f | %.2f |\n", q.c_str(), rows[i].na, rows[i].nb, at(rows[i].a, .5), at(rows[i].a, .95), at(rows[i].b, .5), at(rows[i].b, .95));
    }
    return 0;
}
#endif

int main(int argc, char** argv) {
    log::init(std::filesystem::temp_directory_path() / "a2bench.log");
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    const std::string mode = argc > 1 ? argv[1] : "synthetic";
    const std::size_t count = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 1'000'000;
    ParallelRunner run(ParallelRunner::defaultSearchWorkers());
    if (mode == "export" && argc > 3) {
        std::ofstream f(argv[3], std::ios::binary);
        f << "\xEF\xBB\xBF" "Filename,Size,Date Modified,Date Created,Attributes\r\n";
        std::vector<std::string> paths(count + 16);
        paths[1] = "X:";
        synthetic(count, [&](const FileRecord& r) {
            const std::string p = paths[r.parentId] + "\\" + std::string(r.name);
            if (r.isDirectory()) paths[r.id] = p;
            const auto t = std::to_string(secondsToFileTime(r.modified));
            f << '"' << p << "\"," << (r.isDirectory() ? "" : std::to_string(r.size)) << ',' << t << ',' << t << ',' << r.attributes << "\r\n";
        });
        return 0;
    }
    FileIndex ix;
    std::printf("%u search threads, %s\n", run.width(), mode.c_str());
    const auto t0 = Clock::now();
    if (mode == "drives") {
        std::atomic<std::uint64_t> seen{0};
        const double cpu = cpuSeconds();
        for (const auto& v : sys::enumerateVolumes()) {
            if (v.network) continue;
            addRoot(ix, v.key, v.root, v.rootId);
            const auto slot = static_cast<std::uint8_t>(ix.volumeCount() - 1);
            const auto t = Clock::now();
            ScanOptions o;
            o.syntheticIds = !v.ntfs();
            const auto st = scanTree(v.root, v.rootId, o, [&](const RecordBatch& b) {
                for (std::size_t i = 0; i < b.size();) { auto w = ix.write(); for (const auto end = std::min(b.size(), i + 1024); i < end; ++i) w.upsert(slot, b[i]); }
            });
            std::printf("%s %llu files, %llu folders, %llu without access: %.2f s\n", v.root.c_str(), static_cast<unsigned long long>(st.files), static_cast<unsigned long long>(st.directories), static_cast<unsigned long long>(st.denied), ms(t) / 1000);
        }
        std::printf("CPU time while indexing: %.1f s\n", cpuSeconds() - cpu);
        ix.compact(0.02);  // what the application does after a scan
        report(ix, run, ms(t0), "Index all drives");
    } else {
        addRoot(ix, "synthetic", "X:", 1);
        {
            std::vector<FileRecord> batch;
            auto w = ix.write();
            synthetic(count, [&](const FileRecord& r) { w.upsert(0, r); });
        }
#ifdef _WIN32
        if (mode == "everything") { ix.refreshRanks(run, true); return compare(ix, run); }
#endif
        report(ix, run, ms(t0), "Generate and insert");
    }
    queries(ix, run);
}
