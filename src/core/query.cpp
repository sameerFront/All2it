#include "core/query.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <ctime>
#include <optional>

#include "common/path.h"
#include "common/unicode.h"
#include "core/regex.h"

namespace a2 {
namespace {
constexpr std::size_t kMaxQueryLength = 4096, kMaxTerms = 256;
constexpr int kMaxDepth = 64;
using Type = QueryNode::Type;

QueryPtr node(Type t) {
    auto n = std::make_unique<QueryNode>();
    n->type = t;
    return n;
}

std::tm localTime(std::time_t t) {
    std::tm r{};
#ifdef _WIN32
    localtime_s(&r, &t);
#else
    localtime_r(&t, &r);
#endif
    return r;
}
std::int64_t dayStart(int year, int month, int day) {  // local midnight; out-of-range values are normalised by mktime
    std::tm t{};
    t.tm_year = year - 1900;
    t.tm_mon = month - 1;
    t.tm_mday = day;
    t.tm_isdst = -1;
    const auto r = std::mktime(&t);
    return r < 0 ? 0 : r;
}

struct Interval { std::int64_t lo = 0, hi = 0xFFFFFFFFLL; };  // inclusive seconds
using Range64 = std::pair<std::uint64_t, std::uint64_t>;

bool parseInt(std::string_view s, std::int64_t& v) {
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    return !s.empty() && r.ec == std::errc{} && r.ptr == s.data() + s.size();
}

// One date word: the whole period it names.
std::optional<Interval> period(std::string_view s, std::int64_t now) {
    const std::tm t = localTime(now);
    const int y = t.tm_year + 1900, m = t.tm_mon + 1, d = t.tm_mday;
    const int weekday = t.tm_wday;  // weeks start on Sunday
    auto days = [&](int from, int to) { return Interval{dayStart(y, m, d + from), dayStart(y, m, d + to) - 1}; };
    if (s == "today") return days(0, 1);
    if (s == "yesterday") return days(-1, 0);
    if (s == "thisweek" || s == "week") return days(-weekday, 7 - weekday);
    if (s == "lastweek") return days(-weekday - 7, -weekday);
    if (s == "thismonth" || s == "month") return Interval{dayStart(y, m, 1), dayStart(y, m + 1, 1) - 1};
    if (s == "lastmonth") return Interval{dayStart(y, m - 1, 1), dayStart(y, m, 1) - 1};
    if (s == "thisyear" || s == "year") return Interval{dayStart(y, 1, 1), dayStart(y + 1, 1, 1) - 1};
    if (s == "lastyear") return Interval{dayStart(y - 1, 1, 1), dayStart(y, 1, 1) - 1};

    // 30m 12h 7d 2w 6mo 1y: from that long ago until now
    std::size_t k = 0;
    while (k < s.size() && s[k] >= '0' && s[k] <= '9') ++k;
    std::int64_t n = 0;
    if (k > 0 && k < s.size() && k <= 5 && parseInt(s.substr(0, k), n)) {
        const std::string_view u = s.substr(k);
        const std::int64_t unit = u == "m" || u == "min" ? 60 : u == "h" ? 3600 : u == "d" ? 86400 : u == "w" ? 604800 : u == "mo" ? 2629800 : u == "y" ? 31557600 : 0;
        if (unit) return Interval{std::max<std::int64_t>(0, now - n * unit), now};
    }
    // 2024, 2024-05, 2024-05-17 (also with '/')
    std::int64_t part[3] = {0, 1, 1};
    int parts = 0;
    for (std::size_t at = 0; at <= s.size();) {
        std::size_t e = s.find_first_of("-/", at);
        if (e == std::string_view::npos) e = s.size();
        if (parts == 3 || !parseInt(s.substr(at, e - at), part[parts])) return std::nullopt;
        ++parts;
        at = e + 1;
    }
    if (part[0] < 1970 || part[0] > 2105 || part[1] < 1 || part[1] > 12 || part[2] < 1 || part[2] > 31) return std::nullopt;
    const int Y = static_cast<int>(part[0]), M = static_cast<int>(part[1]), D = static_cast<int>(part[2]);
    if (parts == 1) return Interval{dayStart(Y, 1, 1), dayStart(Y + 1, 1, 1) - 1};
    if (parts == 2) return Interval{dayStart(Y, M, 1), dayStart(Y, M + 1, 1) - 1};
    return Interval{dayStart(Y, M, D), dayStart(Y, M, D + 1) - 1};
}

std::optional<double> sizeNumber(std::string_view s, double& unit) {
    std::size_t k = 0;
    while (k < s.size() && ((s[k] >= '0' && s[k] <= '9') || s[k] == '.')) ++k;
    // Not from_chars: Apple's library lacks it for floating point. Not strtod: that depends on the user's decimal sign.
    double v = 0, scale = 0;
    for (const char c : s.substr(0, k)) {
        if (c == '.') { if (scale != 0) return std::nullopt; scale = 1; continue; }
        v = v * 10 + (c - '0');
        scale *= 10;
    }
    if (k == 0 || s.substr(0, k) == ".") return std::nullopt;
    if (scale > 1) v /= scale;
    const std::string_view u = s.substr(k);
    unit = u.empty() || u == "b"    ? 1
           : u == "k" || u == "kb" ? 1024.0
           : u == "m" || u == "mb" ? 1048576.0
           : u == "g" || u == "gb" ? 1073741824.0
           : u == "t" || u == "tb" ? 1099511627776.0
                                   : 0;
    if (unit == 0 || !(v * unit < 9.2e18)) return std::nullopt;
    return v * unit;
}

// Shared shape of size and date values: "x", ">x", ">=x", "<x", "<=x", "a..b", "a..", "..b".
// `point` maps one value to the closed interval it covers.
template <class P> std::optional<Range64> rangeValue(std::string_view v, std::uint64_t max, P&& point) {
    if (const auto dots = v.find(".."); dots != std::string_view::npos) {
        Range64 r{0, max};
        if (dots > 0) {
            const auto a = point(v.substr(0, dots));
            if (!a) return std::nullopt;
            r.first = a->first;
        }
        if (dots + 2 < v.size()) {
            const auto b = point(v.substr(dots + 2));
            if (!b) return std::nullopt;
            r.second = b->second;
        }
        if (v.size() == 2 || r.first > r.second) return std::nullopt;
        return r;
    }
    const bool gt = v.starts_with('>'), lt = v.starts_with('<');
    const bool eq = (gt || lt) && v.size() > 1 && v[1] == '=';
    const auto p = point(v.substr(static_cast<std::size_t>(gt || lt) + static_cast<std::size_t>(eq)));
    if (!p) return std::nullopt;
    constexpr Range64 nothing{1, 0};
    if (gt) return eq ? Range64{p->first, max} : p->second >= max ? nothing : Range64{p->second + 1, max};
    if (lt) return eq ? Range64{0, p->second} : p->first == 0 ? nothing : Range64{0, p->first - 1};
    return p;
}

class Parser {
public:
    Parser(std::string_view s, const ParseOptions& o, ParsedQuery& out) : s_(s), o_(o), out_(out), now_(o.now ? o.now : std::time(nullptr)) {}

