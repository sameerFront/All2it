#include "application/search_service.h"

#include <algorithm>
#include <unordered_map>

#include "common/log.h"
#include "platform/system.h"

namespace a2 {
namespace {
constexpr std::size_t kCacheEntries = 8, kCacheMaxRefs = 200'000;

void collectContent(const QueryNode& n, std::vector<const QueryNode*>& out) {
    if (n.type == QueryNode::Type::Content) out.push_back(&n);
    for (const auto& k : n.kids) collectContent(*k, out);
}
}  // namespace

SearchService::SearchService(const FileIndex& index, Callback cb, unsigned workers) : index_(index), callback_(std::move(cb)), runner_(workers), thread_([this] { loop(); }) {}

SearchService::~SearchService() {
    {
        std::lock_guard l(m_);
        stop_ = true;
        if (running_) *running_ = true;
    }
    cv_.notify_all();
    thread_.join();
}

void SearchService::setContentLookup(ContentLookup l) {
    std::lock_guard g(m_);
    content_ = std::move(l);
}

std::uint64_t SearchService::submit(SearchRequest r) {
    std::uint64_t t;
    {
        std::lock_guard l(m_);
        pending_ = std::make_unique<SearchRequest>(std::move(r));
        t = ++ticket_;
        if (running_) *running_ = true;
    }
    cv_.notify_all();
    return t;
}

void SearchService::cancel() {
    std::lock_guard l(m_);
    pending_.reset();
    if (running_) *running_ = true;
}

void SearchService::loop() {
    sys::setThreadName("a2 search");
    sys::keepThreadFast();
    runner_.run(runner_.width() * 4, [](std::size_t, unsigned) { sys::keepThreadFast(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); });  // reaches every pool thread
    for (;;) {
        std::unique_ptr<SearchRequest> r;
        std::uint64_t ticket;
        std::shared_ptr<std::atomic<bool>> cancel;
        {
            std::unique_lock l(m_);
            cv_.wait(l, [&] { return stop_ || pending_; });
            if (stop_) return;
            r = std::move(pending_);
            ticket = ticket_;
            cancel = running_ = std::make_shared<std::atomic<bool>>(false);
        }
        std::shared_ptr<SearchResponse> res;
        try {
            res = std::make_shared<SearchResponse>(execute(*r, *cancel));
        } catch (const std::exception&) {  // out of memory on an enormous result: report nothing rather than crash
            log::error("search.failed");
            continue;
        }
        if (res->result.cancelled || *cancel) continue;
        res->ticket = ticket;
        callback_(std::move(res));
    }
}

std::shared_ptr<const ParsedQuery> SearchService::prepare(const SearchRequest& r) {
    auto q = std::make_shared<ParsedQuery>(parseQuery(r.text, r.parse));
    auto all = std::make_unique<QueryNode>();
    all->type = QueryNode::Type::And;
    if (q->root->type == QueryNode::Type::And) all->kids = std::move(q->root->kids);
    else if (q->root->type != QueryNode::Type::All) all->kids.push_back(std::move(q->root));
    if (!r.filter.empty()) {
        auto f = parseQuery(r.filter);
        if (f.root->type != QueryNode::Type::All) all->kids.push_back(std::move(f.root));
        q->diagnostics.insert(q->diagnostics.end(), f.diagnostics.begin(), f.diagnostics.end());
    }
    if (!r.scope.empty()) {
        auto n = std::make_unique<QueryNode>();
        n->type = QueryNode::Type::Under;
        n->text = r.scope;
        all->kids.push_back(std::move(n));
    }
    const auto without = [&](std::uint16_t mask) {
        auto a = std::make_unique<QueryNode>();
        a->type = QueryNode::Type::Attribute;
        a->mask = mask;
        auto n = std::make_unique<QueryNode>();
        n->type = QueryNode::Type::Not;
        n->kids.push_back(std::move(a));
        all->kids.push_back(std::move(n));
    };
    if (r.hideHidden) without(attr::Hidden);
    if (r.hideSystem) without(attr::System);
    if (all->kids.empty()) all->type = QueryNode::Type::All;
    else if (all->kids.size() == 1) { auto only = std::move(all->kids[0]); all = std::move(only); }
    q->root = std::move(all);
    return q;
}

SearchResponse SearchService::execute(const SearchRequest& r, const std::atomic<bool>& cancel) {
    const auto t0 = std::chrono::steady_clock::now();
    {
        std::lock_guard l(cacheMutex_);
        const auto version = index_.version();
        std::erase_if(cache_, [&](const auto& c) { return c->result.version != version; });
        for (auto it = cache_.begin(); it != cache_.end(); ++it) {
            if (!((*it)->request == r)) continue;
            SearchResponse hit = **it;
            hit.fromCache = true;
            hit.result.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            cache_.splice(cache_.begin(), cache_, it);
            return hit;
        }
    }
    SearchResponse res;
    res.request = r;
    res.query = prepare(r);
    SearchOptions o;
    o.sort = r.sort;
    o.descending = r.descending;
    o.cancel = &cancel;

    std::unordered_map<const QueryNode*, std::vector<FileKey>> content;
    if (res.query->usesContent()) {
        ContentLookup lookup;
        { std::lock_guard l(m_); lookup = content_; }
        std::vector<const QueryNode*> nodes;
        collectContent(*res.query->root, nodes);
        for (const auto* n : nodes) content[n] = lookup ? lookup(*n, cancel) : std::vector<FileKey>{};
        o.content = [&](const QueryNode& n, const FileIndex& ix) {
            std::vector<EntryRef> refs;
            for (const auto& [vol, id] : content[&n]) for (EntryRef e : ix.findAll(vol, id)) refs.push_back(e);
            return refs;
        };
    }
    res.result = executeSearch(index_, *res.query->root, o, runner_);
    if (r.sort == SortKey::Relevance)
        for (const auto& [node, keys] : content) {
            if (node->mask != kAbout) continue;
            std::unordered_map<std::uint64_t, std::size_t> place;  // look-ups by meaning return the best match first
            for (std::size_t i = 0; i < keys.size(); ++i) place.emplace(keys[i].second * 64 + keys[i].first, i);
            const auto l = index_.read();
            if (index_.epoch() != res.result.epoch) break;
            const auto at = [&](EntryRef e) { const auto it = place.find(index_.id(e) * 64 + index_.volume(e)); return it == place.end() ? keys.size() : it->second; };
            // NOLINTNEXTLINE(clang-analyzer-core.CallAndMessage): mistaken about the captured structured binding
            std::stable_sort(res.result.refs.begin(), res.result.refs.end(), [&](EntryRef a, EntryRef b) { return at(a) < at(b); });
            break;
        }
    res.result.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (!res.result.cancelled && res.result.refs.size() <= kCacheMaxRefs && !res.query->usesContent()) {
        std::lock_guard l(cacheMutex_);
        cache_.push_front(std::make_shared<SearchResponse>(res));
        if (cache_.size() > kCacheEntries) cache_.pop_back();
    }
    return res;
}

SearchResponse SearchService::runNow(const SearchRequest& r) {
    const std::atomic<bool> never{false};
    return execute(r, never);
}

}  // namespace a2
