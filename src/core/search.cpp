#include "core/search.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>

#include "common/parallel_sort.h"
#include "common/path.h"
#include "common/unicode.h"
#include "core/regex.h"
#include "core/string_search.h"

namespace a2 {
namespace {
using Type = QueryNode::Type;

// Knuth-Morris-Pratt automaton over path bytes. Because the state after a directory's path is all that matters for
// its children, each directory is scanned once and every file only adds its own name.
class PathAutomaton {
public:
    PathAutomaton(const std::string& needle, bool caseSensitive) : m_(static_cast<std::uint16_t>(needle.size())), cs_(caseSensitive) {
        std::uint16_t classes = 1;
        for (char c : needle) {
            auto& k = cls_[static_cast<unsigned char>(c)];
            if (k == 0) k = classes++;
        }
        if (!cs_) for (std::size_t c = 'A'; c <= 'Z'; ++c) cls_[c] = cls_[c | 0x20];
        width_ = classes;
        next_.assign((std::size_t{m_} + 1) * width_, 0);
        std::uint16_t fail = 0;
        for (std::uint16_t s = 0; s < m_; ++s) {
            const std::uint16_t k = cls_[static_cast<unsigned char>(needle[s])];
            for (std::uint16_t c = 0; c < width_; ++c) at(s, c) = s ? at(fail, c) : std::uint16_t{0};
            at(s, k) = static_cast<std::uint16_t>(s + 1);
            if (s) fail = at(fail, k);
        }
        for (std::uint16_t c = 0; c < width_; ++c) at(m_, c) = m_;  // absorbing
    }
    std::uint16_t run(std::uint16_t s, std::string_view t) const {
        for (char c : t) s = next_[std::size_t{s} * width_ + cls_[static_cast<unsigned char>(c)]];
        return s;
    }
    bool accepting(std::uint16_t s) const { return s == m_; }
    std::uint16_t length() const { return m_; }
    bool caseSensitive() const { return cs_; }

private:
    std::uint16_t& at(std::uint16_t s, std::uint16_t c) { return next_[std::size_t{s} * width_ + c]; }
    std::array<std::uint16_t, 256> cls_{};
    std::vector<std::uint16_t> next_;
    std::uint16_t m_, width_ = 1;
    bool cs_;
};

struct Pred {
    enum class Glob { General, Prefix, Suffix, Contains, Exact };
    Type type = Type::All;
    std::vector<Pred> kids;
    const QueryNode* node = nullptr;
    int cost = 0;
    std::optional<SubstringFinder> finder;
    Glob glob = Glob::General;
    std::string literal;
    std::vector<bool> exts;
    // Path, per directory. Below: the directory's own path already contains the text, so does everything in it.
    // Tail: the path ends with the text up to its last separator, so names starting with `tail` complete it.
    enum DirState : std::uint8_t { None, Below, Tail };
    std::vector<std::uint8_t> dirState;
    std::optional<SubstringFinder> tail;
    std::vector<bool> member;             // Under: directory is inside; Content: entry matches
    std::vector<EntryRef> seeds;          // Content
    std::size_t regexSlot = 0;
};

constexpr std::uint16_t kUnset = 0xFFFF;
constexpr std::size_t kMaxDepth = 512;  // deeper than any path Windows can create

class Executor {
public:
    Executor(const FileIndex& ix, const SearchOptions& o, ParallelRunner& r) : ix_(ix), o_(o), run_(r) {}

    SearchResult run(const QueryNode& q) {
        const auto t0 = std::chrono::steady_clock::now();
        const auto lock = ix_.read();
        SearchResult res;
        res.version = ix_.version();
        res.epoch = ix_.epoch();
        const Pred root = compile(q);
        matchers_.resize(run_.width());
        for (auto& m : matchers_) for (const auto& re : regexes_) m.emplace_back(*re);

        collect(root, res.refs);
        if (!cancelled()) sortRefs(q, res.refs);
        res.cancelled = cancelled();
        if (res.cancelled) res.refs.clear();
        res.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return res;
    }

private:
    bool cancelled() const { return o_.cancel && o_.cancel->load(std::memory_order_relaxed); }

