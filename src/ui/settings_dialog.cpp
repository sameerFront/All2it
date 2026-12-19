#include "ui/settings_dialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QRegularExpression>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTableWidget>
#include <QVBoxLayout>

#include "platform/volumes.h"
#include "common/path.h"
#include "content/worker_protocol.h"
#include "platform/shell.h"
#include "ui/format.h"
#include "ui/hotkey.h"
#include "ui/model_panel.h"
#include "ui/theme.h"

namespace a2::ui {
namespace {
QLabel* note(const QString& text, QWidget* parent) {
    auto* l = new QLabel(text, parent);
    l->setObjectName("muted");
    l->setWordWrap(true);
    return l;
}
QStringList lines(const QPlainTextEdit* e) {
    QStringList r;
    for (const auto& l : e->toPlainText().split('\n')) if (!l.trimmed().isEmpty()) r << l.trimmed();
    return r;
}
std::vector<std::string> std_(const QStringList& l) { std::vector<std::string> r; for (const auto& s : l) r.push_back(s.toStdString()); return r; }
QStringList qt(const std::vector<std::string>& l) { QStringList r; for (const auto& s : l) r << QString::fromStdString(s); return r; }
QString reasonText(std::uint32_t r) {
    using S = worker::Status;
    switch (static_cast<S>(r)) {
        case S::Protected: return QObject::tr("password-protected");
        case S::Unreadable: return QObject::tr("damaged or no permission");
        case S::Unsupported: return QObject::tr("not a text document");
        case S::Locked: return QObject::tr("in use by another program");
        case S::TooLarge: return QObject::tr("too large");
        case S::TimedOut: return QObject::tr("took too long");
        default: return QObject::tr("could not be read");
    }
}
}  // namespace

SettingsDialog::SettingsDialog(AppContext& ctx, const QList<ShortcutInfo>& shortcuts, QWidget* parent) : QDialog(parent), ctx_(ctx), shortcuts_(shortcuts) {
    setWindowTitle(tr("Settings"));
    resize(860, 620);
    auto* outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    list_ = new QListWidget(this);
    list_->setObjectName("pages");
    list_->setAccessibleName(tr("Settings pages"));
    list_->setFixedWidth(190);
    list_->setIconSize({16, 16});
    outer->addWidget(list_);
    auto* right = new QVBoxLayout;
    right->setContentsMargins(0, 0, 0, 0);
    right->setSpacing(0);
    stack_ = new QStackedWidget(this);
    right->addWidget(stack_, 1);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    box->setContentsMargins(space::xl, space::m, space::xl, space::l);
    auto* save = box->addButton(tr("Save"), QDialogButtonBox::AcceptRole);
    Theme::mark(save, "primary");
    right->addWidget(box);
    outer->addLayout(right, 1);

    page("general", tr("General"), Glyph::Settings, generalPage());
    page("indexing", tr("Indexing"), Glyph::Drive, indexingPage());
    page("content", tr("Content search"), Glyph::Document, contentPage());
    page("privacy", tr("Privacy"), Glyph::Lock, privacyPage());
    page("shortcuts", tr("Shortcuts"), Glyph::Keyboard, shortcutsPage());
    page("about", tr("About"), Glyph::Info, aboutPage());
    connect(list_, &QListWidget::currentRowChanged, stack_, &QStackedWidget::setCurrentIndex);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(box, &QDialogButtonBox::accepted, this, &SettingsDialog::save);
    list_->setCurrentRow(0);
    Theme::instance().decorate(this);
}

void SettingsDialog::page(const QString& id, const QString& title, Glyph g, QWidget* w) {
    auto* i = new QListWidgetItem(Theme::instance().icon(g), title, list_);
    i->setData(Qt::UserRole, id);
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* holder = new QWidget;
    auto* l = new QVBoxLayout(holder);
    l->setContentsMargins(space::xl, space::l, space::xl, space::l);
    l->setSpacing(space::m);
    auto* head = new QLabel(title, holder);
    head->setFont(Theme::instance().font(18, 600));
    l->addWidget(head);
    l->addWidget(w);
    l->addStretch(1);
    scroll->setWidget(holder);
    stack_->addWidget(scroll);
}
void SettingsDialog::showPage(const QString& id) {
    for (int i = 0; i < list_->count(); ++i) if (list_->item(i)->data(Qt::UserRole).toString() == id) list_->setCurrentRow(i);
}

QWidget* SettingsDialog::generalPage() {
    const Settings& s = ctx_.settings;
    auto* w = new QWidget;
    auto* f = new QFormLayout(w);
    f->setContentsMargins(0, 0, 0, 0);
    f->setHorizontalSpacing(space::xl);
    f->setVerticalSpacing(space::m);
    theme_ = new QComboBox(w);
    theme_->addItems({tr("Same as the system"), tr("Light"), tr("Dark")});
    theme_->setCurrentIndex(static_cast<int>(s.theme));
    f->addRow(tr("&Theme"), theme_);
    density_ = new QComboBox(w);
    density_->addItem(tr("Compact"), 24);
    density_->addItem(tr("Normal"), 30);
    density_->addItem(tr("Roomy"), 38);
    density_->setCurrentIndex(s.rowHeight < 27 ? 0 : s.rowHeight > 34 ? 2 : 1);
    f->addRow(tr("&List density"), density_);
    const auto check = [&](const QString& text, bool on) {
        auto* c = new QCheckBox(text, w);
        c->setChecked(on);
        f->addRow(QString(), c);
        return c;
    };
    hideHidden_ = check(tr("Leave hidden files out of results"), s.hideHidden);
    hideSystem_ = check(tr("Leave system files out of results"), s.hideSystem);
    tray_ = check(tr("Keep running in the notification area when the window is closed"), s.closeToTray);
    autostart_ = check(tr("Start when I log in"), s.startWithWindows);
    if (ctx_.data.portable) { autostart_->setEnabled(false); autostart_->setToolTip(tr("Not available in portable mode")); }
    hotkeyOn_ = check(tr("Open quick search from anywhere with"), s.hotkeyEnabled);
    hotkey_ = new QKeySequenceEdit(QKeySequence(s.hotkey, QKeySequence::PortableText), w);
    hotkey_->setMaximumSequenceLength(1);
    hotkey_->setMaximumWidth(220);
    hotkey_->setEnabled(s.hotkeyEnabled);
    connect(hotkeyOn_, &QCheckBox::toggled, hotkey_, &QWidget::setEnabled);
    if (!GlobalHotkey::supported()) {
        hotkeyOn_->setEnabled(false);
        hotkey_->setEnabled(false);
        hotkeyOn_->setToolTip(tr("This desktop does not let programs register shortcuts. In its keyboard settings, add one that runs: all2it --quick"));
    }
    f->addRow(QString(), hotkey_);
    recycleConfirm_ = check(tr("Ask before moving items to the %1").arg(shell::trashName()), s.confirmRecycle);
    permanent_ = check(tr("Allow permanent deletion with Shift+Delete (always asks first)"), s.allowPermanentDelete);
    delay_ = new QSpinBox(w);
    delay_->setRange(0, 1000);
    delay_->setSuffix(tr(" ms"));
    delay_->setValue(s.debounceMs);
    delay_->setToolTip(tr("Wait this long after a key press before searching"));
    f->addRow(tr("Search &delay"), delay_);

    auto* row = new QHBoxLayout;

    row->setSpacing(space::s);
    auto* exportButton = new QPushButton(tr("Export settings…"), w);
    auto* importButton = new QPushButton(tr("Import settings…"), w);
    row->addWidget(exportButton);
    row->addWidget(importButton);
    row->addStretch(1);
    f->addRow(QString(), row);
    connect(exportButton, &QPushButton::clicked, this, [this] {
        const QString p = QFileDialog::getSaveFileName(this, tr("Export settings"), "all2it-settings.json", tr("Settings (*.json)"));
        if (p.isEmpty()) return;
        QFile file(p);
        if (!file.open(QIODevice::WriteOnly) || file.write(ctx_.settings.toJson()) < 0) QMessageBox::warning(this, tr("Settings were not exported"), file.errorString());
    });
    connect(importButton, &QPushButton::clicked, this, [this] {
        const QString p = QFileDialog::getOpenFileName(this, tr("Import settings"), {}, tr("Settings (*.json)"));
        if (p.isEmpty()) return;
        QFile file(p);
        bool ok = false;
        Settings imported;
        if (file.open(QIODevice::ReadOnly)) imported = Settings::fromJson(file.read(16 << 20), &ok);
        if (!ok) { QMessageBox::warning(this, tr("Settings were not imported"), tr("This is not a settings file exported by All2it.")); return; }
        imported.welcomeShown = true;
        if (imported.content.enabled && !ctx_.settings.content.enabled) imported.content.enabled = false;  // reading file contents always needs consent on this PC
        ctx_.settings = imported;
        ctx_.applySettings();
        accept();
    });
    return w;
}

QWidget* SettingsDialog::indexingPage() {
    const Settings& s = ctx_.settings;
    auto* w = new QWidget;
    auto* l = new QVBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(space::m);
    fixed_ = new QCheckBox(tr("Index built-in drives"), w);
    fixed_->setChecked(s.indexing.indexFixedDrives);
    removable_ = new QCheckBox(tr("Index USB drives when they are connected"), w);
    removable_->setChecked(s.indexing.indexRemovableDrives);
    l->addWidget(fixed_);
    l->addWidget(removable_);

    drives_ = new QTableWidget(0, 5, w);
    drives_->setObjectName("plain");
    drives_->setHorizontalHeaderLabels({tr("Index"), tr("Drive"), tr("Items"), tr("Method"), tr("State")});
    drives_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    drives_->verticalHeader()->hide();
    drives_->setShowGrid(false);
    drives_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    drives_->setSelectionBehavior(QAbstractItemView::SelectRows);
    drives_->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Stretch);
    drives_->setFixedHeight(170);
    drives_->setAccessibleName(tr("Drives"));
    QStringList known;
    const auto add = [&](const QString& key, const QString& name, const VolumeStatus* v, bool on) {
        const int r = drives_->rowCount();
        drives_->insertRow(r);
        auto* c = new QTableWidgetItem;
        c->setCheckState(on ? Qt::Checked : Qt::Unchecked);
        c->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
        c->setData(Qt::UserRole, key);
        drives_->setItem(r, 0, c);
        drives_->setItem(r, 1, new QTableWidgetItem(name));
        QString method, state = tr("Not indexed");
        if (v) {
            method = v->provider == ProviderKind::NtfsMft ? tr("Fast NTFS") : v->provider == ProviderKind::FileIdScan ? tr("Folder scan") : v->provider == ProviderKind::PathScan ? tr("Folder scan") : QString();
            if (v->journal) method += tr(" + change journal");
            state = v->state == VolumeState::Indexing ? tr("Indexing") : v->state == VolumeState::Offline ? tr("Not connected") : tr("Up to date");
            if (v->denied) state += tr(", %1 folders without access").arg(formatCount(v->denied));
            if (!v->message.empty() && v->state != VolumeState::Offline) state += ". " + QString::fromStdString(v->message);
        }
        drives_->setItem(r, 2, new QTableWidgetItem(v ? formatCount(v->entries) : QString()));
        drives_->setItem(r, 3, new QTableWidgetItem(method));
        auto* st = new QTableWidgetItem(state);
        st->setToolTip(state);
        drives_->setItem(r, 4, st);
    };
    for (const auto& v : ctx_.indexing().volumes) {
        if (!sys::isVolumeRoot(v.key, v.root)) continue;
        const QString key = QString::fromStdString(v.key);
        known << key;
        add(key, QString::fromStdString(v.label.empty() ? v.root : v.label + " (" + v.root + ")"), &v, true);
    }
    for (const auto& v : sys::enumerateVolumes()) {
        const QString key = QString::fromStdString(v.key);
        if (v.network || known.contains(key)) continue;
        add(key, QString::fromStdString(v.label.empty() ? v.root : v.label + " (" + v.root + ")"), nullptr, !qt(s.indexing.disabledVolumes).contains(key));
    }
    drives_->resizeColumnsToContents();
    drives_->setColumnWidth(1, qMax(140, drives_->columnWidth(1) + 12));
    l->addWidget(drives_);
    auto* row = new QHBoxLayout;
    row->setSpacing(space::s);
    auto* rescan = new QPushButton(tr("Scan again"), w);
    auto* fast = new QPushButton(Theme::instance().icon(Glyph::Lock), tr("Fast NTFS scan"), w);
    fast->setToolTip(tr("Reads the drive's file table directly. Windows asks for administrator permission once; All2it itself keeps running without it."));
    row->addWidget(rescan);
    row->addWidget(fast);
    fast->setVisible(shell::hasFastScan());
    row->addStretch(1);
    l->addLayout(row);
    const auto scan = [this](bool mft) {
        const int r = drives_->currentRow();
        if (r >= 0) ctx_.coordinator().rescan(drives_->item(r, 0)->data(Qt::UserRole).toString().toStdString(), mft);
        else if (!mft) ctx_.coordinator().rescan({});
        else QMessageBox::information(this, tr("Fast NTFS scan"), tr("Select a drive in the list first."));
    };
    connect(rescan, &QPushButton::clicked, this, [scan] { scan(false); });
    connect(fast, &QPushButton::clicked, this, [scan] { scan(true); });

