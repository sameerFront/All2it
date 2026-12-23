#include "core/file_index.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

#include "common/parallel_sort.h"
#include "common/path.h"
#include "common/unicode.h"

namespace a2 {
namespace {
constexpr std::uint32_t kEmpty = 0xFFFFFFFFu, kGone = 0xFFFFFFFEu;
constexpr std::size_t kMaxExtension = 16;

// Grow by a quarter instead of doubling: at ten million entries the difference is hundreds of megabytes.
template <class T> void ensureRoom(std::vector<T>& v, std::size_t extra) {
    if (v.size() + extra > v.capacity()) v.reserve(std::max(v.size() + extra, v.capacity() + v.capacity() / 4 + 1024));
}
template <class T> void push(std::vector<T>& v, T x) { ensureRoom(v, 1); v.push_back(x); }

int compareNatural(std::string_view a, std::string_view b) {
    std::size_t i = 0, j = 0;
    auto digit = [](char c) { return c >= '0' && c <= '9'; };
    while (i < a.size() && j < b.size()) {
        if (digit(a[i]) && digit(b[j])) {
            while (i < a.size() && a[i] == '0') ++i;
            while (j < b.size() && b[j] == '0') ++j;
            const std::size_t i0 = i, j0 = j;
            while (i < a.size() && digit(a[i])) ++i;
            while (j < b.size() && digit(b[j])) ++j;
            if (i - i0 != j - j0) return i - i0 < j - j0 ? -1 : 1;
            if (const int c = std::memcmp(a.data() + i0, b.data() + j0, i - i0)) return c;
        } else {
            const auto x = static_cast<unsigned char>(asciiLower(a[i])), y = static_cast<unsigned char>(asciiLower(b[j]));
            if (x != y) return x < y ? -1 : 1;
            ++i; ++j;
        }
    }
    if (i < a.size()) return 1;
    if (j < b.size()) return -1;
    return 0;
}

}  // namespace

std::uint64_t sortPrefix(std::string_view s) {
    std::uint64_t k = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        unsigned char c = 0;
        if (i < s.size()) c = static_cast<unsigned char>(asciiLower(s[i]));
        if (c >= '0' && c <= '9') return (k << 8 | '0') << (8 * (7 - i));
        k = k << 8 | c;
    }
    return k;
}

FileIndex::FileIndex() {
    hash_.assign(1024, kEmpty);
    extNames_.emplace_back();  // id 0: no extension
    extIds_.emplace(std::string(), std::uint16_t{0});
}

std::uint64_t FileIndex::hashKey(std::uint8_t v, std::uint64_t id) {
    std::uint64_t x = id ^ (std::uint64_t{v} + 1) * 0x9E3779B97F4A7C15ULL;
    x ^= x >> 32;
    x *= 0xD6E8FEB86659FD93ULL;
    x ^= x >> 32;
    return x;
}

template <class F> void FileIndex::forEachId(std::uint8_t v, std::uint64_t id, F&& f) const {
    const std::size_t mask = hash_.size() - 1;
    for (std::size_t i = hashKey(v, id) & mask;; i = (i + 1) & mask) {
        const std::uint32_t e = hash_[i];
        if (e == kEmpty) return;
        if (e != kGone && ids_[e] == id && volume(e) == v && !(vf_[e] & kDead))
            if (f(e)) return;
    }
}

void FileIndex::rehash(std::size_t minCapacity) {
    std::size_t cap = 1024;
    while (cap * 7 / 10 < minCapacity) cap *= 2;
    hash_.assign(cap, kEmpty);
    hashUsed_ = 0;
    for (EntryRef e = 0; e < slots(); ++e)
        if (!(vf_[e] & kDead)) hashInsert(e);
}

void FileIndex::hashInsert(EntryRef e) {
    const std::size_t mask = hash_.size() - 1;
    std::size_t i = hashKey(volume(e), ids_[e]) & mask;
    while (hash_[i] != kEmpty) i = (i + 1) & mask;
    hash_[i] = e;
    ++hashUsed_;
}

