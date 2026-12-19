#include "application/analysis.h"

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <QCryptographicHash>
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <filesystem>
#include <map>
#include <unordered_map>
#include <unordered_set>

#include "common/path.h"
#include "common/unicode.h"
#include "core/kinds.h"
#include "platform/system.h"

namespace a2::analysis {
namespace {
std::string scoped(const std::string& scope) {
    std::string s = scope;
    std::erase(s, '"');
    return s.empty() ? std::string() : " in:\"" + s + '"';
}
Item itemFor(const FileIndex& ix, EntryRef e) { return {ix.path(e), ix.size(e), ix.modified(e), 0, ix.isDirectory(e)}; }

std::vector<Item> sorted(const FileIndex& ix, const std::string& query, SortKey key, bool descending, std::size_t max, ParallelRunner& run) {
    SearchOptions o;
    o.sort = key;
    o.descending = descending;
    const auto r = executeSearch(ix, *parseQuery(query).root, o, run);
    std::vector<Item> out;
    const auto l = ix.read();
    if (ix.epoch() != r.epoch) return out;
    for (EntryRef e : r.refs) { if (out.size() >= max) break; if (ix.alive(e)) out.push_back(itemFor(ix, e)); }
    return out;
}

// Calls f(e) for every visible entry below `scope`, with the read lock held.
template <class F> void forEachIn(const FileIndex& ix, const std::string& scope, F&& f) {
    const EntryRef top = scope.empty() ? kNoEntry : ix.findPath(scope);
    if (!scope.empty() && top == kNoEntry) return;
    std::vector<std::uint8_t> inside(ix.slots(), 0);  // 1 yes, 2 no
    if (top != kNoEntry) inside[top] = 1;
    const auto check = [&](EntryRef e) {
        if (top == kNoEntry) return true;
        std::array<EntryRef, 512> chain;
        std::size_t n = 0;
        EntryRef c = ix.parent(e);
        while (c != kNoEntry && inside[c] == 0 && n < chain.size()) { chain[n++] = c; c = ix.parent(c); }
        const std::uint8_t r = c != kNoEntry && inside[c] == 1 ? 1 : 2;
        while (n--) inside[chain[n]] = r;
        return r == 1;
    };
    for (EntryRef e = 0; e < ix.slots(); ++e) if (ix.visible(e) && check(e)) f(e);
}

#ifndef _WIN32
class Sha256 {
public:
    void add(const void* d, std::size_t n) { h_.addData(QByteArrayView(static_cast<const char*>(d), static_cast<qsizetype>(n))); }
    std::string finish() { return h_.result().toStdString(); }

private:
    QCryptographicHash h_{QCryptographicHash::Sha256};
};
#else
class Sha256 {
public:
    Sha256() { BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &h_, nullptr, 0, nullptr, 0, 0); }
    ~Sha256() { if (h_) BCryptDestroyHash(h_); }
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;
    void add(const void* d, std::size_t n) { BCryptHashData(h_, static_cast<PUCHAR>(const_cast<void*>(d)), static_cast<ULONG>(n), 0); }
    std::string finish() { std::string r(32, '\0'); BCryptFinishHash(h_, reinterpret_cast<PUCHAR>(r.data()), 32, 0); return r; }

private:
    BCRYPT_HASH_HANDLE h_ = nullptr;
};
#endif

// whole = false: only the first and last 64 KB. Empty on any error or when the size no longer matches.
std::string hashFile(const std::string& path, std::uint64_t size, bool whole, Cancel cancel, const std::function<void(std::uint64_t)>& read) {
    sys::File f = sys::File::openRead(sys::toPath(path));
    if (!f.isOpen() || f.size() != size) return {};
    Sha256 sha;
    static thread_local std::vector<char> buf(1u << 20);
    const auto part = [&](std::uint64_t at, std::uint64_t n) {
        if (!f.seek(at)) return false;
        while (n) {
            if (cancel) return false;
            const auto got = f.read(buf.data(), static_cast<std::size_t>(std::min<std::uint64_t>(n, buf.size())));
            if (got <= 0) return false;
            sha.add(buf.data(), static_cast<std::size_t>(got));
            n -= static_cast<std::uint64_t>(got);
            if (read) read(static_cast<std::uint64_t>(got));
        }
        return true;
    };
    constexpr std::uint64_t edge = 64 << 10;
    const bool ok = whole || size <= 2 * edge ? part(0, size) : part(0, edge) && part(size - edge, edge);
    return ok ? sha.finish() : std::string();
}
}  // namespace

