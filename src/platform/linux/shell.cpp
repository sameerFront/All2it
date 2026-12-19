#include "platform/shell.h"

#include <fcntl.h>
#include <malloc.h>
#include <sys/resource.h>
#include <unistd.h>

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusUnixFileDescriptor>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QMimeDatabase>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QStyleHints>
#include <QUrl>

#include "platform/posix/properties_dialog.h"

namespace a2::shell {

static bool isAppEntry(const QString& path) { return path.endsWith(".desktop") && path.contains("/applications/"); }

QString open(const QString& path) {
    if (!QFileInfo::exists(path) && !QFileInfo(path).isSymLink()) return QObject::tr("This item no longer exists.");
    if (isAppEntry(path)) return QProcess::startDetached("gio", {"launch", path}) ? QString() : QObject::tr("The program could not be started.");
    return QDesktopServices::openUrl(QUrl::fromLocalFile(path)) ? QString() : QObject::tr("No program is set up to open this kind of file.");
}

static bool fileManager(const char* method, const QStringList& paths) {
    QStringList urls;
    for (const auto& p : paths) urls << QUrl::fromLocalFile(p).toString(QUrl::FullyEncoded);
    QDBusMessage m = QDBusMessage::createMethodCall("org.freedesktop.FileManager1", "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1", method);
    m << urls << QString();
    return QDBusConnection::sessionBus().call(m, QDBus::Block, 5000).type() == QDBusMessage::ReplyMessage;
}
QString revealInFolder(const QStringList& paths) {
    if (fileManager("ShowItems", paths)) return {};
    // Without that service the folder can at least be opened.
    QStringList folders;
    for (const auto& p : paths) if (const QString f = QFileInfo(p).path(); !folders.contains(f) && folders.size() < 5) folders << f;
    for (const auto& f : folders) if (!QDesktopServices::openUrl(QUrl::fromLocalFile(f))) return QObject::tr("No file manager answered.");
    return {};
}
QString showProperties(const QStringList& paths, QWidget* owner) {
    if (!fileManager("ShowItemProperties", paths)) posix::showProperties(paths, owner);
    return {};
}
QString openWith(const QString& path, QWidget*) {
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return QObject::tr("This file cannot be read.");
    QDBusMessage m = QDBusMessage::createMethodCall("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", "org.freedesktop.portal.OpenURI", "OpenFile");
    m << QString() << QVariant::fromValue(QDBusUnixFileDescriptor(fd)) << QVariantMap{{"ask", true}};
    ::close(fd);  // the message holds its own copy
    const bool ok = QDBusConnection::sessionBus().call(m, QDBus::Block, 5000).type() == QDBusMessage::ReplyMessage;
    return ok ? QString() : QObject::tr("This desktop offers no program chooser (xdg-desktop-portal is missing).");
}

QString trashName() { return QObject::tr("Trash"); }
QString fileManagerName() { return QObject::tr("file manager"); }
QString computerName() { return QObject::tr("computer"); }
bool hasFastScan() { return false; }
bool hasOcr() { return false; }

static QMimeType mimeFor(const QString& ext) { static const QMimeDatabase db; return db.mimeTypeForFile("file." + ext, QMimeDatabase::MatchExtension); }
QImage typeIcon(const QString& ext, bool folder, int pixels) {
    QIcon icon;
    if (folder) icon = QIcon::fromTheme("folder");
    else {
        const QMimeType m = mimeFor(ext);
        icon = QIcon::fromTheme(m.iconName());
        if (icon.isNull()) icon = QIcon::fromTheme(m.genericIconName());
    }
    return icon.isNull() ? QImage() : icon.pixmap(QSize(pixels, pixels), 1.0).toImage();
}
QString typeName(const QString& ext, bool folder) {
    if (folder) return QObject::tr("Folder");
    const QMimeType m = mimeFor(ext);
    return m.isDefault() || m.comment().isEmpty() ? ext.isEmpty() ? QObject::tr("File") : QObject::tr("%1 file").arg(ext.toUpper()) : m.comment();
}

// Names of .desktop files are technical ("org.gimp.GIMP"), so several fit and the readable name is looked up inside.
QString appQuery(QString words) { return '"' + words.remove('"') + "\" ext:desktop path:\"/applications/\""; }
QString appName(const QString& path, const QString& fileName) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QString name;
    bool entry = false;
    for (const QByteArray& raw : f.read(64 << 10).split('\n')) {
        const QByteArray line = raw.trimmed();
        if (line.startsWith('[')) entry = line == "[Desktop Entry]";
        if (!entry) continue;
        if (line == "NoDisplay=true" || line == "Hidden=true") return {};
        if (name.isEmpty() && line.startsWith("Name=")) name = QString::fromUtf8(line.mid(5));
    }
    return name.isEmpty() ? fileName.chopped(8) : name;
}

static QString autostartFile() { return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/autostart/all2it.desktop"; }
bool setStartAtLogin(bool on) {
    const QString file = autostartFile();
    if (!on) return !QFile::exists(file) || QFile::remove(file);
    QDir().mkpath(QFileInfo(file).path());
    QString program = qEnvironmentVariable("APPIMAGE");  // the mounted copy inside an AppImage changes its place at every start
    if (program.isEmpty()) program = QCoreApplication::applicationFilePath();
    program.replace('\\', "\\\\").replace('"', "\\\"").replace('`', "\\`").replace('$', "\\$").replace('%', "%%");
    QFile f(file);
    return f.open(QIODevice::WriteOnly) && f.write(("[Desktop Entry]\nType=Application\nName=All2it\nExec=\"" + program + "\" --background\nIcon=all2it\nTerminal=false\n").toUtf8()) > 0;
}
bool startsAtLogin() { return QFile::exists(autostartFile()); }

bool systemUsesDarkTheme() { return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark; }
void applyWindowTheme(QWidget*, bool, const QColor&, const QColor&) {}  // the window manager draws the title bar

void trimWorkingSet() {
#ifdef __GLIBC__
    malloc_trim(0);
#endif
}
ProcessUsage processUsage() {
    ProcessUsage r;
    QFile f("/proc/self/status");
    if (f.open(QIODevice::ReadOnly))
        for (const QByteArray& line : f.readAll().split('\n')) {
            const auto kb = [&] { return line.simplified().split(' ').value(1).toULongLong() * 1024; };
            if (line.startsWith("VmRSS:")) r.workingSet = kb();
            if (line.startsWith("RssAnon:") || line.startsWith("VmSwap:")) r.privateBytes += kb();
        }
    rusage u{};
    getrusage(RUSAGE_SELF, &u);
    r.cpuSeconds = static_cast<double>(u.ru_utime.tv_sec + u.ru_stime.tv_sec) + static_cast<double>(u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1e6;
    return r;
}

}  // namespace a2::shell