    // ---------------------------------------------------------------- compilation
    Pred compile(const QueryNode& n) {
        Pred p;
        p.type = n.type;
        p.node = &n;
        p.cost = 1;
        switch (n.type) {
            case Type::And: case Type::Or: case Type::Not:
                for (const auto& k : n.kids) {
                    p.kids.push_back(compile(*k));
                    p.cost += p.kids.back().cost;
                }
                std::stable_sort(p.kids.begin(), p.kids.end(), [](const Pred& a, const Pred& b) { return a.cost < b.cost; });
                break;
            case Type::Name: p.finder.emplace(n.text, n.caseSensitive); p.cost = 10; break;
            case Type::Wildcard: compileGlob(p, n); p.cost = 12; break;
            case Type::Ext: case Type::KindIs: {
                p.exts.assign(ix_.extensionCount(), false);
                const auto add = [&](std::string_view e) { if (const auto id = ix_.findExtension(e)) p.exts[*id] = true; };
                for (const auto& e : n.list) add(e);
                if (n.type == Type::KindIs) for (auto e : extensionsOf(n.kind)) add(e);
                p.exts[0] = false;
                break;
            }
            case Type::Path: {
                std::string t = n.text;
                if (t.size() > 2000) t.resize(2000);  // longer than any useful path fragment; keeps the table small
                buildPathStates(p, PathAutomaton(t, n.caseSensitive), t);
                p.cost = 20;
                break;
            }
            case Type::Regex: {
                auto re = Regex::compile(n.text, n.caseSensitive, nullptr);
                if (!re) {  // the parser validates patterns, so only a hand-built tree gets here: match nothing
                    p.type = Type::Not;
                    p.kids.emplace_back();
                    break;
                }
                if (re->requiredLiteral().size() > 1) p.finder.emplace(re->requiredLiteral());
                p.regexSlot = regexes_.size();
                regexes_.push_back(std::make_unique<Regex>(std::move(*re)));
                p.cost = 40;
                break;
            }
            case Type::Under: buildUnder(p, n.text); p.cost = 2; break;
            case Type::Content:
                if (o_.content) p.seeds = o_.content(n, ix_);
                p.member.assign(ix_.slots(), false);
                for (EntryRef e : p.seeds) p.member[e] = true;
                break;
            case Type::Size: case Type::Time: case Type::Attribute: case Type::File: case Type::Folder: case Type::All: break;
        }
        return p;
    }

    static void compileGlob(Pred& p, const QueryNode& n) {
        const std::string& t = n.text;
        std::string cur;
        for (char c : t + "*") {
            if (c != '*' && c != '?') { cur += c; continue; }
            if (cur.size() > p.literal.size()) p.literal = cur;
            cur.clear();
        }
        if (p.literal.empty()) return;
        p.finder.emplace(p.literal, n.caseSensitive);
        if (t.find('?') != std::string::npos) return;
        const auto stars = std::count(t.begin(), t.end(), '*');
        if (stars == 0) p.glob = Pred::Glob::Exact;
        else if (stars == 1 && t.back() == '*') p.glob = Pred::Glob::Prefix;
        else if (stars == 1 && t.front() == '*') p.glob = Pred::Glob::Suffix;
        else if (stars == 2 && t.front() == '*' && t.back() == '*') p.glob = Pred::Glob::Contains;
    }

    void buildPathStates(Pred& p, const PathAutomaton& a, const std::string& text) {
        const auto cut = text.rfind(kSep);
        const auto tailAt = static_cast<std::uint16_t>(cut == std::string::npos ? kUnset : cut + 1);
        if (cut == std::string::npos) p.finder.emplace(text, a.caseSensitive());  // can also match inside a single name
        else p.tail.emplace(text.substr(cut + 1), a.caseSensitive());

        std::vector<std::uint16_t> state(ix_.slots(), kUnset);
        p.dirState.assign(ix_.slots(), Pred::None);
        const auto& dirs = ix_.directories();
        constexpr std::size_t block = 4096;
        std::uint16_t* st = state.data();
        // Threads may compute the same ancestor twice; the value is identical, so relaxed atomics are enough.
        run_.run((dirs.size() + block - 1) / block, [&](std::size_t b, unsigned) {
            if (cancelled()) return;
            std::array<EntryRef, kMaxDepth> chain;
            for (std::size_t i = b * block; i < std::min(dirs.size(), (b + 1) * block); ++i) {
                std::size_t n = 0;
                EntryRef d = dirs[i];
                std::uint16_t s = kUnset;
                while (d != kNoEntry && n < chain.size() && (s = std::atomic_ref(st[d]).load(std::memory_order_relaxed)) == kUnset) {
                    chain[n++] = d;
                    d = ix_.parent(d);
                }
                while (n--) {
                    const EntryRef c = chain[n];
                    const auto t = textFor(a.caseSensitive(), c);
                    s = s == kUnset ? a.run(0, t) : a.run(a.run(s, kSepText), t);
                    std::atomic_ref(st[c]).store(s, std::memory_order_relaxed);
                }
                const std::uint16_t mine = std::atomic_ref(st[dirs[i]]).load(std::memory_order_relaxed);
                // No prefix of the text that ends in a separator is longer than `tailAt`, so the state tells exactly.
                p.dirState[dirs[i]] = a.accepting(mine) || a.accepting(a.run(mine, kSepText)) ? Pred::Below : a.run(mine, kSepText) == tailAt ? Pred::Tail : Pred::None;
            }
        });
    }
    std::string_view textFor(bool caseSensitive, EntryRef e) const { return caseSensitive ? ix_.name(e) : ix_.searchName(e); }

