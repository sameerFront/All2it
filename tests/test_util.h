#pragma once
#include <windows.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <string>
#include <thread>

#include "common/thread_pool.h"
#include "common/unicode.h"
#include "core/search.h"

namespace a2::test {

// Fresh directory under the system temp folder, removed at the end of the test.
class TempDir {
public:
    TempDir() {
        static int n = 0;
        path_ = std::filesystem::temp_directory_path() / (L"a2test_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(n++) + L"_" + std::to_wstring(GetTickCount64()));
        std::filesystem::create_directories(path_);
        path_ = std::filesystem::canonical(path_);
    }
    ~TempDir() { std::error_code ec; std::filesystem::remove_all(path_, ec); }
    const std::filesystem::path& path() const { return path_; }
    std::filesystem::path operator/(const std::wstring& s) const { return path_ / s; }
    std::string utf8() const { return toUtf8(path_.wstring()); }

private:
    std::filesystem::path path_;
};

inline void writeFile(const std::filesystem::path& p, std::string_view text = "x") {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

inline bool eventually(const std::function<bool()>& f, std::chrono::milliseconds limit = std::chrono::seconds(15)) {
    const auto end = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < end) {
        if (f()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return f();
}

inline ParallelRunner& runner() { static ParallelRunner r(3); return r; }

inline std::vector<std::string> names(const FileIndex& ix, std::string_view query, SearchOptions o = {}, ParseOptions po = {}) {
    const auto q = parseQuery(query, po);
    const auto r = executeSearch(ix, *q.root, o, runner());
    const auto l = ix.read();
    std::vector<std::string> v;
    for (auto e : r.refs) v.emplace_back(ix.name(e));
    return v;
}
inline std::set<std::string> nameSet(const FileIndex& ix, std::string_view query, ParseOptions po = {}) {
    const auto v = names(ix, query, {}, po);
    return {v.begin(), v.end()};
}
using Set = std::set<std::string>;

// Small hand-made index on volume "C:".
class Tree {
public:
    Tree() {
        auto w = ix.write();
        VolumeInfo v;
        v.key = "test"; v.rootId = 1; v.root = "C:";
        vol = w.addVolume(v);
        FileRecord r;
        r.id = 1; r.name = "C:"; r.attributes = attr::Directory;
        w.upsert(vol, r);
    }
    std::uint64_t dir(std::uint64_t parent, std::string_view name, std::uint16_t extra = 0) { return add(parent, name, 0, 0, static_cast<std::uint16_t>(attr::Directory | extra)); }
    std::uint64_t file(std::uint64_t parent, std::string_view name, std::uint64_t size = 10, Seconds32 modified = 1'700'000'000, std::uint16_t attributes = attr::Archive) { return add(parent, name, size, modified, attributes); }
    FileIndex ix;
    std::uint8_t vol = 0;

private:
    std::uint64_t add(std::uint64_t parent, std::string_view name, std::uint64_t size, Seconds32 modified, std::uint16_t a) {
        FileRecord r;
        r.id = ++next; r.parentId = parent; r.name = name; r.size = size; r.modified = modified; r.created = modified; r.accessed = modified; r.attributes = a;
        ix.write().upsert(vol, r);
        return r.id;
    }
    std::uint64_t next = 100;
};

}  // namespace a2::test
