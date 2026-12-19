# Performance

One laptop: Core i7-14700HX, 16 GB, NVMe SSD, Windows 11. p95 over repeated runs of `a2bench`, index in memory.

| Data | Word query | One letter |
|---|---|---|
| 2.95 M real files | 3 to 5 ms | 69 ms |
| 1 M generated | 5.1 ms | 28 ms |
| 5 M generated | 23.9 ms | 148 ms |
| 10 M generated | 47.1 ms | 263 ms |

The goal is 50 ms at p95 for common queries. Word queries meet it up to 10 M files; a single letter misses it above about 1 M, because it matches a large share of all names.

- First scan of 2.95 M files on two drives without administrator rights: 15 s on an idle PC, 36 to 99 s while other programs were busy
- Start with a saved index: 0.6 s to load it
- Memory: 258 MB for 2.95 M files, 77 to 84 bytes per entry; index file 191 MB
- Idle: 0.1 to 0.4 % of one core, no disk activity

Run it yourself: `a2bench` in the build folder.