    const auto folderList = [&](const QString& title, const QString& about, const QStringList& items, bool choose) {
        auto* t = new QLabel(title, w);
        t->setObjectName("title");
        l->addWidget(t);
        l->addWidget(note(about, w));
        auto* e = new QPlainTextEdit(items.join('\n'), w);
        e->setFixedHeight(76);
        e->setLineWrapMode(QPlainTextEdit::NoWrap);
        e->setTabChangesFocus(true);
        e->setAccessibleName(title);
        l->addWidget(e);
        if (choose) {
            auto* b = new QPushButton(tr("Add folder…"), w);
            auto* h = new QHBoxLayout;
            h->setSpacing(space::s);
            h->addWidget(b);
            h->addStretch(1);
            l->addLayout(h);
            connect(b, &QPushButton::clicked, this, [this, e] {
                const QString d = QFileDialog::getExistingDirectory(this);
                if (!d.isEmpty()) e->appendPlainText(QDir::toNativeSeparators(d));
            });
        }
        return e;
    };
    extra_ = folderList(tr("Additional folders"), tr("Network folders or other places that are not on an indexed drive. One per line."), qt(s.indexing.extraFolders), true);
    excluded_ = folderList(tr("Folders to leave out"), tr("Nothing in these folders is indexed. One per line."), qt(s.indexing.exclusions.folders), true);
    patterns_ = folderList(tr("Names to leave out"), tr("Files and folders with these names, for example node_modules or ~$*. One per line."), qt(s.indexing.exclusions.namePatterns), false);
    excludedExtensions_ = new QLineEdit(qt(s.indexing.exclusions.extensions).join("; "), w);
    excludedExtensions_->setPlaceholderText(tr("tmp; bak"));
    auto* f = new QFormLayout;
    f->setHorizontalSpacing(space::l);
    f->addRow(tr("Extensions to leave out"), excludedExtensions_);
    l->addLayout(f);
    skipHidden_ = new QCheckBox(tr("Do not index hidden files"), w);
    skipHidden_->setChecked(s.indexing.exclusions.skipHidden);
    skipSystem_ = new QCheckBox(tr("Do not index system files"), w);
    skipSystem_->setChecked(s.indexing.exclusions.skipSystem);
    l->addWidget(skipHidden_);
    l->addWidget(skipSystem_);
    l->addWidget(note(tr("The name index uses %1 on disk.").arg(formatSize(ctx_.coordinator().snapshotBytes())), w));
    return w;
}

