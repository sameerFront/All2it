#include "core/regex.h"

#include <algorithm>
#include <functional>

#include "common/unicode.h"

namespace a2 {
namespace {
struct RegexError { std::string message; };
constexpr std::size_t kMaxDfaStates = 2000;
constexpr int kMaxRepeat = 255;
using Range = std::pair<char32_t, char32_t>;
constexpr char32_t kMaxCp = 0x10FFFF;

void normalise(std::vector<Range>& r) {
    std::sort(r.begin(), r.end());
    std::vector<Range> out;
    for (const auto& x : r) {
        if (!out.empty() && x.first <= out.back().second + 1) out.back().second = std::max(out.back().second, x.second);
        else out.push_back(x);
    }
    r = std::move(out);
}
std::vector<Range> negate(std::vector<Range> r) {
    normalise(r);
    std::vector<Range> out;
    char32_t at = 0;
    for (const auto& x : r) {
        if (x.first > at) out.push_back({at, x.first - 1});
        at = x.second + 1;
    }
    if (at <= kMaxCp) out.push_back({at, kMaxCp});
    return out;
}
}  // namespace

// Recursive-descent parser producing a tree, then code. The tree is needed because {m,n} duplicates its operand.
class RegexCompiler {
public:
    RegexCompiler(std::string_view p, bool cs, Regex::Limits lim) : p_(p.data()), end_(p.data() + p.size()), cs_(cs), lim_(lim) {}

    Regex compile() {
        auto tree = alternation(0);
        if (p_ != end_) throw RegexError{"Unmatched ')'"};
        emitNode(*tree);
        emit({Regex::Op::Match});
        std::string run;
        findLiteral(*tree, run);
        if (run.size() > re_.literal_.size()) re_.literal_ = run;
        return std::move(re_);
    }

private:
    struct Node {
        enum Kind { Empty, Class, Cat, Alt, Repeat, Bol, Eol } kind = Empty;
        std::vector<Range> ranges;
        std::vector<std::unique_ptr<Node>> kids;
        int min = 0, max = 0;  // max < 0: unbounded
    };
    using Ptr = std::unique_ptr<Node>;

    // Walks the parts that always take part in a match and remembers the longest run of fixed ASCII characters.
    void findLiteral(const Node& n, std::string& run) {
        const auto endRun = [&] { if (run.size() > re_.literal_.size()) re_.literal_ = run; run.clear(); };
        if (n.kind == Node::Bol || n.kind == Node::Eol) return;
        if (n.kind == Node::Cat) { for (const auto& k : n.kids) findLiteral(*k, run); return; }
        if (n.kind == Node::Class) {
            char c = 0;
            bool fixed = !n.ranges.empty();
            for (const auto& [lo, hi] : n.ranges) {
                const char x = lo == hi && lo < 0x80 ? asciiLower(static_cast<char>(lo)) : '\0';
                fixed = fixed && x && (c == 0 || c == x);
                c = x;
            }
            if (fixed) { run += c; return; }
        }
        endRun();
    }

    static Ptr make(Node::Kind k) { auto n = std::make_unique<Node>(); n->kind = k; return n; }

