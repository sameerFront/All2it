#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "common/types.h"

namespace a2 {

class ParallelRunner;

// Order-preserving 8-byte prefix of FileIndex::compareNames: stops after the first digit, whose weight depends on the whole run.
std::uint64_t sortPrefix(std::string_view searchName);

enum class VolumeState : std::uint8_t { Unknown, Indexing, Ready, Offline, Error };
enum class ProviderKind : std::uint8_t { None, NtfsMft, FileIdScan, PathScan };

// Persistent identity and change-tracking checkpoint of one indexed root (normally a drive, optionally a folder).
struct VolumeInfo {
    std::string key;       // stable identity: "volume GUID path|serial|root relative to volume"
    std::string root;      // display root without trailing separator, e.g. "C:" (may change when a drive letter moves)
    std::string label;
    std::string fileSystem;
    ProviderKind provider = ProviderKind::None;
    VolumeState state = VolumeState::Unknown;
    bool removable = false;
    std::uint64_t journalId = 0;  // 0: no journal, the volume must be rescanned on start
    std::int64_t nextUsn = 0;
    std::uint64_t rootId = 0;
    Seconds32 lastFullScan = 0;
    bool scanComplete = false;
};

// Compact in-memory index of every file name.
//
// Structure-of-arrays: one entry costs about 41 bytes plus its name and a share of the id hash table. Names are stored
// once in their original case; a second, folded copy follows only when folding is more than ASCII lower-casing.
//
// Concurrency: many readers (shared lock) and one writer. All writers first take the writer mutex, so a long shared
// section held by a writer-side task (saving a snapshot, computing sort ranks) never makes new searches wait.
class FileIndex {
public:
    static constexpr std::size_t kMaxVolumes = 32;
    static constexpr std::uint32_t kNoRank = 0xFFFFFFFFu;
    static constexpr std::size_t kChunk = 8192;

    enum class Links { Add, Sole };  // Sole: the record is the file's only link, so a different name means a rename

    FileIndex();
    FileIndex(const FileIndex&) = delete;
    FileIndex& operator=(const FileIndex&) = delete;

    // ---- reading; hold a ReadLock while calling anything below ----
    using ReadLock = std::shared_lock<std::shared_mutex>;
    ReadLock read() const { return ReadLock(lock_); }
    ReadLock tryRead() const { return ReadLock(lock_, std::try_to_lock); }  // for the UI thread, which must not wait; check owns_lock()

    std::size_t slots() const { return nameOff_.size(); }  // includes tombstones
    bool alive(EntryRef e) const { return (vf_[e] & (kDead | kPlaceholder)) == 0; }
    bool visible(EntryRef e) const { return alive(e) && parent_[e] != kNoEntry; }  // excludes volume roots
    std::string_view name(EntryRef e) const { return {names_.data() + nameOff_[e]}; }
    // Text used for matching: ASCII still needs case folding by the matcher, everything else is already folded.
    std::string_view searchName(EntryRef e) const {
        const char* p = names_.data() + nameOff_[e];
        if (vf_[e] & kFolded) p += std::char_traits<char>::length(p) + 1;
        return {p};
    }
    bool hasFoldedCopy(EntryRef e) const { return (vf_[e] & kFolded) != 0; }
    EntryRef parent(EntryRef e) const { return parent_[e]; }
    std::uint64_t id(EntryRef e) const { return ids_[e]; }
    std::uint64_t size(EntryRef e) const;
    Seconds32 modified(EntryRef e) const { return mtime_[e]; }
    Seconds32 created(EntryRef e) const { return ctime_[e]; }
    Seconds32 accessed(EntryRef e) const { return atime_[e]; }
    std::uint16_t attributes(EntryRef e) const { return attr_[e]; }
    bool isDirectory(EntryRef e) const { return (attr_[e] & attr::Directory) != 0; }
    std::uint16_t extension(EntryRef e) const { return ext_[e]; }
    std::uint8_t volume(EntryRef e) const { return vf_[e] & kVolumeMask; }
    std::uint32_t rank(EntryRef e) const { return rank_[e]; }
    std::uint32_t rankLimit() const { return rankLimit_; }  // every assigned rank is below this
    std::string path(EntryRef e) const;
    std::string parentPath(EntryRef e) const;

    std::string_view extensionText(std::uint16_t id) const { return extNames_[id]; }
    std::optional<std::uint16_t> findExtension(std::string_view lower) const;
    std::size_t extensionCount() const { return extNames_.size(); }

    const std::vector<EntryRef>& directories() const { return dirs_; }  // may contain dead entries
    const VolumeInfo& volumeInfo(std::uint8_t v) const { return volumes_[v]; }
    std::size_t volumeCount() const { return volumes_.size(); }
    std::size_t liveCount() const { return live_; }
    std::size_t liveCount(std::uint8_t v) const { return volumeLive_[v]; }
    EntryRef findDirectory(std::uint8_t v, std::uint64_t id) const;
    std::vector<EntryRef> findAll(std::uint8_t v, std::uint64_t id) const;
    EntryRef findPath(std::string_view path) const;  // directories and files, case-insensitive; linear in directory entries
    int compareNames(EntryRef a, EntryRef b) const;  // natural order, case-insensitive, total
    std::size_t memoryBytes() const;