QWidget* SettingsDialog::contentPage() {
    const auto& c = ctx_.settings.content;
    auto* w = new QWidget;
    auto* l = new QVBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(space::m);
    content_ = new QCheckBox(tr("Search inside documents"), w);
    content_->setChecked(c.enabled);
    l->addWidget(content_);
    l->addWidget(note(tr("All2it then reads the files in the folders below and keeps their text in an index on this %1. The text never leaves it. Anyone who can open your user account can also read this index.").arg(shell::computerName()), w));
    const auto title = [&](const QString& t) { auto* x = new QLabel(t, w); x->setObjectName("title"); l->addWidget(x); };
    title(tr("Folders to read"));
    contentFolders_ = new QPlainTextEdit(c.folders.join('\n'), w);
    contentFolders_->setFixedHeight(84);
    contentFolders_->setLineWrapMode(QPlainTextEdit::NoWrap);
    contentFolders_->setTabChangesFocus(true);
    contentFolders_->setAccessibleName(tr("Folders to read"));
    contentFolders_->setPlaceholderText(tr("Add at least one folder"));
    l->addWidget(contentFolders_);
    auto* row = new QHBoxLayout;
    row->setSpacing(space::s);
    auto* addFolder = new QPushButton(tr("Add folder…"), w);
    auto* addDocs = new QPushButton(tr("Add my Documents"), w);
    row->addWidget(addFolder);
    row->addWidget(addDocs);
    row->addStretch(1);
    l->addLayout(row);
    connect(addFolder, &QPushButton::clicked, this, [this] { const QString d = QFileDialog::getExistingDirectory(this); if (!d.isEmpty()) contentFolders_->appendPlainText(QDir::toNativeSeparators(d)); });
    connect(addDocs, &QPushButton::clicked, this, [this] {
        const QString d = QDir::toNativeSeparators(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation));
        if (!lines(contentFolders_).contains(d, Qt::CaseInsensitive)) contentFolders_->appendPlainText(d);
    });
    title(tr("File types"));
    contentExtensions_ = new QPlainTextEdit(c.extensions.join(' '), w);
    contentExtensions_->setFixedHeight(64);
    contentExtensions_->setTabChangesFocus(true);
    contentExtensions_->setAccessibleName(tr("File types"));
    l->addWidget(contentExtensions_);
    ocr_ = new QCheckBox(tr("Also recognise text in pictures (slow; uses the recognition built into Windows)"), w);
    ocr_->setChecked(c.ocrImages);
    ocr_->setVisible(shell::hasOcr());
    l->addWidget(ocr_);
    auto* f = new QFormLayout;
    f->setHorizontalSpacing(space::xl);
    const auto spin = [&](const QString& label, int lo, int hi, int v, const QString& suffix) {
        auto* x = new QSpinBox(w);
        x->setRange(lo, hi);
        x->setValue(v);
        x->setSuffix(suffix);
        x->setFixedWidth(130);
        f->addRow(label, x);
        return x;
    };
    maxFile_ = spin(tr("Skip files larger than"), 1, 1024, c.maxFileMB, tr(" MB"));
    maxPages_ = spin(tr("Read at most"), 1, 10000, c.maxPages, tr(" pages"));
    timeout_ = spin(tr("Give up on a file after"), 5, 600, c.timeoutSeconds, tr(" s"));
    cpu_ = spin(tr("Use at most"), 5, 100, c.cpuPercent, tr(" % of the processor"));
    cpu_->setFixedWidth(200);
    workers_ = spin(tr("Files read at the same time"), 1, 8, c.workers, {});
    l->addLayout(f);
    if (AppContext::meaningAvailable()) {
        title(tr("Search by meaning"));
        meaning_ = new QCheckBox(tr("Also find documents that match a description, in any wording (Arabic, English and about 90 more languages)"), w);
        meaning_->setChecked(c.meaning);
        l->addWidget(meaning_);
        model_ = new ModelPanel(ctx_, w);
        l->addWidget(model_);
    }
    const ContentStatus& st = ctx_.contentStatus();
    l->addWidget(note(tr("%1 documents indexed, %2 waiting, %3 could not be read. The content index uses %4 on disk.")
                          .arg(formatCount(st.indexed), formatCount(st.pending), formatCount(st.failed), formatSize(st.databaseBytes)), w));
    auto* actions = new QHBoxLayout;
    actions->setSpacing(space::s);
    auto* failed = new QPushButton(tr("Show unread files…"), w);
    auto* retry = new QPushButton(tr("Try them again"), w);
    auto* clear = new QPushButton(tr("Delete content index…"), w);
    failed->setEnabled(st.failed > 0);
    retry->setEnabled(st.failed > 0);
    clear->setEnabled(st.indexed + st.failed > 0);
    actions->addWidget(failed);
    actions->addWidget(retry);
    actions->addWidget(clear);
    actions->addStretch(1);
    l->addLayout(actions);
    connect(failed, &QPushButton::clicked, this, &SettingsDialog::showFailures);
    connect(retry, &QPushButton::clicked, this, [this, retry] { if (ctx_.content()) ctx_.content()->retryFailed(); retry->setEnabled(false); });
    connect(clear, &QPushButton::clicked, this, [this, clear] {
        QMessageBox m(QMessageBox::Question, tr("Delete the content index?"), tr("The stored text of all documents is deleted. Your files are not touched. If content search stays on, the documents are read again."), QMessageBox::Cancel, this);
        auto* yes = m.addButton(tr("Delete index"), QMessageBox::AcceptRole);
        m.exec();
        if (m.clickedButton() != yes || !ctx_.content()) return;
        ctx_.content()->clear();
        if (ctx_.meaning()) ctx_.meaning()->clear();
        clear->setEnabled(false);
    });
    return w;
}