    Ptr alternation(int depth) {
        if (depth > lim_.maxDepth) throw RegexError{"Pattern is nested too deeply"};
        auto alt = make(Node::Alt);
        alt->kids.push_back(sequence(depth));
        while (p_ != end_ && *p_ == '|') { ++p_; alt->kids.push_back(sequence(depth)); }
        return alt->kids.size() == 1 ? std::move(alt->kids[0]) : std::move(alt);
    }
    Ptr sequence(int depth) {
        auto cat = make(Node::Cat);
        while (p_ != end_ && *p_ != '|' && *p_ != ')') cat->kids.push_back(repeat(depth));
        return cat;
    }
    Ptr repeat(int depth) {
        Ptr a = atom(depth);
        int quantifiers = 0;
        while (p_ != end_) {
            int lo, hi;
            if (*p_ == '*') { lo = 0; hi = -1; ++p_; }
            else if (*p_ == '+') { lo = 1; hi = -1; ++p_; }
            else if (*p_ == '?') { lo = 0; hi = 1; ++p_; }
            else if (*p_ == '{' && bounds(lo, hi)) {}
            else break;
            if (++quantifiers > 4) throw RegexError{"Too many repeated quantifiers"};
            if (a->kind == Node::Bol || a->kind == Node::Eol) throw RegexError{"Nothing to repeat"};
            if (p_ != end_ && *p_ == '?') ++p_;  // laziness does not change whether a name matches
            auto r = make(Node::Repeat);
            r->min = lo; r->max = hi;
            r->kids.push_back(std::move(a));
            a = std::move(r);
        }
        return a;
    }
    // Leaves p_ untouched and returns false when the text is not a quantifier, so "a{b" stays literal.
    bool bounds(int& lo, int& hi) {
        const char* q = p_ + 1;
        auto number = [&](int& v) {
            const char* s = q; v = 0;
            while (q != end_ && *q >= '0' && *q <= '9') { v = std::min(v * 10 + (*q - '0'), 100000); ++q; }
            return q != s;
        };
        if (!number(lo)) return false;
        hi = lo;
        if (q != end_ && *q == ',') { ++q; if (!number(hi)) hi = -1; }
        if (q == end_ || *q != '}') return false;
        if (lo > kMaxRepeat || hi > kMaxRepeat) throw RegexError{"Repeat counts are limited to 255"};
        if (hi >= 0 && hi < lo) throw RegexError{"Invalid repeat range"};
        p_ = q + 1;
        return true;
    }
    Ptr atom(int depth) {
        const char c = *p_;
        switch (c) {
            case '(': {
                ++p_;
                if (p_ != end_ && *p_ == '?') {
                    if (end_ - p_ >= 2 && p_[1] == ':') p_ += 2;
                    else throw RegexError{"Look-around and named groups are not supported"};
                }
                auto n = alternation(depth + 1);
                if (p_ == end_ || *p_ != ')') throw RegexError{"Missing ')'"};
                ++p_;
                return n;
            }
            case '[': return bracket();
            case '.': { ++p_; auto n = make(Node::Class); n->ranges = {{0, kMaxCp}}; return n; }
            case '^': ++p_; return make(Node::Bol);
            case '$': ++p_; return make(Node::Eol);
            case '*': case '+': case '?': throw RegexError{"Nothing to repeat"};
            case '\\': {
                ++p_;
                auto n = make(Node::Class);
                n->ranges = escape();
                return n;
            }
            default: {
                auto n = make(Node::Class);
                const char32_t cp = nextCodePoint(p_, end_);
                addChar(n->ranges, cp, cp);
                return n;
            }
        }
    }
    void addChar(std::vector<Range>& r, char32_t a, char32_t b) {
        r.push_back({a, b});
        if (cs_) return;
        for (char32_t c = std::max<char32_t>(a, 'A'); c <= std::min<char32_t>(b, 'Z'); ++c) r.push_back({c + 32, c + 32});
        for (char32_t c = std::max<char32_t>(a, 'a'); c <= std::min<char32_t>(b, 'z'); ++c) r.push_back({c - 32, c - 32});
        if (a == b && a >= 0x80) {
            // Matched against both the original and the folded name, so the folded form is the one that matters.
            const char32_t one[] = {a};
            std::wstring w;
            if (sizeof(wchar_t) == 4 || one[0] < 0x10000) w += static_cast<wchar_t>(one[0]);
            const std::string f = foldText(toUtf8(w));
            const char* q = f.data();
            if (!f.empty()) { const char32_t fc = nextCodePoint(q, f.data() + f.size()); if (q == f.data() + f.size()) r.push_back({fc, fc}); }
        }
    }
    static std::vector<Range> shorthand(char c) {
        switch (c) {
            case 'd': return {{'0', '9'}};
            case 'w': return {{'0', '9'}, {'A', 'Z'}, {'_', '_'}, {'a', 'z'}, {0xC0, 0x24F}, {0x370, 0x1FFF}, {0x3040, 0xD7FF}};
            case 's': return {{'\t', '\r'}, {' ', ' '}, {0xA0, 0xA0}};
            default: return {};
        }
    }
    std::vector<Range> escape() {
        if (p_ == end_) throw RegexError{"Pattern ends with '\\'"};
        const char c = *p_;
        if (c == 'd' || c == 'w' || c == 's') { ++p_; return shorthand(c); }
        if (c == 'D' || c == 'W' || c == 'S') { ++p_; return negate(shorthand(static_cast<char>(c | 0x20))); }
        if (c >= '1' && c <= '9') throw RegexError{"Back-references are not supported"};
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '0') throw RegexError{std::string("Unknown escape '\\") + c + "'"};
        std::vector<Range> r;
        const char32_t cp = nextCodePoint(p_, end_);
        addChar(r, cp, cp);
        return r;
    }
    Ptr bracket() {
        ++p_;
        const bool neg = p_ != end_ && *p_ == '^';
        if (neg) ++p_;
        auto n = make(Node::Class);
        bool first = true;
        for (;; first = false) {
            if (p_ == end_) throw RegexError{"Missing ']'"};
            if (*p_ == ']' && !first) { ++p_; break; }
            std::vector<Range> item;
            char32_t lo;
            if (*p_ == '\\') {
                ++p_;
                item = escape();
                if (item[0].first != item[0].second) { append(n->ranges, item); continue; }  // a shorthand such as \\d
                lo = item[0].first;
            } else {
                lo = nextCodePoint(p_, end_);
            }
            char32_t hi = lo;
            if (end_ - p_ >= 2 && *p_ == '-' && p_[1] != ']') {
                ++p_;
                if (*p_ == '\\') { ++p_; const auto e = escape(); if (e.empty() || e[0].first != e[0].second) throw RegexError{"Invalid range in [...]"}; hi = e[0].first; }
                else hi = nextCodePoint(p_, end_);
                if (hi < lo) throw RegexError{"Invalid range in [...]"};
            }
            addChar(n->ranges, lo, hi);
        }
        if (neg) n->ranges = negate(std::move(n->ranges));
        normalise(n->ranges);
        if (n->ranges.empty()) throw RegexError{"Empty character class"};
        return n;
    }
    static void append(std::vector<Range>& a, const std::vector<Range>& b) { a.insert(a.end(), b.begin(), b.end()); }

