# Privacy

- There is no telemetry, no account and no update check. File names, paths, searches and contents never leave your computer.
- All2it connects to the internet in one case only: if you choose to download the language model for search by meaning, it is fetched from huggingface.co, which sees your IP address like any website. You can also add the model from files you already have. After that the feature works offline.
- It stores file names, sizes and dates in an index file. If you switch content search on, it also stores the text of documents in the folders you chose, and with search by meaning also numbers computed from that text (`meaning.db`).
- Location: `%LOCALAPPDATA%\All2it` on Windows, `~/.local/share/all2it` on Linux and `~/Library/Application Support/all2it` on macOS, or the `data` folder beside the program in the portable edition. The files are protected by your account's file permissions but are not encrypted.
- Search history can be switched off and cleared in Settings, Privacy. Content search data can be deleted in Settings, Content.
- The log contains event names, counts and error codes. It never contains names, paths, queries or contents.
