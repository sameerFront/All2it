#include "content/worker_process.h"

#include <windows.h>
#include <sddl.h>

#include <random>
#include <vector>

#include "common/log.h"

namespace a2 {
namespace {
// Copy of our own token with low integrity: the child can read what the user can read but cannot write anywhere that matters.
win::UniqueHandle lowIntegrityToken() {
    HANDLE own = nullptr, dup = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT, &own)) return {};
    const win::UniqueHandle o(own);
    if (!DuplicateTokenEx(own, 0, nullptr, SecurityImpersonation, TokenPrimary, &dup)) return {};
    win::UniqueHandle token(dup);
    PSID sid = nullptr;
    if (!ConvertStringSidToSidW(L"S-1-16-4096", &sid)) return {};
    TOKEN_MANDATORY_LABEL label{{sid, SE_GROUP_INTEGRITY}};
    const bool ok = SetTokenInformation(token.get(), TokenIntegrityLevel, &label, sizeof label + GetLengthSid(sid)) != 0;
    LocalFree(sid);
    if (!ok) return {};
    return token;
}

// One-directional pipe whose parent end supports overlapped I/O, so waiting can be interrupted.
bool makePipe(bool childReads, win::UniqueHandle& parent, win::UniqueHandle& child) {
    static std::atomic<unsigned> serial{0};
    std::random_device rd;
    wchar_t name[96];
    swprintf_s(name, L"\\\\.\\pipe\\All2it.worker.%lu.%u.%08x%08x", GetCurrentProcessId(), serial++, rd(), rd());
    parent = win::UniqueHandle(CreateNamedPipeW(name, (childReads ? PIPE_ACCESS_OUTBOUND : PIPE_ACCESS_INBOUND) | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                                PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 16, 1 << 16, 0, nullptr));
    if (!parent) return false;
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    child = win::UniqueHandle(CreateFileW(name, childReads ? GENERIC_READ : GENERIC_WRITE, 0, &inherit, OPEN_EXISTING, 0, nullptr));
    return static_cast<bool>(child);
}
}  // namespace

bool WorkerProcess::start() {
    stop();
    if (exe_.empty()) {
        std::wstring p(32768, L'\0');
        p.resize(GetModuleFileNameW(nullptr, p.data(), static_cast<DWORD>(p.size())));
        exe_ = std::filesystem::path(p).parent_path() / (program_ + ".exe");
    }
    job_ = win::UniqueHandle(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    li.BasicLimitInformation.ActiveProcessLimit = 1;
    li.ProcessMemoryLimit = static_cast<SIZE_T>(limits_.memoryMB) << 20;
    if (!job_ || !SetInformationJobObject(job_.get(), JobObjectExtendedLimitInformation, &li, sizeof li)) return false;
    if (limits_.cpuPercent < 100) {
        JOBOBJECT_CPU_RATE_CONTROL_INFORMATION cpu{};
        cpu.ControlFlags = JOB_OBJECT_CPU_RATE_CONTROL_ENABLE | JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP;
        cpu.CpuRate = static_cast<DWORD>(limits_.cpuPercent) * 100;
        SetInformationJobObject(job_.get(), JobObjectCpuRateControlInformation, &cpu, sizeof cpu);
    }
    win::UniqueHandle childIn, childOut;
    if (!makePipe(true, in_, childIn) || !makePipe(false, out_, childOut)) return false;

    // Only these two handles are inherited, nothing else the application has open.
    HANDLE inherit[] = {childIn.get(), childOut.get()};
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> buf(size);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buf.data());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &size)) return false;
    UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof inherit, nullptr, nullptr);
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = childIn.get();
    si.StartupInfo.hStdOutput = childOut.get();
    si.lpAttributeList = list;
    std::wstring cmd = L"\"" + exe_.wstring() + L"\"" + (limits_.background ? L" --background" : L"");
    if (!argument_.empty()) cmd += L" \"" + argument_.wstring() + L"\"";  // a folder without trailing separator, so the quoting is safe
    const DWORD flags = CREATE_SUSPENDED | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT;
    PROCESS_INFORMATION pi{};
    const win::UniqueHandle token = lowIntegrityToken();
    sandboxed_ = token && CreateProcessAsUserW(token.get(), exe_.c_str(), cmd.data(), nullptr, nullptr, TRUE, flags, nullptr, nullptr, &si.StartupInfo, &pi);
    if (!sandboxed_ && !CreateProcessW(exe_.c_str(), cmd.data(), nullptr, nullptr, TRUE, flags, nullptr, nullptr, &si.StartupInfo, &pi)) {
        log::error("worker.start_failed", {{"code", static_cast<unsigned>(GetLastError())}});
        DeleteProcThreadAttributeList(list);
        return false;
    }
    DeleteProcThreadAttributeList(list);
    process_ = win::UniqueHandle(pi.hProcess);
    pid_ = pi.dwProcessId;
    const win::UniqueHandle thread(pi.hThread);
    if (!AssignProcessToJobObject(job_.get(), pi.hProcess)) { TerminateProcess(pi.hProcess, 1); stop(); return false; }
    ResumeThread(pi.hThread);
    return true;
}

void WorkerProcess::stop() {
    in_.reset();
    out_.reset();
    job_.reset();  // ends the child
    process_.reset();
    pid_ = 0;
}

WorkerProcess::Reply WorkerProcess::call(worker::Request q, const std::string& path, std::chrono::milliseconds timeout, const std::atomic<bool>* cancel) {
    Reply r;
    r.head.status = worker::Status::Crashed;
    if (!process_ && !start()) return r;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    const win::UniqueHandle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    const auto io = [&](bool write, HANDLE h, void* data, std::size_t n) {
        auto* p = static_cast<char*>(data);
        while (n) {
            if (std::chrono::steady_clock::now() > deadline) { r.head.status = worker::Status::TimedOut; return false; }
            OVERLAPPED o{};
            o.hEvent = event.get();
            const auto part = static_cast<DWORD>(std::min<std::size_t>(n, 1u << 20));
            DWORD got = 0;
            if (!(write ? WriteFile(h, p, part, nullptr, &o) : ReadFile(h, p, part, nullptr, &o)) && GetLastError() != ERROR_IO_PENDING) return false;
            while (WaitForSingleObject(event.get(), 50) == WAIT_TIMEOUT) {
                const bool late = std::chrono::steady_clock::now() > deadline;
                if (!late && !(cancel && *cancel)) continue;
                r.head.status = worker::Status::TimedOut;
                CancelIoEx(h, &o);
                GetOverlappedResult(h, &o, &got, TRUE);
                return false;
            }
            if (!GetOverlappedResult(h, &o, &got, FALSE) || got == 0) return false;
            p += got;
            n -= got;
        }
        return true;
    };
    q.pathBytes = static_cast<std::uint32_t>(path.size());
    std::string message(reinterpret_cast<const char*>(&q), sizeof q);
    message += path;
    worker::Response head;
    if (io(true, in_.get(), message.data(), message.size()) && io(false, out_.get(), &head, sizeof head) && head.magic == worker::kMagic && head.payloadBytes <= worker::kMaxPayload) {
        r.payload.resize(head.payloadBytes);
        if (io(false, out_.get(), r.payload.data(), r.payload.size())) { r.head = head; return r; }
    }
    r.payload.clear();
    stop();  // the next call starts a fresh worker
    return r;
}

}  // namespace a2
