#pragma once
#include <functional>
#include <string>
#include <vector>

#include "common/types.h"

namespace a2 {

// A run of records with their names packed into one buffer. Reused between fills to avoid allocations.
class RecordBatch {
public:
    void add(const FileRecord& r) {
        items_.push_back(r);
        offsets_.push_back(arena_.size());
        lengths_.push_back(static_cast<std::uint32_t>(r.name.size()));
        arena_ += r.name;
    }
    std::size_t size() const { return items_.size(); }
    bool empty() const { return items_.empty(); }
    FileRecord operator[](std::size_t i) const {
        FileRecord r = items_[i];
        r.name = std::string_view(arena_).substr(offsets_[i], lengths_[i]);
        return r;
    }
    void clear() { items_.clear(); offsets_.clear(); lengths_.clear(); arena_.clear(); }

private:
    std::vector<FileRecord> items_;
    std::vector<std::size_t> offsets_;
    std::vector<std::uint32_t> lengths_;
    std::string arena_;
};

// Receives finished batches. Called from worker threads, one call at a time.
using RecordSink = std::function<void(const RecordBatch&)>;

}  // namespace a2
