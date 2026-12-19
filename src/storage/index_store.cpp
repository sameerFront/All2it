#include "storage/index_store.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <vector>

#include "common/crc32.h"
#include "common/log.h"
#include "platform/windows/win_util.h"

namespace a2 {
namespace {
constexpr char kMagic[8] = {'A', '2', 'I', 'N', 'D', 'E', 'X', '\n'};
constexpr std::uint32_t kSections = 15;
constexpr std::uint64_t kEndMark = 0x444E45'32414C4CULL;

struct Header { char magic[8]; std::uint32_t schema; std::uint32_t sections; std::uint64_t entries; };
struct SectionHeader { std::uint32_t tag; std::uint32_t crc; std::uint64_t bytes; };

class FileWriter {
public:
    explicit FileWriter(const std::filesystem::path& p) : h_(CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_SEQUENTIAL_SCAN, nullptr)) {}
    bool ok() const { return h_ && !failed_; }
    void write(const void* d, std::size_t n) {
        const auto* p = static_cast<const char*>(d);
        while (n && ok()) {
            const auto part = static_cast<DWORD>(std::min<std::size_t>(n, 16u << 20));
            DWORD w = 0;
            if (!WriteFile(h_.get(), p, part, &w, nullptr) || w != part) { fail(); return; }
            p += part;
            n -= part;
        }
    }
    template <class T> void section(std::uint32_t tag, const std::vector<T>& v) {
        const SectionHeader h{tag, crc32c(v.data(), v.size() * sizeof(T)), v.size() * sizeof(T)};
        write(&h, sizeof h);
        write(v.data(), v.size() * sizeof(T));
    }
    bool finish() {
        if (ok() && !FlushFileBuffers(h_.get())) fail();
        const bool r = ok();
        h_.reset();
        return r;
    }
    DWORD error() const { return error_; }

private:
    void fail() { if (!failed_) error_ = GetLastError(); failed_ = true; }
    win::UniqueHandle h_;
    bool failed_ = false;
    DWORD error_ = h_ ? 0 : GetLastError();
};

class FileReader {
public:
    explicit FileReader(const std::filesystem::path& p) : h_(CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr)) {
        LARGE_INTEGER s{};
        if (h_ && GetFileSizeEx(h_.get(), &s)) left_ = static_cast<std::uint64_t>(s.QuadPart);
    }
    bool opened() const { return static_cast<bool>(h_); }
    bool read(void* d, std::size_t n) {
        if (n > left_) return false;
        auto* p = static_cast<char*>(d);
        left_ -= n;
        while (n) {
            const auto part = static_cast<DWORD>(std::min<std::size_t>(n, 16u << 20));
            DWORD r = 0;
            if (!ReadFile(h_.get(), p, part, &r, nullptr) || r != part) return false;
            p += part;
            n -= part;
        }
        return true;
    }
    template <class T> bool section(std::uint32_t tag, std::vector<T>& v) {
        SectionHeader h{};
        if (!read(&h, sizeof h) || h.tag != tag || h.bytes % sizeof(T) || h.bytes > left_) return false;
        v.reserve(static_cast<std::size_t>(h.bytes / sizeof(T)) + 4096 / sizeof(T));
        v.resize(static_cast<std::size_t>(h.bytes / sizeof(T)));
        return read(v.data(), static_cast<std::size_t>(h.bytes)) && crc32c(v.data(), static_cast<std::size_t>(h.bytes)) == h.crc;
    }

private:
    win::UniqueHandle h_;
    std::uint64_t left_ = 0;
};

// Length-prefixed fields for the small, irregular parts (volumes, extensions, big sizes).
class Blob {
public:
    std::vector<char> data;
    template <class T> void put(T v) { const auto n = data.size(); data.resize(n + sizeof v); std::memcpy(data.data() + n, &v, sizeof v); }
    void put(const std::string& s) { put(static_cast<std::uint32_t>(s.size())); data.insert(data.end(), s.begin(), s.end()); }
    template <class T> bool get(T& v) { if (at_ + sizeof v > data.size()) return false; std::memcpy(&v, data.data() + at_, sizeof v); at_ += sizeof v; return true; }
    bool get(std::string& s) {
        std::uint32_t n = 0;
        if (!get(n) || n > data.size() - at_) return false;
        s.assign(data.data() + at_, n);
        at_ += n;
        return true;
    }

private:
    std::size_t at_ = 0;
};
}  // namespace

