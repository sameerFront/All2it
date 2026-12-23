#include <QAction>
#include <QClipboard>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QProgressDialog>
#include <QPushButton>
#include <QUrl>

#include "application/export.h"
#include "common/path.h"
#include "platform/shell.h"
#include "ui/bulk_rename_dialog.h"
#include "ui/filter_bar.h"
#include "ui/format.h"
#include "ui/main_window.h"
#include "ui/results_view.h"
#include "ui/search_field.h"
#include "ui/sidebar.h"

namespace a2::ui {
namespace {
constexpr qsizetype kManyItems = 20;  // from here on, opening everything at once needs a confirmation

// A question whose buttons say what will happen. Cancel is the default for anything that removes files.
bool confirm(QWidget* parent, const QString& title, const QString& text, const QString& yes, bool danger) {
    QMessageBox m(QMessageBox::NoIcon, title, text, QMessageBox::Cancel, parent);
    auto* b = m.addButton(yes, QMessageBox::AcceptRole);
    Theme::mark(b, danger ? "danger" : "primary");
    if (danger) m.setDefaultButton(QMessageBox::Cancel);
    else m.setDefaultButton(b);
    Theme::instance().decorate(&m);
    m.exec();
    return m.clickedButton() == b;
}
}  // namespace

QString MainWindow::listed(const QStringList& paths) const {
    QStringList names;
    for (const auto& p : paths.mid(0, 6)) names << QFileInfo(p).fileName();
    if (paths.size() > 6) names << tr("and %1 more").arg(formatCount(static_cast<quint64>(paths.size() - 6)));
    return names.join('\n');
}

void MainWindow::notify(const QString& text) {
    if (ctx_.operations().busy()) return;
    operationText_->setText(text);
    operationProgress_->hide();
    operationCancel_->hide();
    operation_->show();
    noticeTimer_.start(4000);
}

void MainWindow::contextMenu(const QPoint& global) {
    QMenu m(this);
    const auto rows = view_->selectedRows();
    const auto put = [&](std::initializer_list<const char*> ids) { for (const char* id : ids) m.addAction(action(id)); };
    put({"open", "folder", "openWith"});
    m.addSeparator();
    put({"copyPath", "copyName", "copyFiles"});
    m.addSeparator();
    put({"copyTo", "moveTo", "rename", "recycle"});
    if (ctx_.settings.allowPermanentDelete) put({"delete"});
    m.addSeparator();
    if (rows.size() == 1) {
        if (const Row* r = view_->results().row(rows.first())) {
            const QString where = r->isFolder() ? r->path() : r->folder;
            connect(m.addAction(Theme::instance().icon(Glyph::Search), r->isFolder() ? tr("Search in this folder") : tr("Search in the same folder")), &QAction::triggered, this, [this, where] {
                FilterState f = filters_->state();
                f.location = where;
                filters_->setState(f);
                sidebar_->setLocation(where);
                setQuery({});
            });
        }
        put({"favorite"});
    }
    put({"exportSelected", "properties"});
    m.setDefaultAction(action("open"));
    m.exec(global);
}

void MainWindow::openPath(const QString& path) {
    // Opening hands the file to the system exactly as a double-click in its file manager does, including its security prompts.
    if (const QString e = shell::open(path); !e.isEmpty()) QMessageBox::warning(this, tr("This item could not be opened"), QFileInfo(path).fileName() + "\n\n" + e);
}
void MainWindow::openSelected() {
    const QStringList p = view_->selectedPaths();
    if (p.isEmpty()) return;
    if (p.size() >= kManyItems && !confirm(this, tr("Open %1 items?").arg(p.size()), tr("All of them will be opened at once."), tr("Open all"), false)) return;
    remember();
    for (const auto& x : p) openPath(x);
}
void MainWindow::openFolder(const QStringList& paths) {
    if (paths.isEmpty()) return;
    remember();
    if (const QString e = shell::revealInFolder(paths); !e.isEmpty()) QMessageBox::warning(this, tr("The folder could not be opened"), e);
}
void MainWindow::openWithDialog() {
    const QStringList p = view_->selectedPaths();
    if (p.size() != 1) return;
    if (const QString e = shell::openWith(p[0], this); !e.isEmpty()) QMessageBox::warning(this, tr("This item could not be opened"), e);
}
void MainWindow::showProperties() {
    const QStringList p = view_->selectedPaths();
    if (p.isEmpty()) return;
    if (const QString e = shell::showProperties(p.mid(0, 1000), this); !e.isEmpty()) QMessageBox::warning(this, tr("The properties could not be shown"), e);
}

void MainWindow::copyText(bool namesOnly) {
    QStringList p = view_->selectedPaths();
    if (p.isEmpty()) return;
    if (namesOnly) for (auto& x : p) x = x.section(QLatin1Char(kSep), -1);
    QGuiApplication::clipboard()->setText(p.join(kSep == '\\' ? "\r\n" : "\n"));
    notify(p.size() == 1 ? (namesOnly ? tr("Name copied") : tr("Path copied")) : (namesOnly ? tr("%1 names copied") : tr("%1 paths copied")).arg(formatCount(static_cast<quint64>(p.size()))));
}
void MainWindow::copyFiles() {
    QList<QUrl> urls;
    for (const auto& p : view_->selectedPaths()) urls << QUrl::fromLocalFile(QDir::fromNativeSeparators(p));
    if (urls.isEmpty()) return;
    auto* m = new QMimeData;
    m->setUrls(urls);
    QGuiApplication::clipboard()->setMimeData(m);
    notify(tr("%1 items ready to paste").arg(formatCount(static_cast<quint64>(urls.size()))));
}

// ---------------------------------------------------------------- changing files

bool MainWindow::startOperation(const FileOperation& op) {
    if (!ctx_.operations().start(op)) {
        QMessageBox::information(this, tr("Still busy"), tr("Another file operation is running. Wait for it to finish or cancel it."));
        return false;
    }
    noticeTimer_.stop();
    operationText_->setText(tr("Preparing…"));
    operationProgress_->setValue(0);
    operationProgress_->show();
    operationCancel_->setEnabled(true);
    operationCancel_->show();
    operation_->show();
    return true;
}

void MainWindow::operationFinished(const FileOperation& op, const FileOperationResult& r) {
    using K = FileOperation::Kind;
    const QString n = formatCount(static_cast<quint64>(r.succeeded));
    QString done = op.kind == K::Copy ? tr("%1 items copied").arg(n) : op.kind == K::Move ? tr("%1 items moved").arg(n) : op.kind == K::Recycle ? tr("%1 items moved to the %2").arg(n, shell::trashName()) : tr("%1 items deleted").arg(n);
    if (r.cancelled) done = tr("Cancelled. %1").arg(done);
    if (r.skipped) done += tr(", %1 skipped").arg(r.skipped);
    if (!r.failures.isEmpty()) done += tr(", %1 failed").arg(r.failures.size());
    operation_->hide();
    notify(done);
    if (r.failures.isEmpty()) return;
    QStringList lines;
    for (const auto& f : r.failures.mid(0, 200)) lines << QDir::toNativeSeparators(f.path) + "\n    " + f.reason;
    QMessageBox m(QMessageBox::Warning, tr("Some items were not processed"), done + "\n\n" + QFileInfo(r.failures[0].path).fileName() + ": " + r.failures[0].reason, QMessageBox::Close, this);
    if (r.failures.size() > 1) m.setDetailedText(lines.join('\n'));
    m.exec();
}

void MainWindow::recycle(const QStringList& paths) {
    if (paths.isEmpty()) return;
    const QString title = paths.size() == 1 ? tr("Move to the %1?").arg(shell::trashName()) : tr("Move %1 items to the %2?").arg(formatCount(static_cast<quint64>(paths.size())), shell::trashName());
    // Several items are always confirmed; the question can be switched off only for single ones.
    if ((ctx_.settings.confirmRecycle || paths.size() > 1) && !confirm(window(), title, listed(paths), tr("Move to %1").arg(shell::trashName()), false)) return;
    startOperation({FileOperation::Kind::Recycle, paths, {}, {}});
}

void MainWindow::removePermanently() {
    if (!ctx_.settings.allowPermanentDelete) return;
    const QStringList p = view_->selectedPaths();
    if (p.isEmpty()) return;
    if (!confirm(this, p.size() == 1 ? tr("Delete this item permanently?") : tr("Delete %1 items permanently?").arg(formatCount(static_cast<quint64>(p.size()))), listed(p) + "\n\n" + tr("This cannot be undone."), tr("Delete permanently"), true)) return;
    startOperation({FileOperation::Kind::DeletePermanently, p, {}, {}});
}

void MainWindow::transfer(bool move) {
    const QStringList p = view_->selectedPaths();
    if (p.isEmpty()) return;
    const QString to = QFileDialog::getExistingDirectory(this, move ? tr("Move to folder") : tr("Copy to folder"), QFileInfo(p[0]).path());
    if (to.isEmpty()) return;
    FileOperation op{move ? FileOperation::Kind::Move : FileOperation::Kind::Copy, p, to, FileOperation::Collision::KeepBoth};
    const QStringList hit = FileOperationRunner::collisions(p, to);
    if (!hit.isEmpty() && !(move && hit.size() == p.size() && QFileInfo(p[0]).dir() == QDir(to))) {
        QMessageBox m(QMessageBox::Question, tr("Some names already exist"), tr("%1 items with the same name are already in this folder:").arg(hit.size()) + "\n\n" + hit.mid(0, 6).join('\n'), QMessageBox::Cancel, this);
        auto* both = m.addButton(tr("Keep both"), QMessageBox::AcceptRole);
        auto* skip = m.addButton(tr("Skip these"), QMessageBox::AcceptRole);
        auto* replace = m.addButton(tr("Replace"), QMessageBox::DestructiveRole);
        m.setDefaultButton(both);
        Theme::instance().decorate(&m);
        m.exec();
        if (m.clickedButton() == skip) op.collision = FileOperation::Collision::Skip;
        else if (m.clickedButton() == replace) op.collision = FileOperation::Collision::Replace;
        else if (m.clickedButton() != both) return;
    } else if (move && p.size() > 1 && !confirm(this, tr("Move %1 items?").arg(formatCount(static_cast<quint64>(p.size()))), tr("To %1").arg(QDir::toNativeSeparators(to)) + "\n\n" + listed(p), tr("Move"), false)) {
        return;
    }
    startOperation(op);
}

void MainWindow::renameSelected() {
    const QStringList p = view_->selectedPaths();
    if (p.isEmpty()) return;
    if (p.size() > 5000) { QMessageBox::information(this, tr("Too many items"), tr("Up to 5,000 items can be renamed at once.")); return; }
    if (p.size() > 1) {
        BulkRenameDialog d(p, this);
        if (d.exec() == QDialog::Accepted) notify(tr("%1 items renamed").arg(p.size()));
        return;
    }
    const QFileInfo f(p[0]);
    QInputDialog d(this);
    d.setWindowTitle(tr("Rename"));
    d.setLabelText(tr("New name:"));
    d.setTextValue(f.fileName());
    d.resize(460, 120);
    if (auto* e = d.findChild<QLineEdit*>()) {  // select the name without its extension, like Explorer
        const qsizetype dot = f.isDir() ? -1 : f.fileName().lastIndexOf('.');
        QMetaObject::invokeMethod(e, [e, dot] { e->setSelection(0, static_cast<int>(dot > 0 ? dot : e->text().size())); }, Qt::QueuedConnection);
    }
    Theme::instance().decorate(&d);
    while (d.exec() == QDialog::Accepted) {
        const QString error = renameItem(p[0], d.textValue().trimmed());
        if (error.isEmpty()) { notify(tr("Renamed")); return; }
        d.setLabelText(error + "\n" + tr("New name:"));
    }
}

void MainWindow::exportList(bool selectedOnly) {
    const auto response = view_->results().response();
    if (!response) return;
    QString filter;
    const QString file = QFileDialog::getSaveFileName(this, selectedOnly ? tr("Export selected paths") : tr("Export results"), QDir::homePath() + (selectedOnly ? "/paths.txt" : "/results.csv"),
                                                      selectedOnly ? tr("Text, one path per line (*.txt);;Table (*.csv)") : tr("Table (*.csv);;Text, one path per line (*.txt)"), &filter);
    if (file.isEmpty()) return;
    std::vector<EntryRef> refs;
    if (selectedOnly) for (int r : view_->selectedRows()) refs.push_back(response->result.refs[static_cast<std::size_t>(r)]);
    else refs = response->result.refs;
    ExportOptions o{file.endsWith(".csv", Qt::CaseInsensitive) ? ExportOptions::Format::Csv : ExportOptions::Format::Txt};
    QProgressDialog progress(tr("Writing %1 rows…").arg(formatCount(refs.size())), tr("Cancel"), 0, 100, this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(400);
    std::atomic<bool> cancel{false};
    const QString error = exportResults(ctx_.index, refs, response->result.epoch, file, o, &cancel, [&](int p) { progress.setValue(p); if (progress.wasCanceled()) cancel = true; });
    progress.reset();
    if (error.isEmpty()) notify(tr("%1 rows exported").arg(formatCount(refs.size())));
    else if (!cancel) QMessageBox::warning(this, tr("The results were not exported"), error);
}

void MainWindow::addFavorite() {
    const auto rows = view_->selectedRows();
    if (rows.isEmpty()) return;
    const Row* r = view_->results().row(rows.first());
    if (!r) return;
    const QString f = r->isFolder() ? r->path() : r->folder;
    if (ctx_.settings.favorites.contains(f, Qt::CaseInsensitive)) { notify(tr("Already a favorite")); return; }
    ctx_.settings.favorites << f;
    ctx_.applySettings();
    notify(tr("Added to favorites"));
}

}  // namespace a2::ui
