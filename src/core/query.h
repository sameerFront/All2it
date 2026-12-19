#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "common/types.h"
#include "core/kinds.h"

namespace a2 {

inline constexpr std::uint16_t kAbout = 2;  // QueryNode::mask of a Content node that asks for a similar meaning

struct QueryNode {
    enum class Type {
        All, And, Or, Not,
        Name,       // text: substring of the name
        Wildcard,   // text: pattern with * and ?, matches the whole name
        Path,       // text: substring of the full path (may contain '\')
        Regex,      // text: pattern, searched in the name
        Ext,        // list: extensions without dot
        KindIs,     // kind
        Size,       // [lo, hi] bytes, files only
        Time,       // [lo, hi] seconds, on `timeField`
        Attribute,  // attributes must include `mask`
        File, Folder,
        Under,      // text: folder path; everything below it
        Content,    // text: words (mask 0) or phrase (mask 1), answered by the content index
    };
    enum class TimeField { Modified, Created, Accessed };

    Type type = Type::All;
    std::vector<std::unique_ptr<QueryNode>> kids;
    std::string text;
    std::vector<std::string> list;
    Kind kind = Kind::Other;
    TimeField timeField = TimeField::Modified;
    std::uint64_t lo = 0, hi = ~0ULL;
    std::uint16_t mask = 0;
    bool caseSensitive = false;
};
using QueryPtr = std::unique_ptr<QueryNode>;
QueryPtr cloneQuery(const QueryNode& n);

struct QueryDiagnostic {
    std::size_t position = 0, length = 0;
    std::string message;
};

struct ParsedQuery {
    QueryPtr root;                             // never null; terms with errors are left out
    std::vector<QueryDiagnostic> diagnostics;  // empty when everything was understood
    std::vector<std::string> highlightNames;   // folded text fragments for highlighting name matches
    std::vector<std::string> highlightPaths;
    std::vector<std::string> regexes;
    std::vector<std::string> contentTerms;
    bool usesContent() const { return !contentTerms.empty(); }
};

struct ParseOptions {
    Seconds32 now = 0;         // 0: current time. Fixed in tests so relative dates are reproducible.
    bool regexMode = false;    // the whole input is one regular expression
    bool caseSensitive = false;
    bool matchPath = false;    // plain words also match the path
    bool contentMode = false;  // plain words search document contents instead of names
};

// Grammar (docs/QUERY_SYNTAX.md):
//   or      := and { ("OR" | "|") and }
//   and     := unary { ["AND" | "&"] unary }
//   unary   := ("NOT" | "!") unary | primary
//   primary := "(" or ")" | field ":" value | "quoted text" | word
// Accepts any input without throwing; nesting, length and term count are limited.
ParsedQuery parseQuery(std::string_view text, const ParseOptions& options = {});

}  // namespace a2