    void buildUnder(Pred& p, const std::string& folder) {
        p.member.assign(ix_.slots(), false);
        const EntryRef target = ix_.findPath(folder);
        if (target == kNoEntry) return;
        enum : std::uint8_t { Unknown, Inside, Outside };
        std::vector<std::uint8_t> state(ix_.slots(), Unknown);
        state[target] = Inside;
        std::array<EntryRef, kMaxDepth> chain;
        for (EntryRef d : ix_.directories()) {
            std::size_t n = 0;
            EntryRef c = d;
            while (c != kNoEntry && n < chain.size() && state[c] == Unknown) { chain[n++] = c; c = ix_.parent(c); }
            const std::uint8_t s = c != kNoEntry && state[c] == Inside ? Inside : Outside;
            while (n--) state[chain[n]] = s;
            if (state[d] == Inside) p.member[d] = true;
        }
    }

    // ---------------------------------------------------------------- evaluation
    static bool globMatches(const Pred& p, std::string_view t) {
        const std::string& l = p.literal;
        switch (p.glob) {
            case Pred::Glob::Exact: return t.size() == l.size() && p.finder->equalsAt(t.data());
            case Pred::Glob::Prefix: return t.size() >= l.size() && p.finder->equalsAt(t.data());
            case Pred::Glob::Suffix: return t.size() >= l.size() && p.finder->equalsAt(t.data() + t.size() - l.size());
            case Pred::Glob::Contains: return p.finder->contains(t);
            case Pred::Glob::General: break;
        }
        return p.node->caseSensitive ? wildcardMatch(p.node->text, t) : wildcardMatch(p.node->text, asciiLowered(t));
    }

    bool eval(const Pred& p, EntryRef e, unsigned w) {
        switch (p.type) {
            case Type::All: return true;
            case Type::And:
                for (const auto& k : p.kids) if (!eval(k, e, w)) return false;
                return true;
            case Type::Or:
                for (const auto& k : p.kids) if (eval(k, e, w)) return true;
                return false;
            case Type::Not: return !eval(p.kids[0], e, w);
            case Type::Name: return p.finder->contains(textFor(p.finder->caseSensitive(), e));
            case Type::Wildcard: return globMatches(p, textFor(p.node->caseSensitive, e));
            case Type::Path: {
                const auto s = p.dirState[ix_.parent(e)];
                if (s == Pred::Below) return true;
                if (p.finder) return p.finder->contains(textFor(p.finder->caseSensitive(), e));
                if (s != Pred::Tail) return false;
                const auto t = textFor(p.tail->caseSensitive(), e);
                return t.size() >= p.tail->needle().size() && p.tail->equalsAt(t.data());
            }
            case Type::Regex: {
                auto& m = matchers_[w][p.regexSlot];
                return m.matches(ix_.name(e)) || (ix_.hasFoldedCopy(e) && !p.node->caseSensitive && m.matches(ix_.searchName(e)));
            }
            case Type::Ext: case Type::KindIs: return p.exts[ix_.extension(e)];
            case Type::Size: {
                if (ix_.isDirectory(e)) return false;
                const auto s = ix_.size(e);
                return s >= p.node->lo && s <= p.node->hi;
            }
            case Type::Time: {
                using TF = QueryNode::TimeField;
                const Seconds32 t = p.node->timeField == TF::Created ? ix_.created(e) : p.node->timeField == TF::Accessed ? ix_.accessed(e) : ix_.modified(e);
                return t >= p.node->lo && t <= p.node->hi;
            }
            case Type::Attribute: return (ix_.attributes(e) & p.node->mask) == p.node->mask;
            case Type::File: return !ix_.isDirectory(e);
            case Type::Folder: return ix_.isDirectory(e);
            case Type::Under: return p.member[ix_.parent(e)];
            case Type::Content: return p.member[e];
        }
        return false;
    }

    static const Pred* seedSource(const Pred& p) {
        if (p.type == Type::Content) return &p;
        if (p.type == Type::And)
            for (const auto& k : p.kids) if (const Pred* s = seedSource(k)) return s;
        return nullptr;
    }