std::vector<Item> diskUsage(const FileIndex& ix, const std::string& folder) {
    const auto l = ix.read();
    std::vector<Item> out;
    const EntryRef top = folder.empty() ? kNoEntry : ix.findPath(folder);
    if (!folder.empty() && top == kNoEntry) return out;
    std::vector<std::uint64_t> bytes(ix.slots(), 0);
    std::vector<std::uint32_t> files(ix.slots(), 0);
    for (EntryRef e = 0; e < ix.slots(); ++e) {
        if (!ix.visible(e) || ix.isDirectory(e)) continue;
        bytes[ix.parent(e)] += ix.size(e);
        ++files[ix.parent(e)];
    }
    // Add every folder to its parent, deepest first.
    std::vector<std::pair<std::uint16_t, EntryRef>> order;
    for (EntryRef d : ix.directories()) {
        if (!ix.alive(d)) continue;
        std::uint16_t depth = 0;
        for (EntryRef p = ix.parent(d); p != kNoEntry && depth < 1000; p = ix.parent(p)) ++depth;
        order.emplace_back(depth, d);
    }
    std::sort(order.begin(), order.end(), std::greater<>());
    for (const auto& [depth, d] : order) if (const EntryRef p = ix.parent(d); p != kNoEntry) { bytes[p] += bytes[d]; files[p] += files[d]; }
    for (EntryRef e = 0; e < ix.slots(); ++e) {
        if (!ix.alive(e) || ix.parent(e) != top) continue;
        Item i = itemFor(ix, e);
        if (i.folder) { i.size = bytes[e]; i.files = files[e]; }
        out.push_back(std::move(i));
    }
    std::sort(out.begin(), out.end(), [](const Item& a, const Item& b) { return a.size > b.size; });
    return out;
}

std::vector<Item> categories(const FileIndex& ix, const std::string& scope) {
    const auto l = ix.read();
    std::vector<Kind> kinds(ix.extensionCount());
    for (std::size_t i = 0; i < kinds.size(); ++i) kinds[i] = kindOfExtension(ix.extensionText(static_cast<std::uint16_t>(i)));
    std::map<Kind, Item> sum;
    forEachIn(ix, scope, [&](EntryRef e) {
        if (ix.isDirectory(e)) return;
        Item& i = sum[kinds[ix.extension(e)]];
        i.size += ix.size(e);
        ++i.files;
    });
    std::vector<Item> out;
    for (auto& [k, i] : sum) { i.path = std::string(kindName(k)); out.push_back(std::move(i)); }
    std::sort(out.begin(), out.end(), [](const Item& a, const Item& b) { return a.size > b.size; });
    return out;
}

std::vector<Item> largeFiles(const FileIndex& ix, const std::string& scope, std::uint64_t min, std::size_t max, ParallelRunner& run) {
    return sorted(ix, "is:file size:>=" + std::to_string(min) + scoped(scope), SortKey::Size, true, max, run);
}
std::vector<Item> oldFiles(const FileIndex& ix, const std::string& scope, Seconds32 before, std::size_t max, ParallelRunner& run) {
    QueryNode root;
    root.type = QueryNode::Type::And;
    root.kids.push_back(parseQuery("is:file" + scoped(scope)).root);
    auto t = std::make_unique<QueryNode>();
    t->type = QueryNode::Type::Time;
    t->lo = 1;
    t->hi = before;
    root.kids.push_back(std::move(t));
    SearchOptions o;
    o.sort = SortKey::Size;
    o.descending = true;
    const auto r = executeSearch(ix, root, o, run);
    std::vector<Item> out;
    const auto l = ix.read();
    if (ix.epoch() != r.epoch) return out;
    for (EntryRef e : r.refs) { if (out.size() >= max) break; if (ix.alive(e)) out.push_back(itemFor(ix, e)); }
    return out;
}

