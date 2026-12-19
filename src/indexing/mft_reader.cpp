#include "indexing/mft_reader.h"

#include <windows.h>
#include <winioctl.h>

#include <algorithm>
#include <cstring>
#include <unordered_map>

#include "common/unicode.h"
#include "platform/windows/win_util.h"

namespace a2 {
namespace mft {
namespace {
template <class T> bool get(std::span<const std::uint8_t> b, std::size_t at, T& v) {
    if (at > b.size() || b.size() - at < sizeof(T)) return false;
    std::memcpy(&v, b.data() + at, sizeof(T));
    return true;
}
constexpr std::uint32_t kStandardInfo = 0x10, kAttributeList = 0x20, kFileName = 0x30, kData = 0x80, kEnd = 0xFFFFFFFF;

bool fixup(std::span<std::uint8_t> r, std::uint32_t sector) {
    std::uint16_t off = 0, count = 0;
    if (sector < 2 || !get(r, 4, off) || !get(r, 6, count) || count == 0 || off + std::size_t{count} * 2 > r.size() || (count - 1u) * std::size_t{sector} > r.size()) return false;
    for (std::uint16_t i = 1; i < count; ++i) {
        std::uint8_t* tail = r.data() + std::size_t{i} * sector - 2;
        if (std::memcmp(tail, r.data() + off, 2) != 0) return false;  // torn write
        std::memcpy(tail, r.data() + off + i * 2, 2);
    }
    return true;
}

// Calls fn(type, attributeBytes) for each attribute; false when the list is malformed.
template <class F> bool forEachAttribute(std::span<const std::uint8_t> r, F&& fn) {
    std::uint16_t first = 0;
    if (!get(r, 0x14, first)) return false;
    for (std::size_t at = first;;) {
        std::uint32_t type = 0, len = 0;
        if (!get(r, at, type)) return false;
        if (type == kEnd) return true;
        if (!get(r, at + 4, len) || len < 0x18 || len > r.size() - at) return false;
        fn(type, r.subspan(at, len));
        at += len;
    }
}
std::span<const std::uint8_t> residentValue(std::span<const std::uint8_t> a) {
    std::uint32_t len = 0;
    std::uint16_t off = 0;
    if (a[8] != 0 || !get(a, 0x10, len) || !get(a, 0x14, off) || off > a.size() || len > a.size() - off) return {};
    return a.subspan(off, len);
}
}  // namespace

bool parseRecord(std::span<std::uint8_t> raw, std::uint64_t index, std::uint32_t sector, ParsedRecord& out) {
    out = {};
    if (raw.size() < 0x30 || std::memcmp(raw.data(), "FILE", 4) != 0) return raw.size() >= 4 && std::all_of(raw.begin(), raw.begin() + 4, [](auto b) { return b == 0; });
    if (!fixup(raw, sector)) return false;
    const std::span<const std::uint8_t> r = raw;
    std::uint16_t seq = 0, flags = 0;
    get(r, 0x10, seq);
    get(r, 0x16, flags);
    get(r, 0x20, out.baseId);
    out.inUse = flags & 1;
    out.directory = flags & 2;
    out.id = index | std::uint64_t{seq} << 48;
    if (!out.inUse) return true;
    return forEachAttribute(r, [&](std::uint32_t type, std::span<const std::uint8_t> a) {
        if (type == kAttributeList) { out.hasAttributeList = true; return; }
        if (type == kStandardInfo) {
            const auto v = residentValue(a);
            if (v.size() < 0x24) return;
            out.hasStandardInfo = get(v, 0, out.created) && get(v, 8, out.modified) && get(v, 0x18, out.accessed) && get(v, 0x20, out.attributes);
        } else if (type == kFileName) {
            const auto v = residentValue(a);
            if (v.size() < 0x42) return;
            const std::size_t n = v[0x40];
            if (v[0x41] == 2 || v.size() < 0x42 + n * 2) return;  // namespace 2: 8.3 alias of a name listed separately
            std::wstring w(n, L'\0');
            std::memcpy(w.data(), v.data() + 0x42, n * 2);
            ParsedRecord::Name name{};
            get(v, 0, name.parentId);
            name.text = toUtf8(w);
            out.names.push_back(std::move(name));
        } else if (type == kData && a[9] == 0) {  // unnamed stream only
            if (a[8] == 0) {
                std::uint32_t len = 0;
                if (get(a, 0x10, len)) { out.size = len; out.hasSize = true; }
            } else {
                std::uint64_t vcn = 1, size = 0;
                if (get(a, 0x10, vcn) && vcn == 0 && get(a, 0x30, size)) { out.size = size; out.hasSize = true; }
            }
        }
    });
}

bool parseDataRuns(std::span<const std::uint8_t> r, std::vector<Extent>& out) {
    std::int64_t lcn = 0;
    for (std::size_t at = 0; at < r.size();) {
        const std::uint8_t h = r[at++];
        if (h == 0) return true;
        const std::size_t nl = h & 0xF, no = h >> 4;
        if (nl == 0 || nl > 8 || no > 8 || nl + no > r.size() - at) return false;
        std::uint64_t len = 0, off = 0;
        for (std::size_t i = 0; i < nl; ++i) len |= std::uint64_t{r[at + i]} << (8 * i);
        for (std::size_t i = 0; i < no; ++i) off |= std::uint64_t{r[at + nl + i]} << (8 * i);
        if (no > 0 && no < 8 && (r[at + nl + no - 1] & 0x80)) off |= ~0ULL << (8 * no);
        at += nl + no;
        if (no == 0) return false;  // the MFT is never sparse
        lcn += static_cast<std::int64_t>(off);
        if (lcn < 0 || len == 0 || len > (1ULL << 40)) return false;
        out.push_back({static_cast<std::uint64_t>(lcn), len});
    }
    return false;
}

bool mftExtents(std::span<std::uint8_t> raw, std::uint32_t sector, std::vector<Extent>& out) {
    if (raw.size() < 0x30 || std::memcmp(raw.data(), "FILE", 4) != 0 || !fixup(raw, sector)) return false;
    bool ok = false, list = false;
    const bool parsed = forEachAttribute(raw, [&](std::uint32_t type, std::span<const std::uint8_t> a) {
        if (type == kAttributeList) list = true;
        std::uint16_t off = 0;
        if (type == kData && a[9] == 0 && a[8] == 1 && get(a, 0x20, off) && off < a.size()) ok = parseDataRuns(a.subspan(off), out);
    });
    return parsed && ok && !list;  // a run list spread over several records is rare; the scanner handles that volume
}
}  // namespace mft

namespace {
constexpr std::size_t kBatch = 8192;
constexpr std::uint64_t kRootIndex = 5, kFirstUserIndex = 16, kExtendIndex = 11;
std::uint64_t indexOf(std::uint64_t id) { return id & 0x0000FFFFFFFFFFFFULL; }

struct Extras { std::vector<mft::ParsedRecord::Name> names; std::uint64_t size = 0; bool hasSize = false; };

class Reading {
public:
    Reading(HANDLE h, const NTFS_VOLUME_DATA_BUFFER& g, const std::atomic<bool>* cancel) : h_(h), g_(g), cancel_(cancel) {}

