#include "indexing/index_coordinator.h"

#include <algorithm>
#include <ctime>
#include <unordered_map>
#include <unordered_set>

#include "common/log.h"
#include "common/unicode.h"
#include "indexing/fast_scan.h"
#include "platform/windows/win_util.h"

namespace a2 {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

struct IndexCoordinator::Worker {
    win::Volume volume;
    std::uint8_t slot = 0;
    std::thread thread;
    std::atomic<bool> stop{false};
    std::atomic<std::uint64_t> progress{0};
    // guarded by IndexCoordinator::m_
    bool rescan = false, rescanWithMft = false, finished = false;
    std::uint64_t denied = 0;
    double scanSeconds = 0;
    std::string message;
    // used by the worker thread only
    UsnJournal journal;
};

IndexCoordinator::IndexCoordinator(FileIndex& index, std::filesystem::path snapshot, IndexingConfig config)
    : index_(index), store_(std::move(snapshot)), rankRunner_(std::min(3u, ParallelRunner::defaultSearchWorkers())), config_(std::move(config)),
      rules_(std::make_shared<ExclusionRules>(config_.exclusions)) {}

IndexCoordinator::~IndexCoordinator() { stop(false); }

void IndexCoordinator::start() {
    if (maintenance_.joinable()) return;
    stopping_ = false;
    maintenance_ = std::thread([this] { maintenance(); });
}

void IndexCoordinator::stop(bool save) {
    if (!maintenance_.joinable()) return;
    {
        std::lock_guard l(m_);
        stopping_ = true;
        for (auto& w : workers_) w->stop = true;
    }
    cv_.notify_all();
    maintenance_.join();
    for (auto& w : workers_) if (w->thread.joinable()) w->thread.join();
    workers_.clear();
    if (save && index_.version() != savedVersion_) saveNow();
    std::lock_guard l(m_);
    phase_ = IndexingStatus::Phase::Stopped;
}

void IndexCoordinator::setPaused(bool p) {
    { std::lock_guard l(m_); paused_ = p; }
    cv_.notify_all();
}

IndexingConfig IndexCoordinator::config() const {
    std::lock_guard l(m_);
    return config_;
}
std::shared_ptr<const ExclusionRules> IndexCoordinator::rules() const {
    std::lock_guard l(m_);
    return rules_;
}

void IndexCoordinator::setConfig(IndexingConfig c) {
    {
        std::lock_guard l(m_);
        if (!(c.exclusions == config_.exclusions)) {
            rules_ = std::make_shared<ExclusionRules>(c.exclusions);
            for (auto& w : workers_) w->rescan = true;
        }
        config_ = std::move(c);
        configChanged_ = true;
    }
    cv_.notify_all();
}

void IndexCoordinator::rescan(const std::string& key, bool useMft) {
    {
        std::lock_guard l(m_);
        for (auto& w : workers_)
            if (key.empty() || w->volume.key == key) { w->rescan = true; w->rescanWithMft = useMft; }
    }
    cv_.notify_all();
}

bool IndexCoordinator::saveNow() {
    const auto v = index_.version();
    std::string err;
    const bool ok = store_.save(index_, &err);
    std::lock_guard l(m_);
    saveError_ = ok ? std::string() : err;
    if (ok) savedVersion_ = v;
    return ok;
}

IndexingStatus IndexCoordinator::status() const {
    IndexingStatus s;
    const auto ix = index_.read();
    std::lock_guard l(m_);
    s.phase = phase_;
    s.paused = paused_;
    s.recovered = recovered_;
    s.saveError = saveError_;
    for (std::size_t i = 0; i < index_.volumeCount(); ++i) {
        const auto& v = index_.volumeInfo(static_cast<std::uint8_t>(i));
        const Worker* w = nullptr;
        for (const auto& x : workers_) if (x->slot == i) w = x.get();
        const auto live = index_.liveCount(static_cast<std::uint8_t>(i));
        if (!w && live == 0) continue;  // switched off or forgotten
        VolumeStatus o;
        o.slot = static_cast<std::uint8_t>(i);
        o.key = v.key; o.root = v.root; o.label = v.label; o.fileSystem = v.fileSystem;
        o.state = v.state; o.provider = v.provider; o.removable = v.removable; o.journal = v.journalId != 0;
        o.entries = live;
        if (w) {
            o.scanned = w->progress;
            o.denied = w->denied;
            o.message = w->message;
            o.lastScanSeconds = w->scanSeconds;
            o.totalBytes = w->volume.totalBytes;
            o.freeBytes = w->volume.freeBytes;
        }
        s.volumes.push_back(std::move(o));
    }
    return s;
}

void IndexCoordinator::setState(Worker& w, VolumeState st, std::string message) {
    {
        auto wr = index_.write();
        if (wr.volume(w.slot).state != st) { wr.volume(w.slot).state = st; wr.touch(); }
    }
    std::lock_guard l(m_);
    w.message = std::move(message);
}

bool IndexCoordinator::waitFor(Worker& w, std::chrono::milliseconds t) {
    std::unique_lock l(m_);
    cv_.wait_for(l, t, [&] { return w.stop.load() || w.rescan; });
    return !w.stop;
}

// ---------------------------------------------------------------- maintenance thread

void IndexCoordinator::maintenance() {
    SetThreadDescription(GetCurrentThread(), L"a2 index maintenance");
    const auto t0 = Clock::now();
    const auto loaded = store_.load(index_);
    if (loaded == IndexStore::LoadResult::Corrupt || loaded == IndexStore::LoadResult::OtherVersion) {
        // Keep the damaged file for diagnosis, rebuild from the file system.
        std::error_code ec;
        auto bad = store_.file();
        bad += ".damaged";
        std::filesystem::rename(store_.file(), bad, ec);
        std::lock_guard l(m_);
        recovered_ = true;
    }
    savedVersion_ = index_.version();
    {
        const auto r = index_.read();
        log::info("index.loaded", {{"result", static_cast<int>(loaded)}, {"entries", index_.liveCount()},
                                   {"ms", static_cast<int>(std::chrono::duration<double, std::milli>(Clock::now() - t0).count())}});
    }
    refreshVolumes();
    { std::lock_guard l(m_); phase_ = IndexingStatus::Phase::Running; }

    auto lastSave = Clock::now();
    auto mask = win::logicalDriveMask();
    bool wasIndexing = false;
    unsigned ticks = 0;
    for (;;) {
        bool changed;
        std::chrono::minutes saveInterval;
        {
            std::unique_lock l(m_);
            cv_.wait_for(l, 1s, [&] { return stopping_.load() || configChanged_; });
            if (stopping_) return;
            changed = std::exchange(configChanged_, false);
            saveInterval = config_.saveInterval;
            // A worker that ended (drive removed) is started again as soon as the drive is back.
            for (const auto& w : workers_) changed |= w->finished;
        }
        const auto now = win::logicalDriveMask();
        if (changed || now != mask) refreshVolumes();
        mask = now;

        const bool indexing = status().indexing();
        if (!indexing || ++ticks % 5 == 0) index_.refreshRanks(rankRunner_);  // sorting names is wasted effort while a scan adds thousands per tick
        const bool justFinished = wasIndexing && !indexing;
        wasIndexing = indexing;
        if (std::unique_lock renumber(renumbering_, std::try_to_lock); renumber) index_.compact(justFinished ? 0.1 : 0.25);
        if (justFinished || (Clock::now() - lastSave > saveInterval && index_.version() != savedVersion_ && !indexing)) {
            if (justFinished) index_.refreshRanks(rankRunner_, true);
            saveNow();
            lastSave = Clock::now();
        }
    }
}

// Brings the set of workers in line with the drives present and the configuration.
void IndexCoordinator::refreshVolumes() {
    const IndexingConfig cfg = config();
    std::vector<win::Volume> want;
    const auto enabled = [&](const win::Volume& v) { return std::find(cfg.disabledVolumes.begin(), cfg.disabledVolumes.end(), v.key) == cfg.disabledVolumes.end(); };
    // A known root can be missing because it is unplugged (keep its entries) or because the user no longer wants it (drop them).
    const auto configured = [&](const std::string& key, const std::string& root, bool removable) {
        if (std::find(cfg.disabledVolumes.begin(), cfg.disabledVolumes.end(), key) != cfg.disabledVolumes.end()) return false;
        const std::string name = foldText(root);
        if (std::any_of(cfg.extraFolders.begin(), cfg.extraFolders.end(), [&](std::string f) { while (f.size() > 1 && f.back() == '\\') f.pop_back(); return foldText(f) == name; })) return true;
        return root.size() == 2 && cfg.discoverDrives && (removable ? cfg.indexRemovableDrives : cfg.indexFixedDrives);
    };
    if (cfg.discoverDrives)
        for (auto& v : win::enumerateVolumes())
            if (!v.network && (v.removable ? cfg.indexRemovableDrives : cfg.indexFixedDrives) && enabled(v)) want.push_back(std::move(v));
    for (const auto& f : cfg.extraFolders)
        if (auto v = win::describeRoot(f); v && enabled(*v)) want.push_back(std::move(*v));

    std::vector<std::unique_ptr<Worker>> retired;
    {
        std::lock_guard l(m_);
        for (auto it = workers_.begin(); it != workers_.end();) {
            const auto match = std::find_if(want.begin(), want.end(), [&](const win::Volume& v) { return v.key == (*it)->volume.key && v.root == (*it)->volume.root; });
            if (match == want.end() || (*it)->finished) {
                (*it)->stop = true;
                retired.push_back(std::move(*it));
                it = workers_.erase(it);
            } else {
                (*it)->volume.freeBytes = match->freeBytes;
                want.erase(match);
                ++it;
            }
        }
    }
    cv_.notify_all();
    for (auto& w : retired) {
        if (w->thread.joinable()) w->thread.join();
        const bool off = !configured(w->volume.key, w->volume.root, w->volume.removable);
        auto wr = index_.write();
        if (off) wr.removeVolumeEntries(w->slot);  // the user asked for this drive not to be searchable
        wr.volume(w->slot).state = VolumeState::Offline;
        if (off) wr.volume(w->slot).scanComplete = false;
        wr.touch();
    }
    // Entries of drives that were switched off while the application was not running.
    {
        auto wr = index_.write();
        for (std::size_t i = 0; i < index_.volumeCount(); ++i) {
            auto& v = wr.volume(static_cast<std::uint8_t>(i));
            if (configured(v.key, v.root, v.removable) || index_.liveCount(static_cast<std::uint8_t>(i)) == 0) continue;
            wr.removeVolumeEntries(static_cast<std::uint8_t>(i));
            v.scanComplete = false;
        }
    }
    for (auto& v : want) {
        auto w = std::make_unique<Worker>();
        w->volume = v;
        try {
            auto wr = index_.write();
            VolumeInfo info;
            info.key = v.key;
            info.rootId = v.rootId;
            w->slot = wr.addVolume(info);
            auto& vi = wr.volume(w->slot);
            if (vi.rootId != v.rootId) { wr.removeVolumeEntries(w->slot); vi.rootId = v.rootId; vi.scanComplete = false; }  // reformatted or folder recreated
            vi.root = v.root;
            vi.label = v.label;
            vi.fileSystem = v.fileSystem;
            vi.removable = v.removable;
            FileRecord root;
            root.id = v.rootId;
            root.name = v.root;
            root.attributes = attr::Directory;
            wr.upsert(w->slot, root);
        } catch (const std::length_error&) {
            log::warn("index.too_many_volumes");
            continue;
        }
        Worker& ref = *w;
        std::lock_guard l(m_);
        if (stopping_) return;
        workers_.push_back(std::move(w));
        ref.thread = std::thread([this, &ref] { workerMain(ref); });
    }
}

// ---------------------------------------------------------------- volume worker

void IndexCoordinator::workerMain(Worker& w) {
    SetThreadDescription(GetCurrentThread(), L"a2 volume worker");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    const bool ntfs = w.volume.ntfs() && !w.volume.network;
    if (ntfs) w.journal.open(w.volume.root);

    bool needScan;
    {
        const auto r = index_.read();
        const auto& vi = index_.volumeInfo(w.slot);
        needScan = !vi.scanComplete || vi.journalId == 0;
        UsnJournal::Info ji;
        // The checkpoint is usable only if it belongs to this very journal and has not been overwritten yet.
        if (!needScan) needScan = w.journal.query(ji) != UsnJournal::Status::Ok || ji.journalId != vi.journalId || vi.nextUsn < ji.first || vi.nextUsn > ji.next;
    }
    bool mft = false;
    while (!w.stop) {
        {
            std::unique_lock l(m_);
            if (w.rescan) { needScan = true; mft = w.rescanWithMft; w.rescan = w.rescanWithMft = false; }
            if (paused_ && needScan) {
                cv_.wait(l, [&] { return w.stop.load() || !paused_; });
                continue;
            }
        }
        if (needScan) {
            if (!scan(w, mft)) {
                if (w.stop) break;
                std::lock_guard l(m_);
                if (w.rescan || paused_) continue;
                break;  // volume gone; maintenance restarts the worker when the drive returns
            }
            needScan = mft = false;
        } else {
            setState(w, VolumeState::Ready);
        }
        const bool keep = w.journal.isOpen() && [&] { const auto r = index_.read(); return index_.volumeInfo(w.slot).journalId != 0; }() ? followJournal(w) : followDirectory(w);
        if (!keep) break;
        needScan = !w.stop;
    }
    if (!w.stop) {
        setState(w, VolumeState::Offline, "The drive is not connected");
        log::info("volume.offline", {{"slot", static_cast<int>(w.slot)}});
        std::unique_lock l(m_);
        cv_.wait_for(l, 2s, [&] { return w.stop.load(); });  // avoid a tight restart loop on a flaky device
    }
    w.journal.close();  // do not keep a handle that would block "safely remove"
    std::lock_guard l(m_);
    w.finished = true;
}

bool IndexCoordinator::scan(Worker& w, bool useMft) {
    const win::FullSpeed fast;
    const std::shared_lock keepNumbers(renumbering_);
    const auto t0 = Clock::now();
    w.progress = 0;
    setState(w, VolumeState::Indexing);
    UsnJournal::Info ji;
    const bool journal = w.journal.isOpen() && w.journal.query(ji) == UsnJournal::Status::Ok;  // taken before the scan, so changes during it are replayed
    const bool stableIds = journal;  // everything without a journal is tracked by path

    std::vector<bool> seen;
    {
        auto wr = index_.write();
        if (wr.volume(w.slot).scanComplete && (wr.volume(w.slot).provider == ProviderKind::PathScan) == stableIds) {
            // Ids of the two schemes must never mix.
            wr.removeVolumeEntries(w.slot);
            FileRecord root;
            root.id = w.volume.rootId;
            root.name = w.volume.root;
            root.attributes = attr::Directory;
            wr.upsert(w.slot, root);
        }
        wr.volume(w.slot).scanComplete = false;
        seen.resize(index_.slots());
        seen[index_.findDirectory(w.slot, w.volume.rootId)] = true;
    }
    const RecordSink sink = [&](const RecordBatch& b) {
        // Short exclusive sections: searches slip in between.
        for (std::size_t at = 0; at < b.size();) {
            auto wr = index_.write();
            for (const std::size_t end = std::min(b.size(), at + 1024); at < end; ++at) {
                const EntryRef e = wr.upsert(w.slot, b[at], FileIndex::Links::Add);
                if (e >= seen.size()) seen.resize(index_.slots() + index_.slots() / 4);
                seen[e] = true;
            }
        }
    };
    const auto rs = rules();
    ScanOptions o;
    o.threads = config().scanThreads;
    o.syntheticIds = !stableIds;
    o.exclusions = rs.get();
    o.cancel = &w.stop;
    o.progress = &w.progress;

    ScanStats st;
    ProviderKind provider = stableIds ? ProviderKind::FileIdScan : ProviderKind::PathScan;
    std::string note;
    bool done = false;
    if (useMft && stableIds) {
        FastScanResult f = fastScan(w.volume.root, w.volume.rootId, o, sink);
        if (f.ok) { st = f.stats; provider = ProviderKind::NtfsMft; done = true; }
        else { note = "Fast NTFS scan not used: " + f.error; log::info("scan.mft_fallback", {{"slot", static_cast<int>(w.slot)}, {"declined", f.declined ? 1 : 0}}); }
    }
    if (!done) st = scanTree(w.volume.root, w.volume.rootId, o, sink);
    if (!st.complete()) return false;

    const double secs = std::chrono::duration<double>(Clock::now() - t0).count();
    std::size_t removed;
    {
        auto wr = index_.write();
        removed = wr.removeUnseen(w.slot, seen);
        auto& v = wr.volume(w.slot);
        v.provider = provider;
        v.journalId = journal ? ji.journalId : 0;
        v.nextUsn = journal ? ji.next : 0;
        v.scanComplete = true;
        v.lastFullScan = static_cast<Seconds32>(std::time(nullptr));
        v.state = VolumeState::Ready;
    }
    log::info("scan.done", {{"slot", static_cast<int>(w.slot)}, {"provider", static_cast<int>(provider)}, {"files", st.files}, {"dirs", st.directories},
                            {"denied", st.denied}, {"errors", st.errors}, {"removed", removed}, {"seconds", secs}});
    std::lock_guard l(m_);
    w.denied = st.denied;
    w.scanSeconds = secs;
    w.message = note;
    return true;
}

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

void IndexCoordinator::indexSubtree(Worker& w, const std::string& path, std::uint64_t id, std::vector<EntryChange>& changes) {
    const auto rs = rules();
    ScanOptions o;
    o.threads = 2;
    o.exclusions = rs.get();
    o.cancel = &w.stop;
    {
        const auto r = index_.read();
        o.syntheticIds = index_.volumeInfo(w.slot).provider == ProviderKind::PathScan;
    }
    scanTree(path, id, o, [&](const RecordBatch& b) {
        auto wr = index_.write();
        for (std::size_t i = 0; i < b.size(); ++i) {
            wr.upsert(w.slot, b[i], FileIndex::Links::Add);
            changes.push_back({w.slot, b[i].id, false});
        }
    });
}

// FAT, exFAT, ReFS and network folders have no readable journal: watch the tree with ReadDirectoryChangesW while running.
// Changes made while the application is closed are found by the full scan each start does for these volumes.
bool IndexCoordinator::followDirectory(Worker& w) {
    const std::wstring root = win::extendedPath(toWide(w.volume.root));
    const win::UniqueHandle dir(CreateFileW(root.c_str(), FILE_LIST_DIRECTORY, win::kShareAll, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr));
    if (!dir) return false;
    const win::UniqueHandle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    std::vector<DWORD> buf(w.volume.network ? 16 << 10 : 64 << 10);  // SMB rejects buffers above 64 KB
    OVERLAPPED ov{};
    ov.hEvent = event.get();
    constexpr DWORD filter = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_ATTRIBUTES | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE;
    const auto arm = [&] {
        ResetEvent(event.get());
        return ReadDirectoryChangesW(dir.get(), buf.data(), static_cast<DWORD>(buf.size() * sizeof(DWORD)), TRUE, filter, nullptr, &ov, nullptr) != 0;
    };
    if (!arm()) {
        std::lock_guard l(m_);
        w.message = "Changes are not reported by this file system; use Rescan to refresh";
    }
    const auto finish = [&](bool r) {
        DWORD n = 0;
        if (CancelIoEx(dir.get(), &ov) || GetLastError() != ERROR_NOT_FOUND) GetOverlappedResult(dir.get(), &ov, &n, TRUE);
        return r;
    };
    auto lastAlive = Clock::now();
    while (!w.stop) {
        const DWORD r = WaitForSingleObject(event.get(), 300);
        { std::lock_guard l(m_); if (w.rescan) return finish(true); }
        if (Clock::now() - lastAlive > 2s) {
            lastAlive = Clock::now();
            if (GetFileAttributesW(root.c_str()) == INVALID_FILE_ATTRIBUTES) return finish(false);
        }
        if (r != WAIT_OBJECT_0) continue;
        DWORD bytes = 0;
        if (!GetOverlappedResult(dir.get(), &ov, &bytes, FALSE)) return GetFileAttributesW(root.c_str()) != INVALID_FILE_ATTRIBUTES;
        if (bytes == 0) return true;  // too many changes at once: rescan
        std::vector<std::string> touched;
        for (const char* p = reinterpret_cast<const char*>(buf.data());;) {
            const auto& n = *reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(p);
            touched.push_back(toUtf8(std::wstring_view(n.FileName, n.FileNameLength / sizeof(wchar_t))));
            if (!n.NextEntryOffset) break;
            p += n.NextEntryOffset;
        }
        if (!arm()) return false;
        std::vector<EntryChange> changes;
        const auto rs = rules();
        for (const auto& rel : touched) {
            // Walk down from the root so ids can be derived and missing parents are noticed.
            std::uint64_t parent = w.volume.rootId;
            std::string parentPath = w.volume.root;
            std::size_t at = 0;
            bool excluded = false;
            for (std::size_t cut; (cut = rel.find('\\', at)) != std::string::npos && !excluded; at = cut + 1) {
                const std::string part = rel.substr(at, cut - at);
                excluded = rs->excludes(parentPath, part, attr::Directory);
                parent = syntheticId(parent, part);
                parentPath += "\\" + part;
            }
            if (excluded) continue;
            const std::string name = rel.substr(at);
            const std::uint64_t id = syntheticId(parent, name);
            ResolvedFile f = resolvePath(toWide(parentPath + "\\" + name));
            if (f.status == ResolvedFile::Status::VolumeGone) return finish(false);
            bool subtree = false;
            {
                auto wr = index_.write();
                if (f.status == ResolvedFile::Status::Gone) {
                    if (wr.removeId(w.slot, id)) changes.push_back({w.slot, id, true});
                } else if (f.status == ResolvedFile::Status::Found && index_.findDirectory(w.slot, parent) != kNoEntry && !rs->excludes(parentPath, name, f.record.attributes)) {
                    FileRecord rec = f.record;
                    rec.id = id;
                    rec.parentId = parent;
                    rec.name = f.name.empty() ? std::string_view(name) : std::string_view(f.name);
                    subtree = rec.isDirectory() && index_.findDirectory(w.slot, id) == kNoEntry;
                    wr.upsert(w.slot, rec, FileIndex::Links::Sole);
                    changes.push_back({w.slot, id, false});
                }
            }
            if (subtree) indexSubtree(w, parentPath + "\\" + name, id, changes);
        }
        if (listener_ && !changes.empty()) listener_(changes);
    }
    return finish(true);
}

}  // namespace a2