void FileIndex::hashErase(EntryRef e) {
    const std::size_t mask = hash_.size() - 1;
    for (std::size_t i = hashKey(volume(e), ids_[e]) & mask; hash_[i] != kEmpty; i = (i + 1) & mask)
        if (hash_[i] == e) { hash_[i] = kGone; return; }
}

EntryRef FileIndex::findDirectory(std::uint8_t v, std::uint64_t id) const {
    EntryRef r = kNoEntry;
    forEachId(v, id, [&](EntryRef e) { if (!isDirectory(e)) return false; r = e; return true; });
    return r;
}

std::vector<EntryRef> FileIndex::findAll(std::uint8_t v, std::uint64_t id) const {
    std::vector<EntryRef> r;
    forEachId(v, id, [&](EntryRef e) { if (alive(e)) r.push_back(e); return false; });
    return r;
}

std::size_t FileIndex::nameEnd(EntryRef e) const {
    const char* p = names_.data() + nameOff_[e];
    std::size_t n = std::strlen(p);
    if (vf_[e] & kFolded) n += 1 + std::strlen(p + n + 1);
    return nameOff_[e] + n;
}

std::uint64_t FileIndex::size(EntryRef e) const {
    if (size_[e] != kBigSize) return size_[e];
    const auto it = bigSizes_.find(e);
    return it == bigSizes_.end() ? 0 : it->second;
}

void FileIndex::setSize(EntryRef e, std::uint64_t s) {
    if (s < kBigSize) {
        if (size_[e] == kBigSize) bigSizes_.erase(e);
        size_[e] = static_cast<std::uint32_t>(s);
    } else {
        size_[e] = kBigSize;
        bigSizes_[e] = s;
    }
}

std::string FileIndex::path(EntryRef e) const {
    std::array<EntryRef, 512> chain;
    std::size_t n = 0, len = 0;
    for (EntryRef c = e; c != kNoEntry && n < chain.size(); c = parent_[c]) { chain[n++] = c; len += name(c).size() + 1; }
    std::string out;
    out.reserve(len);
    while (n--) {
        out += name(chain[n]);
        if (n) out += kSep;
    }
    if (parent_[e] == kNoEntry && (out.empty() || out.back() == ':')) out += kSep;  // "C:\" and "/"; the latter is stored as an empty name
    return out;
}

std::string FileIndex::parentPath(EntryRef e) const { return parent_[e] == kNoEntry ? std::string() : path(parent_[e]); }

std::optional<std::uint16_t> FileIndex::findExtension(std::string_view lower) const {
    const auto it = extIds_.find(std::string(lower));
    if (it == extIds_.end()) return std::nullopt;
    return it->second;
}

EntryRef FileIndex::findPath(std::string_view p) const {
    while (!p.empty() && isSeparator(p.back())) p.remove_suffix(1);
    const std::string want = foldText(p);
    EntryRef at = kNoEntry;
    std::size_t pos = 0;
    for (EntryRef d : dirs_) {  // longest matching root wins
        if (parent_[d] != kNoEntry || !alive(d)) continue;
        const std::string root = foldText(name(d));
        if (want.size() >= root.size() && want.compare(0, root.size(), root) == 0 && (want.size() == root.size() || want[root.size()] == kSep) && (at == kNoEntry || root.size() > pos)) {
            at = d;
            pos = root.size();
        }
    }
    if (at == kNoEntry) return kNoEntry;
    while (pos < want.size()) {
        const std::size_t s = pos + 1, e = std::min(want.find(kSep, s), want.size());
        const std::string part = want.substr(s, e - s);
        EntryRef next = kNoEntry;
        auto same = [&](EntryRef c) {
            if (parent_[c] != at || !alive(c)) return false;
            const auto n = searchName(c);
            return n.size() == part.size() && asciiLowered(n) == part;
        };
        for (EntryRef c : dirs_) if (same(c)) { next = c; break; }
        if (next == kNoEntry && e == want.size())
            for (EntryRef c = 0; c < slots(); ++c) if (same(c)) { next = c; break; }
        if (next == kNoEntry) return kNoEntry;
        at = next;
        pos = e;
    }
    return at;
}