    void collect(const Pred& root, std::vector<EntryRef>& out) {
        if (const Pred* s = seedSource(root)) {
            for (EntryRef e : s->seeds) if (ix_.visible(e) && eval(root, e, 0)) out.push_back(e);
            std::sort(out.begin(), out.end());
            out.erase(std::unique(out.begin(), out.end()), out.end());
            return;
        }
        const std::size_t chunks = (ix_.slots() + FileIndex::kChunk - 1) / FileIndex::kChunk;
        std::vector<std::vector<EntryRef>> parts(chunks);
        run_.run(chunks, [&](std::size_t c, unsigned w) {
            if (cancelled()) return;
            const Chunk k{static_cast<EntryRef>(c * FileIndex::kChunk), static_cast<EntryRef>(std::min(ix_.slots(), (c + 1) * FileIndex::kChunk)), ix_.chunkContiguous(c), w};
            Bits bits{};
            select(k, bits, [&](EntryRef e) { return ix_.visible(e); });
            evalChunk(root, k, bits);
            const std::size_t n = count(bits);
            if (n == 0) return;
            parts[c].reserve(n);
            forEach(k, bits, [&](EntryRef e) { parts[c].push_back(e); });
        });
        std::vector<std::size_t> at(chunks + 1, 0);
        for (std::size_t c = 0; c < chunks; ++c) at[c + 1] = at[c] + parts[c].size();
        out.resize(at[chunks]);
        run_.run(chunks, [&](std::size_t c, unsigned) { std::copy(parts[c].begin(), parts[c].end(), out.begin() + static_cast<std::ptrdiff_t>(at[c])); });
    }

    // ---------------------------------------------------------------- block evaluation
    // One bit per entry of a chunk. A predicate receives the entries still in play and clears those that do not match, so
    // terms combine with bit operations and expensive terms only ever see the survivors of cheap ones.
    using Bits = std::array<std::uint64_t, FileIndex::kChunk / 64>;
    struct Chunk { EntryRef first, last; bool contiguous; unsigned worker; };

    static std::size_t count(const Bits& b) {
        std::size_t n = 0;
        for (const auto w : b) n += static_cast<std::size_t>(std::popcount(w));
        return n;
    }
    template <class F> static void forEach(const Chunk& c, const Bits& b, F&& f) {
        for (std::size_t i = 0; i < b.size(); ++i)
            for (std::uint64_t w = b[i]; w; w &= w - 1) f(static_cast<EntryRef>(c.first + i * 64 + static_cast<std::size_t>(std::countr_zero(w))));
    }
    template <class F> static void select(const Chunk& c, Bits& b, F&& test) {  // sets the bits for which test() holds
        for (EntryRef e = c.first; e < c.last; ++e) b[(e - c.first) / 64] |= std::uint64_t{test(e)} << ((e - c.first) % 64);
    }
    template <class F> static void keep(const Chunk& c, Bits& b, F&& test) {  // clears the bits for which it does not
        for (std::size_t i = 0; i < b.size(); ++i) {
            std::uint64_t out = 0;
            for (std::uint64_t w = b[i]; w; w &= w - 1) {
                const auto bit = static_cast<std::size_t>(std::countr_zero(w));
                out |= std::uint64_t{test(static_cast<EntryRef>(c.first + i * 64 + bit))} << bit;
            }
            b[i] = out;
        }
    }

    void evalChunk(const Pred& p, const Chunk& c, Bits& bits) {
        const auto each = [&] { keep(c, bits, [&](EntryRef e) { return eval(p, e, c.worker); }); };
        switch (p.type) {
            case Type::All: return;
            case Type::And:
                for (const auto& k : p.kids) {
                    evalChunk(k, c, bits);
                    if (std::all_of(bits.begin(), bits.end(), [](auto w) { return w == 0; })) return;
                }
                return;
            case Type::Or: {
                Bits found{}, rest{};
                for (const auto& k : p.kids) {
                    for (std::size_t i = 0; i < bits.size(); ++i) rest[i] = bits[i] & ~found[i];
                    evalChunk(k, c, rest);
                    for (std::size_t i = 0; i < bits.size(); ++i) found[i] |= rest[i];
                }
                bits = found;
                return;
            }
            case Type::Not: {
                Bits hit = bits;
                evalChunk(p.kids[0], c, hit);
                for (std::size_t i = 0; i < bits.size(); ++i) bits[i] &= ~hit[i];
                return;
            }
            case Type::Name: case Type::Wildcard: case Type::Regex: {
                // Scanning the whole text block pays off unless only a handful of entries is left.
                if (!p.finder || p.finder->needle().empty() || !c.contiguous || count(bits) < 200) { each(); return; }
                Bits hit{};
                textHits(*p.finder, c, hit);
                const bool decided = p.type == Type::Name && !p.finder->caseSensitive();
                for (std::size_t i = 0; i < bits.size(); ++i) bits[i] &= hit[i];
                keep(c, bits, [&](EntryRef e) { return decided && !ix_.hasFoldedCopy(e) ? true : eval(p, e, c.worker); });
                return;
            }
            case Type::Path: {
                if (!p.finder || !c.contiguous) { each(); return; }
                Bits hit{};
                textHits(*p.finder, c, hit);
                const bool decided = !p.finder->caseSensitive();
                keep(c, bits, [&](EntryRef e) {
                    if (p.dirState[ix_.parent(e)] == Pred::Below) return true;
                    if (!(hit[(e - c.first) / 64] >> ((e - c.first) % 64) & 1)) return false;
                    return (decided && !ix_.hasFoldedCopy(e)) || p.finder->contains(textFor(!decided, e));
                });
                return;
            }
            default: each(); return;
        }
    }

