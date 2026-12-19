#pragma once
#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "common/thread_pool.h"
#include "core/search.h"

namespace a2::analysis {

// File-intelligence tools. They read the name index (and, where needed, the files) on their own thread and stay
// completely outside the search path. `scope` limits them to one folder or drive; empty means everywhere.
using Cancel = const std::atomic<bool>&;
using Progress = std::function<void(int percent, const std::string& step)>;

struct Item {
    std::string path;
    std::uint64_t size = 0;
    Seconds32 modified = 0;
    std::uint64_t files = 0;  // DiskUsage, Categories: number of files inside
    bool folder = false;
};
struct Group {
    std::string title;
    std::uint64_t wasted = 0;  // duplicates: bytes that deleting all but one would free
    std::vector<Item> items;
};

std::vector<Item> diskUsage(const FileIndex& ix, const std::string& folder);       // direct children, largest first, folders with everything below
std::vector<Item> categories(const FileIndex& ix, const std::string& scope);       // one item per kind; path holds the kind name
std::vector<Item> largeFiles(const FileIndex& ix, const std::string& scope, std::uint64_t minBytes, std::size_t max, ParallelRunner& run);
std::vector<Item> oldFiles(const FileIndex& ix, const std::string& scope, Seconds32 before, std::size_t max, ParallelRunner& run);
// Folders that contain no files at any depth. Each candidate is confirmed on disk, because a folder the user may not
// list looks empty in the index.
std::vector<Item> emptyFolders(const FileIndex& ix, const std::string& scope, std::size_t max, Cancel cancel, const Progress& progress);
// Same size, then same head and tail, then same SHA-256 of the whole file. Hard links to one file are not duplicates.
std::vector<Group> duplicates(const FileIndex& ix, const std::string& scope, std::uint64_t minBytes, Cancel cancel, const Progress& progress);
// Names that differ only in copy marks, version numbers or dates: "Report (1).docx", "Report_final v2.docx".
std::vector<Group> similarNames(const FileIndex& ix, const std::string& scope, std::size_t maxGroups, Cancel cancel);
// Pictures that look alike. `picture` returns a 9x8 greyscale thumbnail (72 bytes) or an empty vector.
using Thumbnail = std::function<std::vector<unsigned char>(const std::string& path)>;
std::vector<Group> similarPictures(const FileIndex& ix, const std::string& scope, std::size_t maxPictures, const Thumbnail& picture, Cancel cancel, const Progress& progress);

std::string normalisedStem(std::string_view fileName);  // exposed for tests
std::uint64_t differenceHash(const std::vector<unsigned char>& grey9x8);

}  // namespace a2::analysis
