# Known issues

- Packages are not code-signed; Windows and macOS show a warning.
- The first start after switching the computer on can take about 2 seconds, because every installed font is examined once.
- The index uses about 80 bytes of memory per file (258 MB for 3 million files).
- Drives without a change journal (FAT, exFAT, ReFS, network) are read again at every start.
- If "Start with Windows" is on, uninstalling leaves that startup entry behind; switch it off first.
- The interface is in English only.
- Text in pictures can be searched on Windows only.
- Linux: every start reads all drives again, and the global shortcut needs X11; under Wayland, assign `all2it --quick` to a key in the desktop settings.
- Search by meaning needs macOS 13.4 or newer; the rest needs macOS 12.
- Full disks and disconnected drives were tested with virtual disks only. Not tested yet: hard disks, real USB drives, several monitors, Windows 10, and Linux and macOS on physical computers.