int FileIndex::compareNames(EntryRef a, EntryRef b) const {
    if (const int c = compareNatural(searchName(a), searchName(b))) return c;
    if (const int c = name(a).compare(name(b))) return c;
    return a < b ? -1 : a > b ? 1 : 0;
}

std::size_t FileIndex::memoryBytes() const {
    auto b = [](const auto& v) { return v.capacity() * sizeof(v[0]); };
    return b(names_) + b(nameOff_) + b(parent_) + b(size_) + b(mtime_) + b(ctime_) + b(atime_) + b(rank_) + b(ext_) + b(attr_) + b(vf_) +
           b(ids_) + b(dirs_) + b(hash_) + chunkDirty_.capacity() / 8 + bigSizes_.size() * 48;
}

std::uint32_t FileIndex::storeName(std::string_view n, bool& folded) {
    n = n.substr(0, n.find('\0'));
    folded = false;
    std::string f;
    if (!isAscii(n)) {
        f = foldText(n);
        folded = f != asciiLowered(n);
    }
    if (names_.size() + n.size() + f.size() + 2 > 0xFFFFFFF0u) throw std::length_error("name storage is limited to 4 GB");
    const auto off = static_cast<std::uint32_t>(names_.size());
    ensureRoom(names_, n.size() + 2 + (folded ? f.size() : 0));
    names_.insert(names_.end(), n.begin(), n.end());
    names_.push_back('\0');
    if (folded) {
        names_.insert(names_.end(), f.begin(), f.end());
        names_.push_back('\0');
    }
    return off;
}

std::uint16_t FileIndex::internExtension(std::string_view n, bool directory) {
    if (directory) return 0;
    const std::size_t dot = n.rfind('.');
    if (dot == std::string_view::npos || dot + 1 == n.size() || n.size() - dot - 1 > kMaxExtension) return 0;
    const std::string_view raw = n.substr(dot + 1);
    if (raw.find(' ') != std::string_view::npos) return 0;
    std::string e = foldText(raw);
    const auto it = extIds_.find(e);
    if (it != extIds_.end()) return it->second;
    if (extNames_.size() >= 0xFFFF) return 0;  // table full: the file is still found by name
    const auto id = static_cast<std::uint16_t>(extNames_.size());
    extNames_.push_back(e);
    extIds_.emplace(std::move(e), id);
    return id;
}

EntryRef FileIndex::append(std::uint8_t v, std::uint64_t id) {
    if (slots() >= 0xFFFFFFF0u) throw std::length_error("too many entries");
    const auto e = static_cast<EntryRef>(slots());
    push(nameOff_, 0u); push(parent_, kNoEntry); push(size_, 0u); push(mtime_, 0u); push(ctime_, 0u); push(atime_, 0u);
    push(rank_, kNoRank); push(ext_, std::uint16_t{0}); push(attr_, std::uint16_t{0}); push(vf_, v); push(ids_, id);
    if (e / kChunk >= chunkDirty_.size()) chunkDirty_.push_back(false);
    ++unranked_;
    if ((hashUsed_ + 1) * 10 > hash_.size() * 7) rehash(live_ + live_ / 4 + 1024);  // includes e
    else hashInsert(e);
    return e;
}

void FileIndex::setName(EntryRef e, std::string_view n, bool fresh) {
    bool folded = false;
    const bool named = !fresh && !name(e).empty();
    nameOff_[e] = storeName(n, folded);
    vf_[e] = static_cast<std::uint8_t>((vf_[e] & ~kFolded) | (folded ? kFolded : 0));
    // Text out of entry order, or an abandoned older name in between, rules out scanning the chunk as one block.
    if (e + 1 != slots() || named) chunkDirty_[e / kChunk] = true;
    if (rank_[e] != kNoRank) { rank_[e] = kNoRank; ++unranked_; }
}

