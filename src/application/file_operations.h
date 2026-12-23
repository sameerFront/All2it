#pragma once
#include <QObject>
#include <QStringList>

#include <atomic>
#include <functional>
#include <memory>
#include <thread>

namespace a2 {

struct FileOperation {
    enum class Kind { Copy, Move, Recycle, DeletePermanently };
    enum class Collision { KeepBoth, Skip, Replace };
    Kind kind = Kind::Copy;
    QStringList sources;
    QString destination;  // existing folder for Copy and Move
    Collision collision = Collision::KeepBoth;
};
struct FileOperationResult {
    int succeeded = 0, skipped = 0;
    bool cancelled = false;
    struct Failure { QString path, reason; };
    QVector<Failure> failures;
};

// Runs copy, move and delete on its own thread, one operation at a time. Windows: through the shell engine, so undo, the
// Recycle Bin and permissions behave as in Explorer. Linux and macOS: own copying, and the trash of the desktop.
class FileOperationRunner : public QObject {
    Q_OBJECT
public:
    explicit FileOperationRunner(QString logFile, QObject* parent = nullptr) : QObject(parent), logFile_(std::move(logFile)) {}
    ~FileOperationRunner() override;
    bool busy() const { return busy_; }
    bool start(const FileOperation& op);  // false while another one is running
    void cancel() { cancel_ = true; }
    static FileOperationResult run(const FileOperation& op, const std::atomic<bool>& cancel, const std::function<void(int percent, const QString& name)>& progress);
    static QStringList collisions(const QStringList& sources, const QString& destination);  // names already present

Q_SIGNALS:
    void progress(int percent, const QString& currentName);
    void finished(const a2::FileOperation& op, const a2::FileOperationResult& result);

private:
    void log(const FileOperation& op, const FileOperationResult& r) const;
    QString logFile_;
    std::thread thread_;
    std::atomic<bool> busy_{false}, cancel_{false};
};

// Renames one item in place. Empty return value: success.
QString renameItem(const QString& path, const QString& newName);
// Empty when the system accepts `name` as a file name, otherwise what is wrong with it.
QString fileNameProblem(const QString& name);

}  // namespace a2
