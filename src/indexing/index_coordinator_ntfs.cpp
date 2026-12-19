// The part of IndexCoordinator that follows the NTFS change journal. Windows only.
#include <unordered_map>
#include <unordered_set>

#include "common/log.h"
#include "common/unicode.h"
#include "indexing/index_coordinator_worker.h"
#include "platform/windows/win_util.h"

namespace a2 {

bool IndexCoordinator::followJournal(Worker& w) {
    std::uint64_t journalId;
    std::int64_t next;
    {
        const auto r = index_.read();
        journalId = index_.volumeInfo(w.slot).journalId;
        next = index_.volumeInfo(w.slot).nextUsn;
    }
    const auto interval = config().pollInterval;
    std::vector<UsnJournal::Event> events;
    int errors = 0;
    while (waitFor(w, interval)) {
        { std::lock_guard l(m_); if (w.rescan) return true; if (paused_) continue; }
        bool more = true;
        while (more && !w.stop && !paused_) {
            events.clear();
            const auto s = w.journal.read(journalId, next, events, more);
            if (s == UsnJournal::Status::Ok) {
                errors = 0;
                if (!events.empty()) applyJournal(w, events, next);
                continue;
            }
            if (s == UsnJournal::Status::Gap || s == UsnJournal::Status::NotSupported) {
                log::warn("journal.gap", {{"slot", static_cast<int>(w.slot)}, {"status", static_cast<int>(s)}});
                return true;  // rescan
            }
            if (s == UsnJournal::Status::VolumeGone || ++errors > 5) return false;
            break;
        }
    }
    return true;
}

void IndexCoordinator::applyJournal(Worker& w, std::vector<UsnJournal::Event>& events, std::int64_t next) {
    struct Item { std::uint64_t id, parent; std::uint32_t reason; bool known = false, wanted = false; };
    std::vector<Item> items;
    {
        std::unordered_map<std::uint64_t, std::size_t> at;
        for (const auto& e : events) {
            const auto [it, fresh] = at.emplace(e.id, items.size());
            if (fresh) items.push_back({e.id, e.parentId, 0});
            items[it->second].parent = e.parentId;  // the latest record names the current parent
            items[it->second].reason |= e.reason;
        }
    }
    {
        // The journal covers the whole volume, including places that are excluded or outside a folder root.
        const auto r = index_.read();
        std::unordered_set<std::uint64_t> fresh;
        for (auto& i : items) {
            i.known = !index_.findAll(w.slot, i.id).empty();
            i.wanted = i.known || index_.findDirectory(w.slot, i.parent) != kNoEntry;
            if (i.wanted) fresh.insert(i.id);
        }
        for (bool grew = true; grew;) {
            grew = false;
            for (auto& i : items) if (!i.wanted && fresh.contains(i.parent)) { i.wanted = grew = true; fresh.insert(i.id); }
        }
    }
    std::erase_if(items, [](const Item& i) { return !i.wanted; });

    // Look up the present state of every touched file. Reading the truth from disk makes replaying idempotent:
    // repeating or reordering events cannot corrupt the index.
    std::vector<ResolvedFile> now(items.size());
    const auto resolve = [&](std::size_t i) {
        if (items[i].reason & UsnJournal::kDelete) now[i].status = ResolvedFile::Status::Gone;  // ids are never reused, so this is final
        else now[i] = resolveFileId(w.journal.handle(), items[i].id);
    };
    if (items.size() < 256) {
        for (std::size_t i = 0; i < items.size(); ++i) resolve(i);
    } else {
        std::atomic<std::size_t> cursor{0};
        std::vector<std::thread> pool;
        const auto run = [&] { for (std::size_t i; (i = cursor.fetch_add(1)) < items.size() && !w.stop;) resolve(i); };
        for (int t = 0; t < 4; ++t) pool.emplace_back(run);
        for (auto& t : pool) t.join();
        if (w.stop) return;  // nothing applied and the checkpoint is unchanged: replayed next time
    }

    struct Link { std::uint64_t parent; std::string name; };
    std::vector<std::vector<Link>> links(items.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
        // After a link was removed, the record names the folder of the link that is gone, so ask for the remaining ones.
        if (now[i].status != ResolvedFile::Status::Found || (now[i].links < 2 && !(items[i].reason & UsnJournal::kHardLink))) continue;
        wchar_t buf[32768];
        DWORD n = 32768;
        const std::wstring drive = toWide(w.volume.root.substr(0, 2));
        const HANDLE f = FindFirstFileNameW(win::extendedPath(drive + now[i].path).c_str(), 0, &n, buf);
        if (f == INVALID_HANDLE_VALUE) continue;
        do {
            const std::wstring p = buf;
            const auto cut = p.find_last_of(L'\\');
            const auto dir = resolvePath(drive + p.substr(0, std::max<std::size_t>(cut, 1)));
            if (dir.status == ResolvedFile::Status::Found) links[i].push_back({dir.record.id, toUtf8(p.substr(cut + 1))});
            n = 32768;
        } while (FindNextFileNameW(f, &n, buf));
        FindClose(f);
    }

    const auto rs = rules();
    std::vector<EntryChange> changes;
    struct Subtree { std::string path; std::uint64_t id; };
    std::vector<Subtree> subtrees;
    std::vector<std::size_t> todo(items.size());
    for (std::size_t i = 0; i < todo.size(); ++i) todo[i] = i;
    const auto apply = [&](FileIndex::Writer& wr, std::size_t i, bool last) {
        const Item& it = items[i];
        ResolvedFile& f = now[i];
        if (f.status == ResolvedFile::Status::Gone) {
            if (wr.removeId(w.slot, it.id)) changes.push_back({w.slot, it.id, true});
            return true;
        }
        if (f.status != ResolvedFile::Status::Found) return true;  // locked or no access: keep what we have
        FileRecord r = f.record;
        r.id = it.id;
        const auto put = [&](std::uint64_t parent, const std::string& name, FileIndex::Links mode) {
            const EntryRef dir = index_.findDirectory(w.slot, parent);
            if (dir == kNoEntry) return false;
            if (rs->excludes(index_.path(dir), name, r.attributes)) { wr.removeId(w.slot, it.id); return true; }
            r.parentId = parent;
            r.name = name;
            wr.upsert(w.slot, r, mode);
            return true;
        };
        if (!links[i].empty()) {
            std::unordered_set<std::string> current;
            for (const auto& l : links[i]) if (put(l.parent, l.name, FileIndex::Links::Add)) current.insert(std::to_string(l.parent) + "|" + l.name);
            for (EntryRef e : index_.findAll(w.slot, it.id)) {
                const EntryRef p = index_.parent(e);
                if (p == kNoEntry || !current.contains(std::to_string(index_.id(p)) + "|" + std::string(index_.name(e)))) wr.removeEntry(e);
            }
            changes.push_back({w.slot, it.id, false});
            return true;
        }
        if (it.id == w.volume.rootId) return true;
        const bool isNewDir = r.isDirectory() && index_.findDirectory(w.slot, it.id) == kNoEntry;
        if (!put(it.parent, f.name, FileIndex::Links::Sole)) {
            if (!last) return false;                                              // its new folder may follow in this batch
            if (wr.removeId(w.slot, it.id)) changes.push_back({w.slot, it.id, true});  // moved to a place that is not indexed
            return true;
        }
        changes.push_back({w.slot, it.id, false});
        // A folder that arrives with contents (moved in from an unindexed place) reports only itself.
        if (isNewDir && !(it.reason & UsnJournal::kCreate) && !(r.attributes & attr::Reparse))
            if (const EntryRef e = index_.findDirectory(w.slot, it.id); e != kNoEntry) subtrees.push_back({index_.path(e), it.id});
        return true;
    };
    for (bool last = false;; ) {
        std::vector<std::size_t> retry;
        for (std::size_t at = 0; at < todo.size();) {
            auto wr = index_.write();
            for (const std::size_t end = std::min(todo.size(), at + 1024); at < end; ++at) if (!apply(wr, todo[at], last)) retry.push_back(todo[at]);
        }
        if (retry.empty()) break;
        last = retry.size() == todo.size();
        todo = std::move(retry);
    }
    for (const auto& s : subtrees) indexSubtree(w, s.path, s.id, changes);
    {
        auto wr = index_.write();
        wr.volume(w.slot).nextUsn = next;  // the checkpoint moves only after its changes are in
        if (!changes.empty()) wr.touch();
    }
    if (listener_ && !changes.empty()) listener_(changes);
}

}  // namespace a2
