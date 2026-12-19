# Baseline before the cross-platform work (2026-12-19)

Git tag: `baseline-windows`. The code had no version control before; that tag is the rollback point.

- **Works:** indexing (file-id scan, change journal, fallback watcher), search, content search, file operations, tools, main window, quick search, settings. Details: [IMPLEMENTATION_STATUS.md](../IMPLEMENTATION_STATUS.md).
- **Architecture:** C++20 engine without Qt, Qt 6 Widgets interface, separate worker and helper processes. About 16,600 lines.
- **Build:** release build without warnings at `/W4`. Debug, clang-tidy and `/analyze` not run yet.
- **Tests:** unit 55, integration 27 plus 1 skipped (administrator rights), application and content 31, interface 23; all passing.
- **Bug found while checking:** the result list lost its selection when the index was renumbered. Fixed for beta 1.
- **Performance:** [PERFORMANCE.md](PERFORMANCE.md). **Limitations:** [KNOWN_ISSUES.md](KNOWN_ISSUES.md).
- **Dependencies:** Qt 6.8.3 (LGPL), GoogleTest (tests only), Windows SDK, SQLite from Windows.
- **Migration risks:** paths use `\` throughout the engine; scanner, journal, worker, shell and file operations call Win32 directly. The interface is Qt Widgets and portable, so it stays; a move to QML would be a rewrite without a benefit to users. The index format and settings file do not change.
