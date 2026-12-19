#include "ui/tools_window.h"

#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "common/path.h"
#include "content/worker_process.h"
#include "platform/shell.h"
#include "ui/format.h"
#include "ui/theme.h"

namespace a2::ui {
namespace {
enum { PathRole = Qt::UserRole, SizeRole, ShareRole };

// Share of the largest entry as a quiet bar under the size.
class SizeDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& i) const override {
        QStyledItemDelegate::paint(p, o, i);
        const double f = i.data(ShareRole).toDouble();
        if (f * (o.rect.width() - 12) >= 2) p->fillRect(QRectF(o.rect.left() + 6, o.rect.bottom() - 3, (o.rect.width() - 12) * f, 2), Theme::t().accent);
    }
};
std::vector<analysis::Group> flat(std::vector<analysis::Item> v) {
    std::vector<analysis::Group> g(1);
    g[0].items = std::move(v);
    return g;
}
// 9x8 grey thumbnail made by the sandboxed worker.
std::vector<unsigned char> greyThumbnail(WorkerProcess& worker, const std::string& path, const std::atomic<bool>& cancel) {
    worker::Request q;
    q.task = worker::Task::RenderImage;
    q.width = q.height = 64;
    const auto a = worker.call(q, path, std::chrono::seconds(10), &cancel);
    std::vector<unsigned char> grey;
    if (a.head.status != worker::Status::Ok || a.payload.size() != std::size_t{a.head.width} * a.head.height * 4 || a.payload.empty()) return grey;
    const QImage img(reinterpret_cast<const uchar*>(a.payload.data()), static_cast<int>(a.head.width), static_cast<int>(a.head.height), static_cast<int>(a.head.width) * 4, QImage::Format_ARGB32_Premultiplied);
    const QImage g = img.scaled(9, 8, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
    for (int y = 0; y < 8; ++y) grey.insert(grey.end(), g.constScanLine(y), g.constScanLine(y) + 9);
    return grey;
}
constexpr std::size_t kMaxItems = 5000;
constexpr int kMaxGroups = 3000;
}  // namespace