    // Raw access for the block scanner: true when the entries [first, last) sit contiguously and in order in the name blob.
    bool chunkContiguous(std::size_t chunk) const { return !chunkDirty_[chunk]; }
    const char* nameBlob() const { return names_.data(); }
    std::uint32_t nameOffset(EntryRef e) const { return nameOff_[e]; }
    std::size_t nameEnd(EntryRef e) const;

    // ---- change notification ----
    std::uint64_t version() const { return version_.load(std::memory_order_acquire); }
    std::uint64_t epoch() const { return epoch_.load(std::memory_order_acquire); }  // changes when EntryRefs are renumbered
    // The present number of an entry known from `epoch`. kNoEntry if it was removed, or if that epoch is too long ago.
    EntryRef renumbered(EntryRef e, std::uint64_t epoch) const {
        const auto now = this->epoch();
        if (epoch == now) return e;
        return epoch + 1 == now && e < moved_.size() ? moved_[e] : kNoEntry;
    }

    // ---- writing ----
    class Writer {
    public:
        ~Writer();
        Writer(Writer&&) = default;
        std::uint8_t addVolume(VolumeInfo info);  // returns the existing slot when the key is known
        VolumeInfo& volume(std::uint8_t v) { return ix_.volumes_[v]; }
        EntryRef upsert(std::uint8_t v, const FileRecord& r, Links links = Links::Add);
        bool removeId(std::uint8_t v, std::uint64_t id);  // every link; directories take their subtree with them
        bool removeLink(std::uint8_t v, std::uint64_t id, std::uint64_t parentId, std::string_view name);
        void removeEntry(EntryRef e);
        void flushRemovals();  // also runs when the writer is destroyed
        void removeVolumeEntries(std::uint8_t v);
        std::size_t removeUnseen(std::uint8_t v, const std::vector<bool>& seen);  // the sweep of mark-and-sweep rescans
        void touch() { changed_ = true; }
        FileIndex& index() { return ix_; }

    private:
        friend class FileIndex;
        explicit Writer(FileIndex& ix) : writer_(ix.writerMutex_), lock_(ix.lock_), ix_(ix) {}
        std::unique_lock<std::mutex> writer_;
        std::unique_lock<std::shared_mutex> lock_;
        FileIndex& ix_;
        bool changed_ = false;
        std::vector<EntryRef> doomed_;
    };
    Writer write() { return Writer(*this); }

    // Recomputes name ranks when enough entries are unranked. Searches keep running meanwhile.
    void refreshRanks(ParallelRunner& runner, bool force = false);
    bool ranksStale() const;
    // Drops tombstones and puts names back in entry order once either affects more than `ratio` of the index.
    // Returns true when entries were renumbered.
    bool compact(double ratio = 0.25);
    void forgetOldNumbers();  // frees what renumbered() needs, once everyone has had time to search again

private:
    friend class IndexStore;
    static constexpr std::uint8_t kVolumeMask = 0x1F, kDead = 0x20, kPlaceholder = 0x40, kFolded = 0x80;
    static constexpr std::uint32_t kBigSize = 0xFFFFFFFFu;

    std::uint32_t storeName(std::string_view name, bool& folded);
    std::uint16_t internExtension(std::string_view name, bool directory);
    EntryRef append(std::uint8_t v, std::uint64_t id);
    void setSize(EntryRef e, std::uint64_t size);
    void setName(EntryRef e, std::string_view name, bool fresh = false);
    void hashInsert(EntryRef e);
    void hashErase(EntryRef e);
    void rehash(std::size_t minCapacity);
    static std::uint64_t hashKey(std::uint8_t v, std::uint64_t id);
    template <class F> void forEachId(std::uint8_t v, std::uint64_t id, F&& f) const;
    void kill(EntryRef e);
    void rebuildDerived();

    mutable std::shared_mutex lock_;
    mutable std::mutex writerMutex_;
    std::atomic<std::uint64_t> version_{1}, epoch_{1};

    std::vector<char> names_;
    std::vector<std::uint32_t> nameOff_, parent_, size_, mtime_, ctime_, atime_, rank_;
    std::vector<std::uint16_t> ext_, attr_;
    std::vector<std::uint8_t> vf_;
    std::vector<std::uint64_t> ids_;
    std::unordered_map<EntryRef, std::uint64_t> bigSizes_;
    std::vector<bool> chunkDirty_;
    std::vector<EntryRef> moved_;  // old number -> new number of the latest compaction
    std::vector<EntryRef> dirs_;

    std::vector<std::uint32_t> hash_;  // open addressing, kEmpty / kGone markers
    std::size_t hashUsed_ = 0;

    std::vector<std::string> extNames_;
    std::unordered_map<std::string, std::uint16_t> extIds_;
    std::vector<VolumeInfo> volumes_;
    std::array<std::size_t, kMaxVolumes> volumeLive_{};
    std::size_t live_ = 0, dead_ = 0, unranked_ = 0;
    std::uint32_t rankLimit_ = 0;
};

}  // namespace a2