    QueryPtr parse() {
        auto n = parseOr(0);
        skip();
        while (at_ < s_.size()) {  // stray ')'
            warn(at_, 1, "Unmatched ')'");
            ++at_;
            n = join(Type::And, std::move(n), parseOr(0));
            skip();
        }
        return n ? std::move(n) : node(Type::All);
    }

private:
    struct Token { std::string text; bool quoted = false; };

    void warn(std::size_t pos, std::size_t len, std::string m) {
        if (out_.diagnostics.size() < 16) out_.diagnostics.push_back({pos, len, std::move(m)});
    }
    static bool space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
    void skip() { while (at_ < s_.size() && space(s_[at_])) ++at_; }

    static QueryPtr join(Type t, QueryPtr a, QueryPtr b) {
        if (!a) return b;
        if (!b) return a;
        if (a->type == t) {
            a->kids.push_back(std::move(b));
            return a;
        }
        auto n = node(t);
        n->kids.push_back(std::move(a));
        n->kids.push_back(std::move(b));
        return n;
    }

    // Operators are whole upper-case words (so "and" stays searchable) or single symbols.
    bool accept(std::string_view word, char symbol) {
        skip();
        if (at_ < s_.size() && s_[at_] == symbol) { ++at_; return true; }
        if (s_.substr(at_, word.size()) != word) return false;
        const std::size_t e = at_ + word.size();
        if (e < s_.size() && !space(s_[e]) && s_[e] != '(' && s_[e] != ')') return false;
        at_ = e;
        return true;
    }
    bool atOr() {
        const std::size_t save = at_;
        const bool r = accept("OR", '|');
        at_ = save;
        return r;
    }

