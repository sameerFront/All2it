// Copy, move, trash and delete for Linux and macOS. Nothing is ever overwritten unless the caller asked for Replace, and a
// file only takes its final name once it is complete.
#include "application/file_operations.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <vector>

#ifdef __APPLE__
#include <copyfile.h>
#else
#include <sys/syscall.h>
#ifndef RENAME_NOREPLACE
#define RENAME_NOREPLACE 1
#endif
#endif

namespace a2 {
namespace fs = std::filesystem;
namespace {

QString describe(int code) {
    switch (code) {
        case ECANCELED: return QObject::tr("Cancelled");
        case EACCES: case EPERM: case EROFS: return QObject::tr("You do not have permission to change this item");
        case EBUSY: case ETXTBSY: return QObject::tr("The file is in use by another program");
        case ENOSPC: case EDQUOT: return QObject::tr("Not enough space on the destination drive");
        case EEXIST: case ENOTEMPTY: return QObject::tr("An item with this name already exists");
        default: return QString::fromLocal8Bit(std::strerror(code));
    }
}
fs::path native(const QString& p) { return fs::path(QFile::encodeName(p).toStdString()); }
QString shown(const fs::path& p) { return QFile::decodeName(p.c_str()); }
bool present(const fs::path& p) { struct stat s; return lstat(p.c_str(), &s) == 0; }

// Fails with EEXIST instead of replacing.
int renameExclusive(const fs::path& from, const fs::path& to) {
#ifdef __APPLE__
    if (renamex_np(from.c_str(), to.c_str(), RENAME_EXCL) == 0) return 0;
    if (errno != ENOTSUP) return errno;
#else
    if (syscall(SYS_renameat2, AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0) return 0;
    if (errno != EINVAL && errno != ENOSYS) return errno;
#endif
    // Some file systems (FAT, network) lack the exclusive form; a hard check is the best that is left.
    if (present(to)) return EEXIST;
    return ::rename(from.c_str(), to.c_str()) == 0 ? 0 : errno;
}

fs::path freeName(const fs::path& wanted) {
    if (!present(wanted)) return wanted;
    const std::string stem = wanted.stem().string(), ext = wanted.extension().string();
    for (int i = 2;; ++i) {
        fs::path p = wanted.parent_path() / (stem + " (" + std::to_string(i) + ")" + ext);
        if (!present(p)) return p;
    }
}

class Transfer {
public:
    Transfer(FileOperationResult& r, const std::atomic<bool>& cancel, const std::function<void(int, const QString&)>& progress) : r_(r), cancel_(cancel), progress_(progress) {}

    void measure(const fs::path& p) {
        std::error_code ec;
        const auto s = fs::symlink_status(p, ec);
        if (fs::is_regular_file(s)) total_ += fs::file_size(p, ec) + 1;
        else if (fs::is_directory(s))
            for (fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end && !cancel_; it.increment(ec)) {
                std::error_code e2;
                if (it->symlink_status(e2).type() == fs::file_type::regular) total_ += it->file_size(e2) + 1;
            }
    }

    // Returns 0 or the first error; failures inside folders are recorded one by one and copying goes on.
    int copy(const fs::path& from, const fs::path& to, bool replace) {
        if (cancel_) return ECANCELED;
        struct stat s;
        if (lstat(from.c_str(), &s) != 0) return errno;
        if (S_ISDIR(s.st_mode)) return copyFolder(from, to, s, replace);
        if (S_ISLNK(s.st_mode)) {
            std::error_code ec;
            if (replace && present(to)) fs::remove(to, ec);
            fs::copy_symlink(from, to, ec);
            return ec ? ec.value() : 0;
        }
        if (!S_ISREG(s.st_mode)) return ENOTSUP;  // sockets, pipes, devices
        struct stat existing;
        if (lstat(to.c_str(), &existing) == 0) {
            if (!replace) return EEXIST;
            if (S_ISDIR(existing.st_mode)) return EISDIR;
            if (existing.st_dev == s.st_dev && existing.st_ino == s.st_ino) return EEXIST;  // a file onto itself
        }
        current_ = shown(from.filename());
        const fs::path part = to.parent_path() / (".all2it-" + std::to_string(getpid()) + "-" + std::to_string(serial_++) + ".part");
        int e = copyData(from, part, s);
        if (e == 0) e = replace ? (::rename(part.c_str(), to.c_str()) == 0 ? 0 : errno) : renameExclusive(part, to);
        if (e) ::unlink(part.c_str());
        tick(1);
        return e;
    }

private:
    void tick(std::uint64_t n) {
        done_ += n;
        if (progress_) progress_(total_ ? static_cast<int>(std::min<std::uint64_t>(100, done_ * 100 / total_)) : 0, current_);
    }

    int copyFolder(const fs::path& from, const fs::path& to, const struct stat& s, bool replace) {
        struct stat existing;
        const bool merge = lstat(to.c_str(), &existing) == 0;
        if (merge && (!replace || !S_ISDIR(existing.st_mode))) return replace ? ENOTDIR : EEXIST;
        if (!merge && mkdir(to.c_str(), 0700) != 0) return errno;
        int first = 0;
        std::error_code ec;
        for (fs::directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec)) {
            const int e = copy(it->path(), to / it->path().filename(), replace);
            if (e == ECANCELED) return e;
            if (e) { if (!first) first = e; r_.failures.append({shown(it->path()), describe(e)}); }
        }
        if (ec && !first) { first = ec.value(); r_.failures.append({shown(from), describe(first)}); }
        if (!merge) {
            chmod(to.c_str(), s.st_mode & 07777);
            keepTimes(AT_FDCWD, to.c_str(), s);
        }
        return first ? EIO : 0;  // details are already in the list
    }
    static void keepTimes(int dir, const char* path, const struct stat& s) {
#ifdef __APPLE__
        const timespec t[2] = {s.st_atimespec, s.st_mtimespec};
#else
        const timespec t[2] = {s.st_atim, s.st_mtim};
#endif
        utimensat(dir, path, t, AT_SYMLINK_NOFOLLOW);
    }

#ifdef __APPLE__
    // Keeps resource forks, tags and other extended attributes; on APFS the copy shares its blocks with the original.
    int copyData(const fs::path& from, const fs::path& to, const struct stat& s) {
        copyfile_state_t st = copyfile_state_alloc();
        copyfile_state_set(st, COPYFILE_STATE_STATUS_CB, reinterpret_cast<const void*>(&Transfer::status));
        copyfile_state_set(st, COPYFILE_STATE_STATUS_CTX, this);
        seen_ = 0;
        const int e = copyfile(from.c_str(), to.c_str(), st, COPYFILE_ALL | COPYFILE_CLONE | COPYFILE_EXCL | COPYFILE_NOFOLLOW) == 0 ? 0 : errno;
        copyfile_state_free(st);
        if (!e) tick(static_cast<std::uint64_t>(s.st_size) - std::min<std::uint64_t>(seen_, static_cast<std::uint64_t>(s.st_size)));
        return cancel_ && e ? ECANCELED : e;
    }
    static int status(int what, int stage, copyfile_state_t st, const char*, const char*, void* ctx) {
        auto* self = static_cast<Transfer*>(ctx);
        if (what == COPYFILE_COPY_DATA && stage == COPYFILE_PROGRESS) {
            off_t n = 0;
            copyfile_state_get(st, COPYFILE_STATE_COPIED, &n);
            if (static_cast<std::uint64_t>(n) > self->seen_) { self->tick(static_cast<std::uint64_t>(n) - self->seen_); self->seen_ = static_cast<std::uint64_t>(n); }
        }
        return self->cancel_ ? COPYFILE_QUIT : COPYFILE_CONTINUE;
    }
    std::uint64_t seen_ = 0;
#else
    int copyData(const fs::path& from, const fs::path& to, const struct stat& s) {
        struct Fd { int v; ~Fd() { if (v >= 0) ::close(v); } };
        const Fd in{::open(from.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW)};
        if (in.v < 0) return errno;
        const Fd out{::open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600)};
        if (out.v < 0) return errno;
        bool direct = true;  // lets the kernel copy, or share blocks on btrfs and XFS
        std::vector<char> buf;
        for (;;) {
            if (cancel_) return ECANCELED;
            ssize_t n;
            if (direct) {
                n = copy_file_range(in.v, nullptr, out.v, nullptr, 32u << 20, 0);
                if (n < 0 || (n == 0 && lseek(in.v, 0, SEEK_CUR) == 0)) {  // not possible between these two, or a special file
                    if (n < 0 && (errno == ENOSPC || errno == EDQUOT || errno == EIO)) return errno;
                    direct = false;
                    continue;
                }
            } else {
                if (buf.empty()) buf.resize(1u << 20);
                n = ::read(in.v, buf.data(), buf.size());
                if (n < 0 && errno == EINTR) continue;
                if (n < 0) return errno;
                for (ssize_t at = 0; at < n;) {
                    const ssize_t w = ::write(out.v, buf.data() + at, static_cast<std::size_t>(n - at));
                    if (w < 0 && errno == EINTR) continue;
                    if (w < 0) return errno;
                    at += w;
                }
            }
            if (n == 0) break;
            tick(static_cast<std::uint64_t>(n));
        }
        if (fchmod(out.v, s.st_mode & 07777) != 0 && errno != EPERM) return errno;  // FAT has no permissions
        const timespec t[2] = {s.st_atim, s.st_mtim};
        futimens(out.v, t);
        return 0;
    }
#endif

