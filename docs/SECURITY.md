# Security design

| Risk | What All2it does |
|---|---|
| Administrator rights | The program runs as the normal user. The optional fast NTFS scan starts `All2itHelper.exe` through the usual Windows prompt. The helper reads the file table of one drive, sends names through a private pipe and ends. Folders you may not list are removed before anything reaches the index. |
| Harmful documents | Documents and pictures are read only in `All2itWorker.exe`: low integrity, no child processes, memory and time limits. On Linux it runs under Landlock and seccomp, on macOS in a sandbox without network and writing. A crash there does not affect the program. |
| Starting files by accident | Previews never run anything. Files open only when you open them. |
| Losing files | Deleting goes to the Recycle Bin and asks first. Permanent deletion is off until you enable it. Bulk rename shows every new name, checks for collisions and rolls back on failure. |
| Downloaded language model | Fetched only on request, over HTTPS, and used only if size and SHA-256 match the values in the program. It runs in a separate process (`All2itEmbed`). |
| Slow regular expressions | Own engine with linear running time. |
| Damaged or manipulated index | Checksums plus bounds and cycle checks on load; a bad index is rebuilt from disk. |
| Leaking data in logs | Names, paths, queries and contents are never logged. |

Not covered: the index is not encrypted, and packages are not code-signed yet.