    QueryPtr parseOr(int depth) {
        auto n = parseAnd(depth);
        while (accept("OR", '|')) {
            auto r = parseAnd(depth);
            if (!n || !r) warn(at_ ? at_ - 1 : 0, 1, "OR needs a term on both sides");
            n = join(Type::Or, std::move(n), std::move(r));
        }
        return n;
    }
    QueryPtr parseAnd(int depth) {
        QueryPtr n;
        for (;;) {
            accept("AND", '&');
            skip();
            if (at_ >= s_.size() || s_[at_] == ')' || atOr()) return n;
            n = join(Type::And, std::move(n), parseUnary(depth));
        }
    }
    QueryPtr parseUnary(int depth) {
        bool negate = false, any = false;
        while (accept("NOT", '!')) { negate = !negate; any = true; }
        skip();
        if (any && (at_ >= s_.size() || s_[at_] == ')' || atOr())) {
            warn(at_, 1, "NOT needs a term");
            return nullptr;
        }
        const std::size_t hn = out_.highlightNames.size(), hp = out_.highlightPaths.size(), hr = out_.regexes.size();
        auto p = parsePrimary(depth);
        if (!negate || !p) return p;
        out_.highlightNames.resize(hn);  // excluded words never appear in results
        out_.highlightPaths.resize(hp);
        out_.regexes.resize(hr);
        auto n = node(Type::Not);
        n->kids.push_back(std::move(p));
        return n;
    }
    QueryPtr parsePrimary(int depth) {
        if (s_[at_] == '(') {
            const std::size_t open = at_++;
            if (depth >= kMaxDepth) {
                warn(open, 1, "Nested too deeply");
                at_ = s_.size();
                return nullptr;
            }
            auto n = parseOr(depth + 1);
            skip();
            if (at_ < s_.size() && s_[at_] == ')') ++at_;
            else warn(open, 1, "Missing ')'");
            return n;
        }
        if (++terms_ > kMaxTerms) {
            warn(at_, 1, "Too many terms");
            at_ = s_.size();
            return nullptr;
        }
        // field:value needs a known field name; "C:\x" and "note:1" stay plain text
        const std::size_t start = at_;
        std::size_t c = at_;
        while (c < s_.size() && ((s_[c] >= 'a' && s_[c] <= 'z') || (s_[c] >= 'A' && s_[c] <= 'Z'))) ++c;
        if (c > at_ + 1 && c < s_.size() && s_[c] == ':') {
            const std::string f = asciiLowered(s_.substr(at_, c - at_));
            if (knownField(f)) {
                at_ = c + 1;
                const Token v = readValue();
                return field(f, v, start);
            }
        }
        return plain(readValue());
    }

    // A value ends at white space, '|' or a closing parenthesis outside quotes. Quotes may start anywhere: path:"a b"\c
    Token readValue() {
        Token t;
        int parens = 0;
        while (at_ < s_.size()) {
            const char ch = s_[at_];
            if (ch == '"') {
                t.quoted = true;
                const std::size_t open = at_++;
                const std::size_t close = s_.find('"', at_);
                if (close == std::string_view::npos) {
                    warn(open, 1, "Missing closing quote");
                    t.text += s_.substr(at_);
                    at_ = s_.size();
                    break;
                }
                t.text += s_.substr(at_, close - at_);
                at_ = close + 1;
                continue;
            }
            if (space(ch) || ch == '|') break;
            if (ch == '(') ++parens;  // "name(1)" is one word
            if (ch == ')' && --parens < 0) break;
            t.text += ch;
            ++at_;
        }
        return t;
    }

    static bool knownField(std::string_view f) {
        static constexpr std::string_view k[] = {"name",    "file", "path",     "in", "folder", "under", "ext", "size",   "modified", "dm",   "date",    "created",
                                                 "dc",      "da",   "accessed", "is", "kind",   "type",  "attrib", "regex", "case",    "content", "about", "startwith", "endwith", "drive"};
        return std::find(std::begin(k), std::end(k), f) != std::end(k);
    }
    static bool hasWildcard(const Token& t) { return !t.quoted && t.text.find_first_of("*?") != std::string::npos; }

