#pragma once
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "platform/volumes.h"

namespace a2 {

// Reports changes below a folder on file systems without an NTFS journal: ReadDirectoryChangesW on Windows, inotify on
// Linux, FSEvents on macOS. Only says where something changed; the receiver looks up the present state on disk.
class DirectoryWatcher {
public:
    struct Change {
        std::uint64_t parentId = 0;  // directory id given to addDirectory(), or 0
        std::string path;            // file name if parentId is set, otherwise relative to the root
        bool newDirectory = false;   // a directory appeared here: everything below it has to be read again
    };
    enum class Event { None, Changes, Lost, Gone };  // Lost: changes were missed, so a full scan is needed

    virtual ~DirectoryWatcher() = default;
    // nullptr when the file system cannot be watched at all.
    static std::unique_ptr<DirectoryWatcher> create(const sys::Volume& volume);

    virtual Event wait(std::chrono::milliseconds timeout, std::vector<Change>& out) = 0;  // appends to `out`
    // inotify watches single directories, so every directory has to be announced before it is listed. Thread-safe.
    virtual void addDirectory(const std::string& /*path*/, std::uint64_t /*id*/) {}
    virtual std::string limitation() const { return {}; }  // why some changes may be missed, for the user; empty if none

    // FSEvents keeps a history on disk: changes made while the program was closed can be replayed. journal 0: not available.
    struct Checkpoint { std::uint64_t journal = 0; std::int64_t next = 0; };
    virtual Checkpoint checkpoint() { return {}; }
    virtual bool resume(const Checkpoint&) { return false; }  // call before the first wait()
};

}  // namespace a2
