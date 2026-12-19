#include "application/file_operations.h"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include "common/unicode.h"
#include "platform/windows/win_util.h"

namespace a2 {
using Microsoft::WRL::ComPtr;
namespace {
std::wstring native(const QString& p) { return QDir::toNativeSeparators(p).toStdWString(); }

QString describe(HRESULT hr) {
    switch (static_cast<DWORD>(hr)) {
        case 0x80270000: return QObject::tr("Cancelled");
        case 0x80270021: case 0x80070005: case 0x8027007A: return QObject::tr("You do not have permission to change this item");
        case 0x80270027: case 0x80070020: return QObject::tr("The file is in use by another program");
        case 0x80070070: case 0x80270080: return QObject::tr("Not enough space on the destination drive");
        default: break;
    }
    const std::string t = win::errorText(HRESULT_FACILITY(hr) == FACILITY_WIN32 ? static_cast<DWORD>(HRESULT_CODE(hr)) : static_cast<DWORD>(hr));
    return QString::fromStdString(t);
}

class Sink : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IFileOperationProgressSink> {
public:
    Sink(FileOperationResult& r, const std::atomic<bool>& cancel, const std::function<void(int, const QString&)>& progress, bool recycle)
        : r_(r), cancel_(cancel), progress_(progress), recycle_(recycle) {}