void FileIndex::kill(EntryRef e) {
    if (vf_[e] & kDead) return;
    hashErase(e);
    if (!(vf_[e] & kPlaceholder)) { --live_; --volumeLive_[volume(e)]; }
    if (rank_[e] == kNoRank) --unranked_;
    if (size_[e] == kBigSize) bigSizes_.erase(e);
    size_[e] = 0;
    vf_[e] |= kDead;
    ++dead_;
}

// ---------------------------------------------------------------- Writer

FileIndex::Writer::~Writer() {
    if (writer_.owns_lock()) flushRemovals();
    if (writer_.owns_lock() && changed_) ix_.version_.fetch_add(1, std::memory_order_acq_rel);
}

std::uint8_t FileIndex::Writer::addVolume(VolumeInfo info) {
    for (std::size_t i = 0; i < ix_.volumes_.size(); ++i)
        if (ix_.volumes_[i].key == info.key) return static_cast<std::uint8_t>(i);
    if (ix_.volumes_.size() >= kMaxVolumes) throw std::length_error("too many volumes");
    ix_.volumes_.push_back(std::move(info));
    changed_ = true;
    return static_cast<std::uint8_t>(ix_.volumes_.size() - 1);
}

EntryRef FileIndex::Writer::upsert(std::uint8_t v, const FileRecord& r, Links links) {
    changed_ = true;
    const bool isRoot = r.id == ix_.volumes_[v].rootId;
    EntryRef parent = kNoEntry;
    if (!isRoot) {
        parent = ix_.findDirectory(v, r.parentId);
        if (parent == kNoEntry) {
            // Children can be reported before their directory when scanning in parallel; hold the place.
            parent = ix_.append(v, r.parentId);
            ix_.vf_[parent] |= kPlaceholder;
            ix_.attr_[parent] = attr::Directory;
            bool f;
            ix_.nameOff_[parent] = ix_.storeName("", f);
            push(ix_.dirs_, parent);
        }
    }

    EntryRef e = kNoEntry, other = kNoEntry;
    if (r.isDirectory()) {
        e = ix_.findDirectory(v, r.id);
    } else {
        ix_.forEachId(v, r.id, [&](EntryRef c) {
            if (ix_.isDirectory(c)) return false;
            if (ix_.parent_[c] == parent && ix_.name(c) == r.name) { e = c; return true; }
            other = c;
            return false;
        });
        if (links == Links::Sole) {
            // A renamed file moves to a new slot so the name text stays in entry order, which the block scan relies on.
            // Directories keep their slot because children refer to it.
            if (e == kNoEntry && other != kNoEntry && ix_.name(other) == r.name) e = other;
            for (EntryRef c : ix_.findAll(v, r.id)) if (c != e) ix_.kill(c);
        }
    }

    if (e == kNoEntry) {
        e = ix_.append(v, r.id);
        ix_.setName(e, r.name, true);
        if (r.isDirectory()) push(ix_.dirs_, e);
        ++ix_.live_;
        ++ix_.volumeLive_[v];
    } else {
        if (ix_.vf_[e] & kPlaceholder) {
            ix_.vf_[e] &= static_cast<std::uint8_t>(~kPlaceholder);
            ++ix_.live_;
            ++ix_.volumeLive_[v];
            ix_.setName(e, r.name);
        } else if (ix_.name(e) != r.name) {
            ix_.setName(e, r.name);
        }
    }
    // Filter drivers can show one folder in two places. Never let that, or a damaged volume, put a folder inside itself.
    bool cycle = false;
    if (r.isDirectory() && ix_.parent_[e] != parent)
        for (EntryRef p = parent; p != kNoEntry && !cycle; p = ix_.parent_[p]) cycle = p == e;
    if (!cycle) ix_.parent_[e] = parent;
    ix_.attr_[e] = r.attributes;
    ix_.ext_[e] = ix_.internExtension(r.name, r.isDirectory());
    ix_.setSize(e, r.isDirectory() ? 0 : r.size);
    ix_.mtime_[e] = r.modified;
    ix_.ctime_[e] = r.created;
    ix_.atime_[e] = r.accessed;
    return e;
}

