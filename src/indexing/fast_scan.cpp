#include "indexing/fast_scan.h"

#include <windows.h>
#include <sddl.h>
#include <shellapi.h>

#include <algorithm>
#include <random>
#include <thread>
#include <unordered_map>

#include "common/unicode.h"
#include "indexing/mft_reader.h"
#include "platform/windows/win_util.h"

namespace a2 {
namespace {
enum Frame : std::uint32_t { Directories = 1, Files = 2, Done = 3, Failed = 4 };
struct FrameHeader { std::uint32_t kind, bytes; };
#pragma pack(push, 1)
struct WireRecord { std::uint64_t id, parent, size; std::uint32_t created, modified, accessed; std::uint16_t attributes, nameBytes; };
#pragma pack(pop)
constexpr std::uint32_t kMaxFrame = 64u << 20;

// Decides which folders the current user may list, parents first, and drops what lies below the others.
class AccessFilter {
public:
    AccessFilter(std::string drive, std::uint64_t rootId, const ScanOptions& o, const RecordSink& sink) : drive_(std::move(drive)), rootId_(rootId), o_(o), sink_(sink) {}

    void directories(const RecordBatch& b) {
        for (std::size_t i = 0; i < b.size(); ++i) { const FileRecord r = b[i]; dirs_.push_back({r, std::string(r.name)}); }
    }
    void finishDirectories() {
        std::unordered_map<std::uint64_t, std::vector<std::size_t>> kids;
        for (std::size_t i = 0; i < dirs_.size(); ++i) kids[dirs_[i].rec.parentId].push_back(i);
        struct Node { std::uint64_t id; std::string path; bool redirects; };
        std::vector<Node> level{{rootId_, drive_, false}};
        RecordBatch out;
        while (!level.empty() && !(o_.cancel && o_.cancel->load())) {
            std::vector<char> listable(level.size(), 0);
            const std::size_t workers = std::clamp<std::size_t>(level.size() / 64, 1, 8);
            std::atomic<std::size_t> next{0};
            const auto check = [&] {
                for (std::size_t i; (i = next.fetch_add(1)) < level.size();) {
                    if (level[i].redirects) continue;  // junction targets are indexed where they really are
                    const win::UniqueHandle h(CreateFileW(win::extendedPath(toWide(level[i].path)).c_str(), FILE_LIST_DIRECTORY, win::kShareAll, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
                    listable[i] = static_cast<bool>(h);
                }
            };
            std::vector<std::thread> pool;
            for (std::size_t i = 1; i < workers; ++i) pool.emplace_back(check);
            check();
            for (auto& t : pool) t.join();

            std::vector<Node> below;
            for (std::size_t i = 0; i < level.size(); ++i) {
                if (!listable[i]) { if (!level[i].redirects) ++stats.denied; continue; }
                const auto parent = allowed_.emplace(level[i].id, level[i].path).first;
                const auto it = kids.find(level[i].id);
                if (it == kids.end()) continue;
                for (std::size_t k : it->second) {
                    const auto& d = dirs_[k];
                    if (o_.exclusions && o_.exclusions->excludes(parent->second, d.name, d.rec.attributes)) continue;
                    FileRecord r = d.rec;
                    r.name = d.name;
                    out.add(r);
                    ++stats.directories;
                    const bool reparse = (r.attributes & attr::Reparse) != 0;
                    bool redirects = false;
                    std::string path = parent->second + "\\" + d.name;
                    if (reparse) {
                        WIN32_FIND_DATAW fd;
                        const HANDLE f = FindFirstFileW(win::extendedPath(toWide(path)).c_str(), &fd);
                        if (f != INVALID_HANDLE_VALUE) { redirects = IsReparseTagNameSurrogate(fd.dwReserved0); FindClose(f); }
                    }
                    below.push_back({r.id, std::move(path), redirects});
                    if (out.size() >= 4096) deliver(out);
                }
            }
            level = std::move(below);
        }
        deliver(out);
        dirs_.clear();
        dirs_.shrink_to_fit();
        if (!o_.exclusions || o_.exclusions->empty()) for (auto& [id, path] : allowed_) std::string().swap(path);
    }
    void files(const RecordBatch& b) {
        RecordBatch out;
        for (std::size_t i = 0; i < b.size(); ++i) {
            const FileRecord r = b[i];
            const auto it = allowed_.find(r.parentId);
            if (it == allowed_.end() || (o_.exclusions && o_.exclusions->excludes(it->second, r.name, r.attributes))) continue;
            out.add(r);
            ++stats.files;
        }
        deliver(out);
    }
    ScanStats stats;

private:
    void deliver(RecordBatch& b) {
        if (b.empty()) return;
        if (o_.progress) o_.progress->fetch_add(b.size());
        sink_(b);
        b.clear();
    }
    struct Dir { FileRecord rec; std::string name; };
    std::string drive_;
    std::uint64_t rootId_;
    const ScanOptions& o_;
    const RecordSink& sink_;
    std::vector<Dir> dirs_;
    std::unordered_map<std::uint64_t, std::string> allowed_;
};

bool writeAll(HANDLE h, const void* d, std::size_t n) {
    const auto* p = static_cast<const char*>(d);
    while (n) {
        DWORD w = 0;
        if (!WriteFile(h, p, static_cast<DWORD>(std::min<std::size_t>(n, 1u << 20)), &w, nullptr) || w == 0) return false;
        p += w;
        n -= w;
    }
    return true;
}
bool sendFrame(HANDLE h, std::uint32_t kind, const std::vector<char>& body) {
    const FrameHeader f{kind, static_cast<std::uint32_t>(body.size())};
    return writeAll(h, &f, sizeof f) && writeAll(h, body.data(), body.size());
}
std::vector<char> pack(const RecordBatch& b) {
    std::vector<char> out;
    out.reserve(b.size() * (sizeof(WireRecord) + 24));
    for (std::size_t i = 0; i < b.size(); ++i) {
        const FileRecord r = b[i];
        const WireRecord w{r.id, r.parentId, r.size, r.created, r.modified, r.accessed, r.attributes, static_cast<std::uint16_t>(r.name.size())};
        const auto* p = reinterpret_cast<const char*>(&w);
        out.insert(out.end(), p, p + sizeof w);
        out.insert(out.end(), r.name.begin(), r.name.end());
    }
    return out;
}
bool unpack(const std::vector<char>& in, RecordBatch& out) {
    out.clear();
    for (std::size_t at = 0; at < in.size();) {
        WireRecord w;
        if (in.size() - at < sizeof w) return false;
        memcpy(&w, in.data() + at, sizeof w);
        at += sizeof w;
        if (w.nameBytes > in.size() - at) return false;
        out.add({w.id, w.parent, std::string_view(in.data() + at, w.nameBytes), w.size, w.created, w.modified, w.accessed, w.attributes});
        at += w.nameBytes;
    }
    return true;
}

// Only the current user (the elevated helper runs as the same user, or as an administrator after a credential prompt) may connect.
win::UniqueHandle createPipe(const std::wstring& name) {
    HANDLE t = nullptr;
    OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t);
    const win::UniqueHandle token(t);
    char buf[256];
    DWORD n = 0;
    wchar_t* sid = nullptr;
    if (!GetTokenInformation(token.get(), TokenUser, buf, sizeof buf, &n) || !ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buf)->User.Sid, &sid)) return {};
    const std::wstring sddl = std::wstring(L"D:P(A;;GA;;;") + sid + L")(A;;GRGW;;;BA)";
    LocalFree(sid);
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, FALSE};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr)) return {};
    win::UniqueHandle p(CreateNamedPipeW(name.c_str(), PIPE_ACCESS_INBOUND | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED, PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 20, 1 << 20, 0, &sa));
    LocalFree(sa.lpSecurityDescriptor);
    return p;
}

