#include "indexing/index_coordinator.h"

#include <algorithm>
#include <ctime>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#include "common/log.h"
#include "common/unicode.h"
#include "common/path.h"
#include "indexing/index_coordinator_worker.h"
#include "platform/system.h"
#ifdef _WIN32
#include "indexing/fast_scan.h"
#endif

namespace a2 {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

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
    sys::setThreadName("a2 maintenance");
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
    auto mask = sys::mountSignature();
    bool wasIndexing = false;
    unsigned ticks = 0;
    std::optional<Clock::time_point> renumbered;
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
        const auto now = sys::mountSignature();
        if (changed || now != mask) refreshVolumes();
        mask = now;

        const bool indexing = status().indexing();
        if (!indexing || ++ticks % 5 == 0) index_.refreshRanks(rankRunner_);  // sorting names is wasted effort while a scan adds thousands per tick
        const bool justFinished = wasIndexing && !indexing;
        wasIndexing = indexing;
        if (std::unique_lock renumber(renumbering_, std::try_to_lock); renumber && index_.compact(justFinished ? 0.1 : 0.25)) renumbered = Clock::now();
        if (renumbered && Clock::now() - *renumbered > 1min) { index_.forgetOldNumbers(); renumbered.reset(); }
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
    std::vector<sys::Volume> want;
    const auto enabled = [&](const sys::Volume& v) { return std::find(cfg.disabledVolumes.begin(), cfg.disabledVolumes.end(), v.key) == cfg.disabledVolumes.end(); };
    // A known root can be missing because it is unplugged (keep its entries) or because the user no longer wants it (drop them).
    const auto configured = [&](const std::string& key, const std::string& root, bool removable) {
        if (std::find(cfg.disabledVolumes.begin(), cfg.disabledVolumes.end(), key) != cfg.disabledVolumes.end()) return false;
        const std::string name = foldText(root);
        if (std::any_of(cfg.extraFolders.begin(), cfg.extraFolders.end(), [&](const std::string& f) { return foldText(cleanFolder(f)) == name; })) return true;
        return sys::isVolumeRoot(key, root) && cfg.discoverDrives && (removable ? cfg.indexRemovableDrives : cfg.indexFixedDrives);
    };
    if (cfg.discoverDrives)
        for (auto& v : sys::enumerateVolumes())
            if (!v.network && (v.removable ? cfg.indexRemovableDrives : cfg.indexFixedDrives) && enabled(v)) want.push_back(std::move(v));
    for (const auto& f : cfg.extraFolders)
        if (auto v = sys::describeRoot(f); v && enabled(*v) && std::none_of(want.begin(), want.end(), [&](const sys::Volume& w) { return w.key == v->key && foldText(w.root) == foldText(v->root); }))
            want.push_back(std::move(*v));  // the same folder may be listed twice

