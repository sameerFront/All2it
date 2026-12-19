#include <QAction>
#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QStandardPaths>
#include <QToolButton>
#include <QVBoxLayout>

#include <memory>

#include "ui/command_palette.h"
#include "platform/volumes.h"
#include "platform/shell.h"
#include "ui/filter_bar.h"
#include "ui/main_window.h"
#include "ui/preview_panel.h"
#include "ui/results_view.h"
#include "ui/search_field.h"
#include "ui/settings_dialog.h"
#include "ui/sidebar.h"
#include "ui/tools_window.h"

namespace a2::ui {

QAction* MainWindow::add(const QString& id, const QString& text, Glyph g, const QString& key, const std::function<void()>& run, QWidget* scope) {
    auto* a = new QAction(Theme::instance().icon(g), text, this);
    connect(a, &QAction::triggered, this, run);
    standardKeys_[id] = QKeySequence(key, QKeySequence::PortableText);
    // Commands on files react only while the list has the focus, so Delete and Ctrl+C keep their meaning in the search box.
    if (scope) a->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    (scope ? scope : this)->addAction(a);
    actions_[id] = a;
    actionOrder_ << id;
    return a;
}

void MainWindow::buildActions() {
    add("open", tr("Open"), Glyph::OpenFile, "", [this] { openSelected(); });
    add("folder", tr("Show in folder"), Glyph::OpenFolder, "", [this] { openFolder(view_->selectedPaths()); });
    add("openWith", tr("Open with…"), Glyph::OpenFile, "", [this] { openWithDialog(); });
    add("copyPath", tr("Copy full path"), Glyph::Copy, "Ctrl+C", [this] { copyText(false); }, view_);
    add("copyName", tr("Copy name"), Glyph::Copy, "Ctrl+Shift+C", [this] { copyText(true); }, view_);
    add("copyFiles", tr("Copy files to clipboard"), Glyph::Copy, "Ctrl+Alt+C", [this] { copyFiles(); }, view_);
    add("copyTo", tr("Copy to folder…"), Glyph::MoveTo, "", [this] { transfer(false); });
    add("moveTo", tr("Move to folder…"), Glyph::MoveTo, "", [this] { transfer(true); });
    add("rename", tr("Rename…"), Glyph::Rename, "F2", [this] { renameSelected(); }, view_);
    add("recycle", tr("Move to %1").arg(shell::trashName()), Glyph::Delete, "Del", [this] { recycle(view_->selectedPaths()); }, view_);
    add("delete", tr("Delete permanently…"), Glyph::Delete, "Shift+Del", [this] { removePermanently(); }, view_);
    add("properties", tr("Properties"), Glyph::Info, "Alt+Return", [this] { showProperties(); }, view_);
    add("favorite", tr("Add folder to favorites"), Glyph::Star, "Ctrl+D", [this] { addFavorite(); });
    add("selectAll", tr("Select all"), Glyph::Check, "Ctrl+A", [this] { view_->selectAll(); }, view_);
    add("invert", tr("Invert selection"), Glyph::Check, "Ctrl+I", [this] { view_->invertSelection(); }, view_);
    add("exportSelected", tr("Export selected paths…"), Glyph::Export, "", [this] { exportList(true); });
    add("export", tr("Export results…"), Glyph::Export, "Ctrl+E", [this] { exportList(false); });
    add("focusSearch", tr("Go to search box"), Glyph::Search, "Ctrl+F", [this] { search_->edit().setFocus(); search_->edit().selectAll(); });
    add("contents", tr("Switch between names and contents"), Glyph::Document, "Ctrl+Shift+F", [this] { filters_->setContentMode(!filters_->contentMode()); });
    add("filters", tr("More filters…"), Glyph::Filter, "Ctrl+Shift+L", [this] { filters_->editAdvanced(); });
    add("saveSearch", tr("Save this search…"), Glyph::Save, "Ctrl+S", [this] { saveSearch(); });
    add("quick", tr("Quick search window"), Glyph::Search, "", [this] { Q_EMIT quickSearchRequested(); });
    add("preview", tr("Preview panel"), Glyph::Panel, "Ctrl+P", [this] {
        ctx_.settings.showPreview = action("preview")->isChecked();
        preview_->setVisible(ctx_.settings.showPreview);
        updateSelection();
    })->setCheckable(true);
    add("sidebar", tr("Sidebar"), Glyph::Panel, "Ctrl+B", [this] {
        ctx_.settings.showSidebar = action("sidebar")->isChecked();
        sidebar_->setVisible(ctx_.settings.showSidebar);
    })->setCheckable(true);
    add("usage", tr("Disk usage"), Glyph::Pie, "", [this] { openTools(ToolsWindow::Usage); });
    add("duplicates", tr("Find duplicates"), Glyph::Copy, "", [this] { openTools(ToolsWindow::Duplicates); });
    add("large", tr("Find large files"), Glyph::Ruler, "", [this] { openTools(ToolsWindow::Large); });
    add("old", tr("Find old files"), Glyph::Calendar, "", [this] { openTools(ToolsWindow::Old); });
    add("empty", tr("Find empty folders"), Glyph::Folder, "", [this] { openTools(ToolsWindow::Empty); });
    add("similar", tr("Find similar files"), Glyph::Text, "", [this] { openTools(ToolsWindow::Names); });
    add("pause", tr("Pause indexing"), Glyph::Pause, "", [this] { ctx_.setPaused(!ctx_.paused()); });
    add("rescan", tr("Scan all drives again"), Glyph::Refresh, "F5", [this] { ctx_.coordinator().rescan({}); });
    add("palette", tr("Commands"), Glyph::Command, "Ctrl+K", [this] { openPalette(); });
    add("settings", tr("Settings"), Glyph::Settings, "Ctrl+,", [this] { openSettings(); });
    add("quit", tr("Exit All2it"), Glyph::Clear, "Ctrl+Q", [this] { Q_EMIT quitRequested(); });
    connect(paletteButton_, &QToolButton::clicked, action("palette"), &QAction::trigger);
    previewButton_->setCheckable(true);
    connect(action("preview"), &QAction::toggled, previewButton_, &QToolButton::setChecked);
    connect(previewButton_, &QToolButton::clicked, action("preview"), &QAction::trigger);
    connect(moreButton_, &QToolButton::clicked, this, [this] {
        const std::unique_ptr<QMenu> m(moreMenu());
        m->exec(moreButton_->mapToGlobal(QPoint(moreButton_->width() - m->sizeHint().width(), moreButton_->height() + 4)));
    });
    applyShortcuts();
}

void MainWindow::applyShortcuts() {
    const auto& custom = ctx_.settings.shortcuts;
    for (auto it = actions_.begin(); it != actions_.end(); ++it)
        (*it)->setShortcut(custom.contains(it.key()) ? QKeySequence(custom[it.key()], QKeySequence::PortableText) : standardKeys_[it.key()]);
    const auto tip = [this](QToolButton* b, const QString& text, const char* id) {
        const QString k = action(id)->shortcut().toString(QKeySequence::NativeText);
        b->setToolTip(k.isEmpty() ? text : QStringLiteral("%1 (%2)").arg(text, k));
    };
    tip(paletteButton_, tr("Commands"), "palette");
    tip(previewButton_, tr("Preview panel"), "preview");
    moreButton_->setToolTip(tr("Menu"));
}

QMenu* MainWindow::moreMenu() {
    auto* m = new QMenu(this);
    for (const char* id : {"saveSearch", "export", "-", "usage", "duplicates", "large", "old", "empty", "similar", "-", "sidebar", "preview", "quick", "-", "pause", "rescan", "-", "settings", "quit"}) {
        if (*id == '-') m->addSeparator();
        else m->addAction(action(id));
    }
    return m;
}

void MainWindow::openPalette() {
    QList<QAction*> all;
    for (const auto& id : actionOrder_) if (id != "palette") all << action(id);
    (new CommandPalette(all, this))->show();
}

void MainWindow::openSettings(const QString& page) {
    QList<SettingsDialog::ShortcutInfo> keys;
    for (const auto& id : actionOrder_) keys.append({id, QString(action(id)->text()).remove("…"), action(id)->shortcut(), standardKeys_[id]});
    SettingsDialog d(ctx_, keys, this);
    if (!page.isEmpty()) d.showPage(page);
    d.exec();
}

void MainWindow::openTools(int tool) {
    if (!tools_) {
        tools_ = new ToolsWindow(ctx_, this);
        connect(tools_, &ToolsWindow::openPath, this, &MainWindow::openPath);
        connect(tools_, &ToolsWindow::openFolder, this, &MainWindow::openFolder);
        connect(tools_, &ToolsWindow::recycle, this, &MainWindow::recycle);
        connect(tools_, &ToolsWindow::searchKind, this, [this](const QString& kind, const QString& scope) {
            FilterState f;
            f.kind = kind == "other" ? QStringLiteral("file") : kind;
            f.location = scope;
            filters_->setState(f);
            filters_->setContentMode(false);
            sidebar_->setLocation(scope);
            bringToFront();
            setQuery({});
        });
    }
    tools_->open(static_cast<ToolsWindow::Tool>(tool), filters_->state().location);
}

// ---------------------------------------------------------------- history and saved searches

void MainWindow::remember() {
    if (!ctx_.settings.historyEnabled || search_->text().trimmed().size() < 2) return;
    ctx_.history.add(search_->text(), ctx_.settings.historyLimit);
    Q_EMIT ctx_.historyChanged();
}

void MainWindow::showHistory(const QPoint& global) {
    QMenu m(this);
    const QString typed = search_->text().trimmed();
    QStringList items = typed.isEmpty() ? QStringList() : ctx_.history.suggestions(typed, 12);
    if (items.isEmpty()) items = ctx_.history.items().mid(0, 12);
    for (const auto& t : items)
        connect(m.addAction(Theme::instance().icon(Glyph::History), QString(t).replace('&', "&&")), &QAction::triggered, this, [this, t] { setQuery(t); });
    if (items.isEmpty()) {
        m.addAction(ctx_.settings.historyEnabled ? tr("No recent searches yet") : tr("Recent searches are turned off"))->setEnabled(false);
    } else {
        m.addSeparator();
        connect(m.addAction(tr("Clear recent searches")), &QAction::triggered, this, [this] { ctx_.history.clear(); Q_EMIT ctx_.historyChanged(); });
    }
    m.exec(global);
}

void MainWindow::saveSearch() {
    bool ok = false;
    const QString suggested = search_->text().trimmed().isEmpty() ? filters_->state().toQuery() : search_->text().trimmed();
    const QString name = QInputDialog::getText(this, tr("Save search"), tr("Name:"), QLineEdit::Normal, suggested, &ok).trimmed();
    if (!ok || name.isEmpty()) return;
    const SavedSearch s{name, filters_->meaningMode() ? "about:\"" + search_->text().remove('"') + '"' : search_->text(), filters_->state(), filters_->contentMode(), search_->regex(), search_->caseSensitive(), search_->matchPath()};
    auto& all = ctx_.settings.saved;
    const auto same = std::find_if(all.begin(), all.end(), [&](const SavedSearch& x) { return x.name.compare(name, Qt::CaseInsensitive) == 0; });
    if (same != all.end()) *same = s;
    else all.append(s);
    ctx_.applySettings();
    notify(tr("Saved as “%1”").arg(name));
}

void MainWindow::applySaved(int i) {
    if (i < 0 || i >= ctx_.settings.saved.size()) return;
    const SavedSearch s = ctx_.settings.saved[i];
    search_->setSwitches(s.caseSensitive, s.regex, s.matchPath);
    filters_->setState(s.filters);
    sidebar_->setLocation(s.filters.location);
    filters_->setContentMode(s.content);
    setQuery(s.text);
}

// ---------------------------------------------------------------- first start

bool showWelcome(AppContext& ctx, QWidget* parent) {
    auto& th = Theme::instance();
    QDialog d(parent);
    d.setWindowTitle("All2it");
    d.setMinimumWidth(520);
    auto* l = new QVBoxLayout(&d);
    l->setContentsMargins(32, space::xl, 32, space::xl);
    l->setSpacing(space::m);
    auto* title = new QLabel(QObject::tr("Find any file as you type"), &d);
    title->setFont(th.font(22, 600));
    l->addWidget(title);
    const auto note = [&](const QString& t) {
        auto* x = new QLabel(t, &d);
        x->setObjectName("muted");
        x->setWordWrap(true);
        l->addWidget(x);
    };
    const auto head = [&](const QString& t) {
        auto* x = new QLabel(t, &d);
        x->setObjectName("title");
        l->addSpacing(space::s);
        l->addWidget(x);
    };
    note(QObject::tr("All2it first reads the names of your files once, which takes from a few seconds to a few minutes. After that it keeps itself up to date. Everything stays on this %1.").arg(shell::computerName()));
    head(QObject::tr("Drives to search"));
    QVector<QPair<QCheckBox*, std::string>> drives;
    for (const auto& v : sys::enumerateVolumes()) {
        if (v.network) continue;
        auto* c = new QCheckBox(QString::fromStdString(v.label.empty() ? v.root : v.label + " (" + v.root + ")"), &d);
        c->setChecked(true);
        l->addWidget(c);
        drives.append({c, v.key});
    }
    head(QObject::tr("Optional"));
    auto* content = new QCheckBox(QObject::tr("Also search inside the files in my Documents folder"), &d);
    l->addWidget(content);
    note(QObject::tr("All2it would then read those files and keep their text in an index on this %1. You can change this at any time.").arg(shell::computerName()));
    auto* autostart = new QCheckBox(QObject::tr("Start when I log in"), &d);
    autostart->setEnabled(!ctx.data.portable);
    l->addWidget(autostart);
    l->addSpacing(space::s);
    note(QObject::tr("Tip: %1 opens a small search box from anywhere.").arg(QKeySequence(ctx.settings.hotkey, QKeySequence::PortableText).toString(QKeySequence::NativeText)));
    auto* ok = new QPushButton(QObject::tr("Start indexing"), &d);
    Theme::mark(ok, "primary");
    ok->setDefault(true);
    QObject::connect(ok, &QPushButton::clicked, &d, &QDialog::accept);
    l->addWidget(ok, 0, Qt::AlignRight);
    th.decorate(&d);
    if (d.exec() != QDialog::Accepted) return false;
    Settings& s = ctx.settings;
    for (const auto& [c, key] : drives) if (!c->isChecked()) s.indexing.disabledVolumes.push_back(key);
    if (content->isChecked()) {
        s.content.enabled = true;
        s.content.folders = {QDir::toNativeSeparators(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation))};
    }
    s.startWithWindows = autostart->isChecked();
    s.welcomeShown = true;
    return true;
}

}  // namespace a2::ui
