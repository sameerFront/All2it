#include "platform/shell.h"

#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <mach/mach.h>
#include <malloc/malloc.h>
#include <sys/resource.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QStandardPaths>
#include <QStyleHints>
#include <QWidget>

#include "platform/posix/properties_dialog.h"

namespace a2::shell {

static NSURL* url(const QString& p) { return [NSURL fileURLWithPath:p.toNSString()]; }

QString open(const QString& path) {
    @autoreleasepool {
        if (!QFileInfo::exists(path)) return QObject::tr("This item no longer exists.");
        return [[NSWorkspace sharedWorkspace] openURL:url(path)] ? QString() : QObject::tr("No program is set up to open this kind of file.");
    }
}
QString revealInFolder(const QStringList& paths) {
    @autoreleasepool {
        NSMutableArray<NSURL*>* urls = [NSMutableArray array];
        for (const auto& p : paths) [urls addObject:url(p)];
        [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:urls];
        return {};
    }
}
QString showProperties(const QStringList& paths, QWidget* owner) { posix::showProperties(paths, owner); return {}; }  // Finder's own window would need permission to control Finder
QString openWith(const QString& path, QWidget* owner) {
    const QString app = QFileDialog::getOpenFileName(owner, QObject::tr("Choose a program"), "/Applications", QObject::tr("Programs (*.app)"));
    if (app.isEmpty()) return {};
    @autoreleasepool {
        [[NSWorkspace sharedWorkspace] openURLs:@[ url(path) ] withApplicationAtURL:url(app) configuration:[NSWorkspaceOpenConfiguration configuration] completionHandler:nil];
        return {};
    }
}

QString trashName() { return QObject::tr("Trash"); }
QString fileManagerName() { return QStringLiteral("Finder"); }
QString computerName() { return QStringLiteral("Mac"); }
bool hasFastScan() { return false; }
bool hasOcr() { return false; }

static UTType* typeFor(const QString& ext) { return ext.isEmpty() ? UTTypeData : [UTType typeWithFilenameExtension:ext.toNSString()]; }
QImage typeIcon(const QString& ext, bool folder, int pixels) {
    @autoreleasepool {
        UTType* type = folder ? UTTypeFolder : typeFor(ext);
        NSImage* icon = [[NSWorkspace sharedWorkspace] iconForContentType:type ? type : UTTypeData];
        if (!icon) return {};
        QImage img(pixels, pixels, QImage::Format_RGBA8888_Premultiplied);
        img.fill(Qt::transparent);
        CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
        CGContextRef c = CGBitmapContextCreate(img.bits(), static_cast<size_t>(pixels), static_cast<size_t>(pixels), 8, static_cast<size_t>(img.bytesPerLine()), space, kCGImageAlphaPremultipliedLast);
        CGColorSpaceRelease(space);
        if (!c) return {};
        NSRect r = NSMakeRect(0, 0, pixels, pixels);
        if (CGImageRef source = [icon CGImageForProposedRect:&r context:nil hints:nil]) CGContextDrawImage(c, CGRectMake(0, 0, pixels, pixels), source);
        CGContextRelease(c);
        return img;
    }
}
QString typeName(const QString& ext, bool folder) {
    if (folder) return QObject::tr("Folder");
    @autoreleasepool {
        NSString* name = [typeFor(ext) localizedDescription];
        return name ? QString::fromNSString(name) : ext.isEmpty() ? QObject::tr("File") : QObject::tr("%1 file").arg(ext.toUpper());
    }
}

// A program is a folder ending in ".app"; the ones inside other programs are helpers and stay out.
QString appQuery(QString words) { return '"' + words.remove('"') + "\" *.app path:Applications is:folder NOT path:\".app/Contents\""; }
QString appName(const QString&, const QString& fileName) { return fileName.chopped(4); }

static QString agentFile() { return QDir::homePath() + "/Library/LaunchAgents/io.github.sameerfront.all2it.plist"; }
bool setStartAtLogin(bool on) {
    const QString file = agentFile();
    if (!on) return !QFile::exists(file) || QFile::remove(file);
    QDir().mkpath(QFileInfo(file).path());
    @autoreleasepool {
        NSDictionary* d = @{ @"Label" : @"io.github.sameerfront.all2it", @"ProgramArguments" : @[ QCoreApplication::applicationFilePath().toNSString(), @"--background" ], @"RunAtLoad" : @YES, @"ProcessType" : @"Interactive" };
        return [d writeToURL:url(file) error:nil];
    }
}
bool startsAtLogin() { return QFile::exists(agentFile()); }

bool systemUsesDarkTheme() { return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark; }
void applyWindowTheme(QWidget* window, bool dark, const QColor&, const QColor&) {
    if (QGuiApplication::platformName() != "cocoa" || !window) return;
    @autoreleasepool {
        NSView* view = reinterpret_cast<NSView*>(window->winId());
        view.window.appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
    }
}

void trimWorkingSet() { malloc_zone_pressure_relief(nullptr, 0); }
ProcessUsage processUsage() {
    ProcessUsage r;
    task_vm_info_data_t info{};
    mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &n) == KERN_SUCCESS) { r.privateBytes = info.phys_footprint; r.workingSet = info.resident_size; }
    rusage u{};
    getrusage(RUSAGE_SELF, &u);
    r.cpuSeconds = static_cast<double>(u.ru_utime.tv_sec + u.ru_stime.tv_sec) + static_cast<double>(u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1e6;
    return r;
}

}  // namespace a2::shell