    std::vector<std::unique_ptr<Worker>> retired;
    {
        std::lock_guard l(m_);
        for (auto it = workers_.begin(); it != workers_.end();) {
            const auto match = std::find_if(want.begin(), want.end(), [&](const sys::Volume& v) { return v.key == (*it)->volume.key && v.root == (*it)->volume.root; });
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
            const std::string name = sys::rootName(v.root);
            FileRecord root;
            root.id = v.rootId;
            root.name = name;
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
    sys::setThreadName("a2 volume");
    sys::lowerThreadPriority();
#ifdef _WIN32
    if (w.volume.ntfs() && !w.volume.network) w.journal.open(w.volume.root);
#endif
    if (!w.hasJournal()) w.watcher = DirectoryWatcher::create(w.volume);  // before any scan, so nothing is missed in between

    // A checkpoint is usable only if it belongs to this very journal and has not been overwritten yet.
    const auto upToDate = [&] {
        const auto r = index_.read();
        const auto& vi = index_.volumeInfo(w.slot);
        if (!vi.scanComplete || vi.journalId == 0) return false;
#ifdef _WIN32
        UsnJournal::Info ji;
        if (w.hasJournal()) return w.journal.query(ji) == UsnJournal::Status::Ok && ji.journalId == vi.journalId && vi.nextUsn >= ji.first && vi.nextUsn <= ji.next;
#endif
        // A drive that was away may have been changed by another computer, which leaves no trace in this history.
        return vi.provider == ProviderKind::PathScan && !w.volume.removable && w.watcher && w.watcher->resume({vi.journalId, vi.nextUsn});
    };
    bool needScan = !upToDate();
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
            mft = false;
        } else {
            setState(w, VolumeState::Ready);
        }
        #ifdef _WIN32
        const bool byJournal = w.hasJournal() && [&] { const auto r = index_.read(); return index_.volumeInfo(w.slot).journalId != 0; }();
        const bool keep = byJournal ? followJournal(w) : followDirectory(w);
#else
        const bool keep = followDirectory(w);
#endif
        if (!keep) break;
        needScan = !w.stop;
    }
    if (!w.stop) {
        if (!w.hasJournal()) index_.write().volume(w.slot).journalId = 0;  // read it again when it comes back
        setState(w, VolumeState::Offline, "The drive is not connected");
        log::info("volume.offline", {{"slot", static_cast<int>(w.slot)}});
        std::unique_lock l(m_);
        cv_.wait_for(l, 2s, [&] { return w.stop.load(); });  // avoid a tight restart loop on a flaky device
    }
    // Do not keep handles that would block "safely remove".
#ifdef _WIN32
    w.journal.close();
#endif
    w.watcher.reset();
    std::lock_guard l(m_);
    w.finished = true;
}