void SettingsDialog::showFailures() {
    if (!ctx_.content()) return;
    QDialog d(this);
    d.setWindowTitle(tr("Files that could not be read"));
    d.resize(720, 420);
    auto* l = new QVBoxLayout(&d);
    auto* t = new QTableWidget(0, 2, &d);
    t->setObjectName("plain");
    t->setHorizontalHeaderLabels({tr("File"), tr("Reason")});
    t->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    t->setColumnWidth(1, 200);
    t->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    t->verticalHeader()->hide();
    t->setShowGrid(false);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    const auto failures = ctx_.content()->failures(1000);
    const auto lock = ctx_.index.read();
    for (const auto& f : failures) {
        const auto refs = ctx_.index.findAll(f.volume, f.fileId);
        if (refs.empty()) continue;
        const int r = t->rowCount();
        t->insertRow(r);
        t->setItem(r, 0, new QTableWidgetItem(QString::fromStdString(ctx_.index.path(refs[0]))));
        t->setItem(r, 1, new QTableWidgetItem(reasonText(f.reason)));
    }
    l->addWidget(t);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Close, &d);
    connect(box, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    l->addWidget(box);
    Theme::instance().decorate(&d);
    d.exec();
}

QWidget* SettingsDialog::privacyPage() {
    auto* w = new QWidget;
    auto* l = new QVBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(space::m);
    l->addWidget(note(tr("All2it works entirely on this %1. It sends no statistics and needs no account. It uses the network only if you press Download for the language model in the Contents settings.").arg(shell::computerName()), w));
    history_ = new QCheckBox(tr("Remember recent searches"), w);
    history_->setChecked(ctx_.settings.historyEnabled);
    l->addWidget(history_);
    auto* row = new QHBoxLayout;
    row->setSpacing(space::s);
    auto* clear = new QPushButton(tr("Clear recent searches"), w);
    clear->setEnabled(!ctx_.history.items().isEmpty());
    auto* folder = new QPushButton(tr("Show data folder"), w);
    row->addWidget(clear);
    row->addWidget(folder);
    row->addStretch(1);
    l->addLayout(row);
    connect(clear, &QPushButton::clicked, this, [this, clear] { ctx_.history.clear(); Q_EMIT ctx_.historyChanged(); clear->setEnabled(false); });
    connect(folder, &QPushButton::clicked, this, [this] { shell::open(ctx_.data.dir); });
    l->addWidget(note(tr("Settings, index and log are stored in %1. The log contains counts and error codes, never file names or search text.").arg(QDir::toNativeSeparators(ctx_.data.dir)), w));
    return w;
}

