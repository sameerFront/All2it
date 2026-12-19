#pragma once
#include <atomic>
#include <string>

#include "indexing/filesystem_scanner.h"

namespace a2 {

// Scans a drive through the MFT. If this process is not elevated, the separate All2itHelper.exe is started through the
// normal UAC prompt; it reads the MFT, streams names back over a private pipe and exits. The app itself never elevates.
//
// The MFT lists files regardless of permissions, so folders the current user cannot list are detected here and their
// contents are dropped before they reach the index.
struct FastScanResult { bool ok = false; bool declined = false; std::string error; ScanStats stats; };
FastScanResult fastScan(const std::string& drive, std::uint64_t rootId, const ScanOptions& options, const RecordSink& sink);

// Entry point of the elevated helper: `drive` such as "C:", `pipe` the name created by fastScan().
int runMftHelper(const std::string& drive, const std::string& pipe);

}  // namespace a2