ToolsWindow::ToolsWindow(AppContext& ctx, QWidget* parent) : QWidget(parent, Qt::Window), ctx_(ctx) {
    setWindowTitle(tr("Storage tools"));
    resize(1020, 680);
    auto* outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    tools_ = new QListWidget(this);
    tools_->setObjectName("pages");
    tools_->setAccessibleName(tr("Tools"));
    tools_->setFixedWidth(200);
    tools_->setIconSize({16, 16});
    const QPair<QString, Glyph> names[] = {{tr("Disk usage"), Glyph::Pie},       {tr("File types"), Glyph::Tag},  {tr("Large files"), Glyph::Ruler},  {tr("Old files"), Glyph::Calendar},
                                           {tr("Empty folders"), Glyph::Folder}, {tr("Duplicates"), Glyph::Copy}, {tr("Similar names"), Glyph::Text}, {tr("Similar pictures"), Glyph::Search}};
    for (const auto& [n, g] : names) new QListWidgetItem(Theme::instance().icon(g), n, tools_);
    outer->addWidget(tools_);

    auto* page = new QWidget(this);
    auto* l = new QVBoxLayout(page);
    l->setContentsMargins(space::xl, space::l, space::xl, space::l);
    l->setSpacing(space::m);
    title_ = new QLabel(page);
    title_->setFont(Theme::instance().font(18, 600));
    about_ = new QLabel(page);
    about_->setObjectName("muted");
    about_->setWordWrap(true);
    l->addWidget(title_);
    l->addWidget(about_);
    auto* row = new QHBoxLayout;
    up_ = new QPushButton(tr("Up"), page);
    scope_ = new QLineEdit(page);
    scope_->setPlaceholderText(tr("Everywhere"));
    scope_->setAccessibleName(tr("Folder to look in"));
    auto* browse = new QPushButton(tr("Choose…"), page);
    option_ = new QComboBox(page);
    option_->setAccessibleName(tr("Limit"));
    run_ = new QPushButton(page);
    Theme::mark(run_, "primary");
    row->addWidget(up_);
    row->addWidget(scope_, 1);
    row->addWidget(browse);
    row->addWidget(option_);
    row->addWidget(run_);
    l->addLayout(row);
    progress_ = new QProgressBar(page);
    progress_->setTextVisible(false);
    progress_->hide();
    l->addWidget(progress_);
    tree_ = new QTreeWidget(page);
    tree_->setObjectName("plain");
    tree_->setHeaderLabels({tr("Name"), tr("Size"), tr("Files"), tr("Modified"), tr("Folder")});
    tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    tree_->setUniformRowHeights(true);
    tree_->setItemDelegateForColumn(1, new SizeDelegate(tree_));
    tree_->setContextMenuPolicy(Qt::CustomContextMenu);
    const int widths[] = {320, 110, 80, 140};
    for (int c = 0; c < 4; ++c) tree_->setColumnWidth(c, widths[c]);
    tree_->setAccessibleName(tr("Results"));
    l->addWidget(tree_, 1);
    auto* bottom = new QHBoxLayout;
    summary_ = new QLabel(page);
    summary_->setObjectName("muted");
    folder_ = new QPushButton(tr("Show in folder"), page);
    delete_ = new QPushButton(tr("Move to %1…").arg(shell::trashName()), page);
    bottom->addWidget(summary_, 1);
    bottom->addWidget(folder_);
    bottom->addWidget(delete_);
    l->addLayout(bottom);
    outer->addWidget(page, 1);

    connect(tools_, &QListWidget::currentRowChanged, this, &ToolsWindow::choose);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, tr("Look in folder"), scope_->text());
        if (!d.isEmpty()) { scope_->setText(QDir::toNativeSeparators(d)); run(); }
    });
    connect(up_, &QPushButton::clicked, this, [this] {
        const QString s = scope_->text();
        const auto cut = s.lastIndexOf(QLatin1Char(kSep));
        scope_->setText(cut > 0 ? s.left(cut) : QString());
        run();
    });
    connect(scope_, &QLineEdit::returnPressed, this, &ToolsWindow::run);
    connect(run_, &QPushButton::clicked, this, [this] { if (running_) cancel_ = true; else run(); });
    connect(tree_, &QTreeWidget::itemSelectionChanged, this, [this] {
        const bool any = !chosen().isEmpty();
        folder_->setEnabled(any);
        delete_->setEnabled(any);
    });
    connect(tree_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* i, int) {
        const QString p = i->data(0, PathRole).toString();
        const int t = tools_->currentRow();
        if (t == Kinds) Q_EMIT searchKind(p, scope_->text());
        else if (t == Usage && i->data(2, SizeRole).toULongLong()) { scope_->setText(p); run(); }
        else if (!p.isEmpty()) Q_EMIT openPath(p);
    });
    connect(folder_, &QPushButton::clicked, this, [this] { Q_EMIT openFolder(chosen()); });
    connect(delete_, &QPushButton::clicked, this, [this] { Q_EMIT recycle(chosen()); });
    connect(tree_, &QWidget::customContextMenuRequested, this, [this](const QPoint& p) {
        if (chosen().isEmpty()) return;
        QMenu m;
        connect(m.addAction(tr("Open")), &QAction::triggered, this, [this] { Q_EMIT openPath(chosen().first()); });
        connect(m.addAction(tr("Show in folder")), &QAction::triggered, folder_, &QPushButton::click);
        connect(m.addAction(tr("Move to %1…").arg(shell::trashName())), &QAction::triggered, delete_, &QPushButton::click);
        m.exec(tree_->viewport()->mapToGlobal(p));
    });
    // Items that were recycled disappear from the list.
    connect(&ctx_.operations(), &FileOperationRunner::finished, this, [this](const FileOperation&, const FileOperationResult& r) {
        if (r.succeeded == 0) return;
        for (auto* i : tree_->selectedItems())
            if (const QString p = i->data(0, PathRole).toString(); !p.isEmpty() && !QFileInfo::exists(p)) delete i;
    });
    Theme::instance().decorate(this);
}
ToolsWindow::~ToolsWindow() { stop(); }

void ToolsWindow::open(Tool t, const QString& scope) {
    scope_->setText(scope);
    show();
    raise();
    activateWindow();
    if (tools_->currentRow() != t) tools_->setCurrentRow(t);
    else choose(t);
}

void ToolsWindow::stop() {
    cancel_ = true;
    if (thread_.joinable()) thread_.join();
    cancel_ = false;
}