    // Marks every entry whose stored text contains the needle, ignoring ASCII case. Only for contiguous chunks.
    void textHits(const SubstringFinder& given, const Chunk& c, Bits& hits) const {
        std::optional<SubstringFinder> lowered;
        if (given.caseSensitive()) lowered.emplace(asciiLowered(given.needle()));
        const SubstringFinder& f = lowered ? *lowered : given;
        const char* blob = ix_.nameBlob();
        const std::size_t base = ix_.nameOffset(c.first), end = ix_.nameEnd(c.last - 1);
        EntryRef e = c.first;
        f.scan(blob + base, end - base, [&](std::size_t at) {
            const std::size_t hit = base + at;
            // Entries are in text order here: gallop, then binary search for the owner of `hit`.
            EntryRef step = 1;
            while (e + step < c.last && ix_.nameOffset(e + step) <= hit) { e += step; step *= 2; }
            EntryRef hi = std::min(c.last, e + step);
            while (hi - e > 1) {
                const EntryRef mid = e + (hi - e) / 2;
                (ix_.nameOffset(mid) <= hit ? e : hi) = mid;
            }
            hits[(e - c.first) / 64] |= std::uint64_t{1} << ((e - c.first) % 64);
            return ++e < c.last ? ix_.nameOffset(e) - base : end - base;  // go on with the next entry
        });
    }

    // ---------------------------------------------------------------- ordering
    struct Key { std::uint64_t k; EntryRef e; };

    static const QueryNode* firstName(const QueryNode& q) {
        if (q.type == Type::Name) return &q;
        if (q.type == Type::And || q.type == Type::Or)
            for (const auto& k : q.kids) if (const auto* n = firstName(*k)) return n;
        return nullptr;
    }
    // 0 whole name or stem, 1 prefix, 2 start of a word, 3 anywhere else, 4 matched by another term
    std::uint32_t relevance(EntryRef e, const SubstringFinder& f) const {
        const char* t = textFor(f.caseSensitive(), e).data();  // zero-terminated; equalsAt stops at the terminator
        const std::size_t m = f.needle().size();
        if (f.equalsAt(t)) return t[m] == '\0' || (t[m] == '.' && std::strchr(t + m + 1, '.') == nullptr) ? 0 : 1;
        static constexpr auto kWord = [] {
            std::array<bool, 256> w{};
            for (std::size_t c = 0; c < 256; ++c) w[c] = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c >= 0x80;
            return w;
        }();
        const char lead = f.needle().empty() ? '\0' : asciiLower(f.needle()[0]);
        for (std::size_t i = 1; t[0] && t[i]; ++i) {
            const char before = t[i - 1], here = t[i];
            if (asciiLower(here) != lead) continue;
            const bool start = !kWord[static_cast<unsigned char>(before)] || (before >= 'a' && before <= 'z' && here >= 'A' && here <= 'Z');
            if (start && f.equalsAt(t + i)) return 2;
        }
        return !alternatives_ || f.contains(t) ? 3 : 4;
    }
    static bool hasAlternatives(const QueryNode& q) {
        return q.type == Type::Or || std::any_of(q.kids.begin(), q.kids.end(), [](const auto& k) { return hasAlternatives(*k); });
    }

    // Position of every directory when all directories are listed in path order.
    std::vector<std::uint32_t> directoryOrder() const {
        struct D { std::uint32_t parent, rank; EntryRef e; };
        std::vector<D> ds;
        ds.reserve(ix_.directories().size());
        for (EntryRef d : ix_.directories()) if (ix_.alive(d)) ds.push_back({ix_.parent(d), ix_.rank(d), d});
        parallelSort(run_, ds, [this](const D& a, const D& b) {
            if (a.parent != b.parent) return a.parent < b.parent;
            if (a.rank != FileIndex::kNoRank && b.rank != FileIndex::kNoRank) return a.rank < b.rank;
            return ix_.compareNames(a.e, b.e) < 0;
        });
        std::vector<std::uint32_t> order(ix_.slots(), 0);
        std::uint32_t n = 0;
        std::vector<EntryRef> stack;
        const auto pushKids = [&](EntryRef p) {
            const auto a = std::lower_bound(ds.begin(), ds.end(), p, [](const D& d, EntryRef x) { return d.parent < x; });
            auto b = a;
            while (b != ds.end() && b->parent == p) ++b;
            while (b != a) stack.push_back((--b)->e);
        };
        pushKids(kNoEntry);
        while (!stack.empty()) {
            const EntryRef d = stack.back();
            stack.pop_back();
            order[d] = ++n;
            pushKids(d);
        }
        return order;
    }

