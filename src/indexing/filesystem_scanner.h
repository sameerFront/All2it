#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

#include "indexing/exclusions.h"
#include "indexing/record_batch.h"

namespace a2 {

struct ScanOptions {
    unsigned threads = 0;           // 0: chosen from the CPU count, at most 8
    bool syntheticIds = false;      // file systems without stable ids: derive ids from the path
    const ExclusionRules* exclusions = nullptr;
    const std::atomic<bool>* cancel = nullptr;
    std::atomic<std::uint64_t>* progress = nullptr;  // entries seen so far
    std::function<void(const std::string& path, std::uint64_t id)> onDirectory;  // called from scan threads before a directory is listed
};
struct ScanStats {
    std::uint64_t files = 0, directories = 0;
    std::uint64_t denied = 0;   // folders the user may not list
    std::uint64_t errors = 0;   // folders that failed for any other reason
    bool cancelled = false;
    bool volumeGone = false;    // the result is partial; existing entries must not be swept
    bool complete() const { return !cancelled && !volumeGone; }
};

// Walks a directory tree with a bounded set of threads using documented directory-enumeration calls. Works on every
// file system and without special rights. Junctions and symbolic links are listed but never followed.
// The starting directory itself is not reported.
ScanStats scanTree(const std::string& rootPath, std::uint64_t rootId, const ScanOptions& options, const RecordSink& sink);

std::uint64_t syntheticId(std::uint64_t parentId, std::string_view name);

}  // namespace a2
