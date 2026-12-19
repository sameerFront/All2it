#pragma once
#include <QString>

#include <atomic>
#include <functional>
#include <vector>

#include "core/file_index.h"

namespace a2 {

struct ExportOptions { enum class Format { Csv, Txt } format = Format::Csv; };
// Writes rows in the given order, reading the index in short sections so searching continues meanwhile.
// Returns an empty string on success. The target file appears only when it is complete.
QString exportResults(const FileIndex& index, const std::vector<EntryRef>& refs, std::uint64_t epoch, const QString& file, ExportOptions options, const std::atomic<bool>* cancel = nullptr,
                      const std::function<void(int)>& progress = {});

}  // namespace a2