std::vector<Item> emptyFolders(const FileIndex& ix, const std::string& scope, std::size_t max, Cancel cancel, const Progress& progress) {
    std::vector<Item> candidates;
    {
        const auto l = ix.read();
        std::vector<bool> filled(ix.slots(), false);
        for (EntryRef e = 0; e < ix.slots(); ++e) {
            const bool counts = ix.visible(e) && (!ix.isDirectory(e) || (ix.attributes(e) & attr::Reparse));
            if (counts) for (EntryRef p = ix.parent(e); p != kNoEntry && !filled[p]; p = ix.parent(p)) filled[p] = true;
        }
        forEachIn(ix, scope, [&](EntryRef e) {
            if (!ix.isDirectory(e) || filled[e] || (ix.attributes(e) & (attr::System | attr::Reparse))) return;
            const EntryRef p = ix.parent(e);
            if (ix.parent(p) != kNoEntry && !filled[p]) return;  // the empty folder above already stands for it
            candidates.push_back(itemFor(ix, e));
        });
    }
    std::vector<Item> out;
    std::function<bool(const std::filesystem::path&, int)> empty = [&](const std::filesystem::path& dir, int depth) {
        std::error_code ec;
        std::filesystem::directory_iterator it(dir, ec), end;
        if (ec || depth > 64) return false;  // not listable: say nothing about it
        for (; it != end; it.increment(ec)) {
            // Links and junctions have types of their own, so they count as content.
            if (it->symlink_status(ec).type() != std::filesystem::file_type::directory || ec || !empty(it->path(), depth + 1)) return false;
            if (ec) return false;
        }
        return !ec;
    };
    for (std::size_t i = 0; i < candidates.size() && out.size() < max && !cancel; ++i) {
        if (empty(sys::toPath(candidates[i].path), 0)) out.push_back(std::move(candidates[i]));
        if (progress && i % 64 == 0) progress(static_cast<int>(i * 100 / candidates.size()), "Checking folders");
    }
    return out;
}

