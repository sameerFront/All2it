#pragma once
#include <filesystem>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

namespace a2::log {

enum class Level { Debug, Info, Warn, Error };

struct Field {
    std::string_view key;
    std::string value;
    Field(std::string_view k, std::string v) : key(k), value(std::move(v)) {}
    Field(std::string_view k, const char* v) : key(k), value(v) {}
    template <class N> requires std::is_arithmetic_v<N>
    Field(std::string_view k, N v) : key(k), value(std::to_string(v)) {}
};

// Local, size-capped log file (one rotation). Nothing is written before init().
// Rule: never pass file names, paths, query text or file contents as field values. Use error codes, counts and volume letters.
void init(const std::filesystem::path& file, Level minimum = Level::Info);
void shutdown();
void write(Level level, std::string_view event, std::initializer_list<Field> fields = {});

inline void info(std::string_view e, std::initializer_list<Field> f = {}) { write(Level::Info, e, f); }
inline void warn(std::string_view e, std::initializer_list<Field> f = {}) { write(Level::Warn, e, f); }
inline void error(std::string_view e, std::initializer_list<Field> f = {}) { write(Level::Error, e, f); }

}  // namespace a2::log
