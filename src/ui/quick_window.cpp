#include "ui/quick_window.h"

#include <QGuiApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPainter>
#include <QScreen>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include "common/unicode.h"
#include "ui/format.h"
#include "ui/results_view.h"
#include "ui/theme.h"

namespace a2::ui {

class QuickWindow::Model : public QAbstractListModel {
public:
    using QAbstractListModel::QAbstractListModel;
    QVector<Hit> hits;
    std::vector<std::string> needles;
    int rowCount(const QModelIndex& p) const override { return p.isValid() ? 0 : static_cast<int>(hits.size()); }
    QVariant data(const QModelIndex& i, int role) const override { return role == Qt::DisplayRole || role == Qt::AccessibleTextRole ? QVariant(hits[i.row()].name) : QVariant(); }
    void set(QVector<Hit> h) { beginResetModel(); hits = std::move(h); endResetModel(); }
};

namespace {
template <class M> class HitDelegate : public QStyledItemDelegate {
public:
    HitDelegate(const M& m, const ResultsModel& icons, QObject* parent) : QStyledItemDelegate(parent), m_(m), icons_(icons) {}
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return {100, 44}; }
    void paint(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& i) const override {
        const Tokens& t = Theme::t();
        auto& th = Theme::instance();
        const auto& h = m_.hits[i.row()];
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        if (o.state & QStyle::State_Selected) { p->setPen(Qt::NoPen); p->setBrush(t.accentSoft); p->drawRoundedRect(o.rect.adjusted(8, 1, -8, -1), 6, 6); }
        Row r;
        r.extension = h.extension;
        if (h.isFolder) r.attributes = attr::Directory;
        p->drawPixmap(o.rect.left() + 22, o.rect.top() + 14, icons_.icon(r, p->device()->devicePixelRatioF()));
        const QRect text = o.rect.adjusted(52, 0, -20, 0);
        ResultsDelegate::drawMarked(p, QRect(text.left(), text.top() + 4, text.width(), 20), h.name, matchSpans(h.name, m_.needles), th.font(13), t.text, false);
        ResultsDelegate::drawMarked(p, QRect(text.left(), text.top() + 23, text.width(), 17), h.app ? QObject::tr("Program") : h.folder, {}, th.font(11), t.muted, true);
        p->restore();
    }

private:
    const M& m_;
    const ResultsModel& icons_;
};
}  // namespace

QuickWindow::QuickWindow(AppContext& ctx) : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint), ctx_(ctx), icons_(ctx) {
    setWindowTitle(tr("All2it quick search"));
    setAttribute(Qt::WA_TranslucentBackground);
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(1, space::s, 1, space::s);
    l->setSpacing(space::xs);
    edit_ = new QLineEdit(this);
    edit_->setPlaceholderText(tr("Search programs, files and folders"));
    edit_->setAccessibleName(tr("Quick search"));
    edit_->setFont(Theme::instance().font(19));
    edit_->setStyleSheet("border:none; background:transparent; padding:8px 20px;");
    edit_->installEventFilter(this);
    list_ = new QListView(this);
    model_ = new Model(this);
    list_->setModel(model_);
    list_->setItemDelegate(new HitDelegate<Model>(*model_, icons_, list_));
    list_->setFocusPolicy(Qt::NoFocus);
    list_->setStyleSheet("background:transparent;");
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setAccessibleName(tr("Results"));
    hint_ = new QLabel(this);
    hint_->setObjectName("muted");
    hint_->setFont(Theme::instance().font(11));
    hint_->setContentsMargins(20, 2, 20, 2);
    l->addWidget(edit_);
    l->addWidget(list_, 1);
    l->addWidget(hint_);
    connect(edit_, &QLineEdit::textChanged, this, &QuickWindow::search);
    connect(list_, &QListView::clicked, this, [this] { activate(false); });
    connect(&ctx_, &AppContext::quickFinished, this, &QuickWindow::received);
    resize(640, 70);
    render();
}

void QuickWindow::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(Theme::t().borderStrong, 1));
    p.setBrush(Theme::t().surface);
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
}

