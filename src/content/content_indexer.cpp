#include "content/content_indexer.h"

#include <windows.h>

#include <unordered_set>

#include "common/log.h"
#include "content/worker_process.h"

namespace a2 {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

namespace {
constexpr std::uint32_t kMaxText = 8u << 20;
constexpr std::uint32_t kMaxAttempts = 4;
constexpr std::size_t kMaxJobs = 5000;  // bounded queue; the next round picks up the rest

std::string quoted(std::string s) { std::erase(s, '"'); return '"' + s + '"'; }
}  // namespace

ContentIndexer::ContentIndexer(const FileIndex& index, ContentStore& store, ContentConfig config) : index_(index), store_(store), config_(std::move(config)) {
    store_.forEach([&](const ContentStore::Document& d) { known_[{d.volumeKey, d.fileId}] = {d.modified, d.size, d.state, d.reason, d.attempts}; });
    textBytes_ = store_.stats().textBytes;
    threads_.emplace_back([this] { planner(); });
    for (unsigned i = 0; i < 8; ++i) threads_.emplace_back([this, i] { workerLoop(i); });  // idle threads cost nothing; `workers` limits how many run
}

ContentIndexer::~ContentIndexer() {
    {
        std::lock_guard l(m_);
        stop_ = true;
        abort_ = true;
    }
    cv_.notify_all();
    for (auto& t : threads_) t.join();
    flush(true);
}

void ContentIndexer::setConfig(ContentConfig c) {
    {
        std::lock_guard l(m_);
        if (c == config_) return;
        config_ = std::move(c);
        ++generation_;
        jobs_.clear();
        dirty_ = true;
        abort_ = true;  // stop the extraction in progress; it is planned again if still wanted
    }
    cv_.notify_all();
}
ContentConfig ContentIndexer::config() const { std::lock_guard l(m_); return config_; }

void ContentIndexer::setPaused(bool p) {
    { std::lock_guard l(m_); paused_ = p; if (!p) dirty_ = true; }
    cv_.notify_all();
}
void ContentIndexer::notifyChanged() {
    { std::lock_guard l(m_); dirty_ = true; }  // the planner batches changes, so no wake-up is needed
}
void ContentIndexer::retryFailed() {
    {
        std::lock_guard l(m_);
        for (auto& [k, v] : known_) if (v.state != ContentStore::State::Indexed) { v.state = ContentStore::State::Retry; v.attempts = 0; }
        dirty_ = true;
    }
    cv_.notify_all();
}
void ContentIndexer::clear() {
    { std::lock_guard l(m_); clearRequested_ = true; ++generation_; jobs_.clear(); finished_.clear(); abort_ = true; }
    cv_.notify_all();
}

ContentStatus ContentIndexer::status() const {
    ContentStatus s;
    {
        std::lock_guard l(m_);
        s.enabled = config_.enabled;
        s.paused = paused_;
        s.pending = jobs_.size() + running_;
        s.working = active() && s.pending > 0;
        s.textBytes = textBytes_;
        s.error = error_;
        for (const auto& [k, v] : known_) ++(v.state == ContentStore::State::Indexed ? s.indexed : s.failed);
    }
    s.databaseBytes = store_.fileBytes();
    return s;
}

std::vector<ContentIndexer::Failure> ContentIndexer::failures(std::size_t max) const {
    std::unordered_map<std::string, std::uint8_t> slots;
    { const auto l = index_.read(); for (std::size_t i = 0; i < index_.volumeCount(); ++i) slots[index_.volumeInfo(static_cast<std::uint8_t>(i)).key] = static_cast<std::uint8_t>(i); }
    std::vector<Failure> r;
    std::lock_guard l(m_);
    for (const auto& [k, v] : known_) {
        if (v.state == ContentStore::State::Indexed) continue;
        if (r.size() >= max) break;
        if (const auto it = slots.find(k.volume); it != slots.end()) r.push_back({it->second, k.id, v.reason});
    }
    return r;
}

// ---------------------------------------------------------------- planning

void ContentIndexer::planner() {
    SetThreadDescription(GetCurrentThread(), L"a2 content planner");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    auto next = Clock::now() + 1s;
    while (true) {
        bool doPlan = false, doClear = false;
        {
            std::unique_lock l(m_);
            cv_.wait_for(l, 1s, [&] { return stop_ || clearRequested_; });
            if (stop_) return;
            if (clearRequested_ && running_ == 0) { clearRequested_ = false; doClear = true; known_.clear(); finished_.clear(); textBytes_ = 0; jobs_.clear(); dirty_ = true; }
            else if (!clearRequested_ && active() && dirty_ && jobs_.empty() && running_ == 0 && Clock::now() >= next) { dirty_ = false; doPlan = true; }
        }
        if (doClear) store_.clear();
        if (doPlan) { plan(); next = Clock::now() + 3s; }  // a burst of file changes leads to one round, not hundreds
        flush(false);
    }
}

void ContentIndexer::plan() {
    ContentConfig cfg;
    std::uint64_t generation;
    { std::lock_guard l(m_); cfg = config_; generation = generation_; }

    std::vector<EntryRef> refs;
    std::uint64_t epoch = 0;
    if (!cfg.folders.empty() && !cfg.extensions.empty()) {
        // Encrypted files are left out because the index would keep their text in the clear; offline files because reading
        // them would download them.
        std::string q = "is:file !is:encrypted !is:offline size:<=" + std::to_string(cfg.maxFileBytes) + " (";
        for (std::size_t i = 0; i < cfg.folders.size(); ++i) q += (i ? " | in:" : "in:") + quoted(cfg.folders[i]);
        q += ") ext:";
        for (const auto& e : cfg.extensions) q += e + ";";
        if (cfg.ocrImages) q += "jpg;jpeg;png;bmp;tif;tiff";
        auto r = executeSearch(index_, *parseQuery(q).root, {}, runner_);
        refs = std::move(r.refs);
        epoch = r.epoch;
    }
    std::deque<Job> jobs;
    std::vector<std::pair<std::string, std::uint64_t>> gone;
    bool more = false, waiting = false;
    {
        const auto ix = index_.read();
        std::unique_lock l(m_);
        if (index_.epoch() != epoch && !refs.empty()) { dirty_ = true; return; }
        if (generation != generation_) return;
        std::vector<std::unordered_set<std::uint64_t>> wanted(index_.volumeCount());
        for (EntryRef e : refs) {
            if (!index_.alive(e)) continue;
            const auto v = index_.volume(e);
            if (!wanted[v].insert(index_.id(e)).second) continue;  // further hard link
            if (index_.volumeInfo(v).state == VolumeState::Offline) continue;
            const Key key{index_.volumeInfo(v).key, index_.id(e)};
            const auto it = known_.find(key);
            std::uint32_t attempts = 0;
            if (it != known_.end() && it->second.modified == index_.modified(e) && it->second.size == index_.size(e)) {
                if (it->second.state != ContentStore::State::Retry) continue;
                attempts = it->second.attempts;
                if (attempts >= kMaxAttempts) continue;
                waiting = true;
            }
            if (jobs.size() >= kMaxJobs) { more = true; continue; }
            jobs.push_back({key, index_.path(e), index_.modified(e), index_.size(e), attempts});
        }
        // Forget files that are gone or no longer selected, but only on drives that are present and fully scanned.
        std::unordered_map<std::string, std::size_t> slot;
        for (std::size_t i = 0; i < index_.volumeCount(); ++i) {
            const auto& v = index_.volumeInfo(static_cast<std::uint8_t>(i));
            if (v.state == VolumeState::Ready) slot[v.key] = i;
        }
        for (auto it = known_.begin(); it != known_.end();) {
            const auto s = slot.find(it->first.volume);
            if (s != slot.end() && !wanted[s->second].contains(it->first.id)) { gone.emplace_back(it->first.volume, it->first.id); it = known_.erase(it); }
            else ++it;
        }
        jobs_ = std::move(jobs);
        dirty_ = dirty_ || more || waiting;
        abort_ = false;
    }
    store_.remove(gone);
    if (!gone.empty()) { const auto s = store_.stats(); std::lock_guard l(m_); textBytes_ = s.textBytes; }
    cv_.notify_all();
}

// ---------------------------------------------------------------- extraction

void ContentIndexer::workerLoop(unsigned number) {
    SetThreadDescription(GetCurrentThread(), L"a2 content worker");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    std::unique_ptr<WorkerProcess> process;
    WorkerProcess::Limits limits;
    for (;;) {
        Job job;
        ContentConfig cfg;
        std::uint64_t generation;
        {
            std::unique_lock l(m_);
            const auto ready = [&] { return stop_ || (active() && !clearRequested_ && !jobs_.empty() && number < static_cast<unsigned>(config_.workers)); };
            if (!cv_.wait_for(l, 20s, ready)) { l.unlock(); process.reset(); continue; }  // idle: give the memory back
            if (stop_) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
            ++running_;
            cfg = config_;
            generation = generation_;
        }
        const WorkerProcess::Limits want{std::max(1, cfg.cpuPercent / std::max(1, cfg.workers)), cfg.memoryMB, true};
        if (!process || want.cpuPercent != limits.cpuPercent || want.memoryMB != limits.memoryMB) { process = std::make_unique<WorkerProcess>(want); limits = want; }
        worker::Request q;
        q.maxTextBytes = kMaxText;
        q.maxPages = static_cast<std::uint32_t>(cfg.maxPages);
        q.flags = cfg.ocrImages ? worker::kOcrImages : 0;
        auto reply = process->call(q, job.path, std::chrono::seconds(cfg.timeoutSeconds), &abort_);

        ContentStore::Document d;
        d.volumeKey = job.key.volume;
        d.fileId = job.key.id;
        d.modified = job.modified;
        d.size = job.size;
        d.attempts = job.attempts + 1;
        d.reason = static_cast<std::uint32_t>(reply.head.status);
        if (reply.head.status == worker::Status::Ok) {
            d.text = std::move(reply.payload);
            d.truncated = reply.head.truncated != 0;
        } else {
            d.state = reply.head.status == worker::Status::Locked ? ContentStore::State::Retry : ContentStore::State::Failed;
        }
        bool keep;
        {
            std::lock_guard l(m_);
            --running_;
            keep = !stop_ && generation == generation_ && !(abort_ && reply.head.status == worker::Status::TimedOut);
            if (keep) {
                known_[job.key] = {d.modified, d.size, d.state, d.reason, d.attempts};
                textBytes_ += d.text.size();
                finished_.push_back(std::move(d));
            }
            if (jobs_.empty() && running_ == 0) cv_.notify_all();
        }
        flush(false);
    }
}

void ContentIndexer::flush(bool force) {
    std::vector<ContentStore::Document> batch;
    {
        std::lock_guard l(m_);
        std::size_t bytes = 0;
        for (const auto& d : finished_) bytes += d.text.size();
        const bool idle = jobs_.empty() && running_ == 0;
        if (finished_.empty() || !(force || idle || finished_.size() >= 200 || bytes > (16u << 20) || Clock::now() - lastFlush_ > 2s)) return;
        batch.swap(finished_);
        lastFlush_ = Clock::now();
    }
    const bool ok = store_.write(batch);
    std::lock_guard l(m_);
    error_ = ok ? "" : "The content index could not be written. The disk may be full.";
    if (ok) return;
    for (const auto& d : batch) known_.erase({d.volumeKey, d.fileId});  // try again later
    dirty_ = true;
}

}  // namespace a2
