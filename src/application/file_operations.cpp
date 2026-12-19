#include "application/file_operations.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>

namespace a2 {

QStringList FileOperationRunner::collisions(const QStringList& sources, const QString& destination) {
    QStringList r;
    for (const auto& s : sources) {
        const QFileInfo i(s);
        if (QFileInfo::exists(destination + '/' + i.fileName()) || QFileInfo(destination + '/' + i.fileName()).isSymLink()) r << i.fileName();
    }
    return r;
}

FileOperationRunner::~FileOperationRunner() {
    cancel_ = true;
    if (thread_.joinable()) thread_.join();
}

bool FileOperationRunner::start(const FileOperation& op) {
    if (busy_.exchange(true)) return false;
    if (thread_.joinable()) thread_.join();
    cancel_ = false;
    thread_ = std::thread([this, op] {
        const FileOperationResult r = run(op, cancel_, [this](int p, const QString& n) { Q_EMIT progress(p, n); });
        log(op, r);
        busy_ = false;
        Q_EMIT finished(op, r);
    });
    return true;
}

// Summary only: time, kind, counts. No names, so the log reveals nothing about the files.
void FileOperationRunner::log(const FileOperation& op, const FileOperationResult& r) const {
    if (logFile_.isEmpty()) return;
    QFile f(logFile_);
    if (f.size() > (1 << 20)) { QFile::remove(logFile_ + ".1"); QFile::rename(logFile_, logFile_ + ".1"); }
    if (!f.open(QIODevice::Append | QIODevice::Text)) return;
    static constexpr const char* kinds[] = {"copy", "move", "recycle", "delete"};
    f.write(QStringLiteral("%1 %2 items=%3 done=%4 skipped=%5 failed=%6%7\n").arg(QDateTime::currentDateTime().toString(Qt::ISODate), QLatin1String(kinds[static_cast<int>(op.kind)]))
                .arg(op.sources.size()).arg(r.succeeded).arg(r.skipped).arg(r.failures.size()).arg(r.cancelled ? " cancelled" : "").toUtf8());
}

QString fileNameProblem(const QString& name) {
    if (name.trimmed().isEmpty()) return QObject::tr("The name is empty");
    if (name == "." || name == "..") return QObject::tr("This name is reserved");
#ifdef _WIN32
    for (QChar c : name) if (c.unicode() < 32 || QStringLiteral("<>:\"/\\|?*").contains(c)) return QObject::tr("A name cannot contain < > : \" / \\ | ? *");
    if (name.endsWith('.') || name.endsWith(' ')) return QObject::tr("A name cannot end with a dot or a space");
    if (name.size() > 255) return QObject::tr("The name is longer than 255 characters");
    static const QStringList reserved{"CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};
    if (reserved.contains(name.section('.', 0, 0).trimmed(), Qt::CaseInsensitive)) return QObject::tr("Windows reserves this name");
#else
    if (name.contains('/') || name.contains(QChar(0))) return QObject::tr("A name cannot contain /");
    if (name.toUtf8().size() > 255) return QObject::tr("The name is longer than 255 bytes");
#endif
    return {};
}

}  // namespace a2
