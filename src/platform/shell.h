#pragma once
#include <QColor>
#include <QImage>
#include <QString>
#include <QStringList>

class QWidget;

// Desktop integration: one implementation per system.
namespace a2::shell {

// Every function takes complete paths and hands them to the system as data; nothing is ever run through a command line.
// Return value: empty on success, otherwise a message for the user.
QString open(const QString& path);
QString revealInFolder(const QStringList& paths);  // opens the folder(s) with the items selected
QString showProperties(const QStringList& paths, QWidget* owner);
QString openWith(const QString& path, QWidget* owner);

// What people call these things on their system, for use inside sentences.
QString trashName();        // "Recycle Bin", "Trash"
QString fileManagerName();  // "Explorer", "Finder", "file manager"
QString computerName();     // "PC", "Mac", "computer"

// Icon for an extension; looks only at the name, never at the file. Empty: none, use an own one.
QImage typeIcon(const QString& extension, bool folder, int pixels);
QString typeName(const QString& extension, bool folder);

bool setStartAtLogin(bool on);
bool startsAtLogin();
bool systemUsesDarkTheme();
void applyWindowTheme(QWidget* window, bool dark, const QColor& caption, const QColor& text);

// Frees pages the process no longer needs after heavy one-off work such as the first scan.
void trimWorkingSet();
struct ProcessUsage { quint64 privateBytes = 0, workingSet = 0; double cpuSeconds = 0; };
ProcessUsage processUsage();

// Features that only some systems have; the interface hides what is missing.
bool hasFastScan();   // reading the NTFS file table
bool hasOcr();        // text recognition in pictures

// Installed programs for quick search: the query that finds their entries among all files, and the name to show for one
// (empty: do not show it).
QString appQuery(QString words);
QString appName(const QString& path, const QString& fileName);

}  // namespace a2::shell
