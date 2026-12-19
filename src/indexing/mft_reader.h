#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include "indexing/record_batch.h"

namespace a2 {

// Parses NTFS file records. The volume handle and geometry come from documented calls (CreateFile on \\.\X:,
// FSCTL_GET_NTFS_VOLUME_DATA), but the record layout itself is not a published contract. Every field is therefore
// bounds-checked, and anything unexpected makes the reader give up so the caller can use the normal scanner instead.
namespace mft {

struct ParsedRecord {
    bool inUse = false, directory = false;
    std::uint64_t id = 0;          // file reference number of this record
    std::uint64_t baseId = 0;      // non-zero: extension of another record
    bool hasStandardInfo = false, hasSize = false, hasAttributeList = false;
    std::uint64_t size = 0;
    std::uint64_t created = 0, modified = 0, accessed = 0;  // FILETIME
    std::uint32_t attributes = 0;
    struct Name { std::uint64_t parentId; std::string text; };
    std::vector<Name> names;       // one per hard link, 8.3 aliases skipped
};

// Applies the update-sequence fix-ups in place and parses the record. Returns false when the record is damaged.
bool parseRecord(std::span<std::uint8_t> raw, std::uint64_t recordIndex, std::uint32_t bytesPerSector, ParsedRecord& out);

struct Extent { std::uint64_t lcn, clusters; };
bool parseDataRuns(std::span<const std::uint8_t> runs, std::vector<Extent>& out);
bool mftExtents(std::span<std::uint8_t> raw, std::uint32_t bytesPerSector, std::vector<Extent>& out);

}  // namespace mft

// Reads the complete Master File Table of a drive such as "C:". Needs administrator rights.
// Directories are delivered before files, so the receiver can apply permissions while files stream in.
class MftReader {
public:
    struct Callbacks { RecordSink directories, files; };
    static bool read(const std::string& drive, const Callbacks& sinks, const std::atomic<bool>* cancel, std::string* error);
};

}  // namespace a2