    // ---- code generation ----
    std::uint16_t emit(Regex::Inst i) {
        if (re_.prog_.size() >= lim_.maxProgram) throw RegexError{"Pattern is too complex"};
        re_.prog_.push_back(i);
        return static_cast<std::uint16_t>(re_.prog_.size() - 1);
    }
    std::uint16_t here() const { return static_cast<std::uint16_t>(re_.prog_.size()); }
    std::uint16_t byteSet(int lo, int hi) {
        std::bitset<256> s;
        for (int b = lo; b <= hi; ++b) s.set(static_cast<std::size_t>(b));
        return internSet(s);
    }
    std::uint16_t internSet(const std::bitset<256>& s) {
        const auto it = std::find(re_.sets_.begin(), re_.sets_.end(), s);
        if (it != re_.sets_.end()) return static_cast<std::uint16_t>(it - re_.sets_.begin());
        re_.sets_.push_back(s);
        return static_cast<std::uint16_t>(re_.sets_.size() - 1);
    }

    using ByteSeq = std::vector<std::pair<int, int>>;
    // Splits a code point range into UTF-8 byte-range sequences (the classic utf8-ranges algorithm).
    static void utf8Ranges(char32_t lo, char32_t hi, std::vector<ByteSeq>& out) {
        static constexpr char32_t limits[] = {0x7F, 0x7FF, 0xFFFF, 0x10FFFF};
        for (char32_t l : limits)
            if (lo <= l && hi > l) { utf8Ranges(lo, l, out); utf8Ranges(l + 1, hi, out); return; }
        if (hi < 0x80) { out.push_back({{static_cast<int>(lo), static_cast<int>(hi)}}); return; }
        const int n = hi < 0x800 ? 2 : hi < 0x10000 ? 3 : 4;
        for (int i = 1; i < n; ++i) {
            const char32_t m = (1u << (6 * i)) - 1;
            if ((lo & ~m) != (hi & ~m)) {
                if ((lo & m) != 0) { utf8Ranges(lo, lo | m, out); utf8Ranges((lo | m) + 1, hi, out); return; }
                if ((hi & m) != m) { utf8Ranges(lo, (hi & ~m) - 1, out); utf8Ranges(hi & ~m, hi, out); return; }
            }
        }
        auto enc = [n](char32_t c) {
            std::vector<int> b(static_cast<std::size_t>(n));
            for (int i = n - 1; i > 0; --i) { b[static_cast<std::size_t>(i)] = 0x80 | static_cast<int>(c & 0x3F); c >>= 6; }
            b[0] = (n == 2 ? 0xC0 : n == 3 ? 0xE0 : 0xF0) | static_cast<int>(c);
            return b;
        };
        const auto a = enc(lo), b = enc(hi);
        ByteSeq s;
        for (int i = 0; i < n; ++i) s.push_back({a[static_cast<std::size_t>(i)], b[static_cast<std::size_t>(i)]});
        out.push_back(std::move(s));
    }
    void emitClass(const std::vector<Range>& ranges) {
        std::vector<Range> norm = ranges;
        normalise(norm);
        std::bitset<256> ascii;
        std::vector<ByteSeq> seqs;
        for (const auto& r : norm) {
            std::vector<ByteSeq> part;
            utf8Ranges(r.first, std::min(r.second, kMaxCp), part);
            for (auto& s : part) {
                if (s.size() == 1) for (int b = s[0].first; b <= s[0].second; ++b) ascii.set(static_cast<std::size_t>(b));
                else seqs.push_back(std::move(s));
            }
        }
        const std::size_t total = seqs.size() + (ascii.any() ? 1 : 0);
        std::vector<std::uint16_t> exits;
        std::size_t done = 0;
        auto branch = [&](auto&& body) {
            const bool last = ++done == total;
            std::uint16_t split = 0;
            if (!last) { split = emit({Regex::Op::Split}); re_.prog_[split].x = here(); }
            body();
            if (!last) { exits.push_back(emit({Regex::Op::Jump})); re_.prog_[split].y = here(); }
        };
        if (ascii.any()) branch([&] { Regex::Inst i{Regex::Op::Byte}; i.set = internSet(ascii); emit(i); });
        for (const auto& s : seqs) branch([&] { for (const auto& [lo, hi] : s) { Regex::Inst i{Regex::Op::Byte}; i.set = byteSet(lo, hi); emit(i); } });
        for (auto e : exits) re_.prog_[e].x = here();
    }
    void emitNode(const Node& n) {
        switch (n.kind) {
            case Node::Empty: break;
            case Node::Class: emitClass(n.ranges); break;
            case Node::Cat: for (const auto& k : n.kids) emitNode(*k); break;
            case Node::Bol: emit({Regex::Op::Bol}); break;
            case Node::Eol: emit({Regex::Op::Eol}); break;
            case Node::Alt: {
                std::vector<std::uint16_t> exits;
                for (std::size_t i = 0; i < n.kids.size(); ++i) {
                    if (i + 1 == n.kids.size()) { emitNode(*n.kids[i]); break; }
                    const auto s = emit({Regex::Op::Split});
                    re_.prog_[s].x = here();
                    emitNode(*n.kids[i]);
                    exits.push_back(emit({Regex::Op::Jump}));
                    re_.prog_[s].y = here();
                }
                for (auto e : exits) re_.prog_[e].x = here();
                break;
            }
            case Node::Repeat: {
                for (int i = 0; i < n.min; ++i) emitNode(*n.kids[0]);
                if (n.max < 0) {
                    const auto s = emit({Regex::Op::Split});
                    re_.prog_[s].x = here();
                    emitNode(*n.kids[0]);
                    Regex::Inst j{Regex::Op::Jump};
                    j.x = s;
                    emit(j);
                    re_.prog_[s].y = here();
                } else {
                    std::vector<std::uint16_t> splits;
                    for (int i = n.min; i < n.max; ++i) {
                        splits.push_back(emit({Regex::Op::Split}));
                        re_.prog_[splits.back()].x = here();
                        emitNode(*n.kids[0]);
                    }
                    for (auto s : splits) re_.prog_[s].y = here();
                }
                break;
            }
        }
    }

