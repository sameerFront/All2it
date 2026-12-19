#pragma once
#include <cstdint>

// Messages between the application and All2itWorker over the worker's stdin/stdout. Little-endian, fixed headers.
namespace a2::worker {

enum class Task : std::uint32_t { ExtractText = 1, RenderImage = 2 };
enum class Status : std::uint32_t {
    Ok = 0,
    Unsupported = 1,  // not a format this task understands
    Unreadable = 2,   // missing, no permission, or damaged
    Protected = 3,    // password-protected or encrypted
    Locked = 4,       // open elsewhere; worth retrying
    TooLarge = 5,     // exceeds a limit
    TimedOut = 6,     // set by the application: the worker was stopped
    Crashed = 7,      // set by the application: the worker ended unexpectedly
};
inline constexpr std::uint32_t kMagic = 0x41325731;  // "A2W1"
inline constexpr std::uint32_t kMaxPayload = 64u << 20;
inline constexpr std::uint32_t kOcrImages = 1;

struct Request {
    std::uint32_t magic = kMagic;
    Task task = Task::ExtractText;
    std::uint32_t pathBytes = 0;     // UTF-8 path follows
    std::uint32_t maxTextBytes = 0;
    std::uint32_t maxPages = 0;
    std::uint32_t flags = 0;
    std::uint32_t width = 0, height = 0;  // RenderImage: bounding box
    std::uint32_t page = 0;
};
struct Response {
    std::uint32_t magic = kMagic;
    Status status = Status::Ok;
    std::uint32_t payloadBytes = 0;  // UTF-8 text (pages separated by \f) or width*height premultiplied BGRA pixels
    std::uint32_t truncated = 0;
    std::uint32_t width = 0, height = 0;
    std::uint32_t pages = 0;
    std::uint32_t sandboxed = 0;  // Linux and macOS: the worker restricted itself successfully
};
}  // namespace a2::worker
