<p align="center"><img src="resources/icons/all2it.png" width="96" alt=""></p>
<h1 align="center">All2it</h1>
<p align="center">Find any file on your computer as fast as you can type. Everything stays on your computer.</p>

![Search results](docs/images/results_dark.png)

> **Beta.** All2it is early software. It never changes files unless you ask it to, but expect rough edges. See [known issues](docs/KNOWN_ISSUES.md).

## Download

Get it from the [releases page](https://github.com/sameerFront/All2it/releases).

| System | Package |
|---|---|
| Windows 10 (1809+) and 11, x64 | `.msi` installer or `-portable.zip` |
| Windows 11 on ARM | `.msi` installer or `-portable.zip` |
| macOS 12+, Apple and Intel processors | `.dmg` |
| Linux, x86_64 and ARM | `.deb`, `.rpm` or `.AppImage` |

The packages are not code-signed yet, so Windows and macOS show a warning on first start. The [release notes](https://github.com/sameerFront/All2it/releases) say how to open them. Compare the file with `SHA256SUMS.txt` if you want to be sure it is ours.

## What it does

- **Instant search** by name or path, with `AND`/`OR`/`NOT`, wildcards, regular expressions and [filters](docs/QUERY_SYNTAX.md) for size, date, kind, folder and attributes
- **Always up to date**: follows file changes as they happen, without administrator rights
- **Search inside documents** (optional): text, source code, PDF, Word, Excel, PowerPoint, and, on Windows, pictures through its built-in text recognition
- **Search by meaning** (optional): describe what a document is about, in many languages; the language model runs on your computer
- **Work with the results**: open, copy, move, rename in bulk with a preview, recycle, export
- **Quick search** from anywhere with a keyboard shortcut, saved searches, favorites, command palette
- **Tools**: disk usage, duplicates, large, old and empty items, similar names and pictures
- Light, dark and system themes; Arabic-aware search

| | |
|---|---|
| ![Document search](docs/images/content_preview.png) | ![Bulk rename](docs/images/bulk_rename.png) |

## Speed

Measured on one laptop (Core i7-14700HX, 16 GB, NVMe) with 2.95 million real files: typical word searches took 3 to 5 ms (p95), a single letter 69 ms. Details and limits: [docs/PERFORMANCE.md](docs/PERFORMANCE.md).

## Privacy

No account, no telemetry, and no file names or contents leave your computer. The only network connection is the download of the language model for search by meaning, if you ask for it. The index lives in your user profile, or beside the program in the portable edition. Document readers run in a separate restricted process. See [docs/PRIVACY.md](docs/PRIVACY.md).

## Build

See [docs/BUILDING.md](docs/BUILDING.md). C++20, Qt 6 Widgets, CMake.

## Contributing and license

Bug reports and ideas are welcome in [issues](https://github.com/sameerFront/All2it/issues); see [CONTRIBUTING.md](CONTRIBUTING.md). All2it is under the [MIT License](LICENSE). It uses Qt under the LGPL 3.0; see [third-party notices](licenses/THIRD_PARTY_NOTICES.md).
