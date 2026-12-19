#pragma once
// Blocking transfers over stdin and stdout, shared by the worker programs.
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/resource.h>
#include <unistd.h>
#endif

#include <cstdint>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
inline bool readAll(void* d, std::uint32_t n) {
    auto* p = static_cast<char*>(d);
    while (n) { DWORD r = 0; if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), p, n, &r, nullptr) || r == 0) return false; p += r; n -= r; }
    return true;
}
inline bool writeAll(const void* d, std::uint32_t n) {
    const auto* p = static_cast<const char*>(d);
    while (n) { DWORD w = 0; if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), p, n, &w, nullptr)) return false; p += w; n -= w; }
    return true;
}
#else
inline bool readAll(void* d, std::uint32_t n) {
    auto* p = static_cast<char*>(d);
    while (n) { const ssize_t r = read(STDIN_FILENO, p, n); if (r <= 0) return false; p += r; n -= static_cast<std::uint32_t>(r); }
    return true;
}
inline bool writeAll(const void* d, std::uint32_t n) {
    const auto* p = static_cast<const char*>(d);
    while (n) { const ssize_t w = write(STDOUT_FILENO, p, n); if (w <= 0) return false; p += w; n -= static_cast<std::uint32_t>(w); }
    return true;
}
inline double cpuSeconds() {
    rusage u{};
    getrusage(RUSAGE_SELF, &u);
    return static_cast<double>(u.ru_utime.tv_sec + u.ru_stime.tv_sec) + static_cast<double>(u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1e6;
}
inline int option(int argc, char** argv, const char* name, int fallback) {
    for (int i = 1; i < argc; ++i) if (std::strncmp(argv[i], name, std::strlen(name)) == 0) return std::atoi(argv[i] + std::strlen(name));
    return fallback;
}
#endif
