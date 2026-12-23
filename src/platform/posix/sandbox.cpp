#include "platform/posix/sandbox.h"

#include <signal.h>
#include <sys/resource.h>
#include <unistd.h>

#ifdef __APPLE__
#include <sandbox.h>
#else
#include <fcntl.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/landlock.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>

#include <cstddef>
#include <cerrno>
#endif

#include <algorithm>

namespace a2::posix {

static void limit(int resource, rlim_t value) {
    rlimit r{};
    if (getrlimit(static_cast<decltype(RLIMIT_CORE)>(resource), &r) != 0) return;
    r.rlim_cur = r.rlim_max = r.rlim_max == RLIM_INFINITY ? value : std::min(r.rlim_max, value);
    setrlimit(static_cast<decltype(RLIMIT_CORE)>(resource), &r);
}

#ifdef __APPLE__
bool enterSandbox(int) {
    limit(RLIMIT_CORE, 0);
    char* error = nullptr;
    // Deprecated since 10.8 without a replacement for programs outside the App Store; browsers use the same call.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    const int r = sandbox_init("(version 1)(allow default)(deny network*)(deny file-write*)(deny process-fork)(deny process-exec*)(deny appleevent-send)", 0, &error);
    if (error) sandbox_free_error(error);
#pragma clang diagnostic pop
    return r == 0;
}
#else
// Landlock (Linux 5.13+): no writing anywhere. The rules cover this process and everything it might start.
static bool denyWriting() {
    const long abi = syscall(SYS_landlock_create_ruleset, nullptr, 0, LANDLOCK_CREATE_RULESET_VERSION);
    if (abi < 1) return false;
    landlock_ruleset_attr a{};
    a.handled_access_fs = LANDLOCK_ACCESS_FS_EXECUTE | LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_REMOVE_DIR | LANDLOCK_ACCESS_FS_REMOVE_FILE | LANDLOCK_ACCESS_FS_MAKE_CHAR |
                          LANDLOCK_ACCESS_FS_MAKE_DIR | LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_MAKE_SOCK | LANDLOCK_ACCESS_FS_MAKE_FIFO | LANDLOCK_ACCESS_FS_MAKE_BLOCK | LANDLOCK_ACCESS_FS_MAKE_SYM;
    const int rules = static_cast<int>(syscall(SYS_landlock_create_ruleset, &a, sizeof a, 0));
    if (rules < 0) return false;
    const bool ok = syscall(SYS_landlock_restrict_self, rules, 0) == 0;
    ::close(rules);
    return ok;
}

// seccomp: no new sockets except local ones, which Qt may probe for; no starting of programs.
static bool denyNetworkAndPrograms() {
#if defined(__x86_64__)
    constexpr unsigned arch = AUDIT_ARCH_X86_64;
#else
    constexpr unsigned arch = AUDIT_ARCH_AARCH64;
#endif
    sock_filter code[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, arch, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
#if defined(__x86_64__)
        BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 4, 0),  // the x32 call table would bypass the checks
#else
        BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x7FFFFFFF, 4, 0),
#endif
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_execve, 3, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_execveat, 2, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_ptrace, 1, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_socket, 1, 4),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, args[0])),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AF_UNIX, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    sock_fprog program{static_cast<unsigned short>(sizeof code / sizeof code[0]), code};
    return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) == 0;
}

bool enterSandbox(int memoryMB) {
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    limit(RLIMIT_CORE, 0);
    // Private writable memory. Not the address space: PDFium reserves many gigabytes of that without using them.
    limit(RLIMIT_DATA, (static_cast<rlim_t>(memoryMB) + 256) << 20);
    prctl(PR_SET_DUMPABLE, 0);
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) return false;
    const bool files = denyWriting(), rest = denyNetworkAndPrograms();
    return files && rest;
}
#endif

}  // namespace a2::posix
