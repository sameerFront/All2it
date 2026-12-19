#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <vector>

#include "core/file_index.h"
#include "core/query.h"

namespace a2 {

enum class SortKey { Relevance, Name, Path, Size, Modified, Created, Accessed, Type };

struct SearchOptions {
    SortKey sort = SortKey::Relevance;
    bool descending = false;
    const std::atomic<bool>* cancel = nullptr;
    // Maps a Content node to matching entries. Called under the index read lock, so it must not touch the disk.
    std::function<std::vector<EntryRef>(const QueryNode&, const FileIndex&)> content;
};

struct SearchResult {
    std::vector<EntryRef> refs;  // valid while index.epoch() == epoch
    std::uint64_t version = 0, epoch = 0;
    double milliseconds = 0;
    bool cancelled = false;
};

// Runs a parsed query against the in-memory index. Never touches the disk.
// The caller must not already hold a read lock.
SearchResult executeSearch(const FileIndex& index, const QueryNode& query, const SearchOptions& options, ParallelRunner& runner);

// '*' matches any run and '?' one code point. Both sides must be folded the same way.
bool wildcardMatch(std::string_view pattern, std::string_view text);

}  // namespace a2
