#pragma once
#include <windows.h>

#include <QImage>
#include <QString>
#include <QStringList>

namespace a2::shell {

// Every function takes complete paths and hands them to Windows as data; nothing is ever run through a command line.
// Return value: empty on success, otherwise a message for the user.
QString open(const QString& path);
QString revealInExplorer(const QStringList& paths);  // opens the folder(s) with the items selected
QString showProperties(const QStringList& paths, HWND owner);
QString openWith(const QString& path, HWND owner);

// Icon Windows shows for an extension; looks only at the name, never at the file.
QImage typeIcon(const QString& extension, bool folder, int pixels);
QImage driveIcon(const QString& root, int pixels);
QString typeName(const QString& extension, bool folder);

bool setStartWithWindows(bool on);  // HKCU ...\Run
bool startsWithWindows();
bool systemUsesDarkTheme();
void applyWindowTheme(HWND window, bool dark, COLORREF caption, COLORREF text);

// Frees pages the process no longer needs after heavy one-off work such as the first scan.
void trimWorkingSet();
struct ProcessUsage { quint64 privateBytes = 0, workingSet = 0; double cpuSeconds = 0; };
ProcessUsage processUsage();

}  // namespace a2::shell