    const char* p_;
    const char* end_;
    bool cs_;
    Regex::Limits lim_;
    Regex re_;
};

std::optional<Regex> Regex::compile(std::string_view pattern, bool cs, std::string* error) { return compile(pattern, cs, error, Limits{}); }

std::optional<Regex> Regex::compile(std::string_view pattern, bool cs, std::string* error, Limits limits) {
    try {
        if (pattern.empty()) throw RegexError{"Empty pattern"};
        if (pattern.size() > limits.maxPattern) throw RegexError{"Pattern is too long"};
        return RegexCompiler(pattern, cs, limits).compile();
    } catch (const RegexError& e) {
        if (error) *error = e.message;
        return std::nullopt;
    }
}

Regex::Matcher::Matcher(const Regex& re) : re_(&re), mark_(re.prog_.size(), 0) {}

// Expands epsilon transitions. Eol instructions stay in the set so end-of-text can be decided later.
void Regex::Matcher::closure(std::vector<std::uint16_t>& set, bool atStart, bool atEnd) {
    ++markGen_;
    std::vector<std::uint16_t> stack(set.rbegin(), set.rend()), out;
    while (!stack.empty()) {
        const auto pc = stack.back();
        stack.pop_back();
        if (mark_[pc] == markGen_) continue;
        mark_[pc] = markGen_;
        const Inst& i = re_->prog_[pc];
        switch (i.op) {
            case Op::Split: stack.push_back(i.y); stack.push_back(i.x); break;
            case Op::Jump: stack.push_back(i.x); break;
            case Op::Bol: if (atStart) stack.push_back(static_cast<std::uint16_t>(pc + 1)); break;
            case Op::Eol: if (atEnd) stack.push_back(static_cast<std::uint16_t>(pc + 1)); else out.push_back(pc); break;
            case Op::Byte: case Op::Match: out.push_back(pc); break;
        }
    }
    std::sort(out.begin(), out.end());
    set = std::move(out);
}