void ToolsWindow::choose(int t) {
    static const char* const about[] = {
        QT_TR_NOOP("What takes up space. Double-click a folder to go deeper."),
        QT_TR_NOOP("How much space each kind of file uses. Double-click to see the files."),
        QT_TR_NOOP("The biggest files, largest first."),
        QT_TR_NOOP("Files that have not changed for a long time, largest first."),
        QT_TR_NOOP("Folders without a single file inside. Some programs expect certain empty folders to exist."),
        QT_TR_NOOP("Files with exactly the same content, confirmed by checksum. Decide yourself which copy to keep."),
        QT_TR_NOOP("Documents and media in one folder whose names differ only in copy marks, versions or numbers."),
        QT_TR_NOOP("Pictures that look alike, even in another size or format.")};
    if (t < 0) return;
    stop();
    ++ticket_;
    running_ = false;
    progress_->hide();
    title_->setText(tools_->item(t)->text());
    about_->setText(tr(about[t]));
    tree_->clear();
    summary_->clear();
    folder_->setEnabled(false);
    delete_->setEnabled(false);
    folder_->setVisible(t != Kinds);
    delete_->setVisible(t != Kinds);
    up_->setVisible(t == Usage);
    tree_->setColumnHidden(2, t != Usage && t != Kinds);
    tree_->setColumnHidden(3, t == Kinds);
    tree_->setColumnHidden(4, t == Usage || t == Kinds);
    tree_->setRootIsDecorated(t >= Duplicates);
    option_->clear();
    const auto add = [this](const QString& s, qulonglong v) { option_->addItem(s, v); };
    if (t == Large) { add(tr("Over 100 MB"), 100ull << 20); add(tr("Over 10 MB"), 10ull << 20); add(tr("Over 1 GB"), 1ull << 30); }
    if (t == Old) { add(tr("Older than 2 years"), 730); add(tr("Older than 6 months"), 182); add(tr("Older than 1 year"), 365); add(tr("Older than 5 years"), 1825); }
    if (t == Duplicates) { add(tr("Over 1 MB"), 1 << 20); add(tr("Over 100 KB"), 100 << 10); add(tr("Over 50 MB"), 50 << 20); add(tr("Any size"), 1); }
    option_->setVisible(option_->count() > 0);
    run_->setText(tr("Find"));
    if (t <= Old) run();  // answered from the index at once; the others read files and wait for a click
    else summary_->setText(tr("Choose where to look, then select Find."));
}

void ToolsWindow::run() {
    const int t = tools_->currentRow();
    if (t < 0) return;
    stop();
    const quint64 ticket = ++ticket_;
    running_ = true;
    tree_->clear();
    run_->setText(t <= Old ? tr("Find") : tr("Stop"));
    progress_->setRange(0, t == Names ? 0 : 100);
    progress_->setValue(0);
    progress_->setVisible(t > Old);
    summary_->setText(tr("Working…"));
    up_->setEnabled(!scope_->text().isEmpty());
    const std::string scope = scope_->text().trimmed().toStdString();
    const quint64 option = option_->currentData().toULongLong();
    thread_ = std::thread([this, t, ticket, scope, option] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        QElapsedTimer clock, throttle;
        clock.start();
        throttle.start();
        const auto progress = [&](int percent, const std::string& step) {
            if (throttle.elapsed() < 100) return;
            throttle.restart();
            QMetaObject::invokeMethod(this, [this, ticket, percent, s = QString::fromStdString(step)] {
                if (ticket != ticket_) return;
                progress_->setValue(percent);
                summary_->setText(tr("%1, %2 %").arg(s).arg(percent));
            }, Qt::QueuedConnection);
        };
        std::vector<analysis::Group> out;
        ParallelRunner pool(1);
        switch (t) {
            case Usage: out = flat(analysis::diskUsage(ctx_.index, scope)); break;
            case Kinds: out = flat(analysis::categories(ctx_.index, scope)); break;
            case Large: out = flat(analysis::largeFiles(ctx_.index, scope, option, kMaxItems, pool)); break;
            case Old: out = flat(analysis::oldFiles(ctx_.index, scope, static_cast<Seconds32>(std::time(nullptr) - static_cast<qint64>(option) * 86400), kMaxItems, pool)); break;
            case Empty: out = flat(analysis::emptyFolders(ctx_.index, scope, kMaxItems, cancel_, progress)); break;
            case Duplicates: out = analysis::duplicates(ctx_.index, scope, option, cancel_, progress); break;
            case Names: out = analysis::similarNames(ctx_.index, scope, kMaxItems, cancel_); break;
            case Pictures: {
                WorkerProcess worker({50, 1024, true});
                out = analysis::similarPictures(ctx_.index, scope, 20000, [&](const std::string& path) { return greyThumbnail(worker, path, cancel_); }, cancel_, progress);
                break;
            }
            default: break;
        }
        const double s = static_cast<double>(clock.elapsed()) / 1000.0;
        QMetaObject::invokeMethod(this, [this, ticket, t, s, out = std::move(out)] { if (ticket == ticket_) finish(out, t >= Duplicates, s); }, Qt::QueuedConnection);
    });
}

