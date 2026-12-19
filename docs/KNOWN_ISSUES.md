# Known issues

- Packages are not code-signed; Windows shows a SmartScreen warning.
- About 2 seconds pass between starting the program and loading a large index.
- The index uses about 80 bytes of memory per file (258 MB for 3 million files).
- Drives without a change journal (FAT, exFAT, ReFS, network) are read again at every start.
- If "Start with Windows" is on, uninstalling leaves that startup entry behind; switch it off first.
- The interface is in English only.
- Not tested yet: hard disks, exFAT and USB removal on real hardware, full disks, several monitors, Windows 10.
