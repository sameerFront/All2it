#pragma once
#include <atomic>
#include <condition_variable>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "common/thread_pool.h"
#include "core/search.h"

namespace a2 {

struct SearchRequest {
    std::string text;
    std::string filter;  // further terms in normal query syntax, combined with `text` by AND whatever its mode
    ParseOptions parse;
    SortKey sort = SortKey::Relevance;
    bool descending = false;
    std::string scope;  // folder or drive everything must be below; empty: everywhere
    bool hideHidden = false, hideSystem = false;
    bool operator==(const SearchRequest& o) const {
        return text == o.text && filter == o.filter && sort == o.sort && descending == o.descending && scope == o.scope && hideHidden == o.hideHidden && hideSystem == o.hideSystem &&
               parse.regexMode == o.parse.regexMode && parse.caseSensitive == o.parse.caseSensitive && parse.matchPath == o.parse.matchPath && parse.contentMode == o.parse.contentMode;
    }
};

struct SearchResponse {
    std::uint64_t ticket = 0;
    SearchRequest request;
    std::shared_ptr<const ParsedQuery> query;
    SearchResult result;
    bool fromCache = false;
};

// Runs searches on one dedicated thread. Submitting a new request cancels the running one, so typing never queues up
// work. Content lookups are resolved before the name index is locked, which keeps them out of the name-search path.
class SearchService {
public:
    // Finds (volume, file id) pairs whose content matches a Content node. May be slow; must poll `cancel`.
    using FileKey = std::pair<std::uint8_t, std::uint64_t>;
    using ContentLookup = std::function<std::vector<FileKey>(const QueryNode&, const std::atomic<bool>& cancel)>;
    using Callback = std::function<void(std::shared_ptr<const SearchResponse>)>;  // called on the search thread, never for cancelled requests

    SearchService(const FileIndex& index, Callback callback, unsigned workers = ParallelRunner::defaultSearchWorkers());
    ~SearchService();
    void setContentLookup(ContentLookup l);

    std::uint64_t submit(SearchRequest request);
    void cancel();
    SearchResponse runNow(const SearchRequest& request);  // synchronous, for the command line and tests

    static std::shared_ptr<const ParsedQuery> prepare(const SearchRequest& request);

private:
    void loop();
    SearchResponse execute(const SearchRequest& request, const std::atomic<bool>& cancel);

    const FileIndex& index_;
    Callback callback_;
    ParallelRunner runner_;
    std::mutex m_;
    std::condition_variable cv_;
    ContentLookup content_;
    std::unique_ptr<SearchRequest> pending_;
    std::uint64_t ticket_ = 0;
    std::shared_ptr<std::atomic<bool>> running_;
    bool stop_ = false;
    std::mutex cacheMutex_;
    std::list<std::shared_ptr<const SearchResponse>> cache_;  // most recent first; bounded by count and by result size
    std::thread thread_;
};

}  // namespace a2