    IFACEMETHODIMP StartOperations() override { return S_OK; }
    IFACEMETHODIMP FinishOperations(HRESULT) override { return S_OK; }
    IFACEMETHODIMP PreRenameItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP PreMoveItem(DWORD, IShellItem* i, IShellItem*, LPCWSTR) override { return begin(i); }
    IFACEMETHODIMP PostMoveItem(DWORD, IShellItem* i, IShellItem*, LPCWSTR, HRESULT hr, IShellItem*) override { return end(i, hr); }
    IFACEMETHODIMP PreCopyItem(DWORD, IShellItem* i, IShellItem*, LPCWSTR) override { return begin(i); }
    IFACEMETHODIMP PostCopyItem(DWORD, IShellItem* i, IShellItem*, LPCWSTR, HRESULT hr, IShellItem*) override { return end(i, hr); }
    IFACEMETHODIMP PreDeleteItem(DWORD flags, IShellItem* i) override {
        // Windows would silently destroy items that do not fit the Recycle Bin (network drives, very large files). Refuse instead.
        if (recycle_ && !(flags & TSF_DELETE_RECYCLE_IF_POSSIBLE)) {
            r_.failures.append({path(i), QObject::tr("This item cannot be moved to the Recycle Bin. Nothing was deleted.")});
            refused_ = true;
            return E_ABORT;
        }
        return begin(i);
    }
    IFACEMETHODIMP PostDeleteItem(DWORD, IShellItem* i, HRESULT hr, IShellItem*) override { return end(i, hr); }
    IFACEMETHODIMP PreNewItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostNewItem(DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP UpdateProgress(UINT total, UINT done) override {
        if (total) percent_ = static_cast<int>(done * 100ULL / total);
        if (progress_) progress_(percent_, current_);
        return cancel_ ? E_ABORT : S_OK;
    }
    IFACEMETHODIMP ResetTimer() override { return S_OK; }
    IFACEMETHODIMP PauseTimer() override { return S_OK; }
    IFACEMETHODIMP ResumeTimer() override { return S_OK; }
    bool refused() const { return refused_; }

private:
    static QString path(IShellItem* i) {
        PWSTR p = nullptr;
        QString r;
        if (i && SUCCEEDED(i->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &p))) { r = QString::fromWCharArray(p); CoTaskMemFree(p); }
        return r;
    }
    HRESULT begin(IShellItem* i) {
        current_ = QFileInfo(path(i)).fileName();
        if (progress_) progress_(percent_, current_);
        return cancel_ ? E_ABORT : S_OK;
    }
    HRESULT end(IShellItem* i, HRESULT hr) {
        if (SUCCEEDED(hr)) { ++r_.succeeded; return S_OK; }
        if (!cancel_ && !refused_) r_.failures.append({path(i), describe(hr)});
        return S_OK;  // go on with the other items
    }
    FileOperationResult& r_;
    const std::atomic<bool>& cancel_;
    const std::function<void(int, const QString&)>& progress_;
    bool recycle_, refused_ = false;
    int percent_ = 0;
    QString current_;
};

HRESULT itemFromPath(const QString& p, ComPtr<IShellItem>& out) { return SHCreateItemFromParsingName(native(p).c_str(), nullptr, IID_PPV_ARGS(&out)); }
}  // namespace

QStringList FileOperationRunner::collisions(const QStringList& sources, const QString& destination) {
    QStringList r;
    for (const auto& s : sources) {
        const QFileInfo i(s);
        if (QFileInfo::exists(destination + '/' + i.fileName()) || QFileInfo(destination + '/' + i.fileName()).isSymLink()) r << i.fileName();
    }
    return r;
}

FileOperationResult FileOperationRunner::run(const FileOperation& op, const std::atomic<bool>& cancel, const std::function<void(int, const QString&)>& progress) {
    using K = FileOperation::Kind;
    FileOperationResult r;
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    struct Uninit { bool on; ~Uninit() { if (on) CoUninitialize(); } } uninit{SUCCEEDED(init)};
    const auto failAll = [&](HRESULT hr) { r.failures.append({op.destination, describe(hr)}); return r; };

    ComPtr<IFileOperation> fo;
    HRESULT hr = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&fo));
    if (FAILED(hr)) return failAll(hr);
    DWORD flags = FOF_SILENT | FOF_NOERRORUI | FOF_NOCONFIRMATION | FOF_NOCONFIRMMKDIR;
    if (op.kind != K::DeletePermanently) flags |= FOF_ALLOWUNDO | FOFX_ADDUNDORECORD;
    if (op.kind == K::Recycle) flags |= FOFX_RECYCLEONDELETE;
    if ((op.kind == K::Copy || op.kind == K::Move) && op.collision == FileOperation::Collision::KeepBoth) flags |= FOF_RENAMEONCOLLISION;
    fo->SetOperationFlags(flags);

    ComPtr<IShellItem> dest;
    const bool transfer = op.kind == K::Copy || op.kind == K::Move;
    if (transfer && FAILED(hr = itemFromPath(op.destination, dest))) return failAll(hr);
    const ComPtr<Sink> sink = Microsoft::WRL::Make<Sink>(r, cancel, progress, op.kind == K::Recycle);
    int queued = 0;
    for (const auto& s : op.sources) {
        const QFileInfo info(s);
        if (transfer) {
            const QString from = QDir::cleanPath(s), to = QDir::cleanPath(op.destination);
            if (info.isDir() && !info.isSymLink() && (to.compare(from, Qt::CaseInsensitive) == 0 || to.startsWith(from + '/', Qt::CaseInsensitive))) {
                r.failures.append({s, QObject::tr("A folder cannot be copied or moved into itself")});
                continue;
            }
            if (op.kind == K::Move && QDir::cleanPath(info.path()).compare(to, Qt::CaseInsensitive) == 0) { ++r.skipped; continue; }  // already there
            if (op.collision == FileOperation::Collision::Skip && QFileInfo::exists(op.destination + '/' + info.fileName())) { ++r.skipped; continue; }
        }
        ComPtr<IShellItem> item;
        hr = itemFromPath(s, item);
        if (SUCCEEDED(hr)) hr = op.kind == K::Copy ? fo->CopyItem(item.Get(), dest.Get(), nullptr, nullptr) : op.kind == K::Move ? fo->MoveItem(item.Get(), dest.Get(), nullptr, nullptr) : fo->DeleteItem(item.Get(), nullptr);
        if (FAILED(hr)) r.failures.append({s, describe(hr)});
        else ++queued;
    }
    if (queued == 0) return r;
    DWORD cookie = 0;
    fo->Advise(sink.Get(), &cookie);
    hr = fo->PerformOperations();
    fo->Unadvise(cookie);
    r.cancelled = cancel;
    if (FAILED(hr) && !r.cancelled && !sink->refused() && r.failures.isEmpty()) r.failures.append({op.sources.value(0), describe(hr)});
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
    for (QChar c : name) if (c.unicode() < 32 || QStringLiteral("<>:\"/\\|?*").contains(c)) return QObject::tr("A name cannot contain < > : \" / \\ | ? *");
    if (name.endsWith('.') || name.endsWith(' ')) return QObject::tr("A name cannot end with a dot or a space");
    if (name.size() > 255) return QObject::tr("The name is longer than 255 characters");
    static const QStringList reserved{"CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};
    if (reserved.contains(name.section('.', 0, 0).trimmed(), Qt::CaseInsensitive)) return QObject::tr("Windows reserves this name");
    return {};
}

QString renameItem(const QString& path, const QString& newName) {
    if (const QString p = fileNameProblem(newName); !p.isEmpty()) return p;
    const QFileInfo i(path);
    if (i.fileName() == newName) return {};
    const QString target = i.path() + '/' + newName;
    // Without MOVEFILE_REPLACE_EXISTING an existing file is never overwritten.
    if (MoveFileExW(win::extendedPath(native(path)).c_str(), win::extendedPath(native(target)).c_str(), 0)) return {};
    const DWORD e = GetLastError();
    if (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS) return QObject::tr("An item with this name already exists");
    return describe(HRESULT_FROM_WIN32(e));
}

}  // namespace a2