QWidget* SettingsDialog::shortcutsPage() {
    auto* w = new QWidget;
    auto* l = new QVBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->addWidget(note(tr("Select a field and press the new keys. Clear a field to remove its shortcut."), w));
    auto* f = new QFormLayout;
    f->setHorizontalSpacing(space::xl);
    f->setVerticalSpacing(space::s);
    for (const auto& s : shortcuts_) {
        auto* e = new QKeySequenceEdit(s.current, w);
        e->setClearButtonEnabled(true);
        e->setMaximumSequenceLength(1);
        e->setMaximumWidth(220);
        f->addRow(s.title, e);
        keys_.append({s, e});
    }
    l->addLayout(f);
    auto* reset = new QPushButton(tr("Restore defaults"), w);
    auto* row = new QHBoxLayout;
    row->setSpacing(space::s);
    row->addWidget(reset);
    row->addStretch(1);
    l->addLayout(row);
    connect(reset, &QPushButton::clicked, this, [this] { for (const auto& [s, e] : keys_) e->setKeySequence(s.standard); });
    return w;
}

QWidget* SettingsDialog::aboutPage() {
    auto* w = new QWidget;
    auto* l = new QVBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(space::m);
    auto* name = new QLabel(QStringLiteral("All2it " A2_VERSION), w);
    name->setFont(Theme::instance().font(15, 600));
    l->addWidget(name);
    l->addWidget(note(tr("Fast, private file search. Version %1.").arg(QCoreApplication::applicationVersion()), w));
    l->addWidget(note(tr("Uses Qt %1 under the GNU LGPL version 3, including PDFium (BSD and Apache 2.0). Qt is linked as separate library files, which you may replace. Full texts are in the licenses folder that comes with the program.").arg(qVersion()), w));
    const auto usage = shell::processUsage();
    l->addWidget(note(tr("Memory in use: %1. Files known: %2.").arg(formatSize(usage.privateBytes), formatCount([this] { quint64 n = 0; for (const auto& v : ctx_.indexing().volumes) n += v.entries; return n; }())), w));
    return w;
}

