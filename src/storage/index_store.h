#pragma once
#include <filesystem>
#include <string>

#include "core/file_index.h"

namespace a2 {

// Saves and restores the whole FileIndex as one checksummed snapshot.
//
// Crash safety: a snapshot is written to a temporary file, flushed, then atomically renamed over the old one, so there
// is always one complete snapshot on disk. Each volume's USN position is stored in the same snapshot; changes made
// after it are replayed from the NTFS journal, which therefore plays the role of the write-ahead log.
class IndexStore {
public:
    static constexpr std::uint32_t kSchemaVersion = 1;
    enum class LoadResult { Loaded, Missing, Corrupt, OtherVersion };

    explicit IndexStore(std::filesystem::path file) : file_(std::move(file)) {}

    LoadResult load(FileIndex& index);               // replaces the contents; on failure the index is left empty
    bool save(const FileIndex& index, std::string* error = nullptr);
    std::uintmax_t fileSize() const;
    const std::filesystem::path& file() const { return file_; }

private:
    std::filesystem::path file_;
};

}  // namespace a2