std::uintmax_t IndexStore::fileSize() const {
    std::error_code ec;
    const auto n = std::filesystem::file_size(file_, ec);
    return ec ? 0 : n;
}

bool IndexStore::save(const FileIndex& ix, std::string* error) {
    std::error_code ec;
    std::filesystem::create_directories(file_.parent_path(), ec);
    auto tmp = file_;
    tmp += ".tmp";
    bool ok;
    DWORD code = 0;
    {
        // The writer mutex keeps updates out; searches go on because only the shared lock is held.
        const std::lock_guard writer(ix.writerMutex_);
        const auto lock = ix.read();
        Blob volumes, exts, big;
        volumes.put(static_cast<std::uint32_t>(ix.volumes_.size()));
        for (const auto& v : ix.volumes_) {
            volumes.put(v.key); volumes.put(v.root); volumes.put(v.label); volumes.put(v.fileSystem);
            volumes.put(static_cast<std::uint8_t>(v.provider));
            volumes.put(static_cast<std::uint8_t>(v.removable));
            volumes.put(static_cast<std::uint8_t>(v.scanComplete));
            volumes.put(v.journalId); volumes.put(v.nextUsn); volumes.put(v.rootId); volumes.put(v.lastFullScan);
        }
        exts.put(static_cast<std::uint32_t>(ix.extNames_.size()));
        for (const auto& e : ix.extNames_) exts.put(e);
        big.put(static_cast<std::uint32_t>(ix.bigSizes_.size()));
        for (const auto& [e, s] : ix.bigSizes_) { big.put(e); big.put(s); }

        FileWriter f(tmp);
        Header h{};
        std::memcpy(h.magic, kMagic, sizeof kMagic);
        h.schema = kSchemaVersion;
        h.sections = kSections;
        h.entries = ix.slots();
        f.write(&h, sizeof h);
        f.section(1, volumes.data); f.section(2, exts.data); f.section(3, big.data);
        f.section(4, ix.names_); f.section(5, ix.nameOff_); f.section(6, ix.parent_); f.section(7, ix.size_);
        f.section(8, ix.mtime_); f.section(9, ix.ctime_); f.section(10, ix.atime_); f.section(11, ix.rank_);
        f.section(12, ix.ext_); f.section(13, ix.attr_); f.section(14, ix.vf_); f.section(15, ix.ids_);
        f.write(&kEndMark, sizeof kEndMark);
        ok = f.finish();
        code = f.error();
    }
    if (ok && !MoveFileExW(tmp.c_str(), file_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { ok = false; code = GetLastError(); }
    if (!ok) {
        std::filesystem::remove(tmp, ec);  // the previous snapshot is untouched
        log::error("index.save_failed", {{"code", static_cast<unsigned>(code)}});
        if (error) *error = win::errorText(code);
    }
    return ok;
}

IndexStore::LoadResult IndexStore::load(FileIndex& ix) {
    const std::lock_guard writer(ix.writerMutex_);
    const std::unique_lock lock(ix.lock_);
    const auto clear = [&] {
        ix.names_ = {}; ix.nameOff_ = {}; ix.parent_ = {}; ix.size_ = {}; ix.mtime_ = {}; ix.ctime_ = {}; ix.atime_ = {}; ix.rank_ = {};
        ix.ext_ = {}; ix.attr_ = {}; ix.vf_ = {}; ix.ids_ = {}; ix.bigSizes_.clear(); ix.volumes_.clear();
        ix.extNames_.assign(1, std::string());
        ix.extIds_.clear();
        ix.extIds_.emplace(std::string(), std::uint16_t{0});
        ix.rebuildDerived();
        ix.epoch_.fetch_add(1);
        ix.version_.fetch_add(1);
    };
    clear();
    FileReader f(file_);
    if (!f.opened()) return LoadResult::Missing;

    Header h{};
    if (!f.read(&h, sizeof h) || std::memcmp(h.magic, kMagic, sizeof kMagic) != 0) return LoadResult::Corrupt;
    if (h.schema != kSchemaVersion) return LoadResult::OtherVersion;  // rebuilt from disk; names and sizes are never the only copy

    Blob volumes, exts, big;
    const bool read = h.sections == kSections && f.section(1, volumes.data) && f.section(2, exts.data) && f.section(3, big.data) && f.section(4, ix.names_) &&
                      f.section(5, ix.nameOff_) && f.section(6, ix.parent_) && f.section(7, ix.size_) && f.section(8, ix.mtime_) && f.section(9, ix.ctime_) &&
                      f.section(10, ix.atime_) && f.section(11, ix.rank_) && f.section(12, ix.ext_) && f.section(13, ix.attr_) && f.section(14, ix.vf_) && f.section(15, ix.ids_);
    int rejectedBy = 0;  // which check failed, for the log
    const auto reject = [&](int check) { rejectedBy = check; return false; };
    const auto valid = [&] {
        std::uint64_t end = 0;
        if (!read || !f.read(&end, sizeof end) || end != kEndMark) return reject(1);
        const std::size_t n = ix.nameOff_.size();
        if (n != h.entries) return reject(2);
        for (std::size_t s : {ix.parent_.size(), ix.size_.size(), ix.mtime_.size(), ix.ctime_.size(), ix.atime_.size(), ix.rank_.size(), ix.ext_.size(), ix.attr_.size(), ix.vf_.size(), ix.ids_.size()})
            if (s != n) return reject(3);
        if (n && (ix.names_.empty() || ix.names_.back() != '\0')) return reject(4);

        std::uint32_t count = 0;
        if (!volumes.get(count) || count > FileIndex::kMaxVolumes) return reject(5);
        for (std::uint32_t i = 0; i < count; ++i) {
            VolumeInfo v;
            std::uint8_t provider = 0, removable = 0, complete = 0;
            if (!volumes.get(v.key) || !volumes.get(v.root) || !volumes.get(v.label) || !volumes.get(v.fileSystem) || !volumes.get(provider) || !volumes.get(removable) ||
                !volumes.get(complete) || !volumes.get(v.journalId) || !volumes.get(v.nextUsn) || !volumes.get(v.rootId) || !volumes.get(v.lastFullScan))
                return reject(6);
            v.provider = static_cast<ProviderKind>(std::min<std::uint8_t>(provider, 3));
            v.removable = removable != 0;
            v.scanComplete = complete != 0;
            v.state = VolumeState::Offline;  // until the coordinator has seen the drive
            ix.volumes_.push_back(std::move(v));
        }
        if (!exts.get(count) || count == 0 || count > 0xFFFF) return reject(7);
        ix.extNames_.clear();
        ix.extIds_.clear();
        for (std::uint32_t i = 0; i < count; ++i) {
            std::string e;
            if (!exts.get(e)) return reject(8);
            ix.extIds_.emplace(e, static_cast<std::uint16_t>(i));
            ix.extNames_.push_back(std::move(e));
        }
        if (!big.get(count)) return reject(9);
        for (std::uint32_t i = 0; i < count; ++i) {
            EntryRef e = 0;
            std::uint64_t s = 0;
            if (!big.get(e) || !big.get(s) || e >= n) return reject(10);
            ix.bigSizes_[e] = s;
        }
        // Checksums catch damage; these checks make sure no stored value can index out of bounds or loop.
        for (std::size_t e = 0; e < n; ++e) {
            const EntryRef p = ix.parent_[e];
            if (ix.nameOff_[e] >= ix.names_.size() || ix.ext_[e] >= ix.extNames_.size() || (ix.vf_[e] & FileIndex::kVolumeMask) >= ix.volumes_.size()) return reject(11);
            if (p != kNoEntry && (p >= n || !(ix.attr_[p] & attr::Directory))) return reject(12);
            if (ix.rank_[e] != FileIndex::kNoRank && ix.rank_[e] >= 0xFFFFFFF0u) return reject(13);
            if ((ix.vf_[e] & FileIndex::kFolded) && ix.nameOff_[e] + std::strlen(ix.names_.data() + ix.nameOff_[e]) + 1 >= ix.names_.size()) return reject(14);
        }
        std::vector<std::uint8_t> state(n, 0);
        std::vector<EntryRef> chain;
        for (EntryRef e = 0; e < n; ++e) {
            if (!(ix.attr_[e] & attr::Directory)) continue;
            EntryRef c = e;
            while (c != kNoEntry && state[c] == 0) { state[c] = 1; chain.push_back(c); c = ix.parent_[c]; }
            if (c != kNoEntry && state[c] == 1) return reject(15);  // a directory inside itself
            for (EntryRef x : chain) state[x] = 2;
            chain.clear();
        }
        return true;
    };
    bool ok = false;
    try {
        ok = valid();
    } catch (const std::bad_alloc&) {
        ok = false;
    }
    if (!ok) {
        clear();
        log::warn("index.corrupt", {{"check", rejectedBy}});
        return LoadResult::Corrupt;
    }
    ix.rebuildDerived();
    return LoadResult::Loaded;
}

}  // namespace a2
