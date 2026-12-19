#pragma once
#include <bitset>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace a2 {

// Small regular-expression engine with guaranteed linear-time matching (Thompson NFA run as a lazily built DFA).
// It exists so a user-typed pattern can never hang or exhaust the search path: there is no backtracking, the program
// size is capped at compile time, and the DFA state cache is capped at match time.
//
// Syntax: literals  .  [a-z] [^a-z]  \d \w \s \D \W \S  ( ) (?: )  |  * + ? {m} {m,} {m,n}  ^ $
// Back-references and look-around cannot be matched in linear time and are rejected with a message.
// Matching works on UTF-8 bytes; '.' and classes consume whole code points.
class Regex {
public:
    struct Limits { std::size_t maxPattern = 1024; std::size_t maxProgram = 4096; int maxDepth = 64; };

    static std::optional<Regex> compile(std::string_view pattern, bool caseSensitive, std::string* error);
    static std::optional<Regex> compile(std::string_view pattern, bool caseSensitive, std::string* error, Limits limits);

    // Longest ASCII run every match must contain, lower-cased; empty when there is none. Lets callers skip most texts cheaply.
    const std::string& requiredLiteral() const { return literal_; }

    // Per-thread mutable matching state. Cheap to create, grows to a fixed bound.
    class Matcher {
    public:
        explicit Matcher(const Regex& re);
        Matcher(Matcher&&) = default;
        Matcher(const Matcher&) = delete;
        bool matches(std::string_view text);                                                         // unanchored search
        std::optional<std::pair<std::size_t, std::size_t>> find(std::string_view text, std::size_t from = 0);  // leftmost-longest [pos,len]

    private:
        struct State { std::vector<std::uint16_t> nfa; bool accepting = false, acceptingAtEnd = false; std::int32_t next[256]; };
        struct Cache { std::vector<std::unique_ptr<State>> states; std::map<std::vector<std::uint16_t>, std::int32_t> ids; std::int32_t start = -1; };
        std::int32_t intern(Cache& c, std::vector<std::uint16_t> set);
        std::int32_t step(Cache& c, std::int32_t s, unsigned char b, bool unanchored);
        std::int32_t startState(Cache& c);
        void closure(std::vector<std::uint16_t>& set, bool atStart, bool atEnd);
        void reset(Cache& c);
        const Regex* re_;
        Cache search_, anchored_;
        std::vector<std::uint32_t> mark_;
        std::uint32_t markGen_ = 0;
    };

private:
    friend class RegexCompiler;
    enum class Op : std::uint8_t { Byte, Split, Jump, Bol, Eol, Match };
    struct Inst { Op op; std::uint16_t x = 0, y = 0; std::uint16_t set = 0; };
    std::vector<Inst> prog_;
    std::vector<std::bitset<256>> sets_;
    std::string literal_;
};

}  // namespace a2