// ReadFile on an overlapped pipe handle, giving up when the helper dies or the scan is cancelled.
class PipeReader {
public:
    PipeReader(HANDLE pipe, HANDLE process, const std::atomic<bool>* cancel) : pipe_(pipe), process_(process), cancel_(cancel), event_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    bool connect() {
        OVERLAPPED o{};
        o.hEvent = event_.get();
        if (ConnectNamedPipe(pipe_, &o)) return true;
        if (GetLastError() == ERROR_PIPE_CONNECTED) return true;
        DWORD n = 0;
        return GetLastError() == ERROR_IO_PENDING && wait(o, n);
    }
    bool read(void* d, std::size_t size) {
        auto* p = static_cast<char*>(d);
        while (size) {
            OVERLAPPED o{};
            o.hEvent = event_.get();
            DWORD n = 0;
            if (!ReadFile(pipe_, p, static_cast<DWORD>(std::min<std::size_t>(size, 1u << 20)), &n, &o)) {
                if (GetLastError() != ERROR_IO_PENDING || !wait(o, n)) return false;
            }
            if (n == 0) return false;
            p += n;
            size -= n;
        }
        return true;
    }

private:
    bool wait(OVERLAPPED& o, DWORD& n) {
        bool exited = false;
        for (;;) {
            if (WaitForSingleObject(event_.get(), 200) == WAIT_OBJECT_0) return GetOverlappedResult(pipe_, &o, &n, FALSE) != 0;
            const bool dead = WaitForSingleObject(process_, 0) == WAIT_OBJECT_0;
            if ((cancel_ && cancel_->load()) || (dead && exited)) { CancelIoEx(pipe_, &o); GetOverlappedResult(pipe_, &o, &n, TRUE); return false; }
            exited = dead;  // one more round, so data sent just before exit is not lost
        }
    }
    HANDLE pipe_, process_;
    const std::atomic<bool>* cancel_;
    win::UniqueHandle event_;
};
}  // namespace