    // Small results: compare the chains of parent folders directly instead of ordering every directory first.
    void sortByPath(std::vector<EntryRef>& refs) const {
        std::unordered_map<EntryRef, std::vector<EntryRef>> chains;
        for (EntryRef e : refs) {
            auto& c = chains[ix_.parent(e)];
            if (!c.empty()) continue;
            for (EntryRef p = ix_.parent(e); p != kNoEntry && c.size() < kMaxDepth; p = ix_.parent(p)) c.push_back(p);
            std::reverse(c.begin(), c.end());
        }
        std::sort(refs.begin(), refs.end(), [&](EntryRef a, EntryRef b) {
            if (ix_.parent(a) == ix_.parent(b)) return ix_.compareNames(a, b) < 0;
            const auto &x = chains.at(ix_.parent(a)), &y = chains.at(ix_.parent(b));
            const auto [i, j] = std::mismatch(x.begin(), x.end(), y.begin(), y.end());
            if (i == x.end() || j == y.end()) return i == x.end();
            return ix_.compareNames(*i, *j) < 0;
        });
        if (o_.descending) std::reverse(refs.begin(), refs.end());
    }

    std::vector<std::uint32_t> extensionOrder() const {
        std::vector<std::uint16_t> ids(ix_.extensionCount());
        for (std::size_t i = 0; i < ids.size(); ++i) ids[i] = static_cast<std::uint16_t>(i);
        std::sort(ids.begin(), ids.end(), [&](auto a, auto b) { return ix_.extensionText(a) < ix_.extensionText(b); });
        std::vector<std::uint32_t> order(ids.size());
        for (std::size_t i = 0; i < ids.size(); ++i) order[ids[i]] = static_cast<std::uint32_t>(i + 1);
        return order;
    }

    // Monotonic 32-bit code of a 64-bit key: exact below 2^27, then 26 significant bits per power of two.
    static std::uint32_t compress(std::uint64_t v) {
        if (v < (1ULL << 27)) return static_cast<std::uint32_t>(v);
        const int e = std::bit_width(v) - 27;
        return static_cast<std::uint32_t>((1ULL << 27) + (static_cast<std::uint64_t>(e - 1) << 26) + ((v >> e) - (1ULL << 26)));
    }
    // Reorders refs by key and keeps the present (name) order among equal keys: a parallel least-significant-digit radix sort.
    // Eight-byte items keep the memory traffic of multi-million results low; keys that share a code are settled at the end.
    template <class K> void radixByCode(std::vector<EntryRef>& refs, const K& key, bool fits32) {
        struct Item { std::uint32_t code; EntryRef e; };
        constexpr std::size_t kRadix = 2048, block = 65536;
        std::vector<Item> v(refs.size()), other(refs.size());
        const std::size_t blocks = (v.size() + block - 1) / block;
        std::vector<std::uint32_t> ors(blocks, 0), ands(blocks, ~0u);
        const auto each = [&](std::size_t b, auto&& f) { for (std::size_t i = b * block; i < std::min(v.size(), (b + 1) * block); ++i) f(i); };
        run_.run(blocks, [&](std::size_t b, unsigned) {
            std::uint32_t o = 0, a = ~0u;  // local: neighbouring slots of ors/ands share a cache line between threads
            each(b, [&](std::size_t i) {
                v[i] = {fits32 ? static_cast<std::uint32_t>(key(refs[i])) : compress(key(refs[i])), refs[i]};
                o |= v[i].code;
                a &= v[i].code;
            });
            ors[b] = o;
            ands[b] = a;
        });
        std::uint32_t all = 0, common = ~0u;
        for (std::size_t b = 0; b < blocks; ++b) { all |= ors[b]; common &= ands[b]; }
        std::vector<std::array<std::uint32_t, kRadix>> counts(blocks);
        for (int shift = 0; shift < 32; shift += 11) {
            if (!((all & ~common) >> shift & (kRadix - 1)) || cancelled()) continue;  // this digit is the same everywhere
            run_.run(blocks, [&](std::size_t b, unsigned) {
                counts[b].fill(0);
                each(b, [&](std::size_t i) { ++counts[b][v[i].code >> shift & (kRadix - 1)]; });
            });
            std::uint32_t sum = 0;
            for (std::size_t d = 0; d < kRadix; ++d)
                for (auto& c : counts) { const auto n = c[d]; c[d] = sum; sum += n; }
            run_.run(blocks, [&](std::size_t b, unsigned) { each(b, [&](std::size_t i) { other[counts[b][v[i].code >> shift & (kRadix - 1)]++] = v[i]; }); });
            v.swap(other);
        }
        run_.run(blocks, [&](std::size_t b, unsigned) { each(b, [&](std::size_t i) { refs[i] = v[i].e; }); });
        if (fits32) return;
        for (std::size_t i = 0; i < v.size();) {
            std::size_t j = i + 1;
            while (j < v.size() && v[j].code == v[i].code) ++j;
            if (v[i].code >= (1u << 27) && j - i > 1)
                std::stable_sort(refs.begin() + static_cast<std::ptrdiff_t>(i), refs.begin() + static_cast<std::ptrdiff_t>(j), [&](EntryRef a, EntryRef b) { return key(a) < key(b); });
            i = j;
        }
    }