    QueryPtr nameTerm(const std::string& raw, bool cs) {
        if (raw.empty()) return nullptr;
        auto n = node(Type::Name);
        n->caseSensitive = cs;
        n->text = cs ? raw : foldText(raw);
        out_.highlightNames.push_back(foldText(raw));
        return n;
    }
    QueryPtr pathTerm(std::string raw, bool cs) {
        if (raw.empty()) return nullptr;
        std::replace_if(raw.begin(), raw.end(), isSeparator, kSep);
        auto n = node(Type::Path);
        n->caseSensitive = cs;
        n->text = cs ? raw : foldText(raw);
        out_.highlightPaths.push_back(foldText(raw));
        return n;
    }
    QueryPtr wildcardTerm(const std::string& raw, bool cs) {
        auto n = node(Type::Wildcard);
        n->caseSensitive = cs;
        n->text = cs ? raw : foldText(raw);
        std::string part;
        for (char ch : foldText(raw) + "*") {
            if (ch != '*' && ch != '?') { part += ch; continue; }
            if (!part.empty()) out_.highlightNames.push_back(part);
            part.clear();
        }
        return n;
    }
    QueryPtr contentTerm(const Token& t) {
        if (t.text.empty()) return nullptr;
        auto n = node(Type::Content);
        n->text = t.text;
        n->mask = t.quoted ? 1 : 0;  // quoted: exact phrase
        out_.contentTerms.push_back(t.text);
        return n;
    }
    QueryPtr plain(const Token& t) {
        if (o_.contentMode) return contentTerm(t);
        const bool cs = o_.caseSensitive;
        const bool separators = t.text.find('\\') != std::string::npos || ((!t.quoted || kSep == '/') && t.text.find('/') != std::string::npos);
        if (separators || o_.matchPath) return pathTerm(t.text, cs);
        return hasWildcard(t) ? wildcardTerm(t.text, cs) : nameTerm(t.text, cs);
    }

    QueryPtr field(const std::string& f, const Token& v, std::size_t start) {
        const std::string low = asciiLowered(v.text);
        auto bad = [&](const std::string& m) -> QueryPtr {
            warn(start, at_ - start, m);
            return nullptr;
        };
        if (v.text.empty()) return bad("'" + f + ":' needs a value");

        const bool cs = o_.caseSensitive;
        if (f == "name" || f == "file") return hasWildcard(v) ? wildcardTerm(v.text, cs) : nameTerm(v.text, cs);
        if (f == "case") return hasWildcard(v) ? wildcardTerm(v.text, true) : nameTerm(v.text, true);
        if (f == "startwith") return wildcardTerm(v.text + "*", cs);
        if (f == "endwith") return wildcardTerm("*" + v.text, cs);
        if (f == "path") return pathTerm(v.text, cs);
        if (f == "content") return contentTerm(v);
        if (f == "about") {
            auto n = contentTerm(v);
            n->mask = kAbout;
            return n;
        }
        if (f == "in" || f == "folder" || f == "under" || f == "drive") {
            auto n = node(Type::Under);
            n->text = v.text;
            std::replace_if(n->text.begin(), n->text.end(), isSeparator, kSep);
            if (kSep == '\\' && n->text.size() == 1) n->text += ':';
            while (n->text.size() > 1 && n->text.back() == kSep) n->text.pop_back();
            return n;
        }
        if (f == "ext") return extTerm(v, bad);
        if (f == "size") return sizeTerm(low, bad);
        if (f == "kind" || f == "type") {
            if (low == "file" || low == "files") return node(Type::File);
            const auto k = kindFromName(low);
            if (!k) return bad("Unknown kind. Use document, image, video, audio, archive, code, executable, font, data, file or folder");
            if (*k == Kind::Folder) return node(Type::Folder);
            auto n = node(Type::KindIs);
            n->kind = *k;
            return n;
        }
        if (f == "is" || f == "attrib") return attributeTerm(low, bad);
        if (f == "regex") {
            std::string err;
            if (!Regex::compile(v.text, cs, &err)) return bad("Invalid regular expression: " + err);
            auto n = node(Type::Regex);
            n->text = v.text;
            n->caseSensitive = cs;
            out_.regexes.push_back(v.text);
            return n;
        }
        return timeTerm(f, low, bad);
    }

