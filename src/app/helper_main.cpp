// Elevated helper: reads the MFT of one NTFS drive and streams file names to the application that started it, then exits.
// It accepts nothing but a drive letter and a pipe name, writes no files and opens no network connection.
#include <windows.h>
#include <shellapi.h>

#include "common/unicode.h"
#include "indexing/fast_scan.h"

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 2;
    const int r = argc == 3 ? a2::runMftHelper(a2::toUtf8(argv[1]), a2::toUtf8(argv[2])) : 2;
    LocalFree(argv);
    return r;
}