    FileOperationResult& r_;
    const std::atomic<bool>& cancel_;
    const std::function<void(int, const QString&)>& progress_;
    std::uint64_t total_ = 0, done_ = 0;
    unsigned serial_ = 0;
    QString current_;
};
}  // namespace

FileOperationResult FileOperationRunner::run(const FileOperation& op, const std::atomic<bool>& cancel, const std::function<void(int, const QString&)>& progress) {
    using K = FileOperation::Kind;
    using C = FileOperation::Collision;
    FileOperationResult r;
    const bool transfer = op.kind == K::Copy || op.kind == K::Move;
    const fs::path dest = native(op.destination);
    struct stat s;
    if (transfer && (stat(dest.c_str(), &s) != 0 || !S_ISDIR(s.st_mode))) { r.failures.append({op.destination, describe(ENOTDIR)}); return r; }

    Transfer t(r, cancel, progress);
    if (op.kind == K::Copy) for (const auto& p : op.sources) t.measure(native(p));
    int index = 0;
    for (const auto& p : op.sources) {
        if (cancel) break;
        const fs::path from = native(p);
        if (progress && op.kind != K::Copy) progress(static_cast<int>(index * 100 / op.sources.size()), shown(from.filename()));
        ++index;
        int e = 0;
        if (op.kind == K::Recycle) {
            QString where;
            // Never falls back to deleting: without a trash on that drive the file stays.
#ifndef __APPLE__
            QDir().mkpath(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation));  // Qt creates the trash in it, but not the folder itself
#endif
            if (!present(from)) e = ENOENT;
            else if (!QFile::moveToTrash(p, &where)) { r.failures.append({p, QObject::tr("This item could not be moved to the trash")}); continue; }
        } else if (op.kind == K::DeletePermanently) {
            std::error_code ec;
            if (!present(from)) e = ENOENT;
            else fs::remove_all(from, ec);  // links are removed, not followed
            if (ec) e = ec.value();
        } else {
            std::error_code ec;
            const fs::path source = fs::canonical(from.parent_path(), ec) / from.filename(), folder = fs::canonical(dest, ec);
            if (lstat(from.c_str(), &s) != 0) { r.failures.append({p, describe(errno)}); continue; }
            if (S_ISDIR(s.st_mode) && (folder == source || (folder.string() + "/").starts_with(source.string() + "/"))) {
                r.failures.append({p, QObject::tr("A folder cannot be copied or moved into itself")});
                continue;
            }
            if (op.kind == K::Move && source.parent_path() == folder) { ++r.skipped; continue; }  // already there
            fs::path to = dest / from.filename();
            if (present(to)) {
                if (op.collision == C::Skip) { ++r.skipped; continue; }
                if (op.collision == C::KeepBoth) to = freeName(to);
            }
            const bool replace = op.collision == C::Replace;
            const auto before = r.failures.size();
            if (op.kind == K::Copy) e = t.copy(from, to, replace);
            else {
                struct stat old;
                const bool overFile = replace && lstat(to.c_str(), &old) == 0 && !S_ISDIR(old.st_mode) && !S_ISDIR(s.st_mode);
                e = overFile ? (::rename(from.c_str(), to.c_str()) == 0 ? 0 : errno) : renameExclusive(from, to);
                if (e == EXDEV || (e == EEXIST && replace)) {  // another drive, or folders that have to be merged
                    e = t.copy(from, to, replace);
                    if (e == 0) { fs::remove_all(from, ec); if (ec) e = ec.value(); }  // only after everything has arrived
                }
            }
            if (e == ECANCELED) break;
            if (e && r.failures.size() > before) continue;  // already explained item by item
        }
        if (e) r.failures.append({p, describe(e)});
        else ++r.succeeded;
    }
    r.cancelled = cancel;
    return r;
}

QString renameItem(const QString& path, const QString& newName) {
    if (const QString p = fileNameProblem(newName); !p.isEmpty()) return p;
    const fs::path from = native(path), to = from.parent_path() / native(newName);
    if (from == to) return {};
    int e = renameExclusive(from, to);
    if (e == EEXIST) {  // only the case changes on a file system that ignores case (macOS): both names are the same file
        struct stat a, b;
        if (lstat(from.c_str(), &a) == 0 && lstat(to.c_str(), &b) == 0 && a.st_ino == b.st_ino && a.st_dev == b.st_dev && QString::compare(QFileInfo(path).fileName(), newName, Qt::CaseInsensitive) == 0)
            e = ::rename(from.c_str(), to.c_str()) == 0 ? 0 : errno;
    }
    return e ? describe(e) : QString();
}

}  // namespace a2