void ToolsWindow::finish(const std::vector<analysis::Group>& groups, bool grouped, double seconds) {
    const int t = tools_->currentRow();
    const bool stopped = cancel_;
    running_ = false;
    progress_->hide();
    run_->setText(tr("Find"));
    QHash<QString, QIcon> icons;
    const auto icon = [&](const analysis::Item& x, const QString& name) {
        const QString ext = x.folder || !name.contains('.') ? QString() : name.section('.', -1).toLower();
        const QString key = x.folder ? "/" : ext;
        if (!icons.contains(key)) icons[key] = QIcon(QPixmap::fromImage(shell::typeIcon(ext, x.folder, 16)));
        return icons[key];
    };
    const auto fill = [&](QTreeWidgetItem* i, const analysis::Item& x, quint64 largest) {
        const QString path = QString::fromStdString(x.path), name = path.section(QLatin1Char(kSep), -1);
        i->setText(0, t == Kinds ? path.left(1).toUpper() + path.mid(1) : name.isEmpty() ? path : name);
        if (t != Kinds) i->setIcon(0, icon(x, name));
        i->setData(0, PathRole, path);
        i->setToolTip(0, path);
        i->setText(1, t == Empty ? QString() : formatSize(x.size));
        i->setData(1, ShareRole, largest ? double(x.size) / double(largest) : 0.0);
        i->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        i->setText(2, x.files ? formatCount(x.files) : QString());
        i->setData(2, SizeRole, static_cast<qulonglong>(x.files));
        i->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
        i->setText(3, formatDate(x.modified));
        i->setText(4, path.section(QLatin1Char(kSep), 0, -2));
    };
    tree_->setUpdatesEnabled(false);
    quint64 items = 0, bytes = 0, wasted = 0;
    int shown = 0;
    for (const auto& g : groups) {
        if (grouped && ++shown > kMaxGroups) break;
        QTreeWidgetItem* parent = nullptr;
        if (grouped) {
            parent = new QTreeWidgetItem(tree_);
            parent->setText(0, tr("%1  (%2 files)").arg(QString::fromStdString(g.title)).arg(g.items.size()));
            if (g.wasted) {
                parent->setText(1, tr("%1 extra").arg(formatSize(g.wasted)));
                parent->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
            }
            QFont f = parent->font(0);
            f.setWeight(QFont::DemiBold);
            parent->setFont(0, f);
            wasted += g.wasted;
        }
        for (const auto& x : g.items) {
            fill(parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree_), x, !grouped && t != Empty ? g.items.front().size : 0);
            ++items;
            bytes += x.size;
        }
        if (parent && shown <= 50) parent->setExpanded(true);
    }
    tree_->setUpdatesEnabled(true);
    QString s;
    if (items == 0) s = stopped ? tr("Stopped") : tr("Nothing found");
    else if (t == Duplicates) s = tr("%1 groups, %2 could be freed").arg(formatCount(groups.size()), formatSize(wasted));
    else if (grouped) s = tr("%1 groups").arg(formatCount(groups.size()));
    else if (t == Empty) s = tr("%1 folders").arg(formatCount(items));
    else s = tr("%1 items, %2").arg(formatCount(items), formatSize(bytes));
    if (!grouped && items >= kMaxItems) s += tr(" (first %1 shown)").arg(formatCount(kMaxItems));
    if (grouped && groups.size() > kMaxGroups) s += tr(" (first %1 shown)").arg(formatCount(kMaxGroups));
    summary_->setText(stopped && items ? tr("Stopped early. %1 so far.").arg(s) : t > Old ? tr("%1. Took %2 s.").arg(s).arg(seconds, 0, 'f', 1) : s);
}

QStringList ToolsWindow::chosen() const {
    QStringList r;
    if (tools_->currentRow() == Kinds) return r;
    for (auto* i : tree_->selectedItems()) if (const QString p = i->data(0, PathRole).toString(); !p.isEmpty()) r << p;
    return r;
}

}  // namespace a2::ui