void QuickWindow::toggle() { if (isVisible() && isActiveWindow()) hide(); else popUp(); }
void QuickWindow::popUp() {
    if (!ctx_.settings.quickGeometry.isEmpty()) restoreGeometry(ctx_.settings.quickGeometry);
    QScreen* s = QGuiApplication::screenAt(QCursor::pos());
    if (!s) s = QGuiApplication::primaryScreen();
    const QRect a = s->availableGeometry();
    if (ctx_.settings.quickGeometry.isEmpty() || !a.contains(geometry().topLeft())) move(a.left() + (a.width() - width()) / 2, a.top() + a.height() / 5);
    edit_->clear();
    render();
    show();
    raise();
    activateWindow();
    edit_->setFocus();
}
void QuickWindow::hideEvent(QHideEvent* e) { ctx_.settings.quickGeometry = saveGeometry(); QWidget::hideEvent(e); }
void QuickWindow::changeEvent(QEvent* e) {
    if (e->type() == QEvent::ActivationChange && !isActiveWindow() && isVisible()) hide();
    QWidget::changeEvent(e);
}

// Two short searches per keystroke: Start menu shortcuts first, then everything.
void QuickWindow::search() {
    text_ = edit_->text().trimmed();
    if (text_.isEmpty()) { ctx_.quickSearch().cancel(); apps_.clear(); files_.clear(); render(); return; }
    appStage_ = true;
    SearchRequest r;
    QString plain = text_;
    r.text = '"' + plain.remove('"').toStdString() + "\" ext:lnk path:\"Start Menu\\Programs\"";
    ctx_.quickSearch().submit(r);
}

QVector<QuickWindow::Hit> QuickWindow::collect(const ResponsePtr& r, int max, bool apps) const {
    QVector<Hit> out;
    const auto l = ctx_.index.read();
    const FileIndex& ix = ctx_.index;
    if (ix.epoch() != r->result.epoch) return out;
    const auto text = [](std::string_view v) { return QString::fromStdWString(toWide(v)); };
    for (EntryRef e : r->result.refs) {
        if (out.size() >= max) break;
        if (!ix.alive(e) || ix.volumeInfo(ix.volume(e)).state == VolumeState::Offline) continue;
        Hit h{text(ix.name(e)), text(ix.parentPath(e)), text(ix.path(e)), text(ix.extensionText(ix.extension(e))), ix.isDirectory(e), apps};
        if (apps) {
            h.name.chop(4);  // ".lnk"
            if (h.name.contains("uninstall", Qt::CaseInsensitive)) continue;
            if (std::any_of(out.begin(), out.end(), [&](const Hit& x) { return x.name == h.name; })) continue;
        }
        out.append(h);
    }
    return out;
}

void QuickWindow::received(const ResponsePtr& r) {
    if (text_.isEmpty()) return;
    if (appStage_) {
        apps_ = collect(r, 3, true);
        appStage_ = false;
        SearchRequest q;
        q.text = text_.toStdString();
        q.hideHidden = q.hideSystem = true;
        ctx_.quickSearch().submit(q);
        return;
    }
    files_ = collect(r, 8 - static_cast<int>(apps_.size()), false);
    model_->needles = r->query->highlightNames;
    render();
}

void QuickWindow::render() {
    model_->set(apps_ + files_);
    const int n = model_->rowCount({});
    list_->setVisible(n > 0);
    hint_->setText(n || text_.isEmpty() ? tr("Enter opens    Ctrl+Enter shows the folder    Tab opens the full window    Esc closes") : tr("No results. Tab opens the full window."));
    setFixedHeight(edit_->sizeHint().height() + hint_->sizeHint().height() + 2 * space::s + 2 * space::xs + n * 44 + (n ? 4 : 0));
    if (n) list_->setCurrentIndex(model_->index(0));
}

void QuickWindow::activate(bool folder) {
    const int i = list_->currentIndex().row();
    if (i < 0 || i >= model_->hits.size()) return;
    const Hit h = model_->hits[i];
    hide();
    if (folder) Q_EMIT openFolder(h.path);
    else Q_EMIT openPath(h.path);
}

bool QuickWindow::eventFilter(QObject* o, QEvent* e) {
    if (e->type() == QEvent::KeyPress) {
        auto* k = static_cast<QKeyEvent*>(e);
        const int n = model_->rowCount({});
        switch (k->key()) {
            case Qt::Key_Escape: hide(); return true;
            case Qt::Key_Down: case Qt::Key_Up:
                if (n) list_->setCurrentIndex(model_->index((list_->currentIndex().row() + (k->key() == Qt::Key_Down ? 1 : n - 1)) % n));
                return true;
            case Qt::Key_Return: case Qt::Key_Enter: activate(k->modifiers() & Qt::ControlModifier); return true;
            case Qt::Key_Tab: { const QString t = edit_->text(); hide(); Q_EMIT showInMainWindow(t); return true; }
            default: break;
        }
    }
    return QWidget::eventFilter(o, e);
}

}  // namespace a2::ui
