# Implementation status (2026-12-19)

Read this first in the next session. Not a finished release: see "Remaining".

## Build and test
- Build: `scripts\dev.cmd cmake --preset release`, then `scripts\dev.cmd cmake --build --preset release`
- Programs: `build\release\bin` (All2it.exe, All2itWorker.exe, All2itHelper.exe, a2cli.exe, a2bench.exe)
- Tests: `scripts\dev.cmd ctest --preset release`, or run a2_unit_tests, a2_integration_tests, a2_app_tests, a2_ui_tests in that folder
- Needs `third_party/qt` (Qt 6.8.3 qtbase + qtpdf, msvc2022_64) and `third_party/googletest` (1.17.0); both git-ignored

## Implemented
- Phase 0: feasibility experiments in `spikes/`
- Phase 1: index, query parser, linear-time regex, SIMD search, snapshots, USN tracking without admin, recovery, fallback scan/watch
- Phase 2/3: main window, themes, filters, sidebar, saved searches, history, favorites, hotkey, quick search, command palette, tray, portable mode, export
- Phase 4: open/reveal/copy/move/rename/recycle/properties, bulk rename with preview and rollback, sandboxed preview
- Phase 5: content index (Windows SQLite FTS5), sandboxed worker, TXT/code/PDF/DOCX/XLSX/PPTX, optional OCR
- Phase 7: disk usage, file types, large, old, empty, duplicates, similar names and pictures

## Decisions
- Unprivileged USN records have blank names, so files are looked up by id (OpenFileById). The journal is the write-ahead log.
- MFT access needs admin: separate All2itHelper.exe through UAC, only on request. Folders the user cannot list are dropped.
- MFT record layout is not a published contract: any anomaly falls back to the directory scan.
- ReFS/FAT/network: path-based ids, ReadDirectoryChangesW, full rescan at each start.

## Measurements (i7-14700HX, 16 GB, NVMe; raw tables in build/results, not kept in git)
- Word queries on 2.95 M real files: p95 3 to 5 ms; one letter: 69 ms
- Synthetic: 1 M "report" p95 5.1 ms, 5 M 23.9 ms, 10 M 47.1 ms; one letter 28 / 148 / 263 ms (over the 50 ms target above 1 M)
- Index memory 77 to 84 bytes per entry; app 258 MB private for 2.95 M entries (target was 250 MB), snapshot 191 MB
- First scan of both drives: 15 s, or 36 to 50 s (99 s once) while other programs were busy. Saved index loads in 0.6 s
- Idle CPU 0.1 to 0.4 % of one core, no disk I/O

## Remaining
1. MFT fast scan has never run on a real volume (needs admin): run a2_integration_tests elevated, test MftElevated
2. Start-up spends about 2 s before the index loads; cause unknown
3. Installer (NSIS), packaged release, licenses folder (the About page already refers to it)
4. docs/: ARCHITECTURE, PERFORMANCE, SECURITY, QUERY_SYNTAX, ROADMAP, ADRs; README and LICENSE
5. Comparison with Everything (a2bench can export the dataset as .efu)
6. Debug build, clang-tidy and MSVC /analyze runs
7. Untested: HDD, exFAT/ReFS, real USB removal (only a substituted drive), disk full, display scaling above 100 %, hours-long runs, Windows 10
8. The real window, tray, hotkey and file dialogs were not tried by hand; only off-screen UI tests and a background run
9. Not implemented: local semantic search, code signing