bool IndexCoordinator::scan(Worker& w, bool useMft) {
    const sys::FullSpeed fast;
    const std::shared_lock keepNumbers(renumbering_);
    const auto t0 = Clock::now();
    w.progress = 0;
    setState(w, VolumeState::Indexing);
    // Taken before the scan, so changes during it are replayed afterwards.
    std::uint64_t journalId = 0;
    std::int64_t journalNext = 0;
#ifdef _WIN32
    if (UsnJournal::Info ji; w.hasJournal() && w.journal.query(ji) == UsnJournal::Status::Ok) { journalId = ji.journalId; journalNext = ji.next; }
#endif
    const bool stableIds = journalId != 0;  // everything without a journal is tracked by path
    w.early.clear();
    if (!stableIds) {
        if (!w.watcher) w.watcher = DirectoryWatcher::create(w.volume);
        if (w.watcher) { const auto c = w.watcher->checkpoint(); journalId = c.journal; journalNext = c.next; }
    }

    std::vector<bool> seen;
    {
        auto wr = index_.write();
        if (wr.volume(w.slot).scanComplete && (wr.volume(w.slot).provider == ProviderKind::PathScan) == stableIds) {
            // Ids of the two schemes must never mix.
            wr.removeVolumeEntries(w.slot);
            const std::string name = sys::rootName(w.volume.root);
            FileRecord root;
            root.id = w.volume.rootId;
            root.name = name;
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
#ifdef _WIN32
    if (useMft && stableIds) {
        FastScanResult f = fastScan(w.volume.root, w.volume.rootId, o, sink);
        if (f.ok) { st = f.stats; provider = ProviderKind::NtfsMft; done = true; }
        else { note = "Fast NTFS scan not used: " + f.error; log::info("scan.mft_fallback", {{"slot", static_cast<int>(w.slot)}, {"declined", f.declined ? 1 : 0}}); }
    }
#else
    (void)useMft;
#endif
    if (!done) {
        // System buffers for change reports are small, so they are emptied while the scan runs.
        std::atomic<bool> scanning{true}, lost{false};
        std::thread pump;
        if (!stableIds && w.watcher) {
            o.onDirectory = [&](const std::string& path, std::uint64_t id) { w.watcher->addDirectory(path, id); };
            pump = std::thread([&] {
                while (scanning) if (w.watcher->wait(100ms, w.early) == DirectoryWatcher::Event::Lost || w.early.size() > 1'000'000) { lost = true; w.early.clear(); }
            });
        }
        st = scanTree(w.volume.root, w.volume.rootId, o, sink);
        scanning = false;
        if (pump.joinable()) pump.join();
        if (lost) note = "Many files changed during the scan, so some recent changes may be missing until the next one";
    }
    if (!st.complete()) return false;

    const double secs = std::chrono::duration<double>(Clock::now() - t0).count();
    std::size_t removed;
    {
        auto wr = index_.write();
        removed = wr.removeUnseen(w.slot, seen);
        auto& v = wr.volume(w.slot);
        v.provider = provider;
        v.journalId = journalId;
        v.nextUsn = journalNext;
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

void IndexCoordinator::indexSubtree(Worker& w, const std::string& path, std::uint64_t id, std::vector<EntryChange>& changes) {
    const auto rs = rules();
    ScanOptions o;
    o.threads = 2;
    o.exclusions = rs.get();
    o.cancel = &w.stop;
    if (w.watcher) o.onDirectory = [&w](const std::string& p, std::uint64_t d) { w.watcher->addDirectory(p, d); };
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

// Everything without an NTFS journal: changes are reported per path while running. On macOS the history since the last run is
// replayed as well; elsewhere changes made while the program was closed are found by the scan each start does.
bool IndexCoordinator::followDirectory(Worker& w) {
    if (!w.watcher) {
        { std::lock_guard l(m_); w.message = "Changes are not reported by this file system; use Rescan to refresh"; }
        while (waitFor(w, 2s)) {
            if (!sys::exists(w.volume.root)) return false;
            std::lock_guard l(m_);
            if (w.rescan) return true;
        }
        return true;
    }
    std::vector<DirectoryWatcher::Change> changes = std::move(w.early);
    w.early = {};
    auto lastScan = Clock::now();
    bool limited = false;
    for (;;) {
        // While paused, reports are kept for later; a scan takes over if there are too many.
        if (!paused_) {
            if (!changes.empty()) applyChanges(w, changes);
            changes.clear();
        } else if (changes.size() > 1'000'000) return true;
        if (const auto c = w.watcher->checkpoint(); c.journal && !paused_) {
            auto wr = index_.write();
            wr.volume(w.slot).journalId = c.journal;
            wr.volume(w.slot).nextUsn = c.next;
        }
        if (w.stop) return true;
        if (!limited && !w.watcher->limitation().empty()) { limited = true; std::lock_guard l(m_); w.message = w.watcher->limitation(); }
        if (limited && Clock::now() - lastScan > 30min) return true;
        { std::lock_guard l(m_); if (w.rescan) return true; }
        const auto e = w.watcher->wait(300ms, changes);
        if (e == DirectoryWatcher::Event::Gone) return false;
        if (e == DirectoryWatcher::Event::Lost) { log::warn("watch.lost", {{"slot", static_cast<int>(w.slot)}}); return true; }
        if (e == DirectoryWatcher::Event::Changes && !w.stop) {  // writing a file causes several reports; take them together
            std::this_thread::sleep_for(50ms);
            if (w.watcher->wait(0ms, changes) == DirectoryWatcher::Event::Lost) return true;
        }
    }
}

// A late report about a file on a drive that has just gone finds nothing, although nothing was deleted.
static bool rootPresent(const sys::Volume& v) {
#ifdef _WIN32
    return sys::exists(v.root);
#else
    const auto r = sys::resolvePath(v.root);  // the folder a drive was mounted on can stay behind, but it is another folder
    return r.status == sys::ResolvedFile::Status::Found && r.record.id == v.rootId;
#endif
}

// Removes what is below the given folders but was not found when they were read again.
void IndexCoordinator::removeStale(Worker& w, const std::vector<std::uint64_t>& folders, std::vector<EntryChange>& changes) {
    std::unordered_set<std::uint64_t> found;
    for (const auto& c : changes) if (!c.removed) found.insert(c.id);
    auto wr = index_.write();
    enum : std::uint8_t { Unknown, Inside, Outside };
    std::vector<std::uint8_t> where(index_.slots(), Unknown);
    for (const auto id : folders) if (const EntryRef e = index_.findDirectory(w.slot, id); e != kNoEntry) where[e] = Inside;
    std::vector<bool> keep(index_.slots(), true);
    std::vector<EntryRef> way;
    for (EntryRef e = 0; e < index_.slots(); ++e) {
        if (!index_.visible(e) || index_.volume(e) != w.slot || index_.parent(e) == kNoEntry) continue;
        way.clear();
        EntryRef p = index_.parent(e);
        while (p != kNoEntry && where[p] == Unknown) { way.push_back(p); p = index_.parent(p); }
        const std::uint8_t is = p == kNoEntry ? std::uint8_t{Outside} : where[p];
        for (const EntryRef d : way) where[d] = is;
        if (is != Inside || found.contains(index_.id(e))) continue;
        keep[e] = false;
        changes.push_back({w.slot, index_.id(e), true});
    }
    wr.removeUnseen(w.slot, keep);
}

void IndexCoordinator::applyChanges(Worker& w, const std::vector<DirectoryWatcher::Change>& reports) {
    std::vector<EntryChange> changes;
    const auto rs = rules();
    std::unordered_set<std::string> done;
    std::vector<std::uint64_t> replaced;  // folders already known that were reported as new
    for (std::size_t n = 0; n < reports.size() && !w.stop; ++n) {
        const auto& c = reports[n];
        const std::string key = std::to_string(c.parentId) + (c.newDirectory ? "+" : "|") + c.path;
        if (!done.insert(key).second && !c.newDirectory) continue;  // the state on disk is the same for every repeat
        std::uint64_t parent = c.parentId ? c.parentId : w.volume.rootId;
        std::string parentPath = w.volume.root, name = c.path;
        bool excluded = false;
        if (c.parentId) {
            const auto r = index_.read();
            const EntryRef dir = index_.findDirectory(w.slot, parent);
            if (dir == kNoEntry) continue;  // gone or excluded meanwhile
            parentPath = index_.path(dir);
        } else {
            // Walk down from the root so ids can be derived and missing parents are noticed.
            std::size_t at = 0;
            for (std::size_t cut; (cut = c.path.find(kSep, at)) != std::string::npos && !excluded; at = cut + 1) {
                const std::string part = c.path.substr(at, cut - at);
                excluded = rs->excludes(parentPath, part, attr::Directory);
                parent = syntheticId(parent, part);
                parentPath = joinPath(parentPath, part);
            }
            name = c.path.substr(at);
        }
        if (excluded || name.empty()) continue;
        const std::string path = joinPath(parentPath, name);
        std::uint64_t id = syntheticId(parent, name);
        const sys::ResolvedFile f = sys::resolvePath(path);
        if (f.status == sys::ResolvedFile::Status::Gone && !rootPresent(w.volume)) break;
        bool subtree = false;
        {
            auto wr = index_.write();
            if (f.status == sys::ResolvedFile::Status::Gone) {
                if (wr.removeId(w.slot, id)) changes.push_back({w.slot, id, true});
            } else if (f.status == sys::ResolvedFile::Status::Found && index_.findDirectory(w.slot, parent) != kNoEntry && !rs->excludes(parentPath, name, f.record.attributes)) {
                FileRecord rec = f.record;
                rec.name = f.name.empty() ? std::string_view(name) : std::string_view(f.name);
                rec.parentId = parent;
                rec.id = id = syntheticId(parent, rec.name);
                const bool known = index_.findDirectory(w.slot, id) != kNoEntry;
                if (c.newDirectory && rec.isDirectory()) {
                    // It may have replaced another folder of the same name. What is there stays searchable while it is read again.
                    if (known) replaced.push_back(id);
                    else wr.removeId(w.slot, id);  // it was a file
                }
                subtree = rec.isDirectory() && (!known || c.newDirectory);
                wr.upsert(w.slot, rec, FileIndex::Links::Sole);
                changes.push_back({w.slot, id, false});
            }
        }
        if (subtree) indexSubtree(w, path, id, changes);
    }
    if (!replaced.empty() && !w.stop && rootPresent(w.volume)) removeStale(w, replaced, changes);
    if (listener_ && !changes.empty()) listener_(changes);
}

}  // namespace a2