void SettingsDialog::save() {
    // Validate before anything is changed.
    const QString hot = hotkey_->keySequence().toString(QKeySequence::PortableText);
    if (hotkeyOn_->isChecked() && !GlobalHotkey::usable(hotkey_->keySequence())) {
        showPage("general");
        QMessageBox::warning(this, tr("This shortcut cannot be used"), kSep == '\\' ? tr("Combine a letter or number with Ctrl, Alt or the Windows key.") : tr("Combine a letter or number with Ctrl, Alt or the Super or Command key."));
        return;
    }
    QHash<QString, QString> used;
    for (const auto& [s, e] : keys_) {
        const QString k = e->keySequence().toString(QKeySequence::PortableText);
        if (k.isEmpty()) continue;
        if (used.contains(k)) {
            showPage("shortcuts");
            QMessageBox::warning(this, tr("Two commands share a shortcut"), tr("%1 is used for both “%2” and “%3”.").arg(e->keySequence().toString(QKeySequence::NativeText), used[k], s.title));
            return;
        }
        used[k] = s.title;
    }
    if (content_->isChecked() && lines(contentFolders_).isEmpty()) {
        showPage("content");
        QMessageBox::information(this, tr("No folder chosen"), tr("Add at least one folder whose documents should be searchable, or turn content search off."));
        return;
    }
    Settings& s = ctx_.settings;
    s.theme = static_cast<Settings::Theme>(theme_->currentIndex());
    s.rowHeight = density_->currentData().toInt();
    s.hideHidden = hideHidden_->isChecked();
    s.hideSystem = hideSystem_->isChecked();
    s.closeToTray = tray_->isChecked();
    s.startWithWindows = autostart_->isChecked();
    s.hotkeyEnabled = hotkeyOn_->isChecked();
    s.hotkey = hot;
    s.confirmRecycle = recycleConfirm_->isChecked();
    s.allowPermanentDelete = permanent_->isChecked();
    s.debounceMs = delay_->value();
    s.historyEnabled = history_->isChecked();

    auto& ix = s.indexing;
    ix.indexFixedDrives = fixed_->isChecked();
    ix.indexRemovableDrives = removable_->isChecked();
    for (int r = 0; r < drives_->rowCount(); ++r) {
        const std::string key = drives_->item(r, 0)->data(Qt::UserRole).toString().toStdString();
        std::erase(ix.disabledVolumes, key);
        if (drives_->item(r, 0)->checkState() != Qt::Checked) ix.disabledVolumes.push_back(key);
    }
    ix.extraFolders = std_(lines(extra_));
    ix.exclusions.folders = std_(lines(excluded_));
    ix.exclusions.namePatterns = std_(lines(patterns_));
    static const QRegularExpression separators("[;,\\s]+");
    ix.exclusions.extensions = std_(excludedExtensions_->text().split(separators, Qt::SkipEmptyParts));
    ix.exclusions.skipHidden = skipHidden_->isChecked();
    ix.exclusions.skipSystem = skipSystem_->isChecked();

    auto& c = s.content;
    c.enabled = content_->isChecked();
    c.folders = lines(contentFolders_);
    c.extensions.clear();
    for (QString e : contentExtensions_->toPlainText().split(separators, Qt::SkipEmptyParts)) { e = e.toLower().remove('.').remove('*'); if (!e.isEmpty() && !c.extensions.contains(e)) c.extensions << e; }
    c.ocrImages = ocr_->isChecked();
    if (meaning_) c.meaning = meaning_->isChecked();
    c.maxFileMB = maxFile_->value();
    c.maxPages = maxPages_->value();
    c.timeoutSeconds = timeout_->value();
    c.cpuPercent = cpu_->value();
    c.workers = workers_->value();

    s.shortcuts.clear();
    for (const auto& [info, e] : keys_) if (e->keySequence() != info.standard) s.shortcuts[info.id] = e->keySequence().toString(QKeySequence::PortableText);
    ctx_.applySettings();
    accept();
}

}  // namespace a2::ui