    void sortRefs(const QueryNode& q, std::vector<EntryRef>& refs) {
        if (refs.size() < 2) return;
        SortKey sort = o_.sort;
        std::optional<SubstringFinder> f;
        if (sort == SortKey::Relevance) {
            alternatives_ = hasAlternatives(q);
            if (const auto* n = firstName(q)) f.emplace(n->text, n->caseSensitive);
            else sort = SortKey::Name;
        }
        if ((sort == SortKey::Name || sort == SortKey::Relevance) && placeByRank(refs, f ? &*f : nullptr, o_.descending)) return;

        if (sort == SortKey::Path && refs.size() < 20000) { sortByPath(refs); return; }
        std::vector<std::uint32_t> dirOrder, extOrder;
        if (sort == SortKey::Path) dirOrder = directoryOrder();
        if (sort == SortKey::Type) extOrder = extensionOrder();
        const auto primaryOf = [&](EntryRef e) -> std::uint64_t {
            switch (sort) {
                case SortKey::Relevance: return relevance(e, *f);
                case SortKey::Name: return 0;
                case SortKey::Path: return dirOrder[ix_.parent(e)];
                case SortKey::Size: return ix_.isDirectory(e) ? 0 : ix_.size(e) + 1;
                case SortKey::Modified: return ix_.modified(e);
                case SortKey::Created: return ix_.created(e);
                case SortKey::Accessed: return ix_.accessed(e);
                case SortKey::Type: return ix_.isDirectory(e) ? 0 : extOrder[ix_.extension(e)];
            }
            return 0;
        };
        if (refs.size() > 300'000 && placeByRank(refs, nullptr, false)) {
            radixByCode(refs, primaryOf, sort != SortKey::Size);
            if (o_.descending) std::reverse(refs.begin(), refs.end());
            return;
        }
        std::vector<std::uint64_t> primary(refs.size(), 0);
        constexpr std::size_t block = 16384;
        run_.run((refs.size() + block - 1) / block, [&](std::size_t b, unsigned) {
            for (std::size_t i = b * block; i < std::min(refs.size(), (b + 1) * block); ++i) primary[i] = primaryOf(refs[i]);
        });
        if (cancelled()) return;

        // Entries with a rank compare as integers. The few that are newer than the ranks are sorted by text and merged in.
        const bool wide = sort == SortKey::Size;  // sizes need all 64 bits, everything else packs the rank into the key
        std::vector<Key> ranked, fresh;
        ranked.reserve(refs.size());
        for (std::size_t i = 0; i < refs.size(); ++i) {
            const EntryRef e = refs[i];
            if (ix_.rank(e) == FileIndex::kNoRank) fresh.push_back({primary[i], e});
            else ranked.push_back({wide ? primary[i] : primary[i] << 32 | ix_.rank(e), e});
        }
        if (wide) {
            parallelSort(run_, ranked, [&](const Key& a, const Key& b) { return a.k != b.k ? a.k < b.k : ix_.rank(a.e) < ix_.rank(b.e); });
        } else {
            parallelSort(run_, ranked, [](const Key& a, const Key& b) { return a.k < b.k; });
        }
        if (cancelled()) return;
        if (fresh.size() > 50000) {
            // Only while a first scan is running: order by leading characters, exact order follows with the next rank refresh.
            for (auto& x : fresh) if (!wide) x.k = x.k << 32 | sortPrefix(ix_.searchName(x.e)) >> 32;
            parallelSort(run_, fresh, [](const Key& a, const Key& b) { return a.k < b.k; });
            for (auto& x : fresh) if (!wide) x.k >>= 32;
        } else {
            std::sort(fresh.begin(), fresh.end(), [&](const Key& a, const Key& b) { return a.k != b.k ? a.k < b.k : ix_.compareNames(a.e, b.e) < 0; });
        }
        std::size_t i = 0, j = 0, n = 0;
        while (i < ranked.size() || j < fresh.size()) {
            bool takeFresh = i == ranked.size();
            if (!takeFresh && j < fresh.size()) {
                const std::uint64_t a = fresh[j].k, b = wide ? ranked[i].k : ranked[i].k >> 32;
                takeFresh = a != b ? a < b : ix_.compareNames(fresh[j].e, ranked[i].e) < 0;
            }
            refs[n++] = takeFresh ? fresh[j++].e : ranked[i++].e;
        }
        if (o_.descending) std::reverse(refs.begin(), refs.end());
    }

