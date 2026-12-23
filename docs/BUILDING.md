# Building

## Windows

Needs Visual Studio 2022 or newer with "Desktop development with C++" (brings CMake and Ninja), and Qt 6.8.3 with Qt Pdf:

```powershell
pip install aqtinstall==3.3.0
python -m aqt install-qt windows desktop 6.8.3 win64_msvc2022_64 -m qtpdf --outputdir qt-download
Move-Item qt-download\6.8.3\msvc2022_64 third_party\qt
scripts\dev.cmd cmake --preset release
scripts\dev.cmd cmake --build --preset release
scripts\dev.cmd ctest --preset release
```

`scripts\dev.cmd` runs a command inside the Visual Studio environment. Programs end up in `build\release\bin`. GoogleTest is downloaded on the first configure unless `third_party/googletest` exists. Packages: `cpack` in `build\release` (the MSI needs WiX 3.14).

Search by meaning is built if `third_party/onnxruntime` exists: `python scripts/get_onnxruntime.py` downloads it. On Windows for ARM, use Qt 6.9.3.

Other presets: `debug`, and `analyze` for the MSVC static analyser.

## Linux and macOS

The exact steps, including the system packages, are in [the build workflow](../.github/workflows/build.yml). In short: put Qt 6.8.3 into `third_party/qt`, then

```sh
cmake --preset unix-release && cmake --build --preset unix-release && ctest --preset unix-release
```

Use the preset `macos-universal` for a program that runs on both kinds of Mac, and `unix-asan` for the address sanitizer.