std::vector<Group> duplicates(const FileIndex& ix, const std::string& scope, std::uint64_t min, Cancel cancel, const Progress& progress) {
    struct File { Item item; std::uint8_t volume; std::uint64_t id; };
    // Names of the same file take no extra space.
    const auto dropHardLinks = [](std::vector<File>& files) {
        std::sort(files.begin(), files.end(), [](const File& a, const File& b) { return std::tie(a.volume, a.id, a.item.path) < std::tie(b.volume, b.id, b.item.path); });
        files.erase(std::unique(files.begin(), files.end(), [](const File& a, const File& b) { return a.volume == b.volume && a.id == b.id; }), files.end());
    };
    std::vector<std::vector<File>> bySize;
    {
        const auto l = ix.read();
        std::unordered_map<std::uint64_t, std::uint32_t> count;
        const auto eligible = [&](EntryRef e) { return !ix.isDirectory(e) && ix.size(e) >= std::max<std::uint64_t>(1, min) && !(ix.attributes(e) & (attr::Offline | attr::Reparse)) && ix.volumeInfo(ix.volume(e)).state != VolumeState::Offline; };
        forEachIn(ix, scope, [&](EntryRef e) { if (eligible(e)) ++count[ix.size(e)]; });
        std::unordered_map<std::uint64_t, std::vector<File>> groups;
        forEachIn(ix, scope, [&](EntryRef e) { if (eligible(e) && count[ix.size(e)] > 1) groups[ix.size(e)].push_back({itemFor(ix, e), ix.volume(e), ix.id(e)}); });
        for (auto& [size, files] : groups) {
            dropHardLinks(files);
            if (files.size() > 1) bySize.push_back(std::move(files));
        }
    }
    // Largest first: the most useful results appear even when the user stops early.
    std::sort(bySize.begin(), bySize.end(), [](const auto& a, const auto& b) { return a[0].item.size > b[0].item.size; });
    const auto split = [&](std::vector<std::vector<File>>& groups, bool whole, int from, int to, const char* step) {
        std::uint64_t total = 1, done = 0;
        for (const auto& g : groups) total += g.size() * (whole ? g[0].item.size : 1);
        std::vector<std::vector<File>> out;
        for (auto& g : groups) {
            if (cancel) break;
#ifndef _WIN32
            if (whole) {  // the index identifies files by path here, so ask the disk which names belong together
                for (auto& f : g) f.id = sys::resolvePath(f.item.path).record.id;
                dropHardLinks(g);
                if (g.size() < 2) continue;
            }
#endif
            std::map<std::string, std::vector<File>> same;
            for (auto& f : g) {
                if (cancel) break;
                const auto tick = [&](std::uint64_t n) { if (whole) done += n; if (progress) progress(from + static_cast<int>(static_cast<double>(done) / static_cast<double>(total) * (to - from)), step); };
                const std::string h = hashFile(f.item.path, f.item.size, whole, cancel, tick);
                if (!whole) ++done;
                if (!h.empty()) same[h].push_back(std::move(f));
            }
            for (auto& [h, files] : same) if (files.size() > 1) out.push_back(std::move(files));
        }
        groups = std::move(out);
    };
    split(bySize, false, 0, 20, "Comparing beginnings and ends");
    std::vector<std::vector<File>> small, large;  // up to 128 KB the first pass already read everything
    for (auto& g : bySize) (g[0].item.size <= (128 << 10) ? small : large).push_back(std::move(g));
    split(large, true, 20, 100, "Comparing complete files");
    std::vector<Group> out;
    for (auto* part : {&large, &small})
        for (auto& g : *part) {
            Group r;
            r.wasted = g[0].item.size * (g.size() - 1);
            for (auto& f : g) r.items.push_back(std::move(f.item));
            std::sort(r.items.begin(), r.items.end(), [](const Item& a, const Item& b) { return a.modified < b.modified; });
            r.title = r.items[0].path.substr(r.items[0].path.find_last_of(kSep) + 1);
            out.push_back(std::move(r));
        }
    std::sort(out.begin(), out.end(), [](const Group& a, const Group& b) { return a.wasted > b.wasted; });
    return out;
}

std::string normalisedStem(std::string_view name) {
    const auto dot = name.rfind('.');
    std::string s = foldText(dot == std::string_view::npos || dot == 0 ? name : name.substr(0, dot));
    for (char& c : s) if (c == '_' || c == '-' || c == '.' || c == '(' || c == ')' || c == '[' || c == ']' || c == '+') c = ' ';
    static const std::unordered_set<std::string> noise{"copy", "final", "new", "old", "draft", "latest", "edited", "edit", "backup", "bak", "version", "rev", "of", "نسخه", "نهائي", "kopie", "copie", "copia"};
    std::string out, word;
    for (char c : s + " ") {
        if (c != ' ') { word += c; continue; }
        const bool digits = !word.empty() && word.find_first_not_of("0123456789") == std::string::npos;
        const bool version = word.size() > 1 && (word[0] == 'v' || word[0] == 'r') && word.find_first_not_of("0123456789", 1) == std::string::npos;
        if (!word.empty() && !digits && !version && !noise.contains(word)) { if (!out.empty()) out += ' '; out += word; }
        word.clear();
    }
    return out;
}

std::vector<Group> similarNames(const FileIndex& ix, const std::string& scope, std::size_t maxGroups, Cancel cancel) {
    std::vector<Group> out;
    const auto l = ix.read();
    std::unordered_map<std::string, std::vector<EntryRef>> groups;
    forEachIn(ix, scope, [&](EntryRef e) {
        // Documents, pictures, media and archives are what people keep several versions of; program files would only add noise.
        if (cancel || ix.isDirectory(e) || ix.size(e) == 0) return;
        const Kind k = kindOfExtension(ix.extensionText(ix.extension(e)));
        if (k != Kind::Document && k != Kind::Image && k != Kind::Video && k != Kind::Audio && k != Kind::Archive) return;
        const std::string stem = normalisedStem(ix.name(e));
        if (stem.size() >= 4) groups[stem + '.' + std::string(ix.extensionText(ix.extension(e))) + '|' + std::to_string(ix.parent(e))].push_back(e);
    });
    for (auto& [key, refs] : groups) {
        if (refs.size() < 2 || refs.size() > 50 || cancel) continue;  // longer runs are numbered series such as camera files
        Group g;
        g.title = key.substr(0, key.find('|'));
        for (EntryRef e : refs) g.items.push_back(itemFor(ix, e));
        std::sort(g.items.begin(), g.items.end(), [](const Item& a, const Item& b) { return a.modified > b.modified; });
        out.push_back(std::move(g));
    }
    std::sort(out.begin(), out.end(), [](const Group& a, const Group& b) { return a.title < b.title; });
    if (out.size() > maxGroups) out.resize(maxGroups);
    return out;
}