void FileIndex::Writer::removeEntry(EntryRef e) {
    if (ix_.vf_[e] & kDead) return;
    changed_ = true;
    if (ix_.isDirectory(e)) doomed_.push_back(e);
    ix_.kill(e);
}

// Kills everything still below directories removed by this writer. Batched, because deleting a big tree reports
// thousands of directories and one sweep costs a pass over the whole index.
void FileIndex::Writer::flushRemovals() {
    if (doomed_.empty()) return;
    std::vector<bool> doomed(ix_.slots(), false);
    for (EntryRef e : doomed_) doomed[e] = true;
    doomed_.clear();
    for (bool grew = true; grew;) {  // a parent may be stored after its children, so repeat until stable
        grew = false;
        for (EntryRef d : ix_.dirs_) {
            if (doomed[d] || (ix_.vf_[d] & kDead)) continue;
            const EntryRef p = ix_.parent_[d];
            if (p != kNoEntry && doomed[p]) { doomed[d] = true; grew = true; }
        }
    }
    for (EntryRef c = 0; c < ix_.slots(); ++c) {
        const EntryRef p = ix_.parent_[c];
        if (p != kNoEntry && doomed[p] && !(ix_.vf_[c] & kDead)) ix_.kill(c);
    }
}

bool FileIndex::Writer::removeId(std::uint8_t v, std::uint64_t id) {
    bool any = false;
    std::vector<EntryRef> hits;
    ix_.forEachId(v, id, [&](EntryRef e) { hits.push_back(e); return false; });
    for (EntryRef e : hits) { removeEntry(e); any = true; }
    return any;
}

bool FileIndex::Writer::removeLink(std::uint8_t v, std::uint64_t id, std::uint64_t parentId, std::string_view name) {
    const EntryRef parent = ix_.findDirectory(v, parentId);
    for (EntryRef e : ix_.findAll(v, id))
        if (ix_.parent_[e] == parent && ix_.name(e) == name) { removeEntry(e); return true; }
    return false;
}

void FileIndex::Writer::removeVolumeEntries(std::uint8_t v) {
    changed_ = true;
    for (EntryRef e = 0; e < ix_.slots(); ++e)
        if (ix_.volume(e) == v) ix_.kill(e);
}

std::size_t FileIndex::Writer::removeUnseen(std::uint8_t v, const std::vector<bool>& seen) {
    changed_ = true;
    std::size_t n = 0;
    for (EntryRef e = 0; e < ix_.slots(); ++e) {
        if (ix_.volume(e) != v || (ix_.vf_[e] & kDead) || (e < seen.size() && seen[e])) continue;
        ix_.kill(e);
        ++n;
    }
    return n;
}

// ---------------------------------------------------------------- maintenance

bool FileIndex::ranksStale() const {
    const auto l = read();
    return unranked_ > std::max<std::size_t>(5000, live_ / 100);
}

void FileIndex::refreshRanks(ParallelRunner& runner, bool force) {
    std::unique_lock writer(writerMutex_);  // no writer can interleave, readers are unaffected
    std::vector<std::uint32_t> ranks;
    {
        const auto l = read();
        if (!force && unranked_ <= std::max<std::size_t>(5000, live_ / 100)) return;
        struct Key { std::uint64_t prefix; EntryRef e; };
        std::vector<Key> keys;
        keys.reserve(live_);
        for (EntryRef e = 0; e < slots(); ++e)
            if (!(vf_[e] & kDead)) keys.push_back({sortPrefix(searchName(e)), e});
        const auto less = [this](const Key& a, const Key& b) { return a.prefix != b.prefix ? a.prefix < b.prefix : compareNames(a.e, b.e) < 0; };
        parallelSort(runner, keys, less);
        ranks.assign(slots(), kNoRank);
        for (std::size_t i = 0; i < keys.size(); ++i) ranks[keys[i].e] = static_cast<std::uint32_t>(i);
    }
    std::unique_lock l(lock_);
    rank_ = std::move(ranks);
    unranked_ = 0;
    rankLimit_ = static_cast<std::uint32_t>(slots() - dead_);
}