    // Large results in name order (optionally grouped by relevance class): every entry is dropped into the position its rank
    // dictates, then the table is compacted. Linear and parallel, where a comparison sort would dominate the whole search.
    bool placeByRank(std::vector<EntryRef>& refs, const SubstringFinder* f, bool descending) {
        const std::size_t limit = ix_.rankLimit();
        if (refs.size() < 16384 || refs.size() < limit / 16) return false;
        constexpr std::size_t kClasses = 5, block = 32768;
        std::vector<EntryRef> table(limit, kNoEntry);
        std::vector<std::uint8_t> cls(f ? limit : 0);
        std::vector<EntryRef> fresh;
        std::mutex freshMutex;
        const auto blocks = [](std::size_t n) { return (n + block - 1) / block; };
        run_.run(blocks(refs.size()), [&](std::size_t b, unsigned) {
            if (cancelled()) return;
            std::vector<EntryRef> mine;
            for (std::size_t i = b * block; i < std::min(refs.size(), (b + 1) * block); ++i) {
                const EntryRef e = refs[i];
                const auto r = ix_.rank(e);  // unique, so threads never write the same slot
                if (r == FileIndex::kNoRank) { mine.push_back(e); continue; }
                table[r] = e;
                if (f) cls[r] = static_cast<std::uint8_t>(relevance(e, *f));
            }
            if (!mine.empty()) { std::lock_guard l(freshMutex); fresh.insert(fresh.end(), mine.begin(), mine.end()); }
        });
        if (cancelled()) return true;
        if (fresh.size() > 50000) return false;

        using Counts = std::array<std::size_t, kClasses>;
        std::vector<Counts> at(blocks(limit), Counts{});
        run_.run(at.size(), [&](std::size_t b, unsigned) {
            Counts n{};
            for (std::size_t r = b * block; r < std::min(limit, (b + 1) * block); ++r) if (table[r] != kNoEntry) ++n[f ? cls[r] : 0];
            at[b] = n;
        });
        Counts start{}, end{};
        std::size_t sum = 0;
        for (std::size_t c = 0; c < kClasses; ++c) {
            start[c] = sum;
            for (auto& x : at) { const std::size_t n = x[c]; x[c] = sum; sum += n; }
            end[c] = sum;
        }
        std::vector<EntryRef> dense(sum);
        run_.run(at.size(), [&](std::size_t b, unsigned) {
            Counts n = at[b];
            for (std::size_t r = b * block; r < std::min(limit, (b + 1) * block); ++r) if (table[r] != kNoEntry) dense[n[f ? cls[r] : 0]++] = table[r];
        });
        // Entries newer than the ranks are few: sort them by text and merge them into their class.
        std::array<std::vector<EntryRef>, kClasses> late;
        for (EntryRef e : fresh) late[f ? relevance(e, *f) : 0].push_back(e);
        const auto less = [&](EntryRef a, EntryRef b) { return ix_.compareNames(a, b) < 0; };
        auto out = refs.begin();
        for (std::size_t c = 0; c < kClasses; ++c) {
            std::sort(late[c].begin(), late[c].end(), less);
            auto from = dense.cbegin() + static_cast<std::ptrdiff_t>(start[c]);
            const auto stop = dense.cbegin() + static_cast<std::ptrdiff_t>(end[c]);
            for (EntryRef x : late[c]) {
                const auto to = std::lower_bound(from, stop, x, less);
                out = std::copy(from, to, out);
                *out++ = x;
                from = to;
            }
            out = std::copy(from, stop, out);
        }
        if (descending) std::reverse(refs.begin(), refs.end());
        return true;
    }

    const FileIndex& ix_;
    const SearchOptions& o_;
    bool alternatives_ = false;  // the query has an OR, so a result need not contain the ranking word
    ParallelRunner& run_;
    std::vector<std::unique_ptr<Regex>> regexes_;  // matchers point into these, so their addresses must be stable
    std::vector<std::vector<Regex::Matcher>> matchers_;
};
}  // namespace

bool wildcardMatch(std::string_view p, std::string_view t) {
    const auto advance = [&](std::size_t at) {  // one code point
        ++at;
        while (at < t.size() && (static_cast<unsigned char>(t[at]) & 0xC0) == 0x80) ++at;
        return at;
    };
    std::size_t i = 0, j = 0, star = std::string_view::npos, mark = 0;
    while (j < t.size()) {
        if (i < p.size() && p[i] == '*') { star = ++i; mark = j; }
        else if (i < p.size() && p[i] == '?') { ++i; j = advance(j); }
        else if (i < p.size() && p[i] == t[j]) { ++i; ++j; }
        else if (star != std::string_view::npos) { i = star; mark = advance(mark); j = mark; }
        else return false;
    }
    while (i < p.size() && p[i] == '*') ++i;
    return i == p.size();
}

SearchResult executeSearch(const FileIndex& index, const QueryNode& query, const SearchOptions& options, ParallelRunner& runner) {
    return Executor(index, options, runner).run(query);
}

}  // namespace a2
