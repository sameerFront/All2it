#include "ui/main_window.h"

#include <QKeyEvent>
#include <QSystemTrayIcon>
#include <QAction>
#include <QCloseEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include "platform/shell.h"
#include "ui/filter_bar.h"
#include "ui/format.h"
#include "ui/preview_panel.h"
#include "ui/results_view.h"
#include "ui/search_field.h"
#include "ui/sidebar.h"
#include "ui/tools_window.h"

namespace a2::ui {

MainWindow::MainWindow(AppContext& ctx, QWidget* parent) : QMainWindow(parent), ctx_(ctx) {
    setWindowTitle("All2it");
    setMinimumSize(720, 460);
    buildLayout();
    buildActions();
    const Settings& s = ctx_.settings;
    if (s.windowGeometry.isEmpty() || !restoreGeometry(s.windowGeometry)) resize(1240, 780);
    view_->restoreHeader(s.headerState);
    view_->setRowHeight(s.rowHeight);
    splitter_->setSizes({220, 760, 340});
    if (!s.splitterState.isEmpty()) splitter_->restoreState(s.splitterState);
    sidebar_->setVisible(s.showSidebar);
    preview_->setVisible(s.showPreview);
    action("preview")->setChecked(s.showPreview);
    action("sidebar")->setChecked(s.showSidebar);

    debounce_.setSingleShot(true);
    connect(&debounce_, &QTimer::timeout, this, [this] { searchNow(false); });
    refresh_.setSingleShot(true);
    connect(&refresh_, &QTimer::timeout, this, [this] { if (stale_ && isVisible() && !isMinimized()) searchNow(true); });
    slow_.setSingleShot(true);
    connect(&slow_, &QTimer::timeout, this, [this] { if (waiting_) count_->setText(tr("Searching…")); });
    noticeTimer_.setSingleShot(true);
    connect(&noticeTimer_, &QTimer::timeout, this, [this] { if (!ctx_.operations().busy()) operation_->hide(); });

    connect(search_, &SearchField::textEdited, this, &MainWindow::searchSoon);
    connect(search_, &SearchField::switchesChanged, this, [this] { searchNow(false); });
    connect(search_, &SearchField::moveDown, this, [this] {
        if (view_->results().rowCount() == 0) return;
        remember();
        view_->setFocus();
        if (!view_->selectionModel()->hasSelection()) view_->selectRow(qMax(0, view_->currentRow()));
    });
    connect(search_, &SearchField::activated, this, [this](Qt::KeyboardModifiers m) {
        if (debounce_.isActive()) { debounce_.stop(); searchNow(false); return; }
        if (waiting_ || view_->results().rowCount() == 0) return;
        if (view_->selectionModel()->selection().isEmpty()) view_->selectRow(0);
        remember();
        if (m & Qt::ControlModifier) openFolder(view_->selectedPaths());
        else openSelected();
    });
    connect(search_, &SearchField::escapePressed, this, [this] {
        if (!search_->text().isEmpty()) search_->setText({});
        else if (ctx_.settings.closeToTray) close();
    });
    connect(search_, &SearchField::historyRequested, this, &MainWindow::showHistory);
    connect(filters_, &FilterBar::changed, this, [this] { sidebar_->setLocation(filters_->state().location); searchNow(false); });
    connect(filters_, &FilterBar::modeChanged, this, [this] {
        const bool content = filters_->contentMode();
        search_->edit().setPlaceholderText(content ? tr("Search inside documents") : tr("Search files and folders"));
        view_->showMatchColumn(content);
        searchNow(false);
    });
    connect(sidebar_, &Sidebar::locationChosen, this, [this](const QString& p) {
        FilterState f = filters_->state();
        f.location = p;
        filters_->setState(f);
        sidebar_->setLocation(p);
        searchNow(false);
    });
    connect(sidebar_, &Sidebar::savedChosen, this, &MainWindow::applySaved);
    connect(sidebar_, &Sidebar::recentChosen, this, &MainWindow::setQuery);
    connect(sidebar_, &Sidebar::settingsRequested, this, &MainWindow::openSettings);
    connect(view_, &ResultsView::openRequested, this, &MainWindow::openSelected);
    connect(view_, &ResultsView::openFolderRequested, this, [this] { openFolder(view_->selectedPaths()); });
    connect(view_, &ResultsView::menuRequested, this, &MainWindow::contextMenu);
    connect(view_, &ResultsView::leaveUp, this, [this] { search_->edit().setFocus(); });
    connect(view_, &ResultsView::typed, search_, &SearchField::insertText);
    connect(view_, &ResultsView::sortRequested, this, [this](SortKey k, bool d) {
        sort_ = k;
        descending_ = d;
        view_->setSortIndicator(k, d);
        searchNow(false);
    });
    connect(view_->selectionModel(), &QItemSelectionModel::selectionChanged, this, &MainWindow::updateSelection);
    connect(&view_->results(), &ResultsModel::stale, this, [this] { if (!waiting_) searchNow(true); });
    connect(preview_, &PreviewPanel::openRequested, this, &MainWindow::openSelected);
    connect(preview_, &PreviewPanel::openFolderRequested, this, [this] { openFolder(view_->selectedPaths()); });
    connect(preview_, &PreviewPanel::copyPathRequested, this, [this] { copyText(false); });
    connect(&ctx_, &AppContext::searchFinished, this, &MainWindow::received);
    connect(&ctx_, &AppContext::indexChanged, this, &MainWindow::indexChanged);
    connect(&ctx_, &AppContext::statusChanged, this, &MainWindow::updateStatus);
    connect(&ctx_, &AppContext::settingsChanged, this, [this] {
        Theme::instance().setMode(static_cast<Theme::Mode>(ctx_.settings.theme));
        view_->setRowHeight(ctx_.settings.rowHeight);
        applyShortcuts();
        Q_EMIT hotkeyMayHaveChanged();
        searchNow(true);
    });
    connect(&ctx_.operations(), &FileOperationRunner::progress, this, [this](int p, const QString& n) { operationProgress_->setValue(p); operationText_->setText(n); });
    connect(&ctx_.operations(), &FileOperationRunner::finished, this, &MainWindow::operationFinished);
    connect(&Theme::instance(), &Theme::changed, this, &MainWindow::applyTheme);
    applyTheme();
    updateSelection();
    search_->edit().setFocus();
}

MainWindow::~MainWindow() = default;

// ---------------------------------------------------------------- layout

QWidget* MainWindow::buildBanner() {
    banner_ = new QFrame(this);
    banner_->setObjectName("banner");
    auto* l = new QHBoxLayout(banner_);
    l->setContentsMargins(space::l, space::s, space::s, space::s);
    bannerIcon_ = new QLabel(banner_);
    bannerText_ = new QLabel(banner_);
    bannerText_->setWordWrap(true);
    auto* dismiss = new QToolButton(banner_);
    dismiss->setAccessibleName(tr("Dismiss"));
    dismiss->setToolTip(tr("Dismiss"));
    dismiss->setIcon(Theme::instance().icon(Glyph::Clear));
    dismiss->setIconSize({10, 10});
    l->addWidget(bannerIcon_);
    l->addWidget(bannerText_, 1);
    l->addWidget(dismiss);
    connect(dismiss, &QToolButton::clicked, this, [this] { bannerDismissed_ = bannerText_->text(); banner_->hide(); });
    banner_->hide();
    return banner_;
}

QWidget* MainWindow::buildEmptyPage() {
    auto& th = Theme::instance();
    auto* page = new QWidget(this);
    auto* l = new QVBoxLayout(page);
    l->setSpacing(space::s);
    emptyIcon_ = new QLabel(page);
    emptyIcon_->setAlignment(Qt::AlignCenter);
    emptyTitle_ = new QLabel(page);
    emptyTitle_->setFont(th.font(18, 600));
    emptyTitle_->setAlignment(Qt::AlignCenter);
    emptyText_ = new QLabel(page);
    emptyText_->setObjectName("muted");
    emptyText_->setAlignment(Qt::AlignCenter);
    emptyText_->setWordWrap(true);
    emptyButton_ = new QPushButton(page);
    Theme::mark(emptyButton_, "primary");
    connect(emptyButton_, &QPushButton::clicked, this, [this] { if (emptyRun_) emptyRun_(); });
    examples_ = new QWidget(page);
    auto* x = new QHBoxLayout(examples_);
    x->addStretch(1);
    for (const char* q : {"*.pdf modified:thismonth", "kind:image size:>5MB", "report NOT draft"}) {
        auto* b = new QToolButton(examples_);
        b->setObjectName("chip");
        b->setText(q);
        connect(b, &QToolButton::clicked, this, [this, b] { setQuery(b->text()); });
        x->addWidget(b);
    }
    x->addStretch(1);
    l->addStretch(2);
    l->addWidget(emptyIcon_);
    l->addSpacing(space::s);
    l->addWidget(emptyTitle_);
    l->addWidget(emptyText_);
    l->addSpacing(space::s);
    l->addWidget(examples_);
    l->addWidget(emptyButton_, 0, Qt::AlignCenter);
    l->addStretch(3);
    return page;
}

QWidget* MainWindow::buildOperationBar() {
    operation_ = new QFrame(this);
    operation_->setObjectName("banner");
    auto* l = new QHBoxLayout(operation_);
    l->setContentsMargins(space::l, space::s, space::l, space::s);
    operationText_ = new QLabel(operation_);
    operationProgress_ = new QProgressBar(operation_);
    operationProgress_->setTextVisible(false);
    operationProgress_->setFixedWidth(220);
    operationCancel_ = new QPushButton(tr("Cancel"), operation_);
    connect(operationCancel_, &QPushButton::clicked, this, [this] { ctx_.operations().cancel(); operationCancel_->setEnabled(false); });
    l->addWidget(operationText_, 1);
    l->addWidget(operationProgress_);
    l->addWidget(operationCancel_);
    operation_->hide();
    return operation_;
}

QWidget* MainWindow::buildStatusBar() {
    auto* bar = new QWidget(this);
    bar->setFixedHeight(28);
    auto* l = new QHBoxLayout(bar);
    l->setContentsMargins(space::l, 0, space::l, 0);
    l->setSpacing(space::s);
    const auto label = [&](bool muted) {
        auto* x = new QLabel(bar);
        if (muted) x->setObjectName("muted");
        x->setFont(Theme::instance().font(11));
        l->addWidget(x);
        return x;
    };
    stateIcon_ = label(false);
    state_ = label(false);
    l->addSpacing(space::l);
    items_ = label(true);
    l->addStretch(1);
    contentState_ = label(true);
    l->addSpacing(space::l);
    memory_ = label(true);
    return bar;
}

void MainWindow::buildLayout() {
    auto* root = new QWidget(this);
    auto* l = new QVBoxLayout(root);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(0);
    auto* top = new QVBoxLayout;
    top->setContentsMargins(space::l, space::m, space::l, space::m);
    top->setSpacing(space::m);
    auto* row = new QHBoxLayout;
    row->setSpacing(space::s);
    search_ = new SearchField(root);
    row->addWidget(search_, 1);
    const auto button = [&](const QString& name) {
        auto* b = new QToolButton(root);
        b->setAccessibleName(name);
        b->setFixedSize(40, 40);
        b->setIconSize({17, 17});
        row->addWidget(b);
        return b;
    };
    paletteButton_ = button(tr("Commands"));
    previewButton_ = button(tr("Preview panel"));
    moreButton_ = button(tr("Menu"));
    top->addLayout(row);
    filters_ = new FilterBar(root);
    top->addWidget(filters_);
    l->addLayout(top);
    const auto line = [&] {
        auto* f = new QFrame(root);
        f->setObjectName("line");
        f->setFixedHeight(1);
        l->addWidget(f);
    };
    line();
    l->addWidget(buildBanner());

    splitter_ = new QSplitter(Qt::Horizontal, root);
    splitter_->setHandleWidth(1);
    sidebar_ = new Sidebar(ctx_, splitter_);
    auto* center = new QWidget(splitter_);
    auto* cl = new QVBoxLayout(center);
    cl->setContentsMargins(0, 0, 0, 0);
    cl->setSpacing(0);
    auto* head = new QWidget(center);
    head->setFixedHeight(32);
    auto* hl = new QHBoxLayout(head);
    hl->setContentsMargins(space::m, 0, space::m, 0);
    count_ = new QLabel(head);
    count_->setFont(Theme::instance().font(12, 600));
    problem_ = new QLabel(head);
    problem_->setObjectName("danger");
    time_ = new QLabel(head);
    time_->setObjectName("muted");
    hl->addWidget(count_);
    hl->addSpacing(space::m);
    hl->addWidget(problem_, 1);
    hl->addWidget(time_);
    cl->addWidget(head);
    stack_ = new QStackedWidget(center);
    view_ = new ResultsView(ctx_, stack_);
    stack_->addWidget(view_);
    stack_->addWidget(buildEmptyPage());
    cl->addWidget(stack_, 1);
    preview_ = new PreviewPanel(ctx_, splitter_);
    for (int i = 0; i < 3; ++i) splitter_->setStretchFactor(i, i == 1);
    splitter_->setChildrenCollapsible(false);
    l->addWidget(splitter_, 1);
    l->addWidget(buildOperationBar());
    line();
    l->addWidget(buildStatusBar());
    setCentralWidget(root);
}

void MainWindow::applyTheme() {
    auto& th = Theme::instance();
    paletteButton_->setIcon(th.icon(Glyph::Command));
    previewButton_->setIcon(th.icon(Glyph::Panel));
    moreButton_->setIcon(th.icon(Glyph::More));
    updateStatus();
    updateState();
}

// ---------------------------------------------------------------- searching

SearchRequest MainWindow::request() const {
    SearchRequest r;
    r.text = search_->text().toStdString();
    if (filters_->meaningMode()) r.text = r.text.find_first_not_of(" \t") == std::string::npos ? std::string() : "about:\"" + search_->text().remove('"').toStdString() + '"';
    r.filter = filters_->state().toQuery().toStdString();
    r.parse.caseSensitive = search_->caseSensitive();
    r.parse.contentMode = filters_->contentMode();
    r.parse.regexMode = search_->regex() && !r.parse.contentMode && !filters_->meaningMode();
    r.parse.matchPath = search_->matchPath() && !r.parse.contentMode && !filters_->meaningMode();
    r.sort = sort_;
    r.descending = descending_;
    r.hideHidden = ctx_.settings.hideHidden;
    r.hideSystem = ctx_.settings.hideSystem;
    return r;
}

void MainWindow::setQuery(const QString& t) {
    search_->setText(t);
    debounce_.stop();
    searchNow(false);
    search_->edit().setFocus();
    search_->edit().end(false);
}

void MainWindow::searchSoon() { debounce_.start(filters_->meaningMode() ? 350 : ctx_.settings.debounceMs); }

void MainWindow::searchNow(bool refresh) {
    stale_ = false;
    sinceRefresh_.restart();
    if (search_->text().trimmed().isEmpty() && filters_->state().isEmpty()) {  // nothing asked: show the start page, not millions of rows
        ctx_.mainSearch().cancel();
        waiting_ = false;
        ticket_ = 0;
        lastMs_ = 0;
        view_->results().setResponse({});
        updateState();
        updateSelection();
        return;
    }
    refreshing_ = refresh && view_->results().response() != nullptr;
    waiting_ = true;
    ticket_ = ctx_.mainSearch().submit(request());
    if (!refreshing_) slow_.start(150);
}

void MainWindow::received(const ResponsePtr& r) {
    if (r->ticket != ticket_) return;  // an answer to older text
    waiting_ = false;
    slow_.stop();
    lastMs_ = r->result.milliseconds;
    if (refreshing_) {
        view_->results().refresh(r);
    } else {
        view_->results().setResponse(r);
        view_->scrollToTop();
    }
    updateState();
    updateSelection();
}

// The disk is never quiet, so results follow changes at a relaxed pace that depends on how expensive the search is.
void MainWindow::indexChanged() {
    if (!view_->results().response()) { updateState(); return; }
    stale_ = true;
    if (!isVisible() || isMinimized() || waiting_ || refresh_.isActive()) return;
    qint64 selected = 0;
    for (const auto& s : view_->selectionModel()->selection()) selected += s.height();
    if (selected > 2000) return;  // do not disturb a large selection
    const qint64 pause = qMax<qint64>(isActiveWindow() ? 1500 : 5000, static_cast<qint64>(lastMs_ * 30));
    refresh_.start(static_cast<int>(qMax<qint64>(0, pause - sinceRefresh_.elapsed())));
}

void MainWindow::updateState() {
    filters_->offerMeaning(ctx_.settings.content.enabled && ctx_.settings.content.meaning && ctx_.meaningStatus().modelReady);
    const auto& response = view_->results().response();
    const auto& ix = ctx_.indexing();
    const int rows = view_->results().rowCount();
    const bool content = filters_->contentMode();
    QString problem;
    if (response && !response->query->diagnostics.empty()) problem = QString::fromStdString(response->query->diagnostics.front().message);
    problem_->setText(problem);
    search_->setProblem(problem);
    count_->setText(!response ? QString() : rows == 1 ? tr("1 result") : tr("%1 results").arg(formatCount(static_cast<quint64>(rows))));
    time_->setText(response ? formatDuration(lastMs_) : QString());

    if (content && !ctx_.settings.content.enabled) {
        showEmpty(Glyph::Document, tr("Content search is off"), tr("All2it can search inside your documents. It reads only the folders you choose, and the text stays on this %1.").arg(shell::computerName()),
                  tr("Set up content search…"), [this] { openSettings("content"); });
        return;
    }
    if (rows > 0) { stack_->setCurrentIndex(0); return; }
    if (ix.phase == IndexingStatus::Phase::Loading) { showEmpty(Glyph::Drive, tr("Loading the index"), tr("This takes a moment after the first start of the day.")); return; }
    quint64 known = 0;
    for (const auto& v : ix.volumes) known += v.entries;
    if (!response) {
        if (ix.volumes.empty()) {
            showEmpty(Glyph::Drive, tr("No drive is indexed"), tr("Choose which drives All2it should search."), tr("Open indexing settings…"), [this] { openSettings("indexing"); });
        } else if (filters_->meaningMode()) {
            const auto& m = ctx_.meaningStatus();
            showEmpty(Glyph::Book, tr("Describe what you are looking for"), tr("For example: rental agreement for the flat. %1 documents are ready%2.").arg(formatCount(m.documents), m.pending ? tr(", %1 waiting").arg(formatCount(m.pending)) : QString()));
        } else if (content) {
            showEmpty(Glyph::Document, tr("Type to search inside %1 documents").arg(formatCount(ctx_.contentStatus().indexed)), tr("Use quotation marks for an exact phrase."));
        } else if (ix.indexing()) {
            showEmpty(Glyph::Search, tr("Indexing your drives"), tr("%1 items so far. You can already search.").arg(formatCount(known)));
        } else {
            showEmpty(Glyph::Search, tr("Type to search %1 files and folders").arg(formatCount(known)), tr("Words can be combined with filters, for example:"), {}, {}, true);
        }
        return;
    }
    if (!problem.isEmpty() && search_->regex()) { showEmpty(Glyph::Warning, tr("The search could not be understood"), problem); return; }
    const bool filtered = !filters_->state().isEmpty();
    QString text = filters_->meaningMode() ? tr("No document comes close in meaning.") : content ? tr("No indexed document contains these words.") : tr("No file or folder matches.");
    if (ix.indexing()) text += ' ' + tr("Indexing is still running, so more may appear.");
    else if (content && ctx_.contentStatus().working) text += ' ' + tr("Documents are still being read, so more may appear.");
    else if (filtered) text += ' ' + tr("Filters are active.");
    showEmpty(Glyph::Search, tr("No results"), text, filtered ? tr("Clear filters") : QString(), [this] {
        filters_->setState({});
        sidebar_->setLocation({});
        searchNow(false);
    });
}

void MainWindow::showEmpty(Glyph g, const QString& title, const QString& text, const QString& button, const std::function<void()>& run, bool examples) {
    emptyIcon_->setPixmap(Theme::instance().glyph(g, 40, Theme::t().borderStrong, devicePixelRatioF()));
    emptyTitle_->setText(title);
    emptyText_->setText(text);
    emptyButton_->setText(button);
    emptyButton_->setVisible(!button.isEmpty());
    emptyRun_ = run;
    examples_->setVisible(examples);
    stack_->setCurrentIndex(1);
}

void MainWindow::updateStatus() {
    const auto& ix = ctx_.indexing();
    const Tokens& t = Theme::t();
    quint64 entries = 0, scanned = 0, denied = 0;
    int online = 0;
    QStringList offline;
    for (const auto& v : ix.volumes) {
        entries += v.entries;
        denied += v.denied;
        if (v.state == VolumeState::Indexing) scanned += v.scanned;
        if (v.state == VolumeState::Offline && ix.phase == IndexingStatus::Phase::Running) offline << QString::fromStdString(v.root);
        else ++online;
    }
    Glyph g = Glyph::Check;
    QColor c = t.success;
    QString text = tr("Index up to date");
    if (ix.phase == IndexingStatus::Phase::Loading) { g = Glyph::Refresh; c = t.accent; text = tr("Loading the index"); }
    else if (ix.paused) { g = Glyph::Pause; c = t.warning; text = tr("Indexing paused"); }
    else if (ix.indexing()) { g = Glyph::Refresh; c = t.accent; text = tr("Indexing, %1 items read").arg(formatCount(scanned)); }
    else if (ix.volumes.empty()) { g = Glyph::Warning; c = t.warning; text = tr("Nothing is indexed"); }
    stateIcon_->setPixmap(Theme::instance().glyph(g, 12, c, devicePixelRatioF()));
    state_->setText(text);
    items_->setText(tr("%1 items on %2").arg(formatCount(entries), online == 1 ? tr("1 drive") : tr("%1 drives").arg(online)));
    items_->setToolTip(denied ? tr("%1 folders were skipped because your account may not open them.").arg(formatCount(denied)) : QString());
    memory_->setText(tr("Memory %1").arg(formatSize(shell::processUsage().privateBytes)));
    const auto& cs = ctx_.contentStatus();
    contentState_->setText(!cs.enabled ? tr("Content search off") : cs.paused ? tr("Content index paused") : cs.pending ? tr("Reading documents, %1 waiting").arg(formatCount(cs.pending)) : cs.indexed == 1 ? tr("1 document readable") : tr("%1 documents readable").arg(formatCount(cs.indexed)));
    action("pause")->setText(ix.paused ? tr("Resume indexing") : tr("Pause indexing"));

    // At most one message at a time, the most important first.
    QString message;
    Glyph icon = Glyph::Warning;
    if (!ix.saveError.empty()) message = tr("The index could not be saved: %1 Searching still works, but the next start will take longer.").arg(QString::fromStdString(ix.saveError));
    else if (ctx_.settingsWereDamaged()) message = tr("The settings file was damaged. A backup or the default settings are in use.");
    else if (ix.recovered) { message = tr("The saved index was damaged and has been rebuilt from your drives."); icon = Glyph::Info; }
    else if (!cs.error.empty()) message = QString::fromStdString(cs.error);
    else if (!offline.isEmpty()) {
        message = offline.size() == 1 ? tr("%1 is not connected. Its files are still listed but cannot be opened.").arg(offline[0]) : tr("%1 are not connected. Their files are still listed but cannot be opened.").arg(offline.join(", "));
        icon = Glyph::Offline;
    }
    const bool show = !message.isEmpty() && message != bannerDismissed_;
    if (show) {
        bannerText_->setText(message);
        bannerIcon_->setPixmap(Theme::instance().glyph(icon, 14, t.warning, devicePixelRatioF()));
    }
    banner_->setVisible(show);
    if (stack_->currentIndex() == 1 && !waiting_) updateState();
}

void MainWindow::updateSelection() {
    qint64 n = 0;
    for (const auto& r : view_->selectionModel()->selection()) n += r.height();
    view_->results().remember(n <= 2000 ? view_->selectedRows() : QList<int>());
    for (const char* id : {"open", "folder", "openWith", "copyPath", "copyName", "copyFiles", "copyTo", "moveTo", "rename", "recycle", "properties", "exportSelected", "favorite"}) action(id)->setEnabled(n > 0);
    action("openWith")->setEnabled(n == 1);
    action("delete")->setEnabled(n > 0 && ctx_.settings.allowPermanentDelete);
    action("rename")->setText(n > 1 ? tr("Rename %1 items…").arg(formatCount(static_cast<quint64>(n))) : tr("Rename…"));
    action("export")->setEnabled(view_->results().rowCount() > 0);
    action("saveSearch")->setEnabled(view_->results().response() != nullptr);
    if (!ctx_.settings.showPreview) return;
    if (n > 1) {
        quint64 bytes = 0;
        if (n <= 2000) for (int r : view_->selectedRows()) if (const Row* x = view_->results().row(r)) bytes += x->size;
        preview_->showSelection(static_cast<int>(n), bytes);
    } else {
        const Row* r = n == 1 ? view_->results().row(view_->selectedRows().first()) : nullptr;
        const Row copy = r ? *r : Row{};
        preview_->show(r ? &copy : nullptr, view_->results().response());
    }
}

// ---------------------------------------------------------------- window

// Shortcuts with a punctuation key, such as Ctrl+comma, on a keyboard layout that has a letter there. Qt itself does this only
// for letters. Keys that a shortcut or the focused field has used do not arrive here.
void MainWindow::keyPressEvent(QKeyEvent* e) {
#ifdef Q_OS_WIN
    static const QHash<quint32, Qt::Key> keys{{0xBA, Qt::Key_Semicolon}, {0xBB, Qt::Key_Equal}, {0xBC, Qt::Key_Comma}, {0xBD, Qt::Key_Minus}, {0xBE, Qt::Key_Period}, {0xBF, Qt::Key_Slash},
                                              {0xC0, Qt::Key_QuoteLeft}, {0xDB, Qt::Key_BracketLeft}, {0xDC, Qt::Key_Backslash}, {0xDD, Qt::Key_BracketRight}, {0xDE, Qt::Key_Apostrophe}};
    if (const auto it = keys.constFind(e->nativeVirtualKey()); it != keys.cend() && e->key() >= 0x80 && e->key() < Qt::Key_Escape && e->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) {
        const QKeySequence wanted(QKeyCombination(e->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier), *it));
        for (QAction* a : std::as_const(actions_))
            if (a->shortcut() == wanted && a->isEnabled() && (a->shortcutContext() == Qt::WindowShortcut || view_->hasFocus())) { a->trigger(); return; }
    }
#endif
    QMainWindow::keyPressEvent(e);
}
void MainWindow::showEvent(QShowEvent* e) {
    QMainWindow::showEvent(e);
    Theme::instance().decorate(this);
    if (stale_) refresh_.start(0);
}

void MainWindow::bringToFront() {
    if (isMinimized()) showNormal();
    else show();
    raise();
    activateWindow();
    search_->edit().setFocus();
    search_->edit().selectAll();
}

void MainWindow::prepareToQuit() {
    quitting_ = true;
    if (tools_) tools_->stop();
    Settings& s = ctx_.settings;
    s.windowGeometry = saveGeometry();
    s.splitterState = splitter_->saveState();
    s.headerState = view_->headerState();
}

void MainWindow::closeEvent(QCloseEvent* e) {
    if (quitting_) { e->accept(); return; }
    e->ignore();
    // Some desktops have no notification area; a hidden window could not be found again there.
    const bool tray = QSystemTrayIcon::isSystemTrayAvailable() || QGuiApplication::platformName() == "offscreen";
    if (!ctx_.settings.closeToTray || !tray) { Q_EMIT quitRequested(); return; }
    hide();
    if (!std::exchange(trayHintShown_, true)) Q_EMIT hiddenToTray();
}

}  // namespace a2::ui
