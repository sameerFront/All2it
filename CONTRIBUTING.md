# Contributing

1. Open an issue first for anything larger than a small fix.
2. Build and run the tests ([docs/BUILDING.md](docs/BUILDING.md)). New behaviour needs a test that fails without the change.
3. Searching names must stay instant: nothing slow may run on the search or interface thread. Run `a2bench` for changes in `src/core`.
4. Never log file names, paths, queries or contents.
5. Contributions are accepted under the MIT License.