bool FileIndex::compact(double ratio) {
    std::unique_lock writer(writerMutex_);
    std::unique_lock l(lock_);
    const auto scattered = static_cast<double>(std::count(chunkDirty_.begin(), chunkDirty_.end(), true));
    if (static_cast<double>(dead_) <= ratio * static_cast<double>(slots()) && scattered <= ratio * static_cast<double>(chunkDirty_.size())) return false;
    std::vector<EntryRef> map(slots(), kNoEntry);
    EntryRef n = 0;
    for (EntryRef e = 0; e < slots(); ++e)
        if (!(vf_[e] & kDead)) map[e] = n++;
    std::vector<char> names;
    names.reserve(names_.size());
    std::unordered_map<EntryRef, std::uint64_t> big;
    for (EntryRef e = 0; e < map.size(); ++e) {
        const EntryRef t = map[e];
        if (t == kNoEntry) continue;
        const std::size_t from = nameOff_[e], to = nameEnd(e) + 1;
        const auto off = static_cast<std::uint32_t>(names.size());
        names.insert(names.end(), names_.begin() + static_cast<std::ptrdiff_t>(from), names_.begin() + static_cast<std::ptrdiff_t>(to));
        if (size_[e] == kBigSize) big[t] = size(e);
        nameOff_[t] = off;
        parent_[t] = parent_[e] == kNoEntry ? kNoEntry : map[parent_[e]];
        size_[t] = size_[e]; mtime_[t] = mtime_[e]; ctime_[t] = ctime_[e]; atime_[t] = atime_[e];
        rank_[t] = rank_[e];  // ranks keep their relative order; gaps are harmless
        ext_[t] = ext_[e]; attr_[t] = attr_[e]; vf_[t] = vf_[e]; ids_[t] = ids_[e];
    }
    names_ = std::move(names);
    bigSizes_ = std::move(big);
    const auto shrink = [n](auto& v) { v.resize(n); v.shrink_to_fit(); };
    shrink(nameOff_); shrink(parent_); shrink(size_); shrink(mtime_); shrink(ctime_); shrink(atime_); shrink(rank_);
    shrink(ext_); shrink(attr_); shrink(vf_); shrink(ids_);
    rebuildDerived();
    moved_ = std::move(map);
    epoch_.fetch_add(1, std::memory_order_acq_rel);
    version_.fetch_add(1, std::memory_order_acq_rel);
    return true;
}

void FileIndex::forgetOldNumbers() {
    std::unique_lock writer(writerMutex_);
    std::unique_lock l(lock_);
    moved_ = {};
}

// Recomputes everything that is not stored: hash table, directory list, counters and chunk flags.
void FileIndex::rebuildDerived() {
    live_ = dead_ = unranked_ = 0;
    rankLimit_ = 0;
    volumeLive_.fill(0);
    dirs_.clear();
    chunkDirty_.assign((slots() + kChunk - 1) / kChunk, false);
    for (EntryRef e = 0; e < slots(); ++e) {
        if (vf_[e] & kDead) { ++dead_; continue; }
        if (!(vf_[e] & kPlaceholder)) { ++live_; ++volumeLive_[volume(e)]; }
        if (rank_[e] == kNoRank) ++unranked_;
        else rankLimit_ = std::max(rankLimit_, rank_[e] + 1);
        if (isDirectory(e)) dirs_.push_back(e);
        if (e % kChunk != 0 && nameOff_[e] <= nameOff_[e - 1]) chunkDirty_[e / kChunk] = true;
    }
    rehash(live_ + live_ / 8);
}

}  // namespace a2