FastScanResult fastScan(const std::string& drive, std::uint64_t rootId, const ScanOptions& o, const RecordSink& sink) {
    FastScanResult res;
    AccessFilter filter(drive, rootId, o, sink);
    bool dirsDone = false;
    const auto onFiles = [&](const RecordBatch& b) { if (!dirsDone) { filter.finishDirectories(); dirsDone = true; } filter.files(b); };

    if (win::isElevated()) {
        res.ok = MftReader::read(drive, {[&](const RecordBatch& b) { filter.directories(b); }, onFiles}, o.cancel, &res.error);
    } else {
        std::random_device rd;
        wchar_t suffix[40];
        swprintf_s(suffix, L"%08x%08x%08x%08x", rd(), rd(), rd(), rd());
        const std::wstring pipeName = std::wstring(L"\\\\.\\pipe\\All2it.mft.") + suffix;
        const win::UniqueHandle pipe = createPipe(pipeName);
        if (!pipe) { res.error = "Could not create the helper pipe"; return res; }

        std::wstring exe(32768, L'\0');
        exe.resize(GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size())));
        exe = exe.substr(0, exe.find_last_of(L'\\') + 1) + L"All2itHelper.exe";
        const std::wstring args = toWide(drive) + L" " + pipeName;
        SHELLEXECUTEINFOW si{};
        si.cbSize = sizeof si;
        si.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
        si.lpVerb = L"runas";
        si.lpFile = exe.c_str();
        si.lpParameters = args.c_str();
        si.nShow = SW_HIDE;
        if (!ShellExecuteExW(&si) || !si.hProcess) {
            res.declined = GetLastError() == ERROR_CANCELLED;
            res.error = res.declined ? "Administrator permission was not given" : win::errorText(GetLastError());
            return res;
        }
        const win::UniqueHandle process(si.hProcess);
        PipeReader reader(pipe.get(), process.get(), o.cancel);
        ULONG client = 0;
        if (!reader.connect() || !GetNamedPipeClientProcessId(pipe.get(), &client) || client != GetProcessId(process.get())) {
            res.error = "The helper did not connect";
            return res;
        }
        RecordBatch batch;
        std::vector<char> body;
        for (;;) {
            FrameHeader f{};
            if (!reader.read(&f, sizeof f) || f.bytes > kMaxFrame) { res.error = "The helper stopped early"; break; }
            body.resize(f.bytes);
            if (f.bytes && !reader.read(body.data(), body.size())) { res.error = "The helper stopped early"; break; }
            if (f.kind == Done) { res.ok = true; break; }
            if (f.kind == Failed) { res.error.assign(body.begin(), body.end()); break; }
            if (!unpack(body, batch)) { res.error = "The helper sent invalid data"; break; }
            if (f.kind == Directories) filter.directories(batch);
            else onFiles(batch);
        }
    }
    if (res.ok && !dirsDone) filter.finishDirectories();
    res.stats = filter.stats;
    res.stats.cancelled = o.cancel && o.cancel->load();
    if (res.stats.cancelled) res.ok = false;
    return res;
}

int runMftHelper(const std::string& drive, const std::string& pipeName) {
    if (drive.size() != 2 || drive[1] != ':' || !pipeName.starts_with("\\\\.\\pipe\\All2it.mft.")) return 2;
    const win::UniqueHandle pipe(CreateFileW(toWide(pipeName).c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
    if (!pipe) return 3;
    std::atomic<bool> broken{false};
    const auto send = [&](std::uint32_t kind) { return [&, kind](const RecordBatch& b) { if (!sendFrame(pipe.get(), kind, pack(b))) broken = true; }; };
    std::string error;
    const bool ok = MftReader::read(drive, {send(Directories), send(Files)}, &broken, &error);
    sendFrame(pipe.get(), ok ? Done : Failed, std::vector<char>(error.begin(), error.end()));
    FlushFileBuffers(pipe.get());
    return ok ? 0 : 1;
}

}  // namespace a2
