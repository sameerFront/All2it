#include "common/log.h"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <mutex>

namespace a2::log {
namespace {
constexpr std::uintmax_t kMaxBytes = 2u << 20;
std::mutex g_mutex;
std::ofstream g_out;
std::filesystem::path g_path;
std::uintmax_t g_size = 0;
Level g_min = Level::Info;

void openFile() {
    std::error_code ec;
    g_size = std::filesystem::exists(g_path, ec) ? std::filesystem::file_size(g_path, ec) : 0;
    g_out.open(g_path, std::ios::app | std::ios::binary);
}
}  // namespace

void init(const std::filesystem::path& file, Level minimum) {
    std::lock_guard l(g_mutex);
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    g_out.close();
    g_path = file;
    g_min = minimum;
    openFile();
}

void shutdown() {
    std::lock_guard l(g_mutex);
    g_out.close();
}

void write(Level level, std::string_view event, std::initializer_list<Field> fields) {
    if (level < g_min) return;
    static constexpr const char* names[] = {"DEBUG", "INFO", "WARN", "ERROR"};
    using namespace std::chrono;
    const auto now = floor<milliseconds>(system_clock::now());
    const auto midnight = floor<days>(now);
    const year_month_day d(midnight);
    const hh_mm_ss t(now - midnight);
    char head[64];
    std::snprintf(head, sizeof head, "%04d-%02u-%02uT%02d:%02d:%02d.%03dZ %s ", static_cast<int>(d.year()), static_cast<unsigned>(d.month()), static_cast<unsigned>(d.day()),
                  static_cast<int>(t.hours().count()), static_cast<int>(t.minutes().count()), static_cast<int>(t.seconds().count()), static_cast<int>(t.subseconds().count()), names[static_cast<int>(level)]);
    std::string line = head;
    line += event;
    for (const auto& f : fields) {
        line += ' ';
        line += f.key;
        line += '=';
        for (char c : f.value) line += (c == '\n' || c == '\r') ? ' ' : c;  // one event is always one line
    }
    line += '\n';

    std::lock_guard l(g_mutex);
    if (!g_out.is_open()) return;
    if (g_size + line.size() > kMaxBytes) {
        g_out.close();
        std::error_code ec;
        auto old = g_path;
        old += ".1";
        std::filesystem::rename(g_path, old, ec);
        openFile();
    }
    g_out << line;
    g_out.flush();
    g_size += line.size();
}

}  // namespace a2::log