    template <class B> QueryPtr extTerm(const Token& v, B& bad) {
        auto n = node(Type::Ext);
        std::string cur;
        for (char ch : foldText(v.text) + ";") {
            if (ch != ';' && ch != ',') {
                if (ch != '.' && ch != '*') cur += ch;
                continue;
            }
            if (!cur.empty()) n->list.push_back(std::move(cur));
            cur.clear();
        }
        if (n->list.empty()) return bad("ext: needs an extension, for example ext:pdf");
        return n;
    }
    template <class B> QueryPtr sizeTerm(const std::string& low, B& bad) {
        auto n = node(Type::Size);
        if (low == "empty") { n->lo = n->hi = 0; return n; }
        const auto r = rangeValue(low, ~0ULL, [](std::string_view s) -> std::optional<Range64> {
            double unit = 1;
            const auto x = sizeNumber(s, unit);
            if (!x) return std::nullopt;
            const auto b = static_cast<std::uint64_t>(std::llround(*x));
            return Range64{b, b};
        });
        if (!r) return bad("Size not understood. Try size:>100MB or size:1MB..5MB");
        n->lo = r->first;
        n->hi = r->second;
        // "size:2MB" means "shows as about 2 MB"; an exact byte count is rarely what anyone types
        if (low[0] != '<' && low[0] != '>' && low.find("..") == std::string::npos) {
            double unit = 1;
            sizeNumber(low, unit);
            const auto half = static_cast<std::uint64_t>(unit / 2);
            n->lo -= std::min(n->lo, half);
            n->hi += half;
        }
        return n;
    }
    template <class B> QueryPtr timeTerm(const std::string& f, const std::string& low, B& bad) {
        const auto r = rangeValue(low, 0xFFFFFFFFu, [this](std::string_view s) -> std::optional<Range64> {
            const auto i = period(s, now_);
            if (!i) return std::nullopt;
            return Range64{static_cast<std::uint64_t>(std::max<std::int64_t>(0, i->lo)), static_cast<std::uint64_t>(std::max<std::int64_t>(0, i->hi))};
        });
        if (!r) return bad("Date not understood. Try today, 7d, 2024-05 or 2024-01-01..2024-06-30");
        auto n = node(Type::Time);
        n->lo = std::max<std::uint64_t>(1, r->first);  // 0 means "unknown" and never matches
        n->hi = r->second;
        using TF = QueryNode::TimeField;
        n->timeField = f == "created" || f == "dc" ? TF::Created : f == "accessed" || f == "da" ? TF::Accessed : TF::Modified;
        return n;
    }
    template <class B> QueryPtr attributeTerm(const std::string& low, B& bad) {
        if (low == "file" || low == "files") return node(Type::File);
        if (low == "folder" || low == "folders" || low == "dir" || low == "d") return node(Type::Folder);
        struct A { std::string_view word, letter; std::uint16_t mask; };
        static constexpr A table[] = {{"hidden", "h", attr::Hidden},         {"system", "s", attr::System},       {"readonly", "r", attr::ReadOnly}, {"archive", "a", attr::Archive},
                                      {"compressed", "c", attr::Compressed}, {"encrypted", "e", attr::Encrypted}, {"link", "l", attr::Reparse},      {"offline", "o", attr::Offline}};
        for (const A& a : table)
            if (low == a.word || low == a.letter) {
                auto n = node(Type::Attribute);
                n->mask = a.mask;
                return n;
            }
        return bad("Unknown attribute. Use hidden, system, readonly, file, folder, compressed, encrypted or link");
    }

    std::string_view s_;
    const ParseOptions& o_;
    ParsedQuery& out_;
    std::size_t at_ = 0, terms_ = 0;
    std::int64_t now_;
};
}  // namespace

QueryPtr cloneQuery(const QueryNode& n) {
    auto c = node(n.type);
    c->text = n.text;
    c->list = n.list;
    c->kind = n.kind;
    c->timeField = n.timeField;
    c->lo = n.lo;
    c->hi = n.hi;
    c->mask = n.mask;
    c->caseSensitive = n.caseSensitive;
    for (const auto& k : n.kids) c->kids.push_back(cloneQuery(*k));
    return c;
}

ParsedQuery parseQuery(std::string_view text, const ParseOptions& options) {
    ParsedQuery out;
    if (text.size() > kMaxQueryLength) {
        out.diagnostics.push_back({kMaxQueryLength, text.size() - kMaxQueryLength, "Query is too long; the rest is ignored"});
        text = text.substr(0, kMaxQueryLength);
    }
    if (options.regexMode && !text.empty()) {
        std::string err;
        if (Regex::compile(text, options.caseSensitive, &err)) {
            out.root = node(Type::Regex);
            out.root->text = std::string(text);
            out.root->caseSensitive = options.caseSensitive;
            out.regexes.emplace_back(text);
        } else {
            out.diagnostics.push_back({0, text.size(), "Invalid regular expression: " + err});
            out.root = node(Type::All);
        }
        return out;
    }
    out.root = Parser(text, options, out).parse();
    return out;
}

}  // namespace a2