std::uint64_t differenceHash(const std::vector<unsigned char>& g) {
    std::uint64_t h = 0;
    if (g.size() < 72) return 0;
    for (std::size_t y = 0; y < 8; ++y) for (std::size_t x = 0; x < 8; ++x) h = h << 1 | (g[y * 9 + x] < g[y * 9 + x + 1] ? 1u : 0u);
    return h;
}

std::vector<Group> similarPictures(const FileIndex& ix, const std::string& scope, std::size_t maxPictures, const Thumbnail& picture, Cancel cancel, const Progress& progress) {
    struct P { Item item; std::uint64_t hash = 0; bool ok = false; };
    std::vector<P> pics;
    {
        const auto l = ix.read();
        static const std::unordered_set<std::string_view> ext{"jpg", "jpeg", "png", "bmp", "webp", "heic", "tif", "tiff", "gif"};
        forEachIn(ix, scope, [&](EntryRef e) { if (!ix.isDirectory(e) && pics.size() < maxPictures && ix.size(e) > 4096 && !(ix.attributes(e) & attr::Offline) && ext.contains(ix.extensionText(ix.extension(e)))) pics.push_back({itemFor(ix, e)}); });
    }
    for (std::size_t i = 0; i < pics.size() && !cancel; ++i) {
        const auto g = picture(pics[i].item.path);
        if (g.size() >= 72) {
            pics[i].hash = differenceHash(g);
            // A nearly uniform picture has no structure to compare and would match every other plain one.
            const int bits = std::popcount(pics[i].hash);
            pics[i].ok = bits > 4 && bits < 60;
        }
        if (progress) progress(static_cast<int>((i + 1) * 100 / pics.size()), "Looking at pictures");
    }
    std::erase_if(pics, [](const P& p) { return !p.ok; });
    // Hashes within 6 of 64 bits share at least one of seven 9-bit slices exactly, so only those pairs are compared.
    std::vector<std::size_t> root(pics.size());
    for (std::size_t i = 0; i < root.size(); ++i) root[i] = i;
    const std::function<std::size_t(std::size_t)> find = [&](std::size_t i) { while (root[i] != i) i = root[i] = root[root[i]]; return i; };
    for (int s = 0; s < 7 && !cancel; ++s) {
        std::unordered_map<std::uint64_t, std::vector<std::size_t>> bucket;
        for (std::size_t i = 0; i < pics.size(); ++i) bucket[pics[i].hash >> (s * 9) & 0x1FF].push_back(i);
        for (const auto& [k, v] : bucket)
            for (std::size_t a = 0; a < v.size() && !cancel; ++a)
                for (std::size_t b = a + 1; b < v.size(); ++b) if (std::popcount(pics[v[a]].hash ^ pics[v[b]].hash) <= 6) root[find(v[a])] = find(v[b]);
    }
    std::map<std::size_t, Group> groups;
    for (std::size_t i = 0; i < pics.size(); ++i) groups[find(i)].items.push_back(pics[i].item);
    std::vector<Group> out;
    for (auto& [k, g] : groups) {
        if (g.items.size() < 2) continue;
        std::sort(g.items.begin(), g.items.end(), [](const Item& a, const Item& b) { return a.size > b.size; });
        g.title = g.items[0].path.substr(g.items[0].path.find_last_of(kSep) + 1);
        out.push_back(std::move(g));
    }
    return out;
}

}  // namespace a2::analysis