void Regex::Matcher::reset(Cache& c) { c.states.clear(); c.ids.clear(); c.start = -1; }

std::int32_t Regex::Matcher::intern(Cache& c, std::vector<std::uint16_t> set) {
    const auto it = c.ids.find(set);
    if (it != c.ids.end()) return it->second;
    auto s = std::make_unique<State>();
    std::fill(std::begin(s->next), std::end(s->next), -1);
    for (auto pc : set) if (re_->prog_[pc].op == Op::Match) s->accepting = true;
    auto atEnd = set;
    closure(atEnd, false, true);
    for (auto pc : atEnd) if (re_->prog_[pc].op == Op::Match) s->acceptingAtEnd = true;
    s->nfa = set;
    const auto id = static_cast<std::int32_t>(c.states.size());
    c.states.push_back(std::move(s));
    c.ids.emplace(std::move(set), id);
    return id;
}

std::int32_t Regex::Matcher::startState(Cache& c) {
    if (c.start < 0) {
        std::vector<std::uint16_t> set{0};
        closure(set, true, false);
        c.start = intern(c, std::move(set));
    }
    return c.start;
}

std::int32_t Regex::Matcher::step(Cache& c, std::int32_t s, unsigned char b, bool unanchored) {
    std::vector<std::uint16_t> next;
    for (auto pc : c.states[static_cast<std::size_t>(s)]->nfa) {
        const Inst& i = re_->prog_[pc];
        if (i.op == Op::Byte && re_->sets_[i.set].test(b)) next.push_back(static_cast<std::uint16_t>(pc + 1));
    }
    if (unanchored) next.push_back(0);  // a new match attempt may start at every byte
    closure(next, false, false);
    if (c.states.size() >= kMaxDfaStates) { reset(c); return intern(c, std::move(next)); }  // bounded memory: drop and rebuild
    const auto id = intern(c, std::move(next));
    c.states[static_cast<std::size_t>(s)]->next[b] = id;
    return id;
}

bool Regex::Matcher::matches(std::string_view text) {
    std::int32_t s = startState(search_);
    for (const char ch : text) {
        const State& st = *search_.states[static_cast<std::size_t>(s)];
        if (st.accepting) return true;
        const auto b = static_cast<unsigned char>(ch);
        s = st.next[b] >= 0 ? st.next[b] : step(search_, s, b, true);
    }
    const State& st = *search_.states[static_cast<std::size_t>(s)];
    return st.accepting || st.acceptingAtEnd;
}

std::optional<std::pair<std::size_t, std::size_t>> Regex::Matcher::find(std::string_view text, std::size_t from) {
    for (std::size_t at = from; at <= text.size(); ++at) {
        std::int32_t s;
        if (at == 0) {
            s = startState(anchored_);
        } else {
            std::vector<std::uint16_t> set{0};
            closure(set, false, false);
            s = intern(anchored_, std::move(set));
        }
        std::optional<std::size_t> best;
        std::size_t i = at;
        for (;; ++i) {
            const State& st = *anchored_.states[static_cast<std::size_t>(s)];
            if (st.accepting || (i == text.size() && st.acceptingAtEnd)) best = i - at;
            if (i == text.size() || st.nfa.empty()) break;
            const auto b = static_cast<unsigned char>(text[i]);
            s = st.next[b] >= 0 ? st.next[b] : step(anchored_, s, b, false);
        }
        if (best && *best > 0) return std::make_pair(at, *best);
    }
    return std::nullopt;
}

}  // namespace a2