    bool loadExtents() {
        std::vector<std::uint8_t> rec(std::max<DWORD>(g_.BytesPerFileRecordSegment, g_.BytesPerCluster));
        return readAt(static_cast<std::uint64_t>(g_.MftStartLcn.QuadPart) * g_.BytesPerCluster, rec) &&
               mft::mftExtents({rec.data(), g_.BytesPerFileRecordSegment}, g_.BytesPerSector, extents_);
    }
    template <class F> bool forEachRecord(F&& fn) {
        const std::size_t rs = g_.BytesPerFileRecordSegment;
        const std::uint64_t total = static_cast<std::uint64_t>(g_.MftValidDataLength.QuadPart) / rs;
        std::vector<std::uint8_t> buf(4u << 20);
        std::uint64_t index = 0, bad = 0;
        mft::ParsedRecord p;
        for (const auto& x : extents_) {
            const std::uint64_t bytes = x.clusters * g_.BytesPerCluster;
            if (bytes % rs) return false;
            for (std::uint64_t at = 0; at < bytes && index < total; at += buf.size()) {
                if (cancel_ && cancel_->load()) return false;
                const std::span<std::uint8_t> part(buf.data(), static_cast<std::size_t>(std::min<std::uint64_t>(buf.size(), bytes - at)));
                if (!readAt(x.lcn * g_.BytesPerCluster + at, part)) return false;
                for (std::size_t o = 0; o + rs <= part.size() && index < total; o += rs, ++index) {
                    if (!mft::parseRecord(part.subspan(o, rs), index, g_.BytesPerSector, p)) { ++bad; continue; }
                    if (p.inUse) fn(p);
                }
            }
        }
        // A few torn records are normal on a live volume. Many mean the layout is not what we think it is.
        return index == total && bad < 64 + total / 1000;
    }

private:
    bool readAt(std::uint64_t pos, std::span<std::uint8_t> out) {
        LARGE_INTEGER li{};
        li.QuadPart = static_cast<LONGLONG>(pos);
        DWORD got = 0;
        return SetFilePointerEx(h_, li, nullptr, FILE_BEGIN) && ReadFile(h_, out.data(), static_cast<DWORD>(out.size()), &got, nullptr) && got == out.size();
    }
    HANDLE h_;
    const NTFS_VOLUME_DATA_BUFFER& g_;
    const std::atomic<bool>* cancel_;
    std::vector<mft::Extent> extents_;
};
}  // namespace

bool MftReader::read(const std::string& drive, const Callbacks& sinks, const std::atomic<bool>* cancel, std::string* error) {
    const auto fail = [&](std::string m) { if (error) *error = std::move(m); return false; };
    if (drive.size() != 2 || drive[1] != ':') return fail("Fast indexing works on whole drives only");
    const std::wstring device = L"\\\\.\\" + toWide(drive);
    const win::UniqueHandle h(CreateFileW(device.c_str(), GENERIC_READ, win::kShareAll, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (!h) return fail(win::errorText(GetLastError()));
    NTFS_VOLUME_DATA_BUFFER g{};
    DWORD got = 0;
    if (!DeviceIoControl(h.get(), FSCTL_GET_NTFS_VOLUME_DATA, nullptr, 0, &g, sizeof g, &got, nullptr)) return fail(win::errorText(GetLastError()));
    if (g.BytesPerFileRecordSegment < 512 || g.BytesPerFileRecordSegment > 65536 || g.BytesPerSector < 512 || g.BytesPerCluster == 0) return fail("Unexpected NTFS geometry");

    Reading io(h.get(), g, cancel);
    if (!io.loadExtents()) return fail("Unexpected MFT layout");

    // One pass over the table. Directories have to go out before files, so files wait in memory (about 60 bytes plus the
    // name each). A record that outgrew its slot keeps some attributes in extension records, possibly even its name, and
    // those can come earlier or later in the table; such records wait until everything has been read.
    std::unordered_map<std::uint64_t, Extras> extras;  // by id of the base record
    std::vector<mft::ParsedRecord> incomplete;
    std::vector<RecordBatch> directories(1), files(1);
    const auto put = [&](const mft::ParsedRecord& p, const std::vector<mft::ParsedRecord::Name>& names, std::uint64_t size) {
        FileRecord r;
        r.id = p.id;
        r.size = p.directory ? 0 : size;
        r.created = fileTimeToSeconds(p.created);
        r.modified = fileTimeToSeconds(p.modified);
        r.accessed = fileTimeToSeconds(p.accessed);
        r.attributes = static_cast<std::uint16_t>((p.attributes & 0xFFEF) | (p.directory ? attr::Directory : 0));
        for (const auto& n : names) {
            if (indexOf(n.parentId) == kExtendIndex) continue;
            r.parentId = n.parentId;
            r.name = n.text;
            auto& to = p.directory ? directories : files;
            if (to.back().size() >= kBatch) to.emplace_back();
            to.back().add(r);
        }
    };
    const bool read = io.forEachRecord([&](const mft::ParsedRecord& p) {
        if (p.baseId != 0) {
            if (p.names.empty() && !p.hasSize) return;
            auto& x = extras[p.baseId];
            x.names.insert(x.names.end(), p.names.begin(), p.names.end());
            if (p.hasSize) { x.size = p.size; x.hasSize = true; }
        } else if (indexOf(p.id) >= kFirstUserIndex) {
            if (p.hasAttributeList) incomplete.push_back(p);
            else put(p, p.names, p.size);
        }
    });
    if (!read) return fail(cancel && cancel->load() ? "Cancelled" : "The MFT could not be read completely");
    for (auto& p : incomplete) {
        if (const auto it = extras.find(p.id); it != extras.end()) {
            p.names.insert(p.names.end(), it->second.names.begin(), it->second.names.end());
            if (!p.hasSize && it->second.hasSize) p.size = it->second.size;
        }
        put(p, p.names, p.size);
    }
    extras.clear();
    for (auto* all : {&directories, &files})
        for (auto& batch : *all) {
            if (!batch.empty()) (all == &directories ? sinks.directories : sinks.files)(batch);
            batch = {};
        }
    return true;
}

}  // namespace a2
