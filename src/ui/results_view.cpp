#include "ui/results_view.h"

#include <QHeaderView>
#include <QKeyEvent>
#include <QMenu>
#include <QPainter>
#include <QTextLayout>

#include <algorithm>

#include "common/path.h"
#include "common/unicode.h"
#include "ui/format.h"
#include "ui/theme.h"

namespace a2::ui {

void ResultsDelegate::drawMarked(QPainter* p, const QRect& r, const QString& text, const QVector<Span>& spans, const QFont& font, const QColor& color, bool middle) {
    const QFontMetrics fm(font);
    QString shown = text;
    QVector<Span> marks = spans;
    if (fm.horizontalAdvance(text) > r.width()) {
        shown = fm.elidedText(text, middle ? Qt::ElideMiddle : Qt::ElideRight, r.width());
        // Keep only the marks in the parts that stayed visible.
        const qsizetype cut = shown.indexOf(QChar(0x2026));
        const qsizetype tail = cut < 0 ? 0 : shown.size() - cut - 1, shift = shown.size() - text.size();
        marks.clear();
        for (const Span& s : spans) {
            if (cut < 0 || s.start + s.length <= cut) marks.append(s);
            else if (s.start < cut) marks.append({s.start, static_cast<int>(cut) - s.start});
            else if (s.start >= text.size() - tail) marks.append({static_cast<int>(s.start + shift), s.length});
        }
    }
    const Tokens& t = Theme::t();
    QTextLayout layout(shown, font);
    QTextOption opt;
    opt.setWrapMode(QTextOption::NoWrap);
    opt.setTextDirection(Qt::LeftToRight);
    layout.setTextOption(opt);
    QList<QTextLayout::FormatRange> formats;
    for (const Span& s : marks) {
        QTextCharFormat f;
        f.setFontWeight(QFont::DemiBold);
        f.setBackground(t.match);
        f.setForeground(t.dark ? QColor("#FFF3CC") : QColor("#2B2200"));
        formats.append({s.start, s.length, f});
    }
    layout.setFormats(formats);
    layout.beginLayout();
    QTextLine line = layout.createLine();
    line.setLineWidth(r.width() + 200);
    layout.endLayout();
    p->save();
    p->setClipRect(r);
    p->setPen(color);
    layout.draw(p, QPointF(r.left(), r.top() + (r.height() - line.height()) / 2));
    p->restore();
}

void ResultsDelegate::paint(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& i) const {
    const Tokens& t = Theme::t();
    const bool selected = o.state & QStyle::State_Selected, current = (o.state & QStyle::State_HasFocus);
    if (selected) p->fillRect(o.rect, t.selection);
    else if (i.row() == hover_) p->fillRect(o.rect, t.hover);
    const Row* r = model_.row(i.row());
    if (!r) return;
    const auto& response = model_.response();
    const bool dim = r->offline || (r->attributes & (attr::Hidden | attr::System));
    const QRect cell = o.rect.adjusted(10, 0, -8, 0);
    if (i.column() == ResultsModel::Name) {
        if (selected) p->fillRect(QRect(o.rect.left(), o.rect.top() + 5, 3, o.rect.height() - 10), t.accent);
        const QPixmap& icon = model_.icon(*r, p->device()->devicePixelRatioF());
        p->setOpacity(dim ? 0.55 : 1.0);
        p->drawPixmap(cell.left(), o.rect.top() + (o.rect.height() - 16) / 2, icon);
        p->setOpacity(1.0);
        QRect text = cell.adjusted(24, 0, 0, 0);
        if (r->offline) {
            p->drawPixmap(text.right() - 12, o.rect.top() + (o.rect.height() - 12) / 2, Theme::instance().glyph(Glyph::Offline, 12, t.warning, p->device()->devicePixelRatioF()));
            text.setRight(text.right() - 18);
        }
        auto needles = response->query->highlightNames;
        for (const auto& h : response->query->highlightPaths) if (h.find(kSep) == std::string::npos) needles.push_back(h);
        drawMarked(p, text, r->name, matchSpans(r->name, needles, response->query->regexes, response->request.parse.caseSensitive), o.font, dim ? t.muted : t.text, false);
    } else if (i.column() == ResultsModel::Path) {
        drawMarked(p, cell, r->folder, matchSpans(r->folder, response->query->highlightPaths), o.font, t.muted, true);
    } else if (i.column() == ResultsModel::Match) {
        std::vector<std::string> needles;
        for (const auto& term : response->query->contentTerms) {
            for (const auto& w : QString::fromStdString(foldText(term)).split(' ', Qt::SkipEmptyParts)) needles.push_back(w.toStdString());
        }
        QString s = i.data().toString();
        s.remove(QChar(2)).remove(QChar(3));
        drawMarked(p, cell, s, matchSpans(s, needles), o.font, t.muted, false);
    } else {
        p->setFont(o.font);
        p->setPen(t.muted);
        const QString s = i.data().toString();
        p->drawText(cell, static_cast<int>(i.data(Qt::TextAlignmentRole).toInt()) | Qt::TextSingleLine, QFontMetrics(o.font).elidedText(s, Qt::ElideRight, cell.width()));
    }
    if (current && !selected) {
        p->setPen(QPen(t.accent, 1));
        p->drawLine(o.rect.topLeft(), o.rect.topRight());
        p->drawLine(o.rect.bottomLeft(), o.rect.bottomRight());
    }
}

ResultsView::ResultsView(AppContext& ctx, QWidget* parent) : QTableView(parent), ctx_(ctx), model_(ctx), delegate_(new ResultsDelegate(model_, this)) {
    setObjectName("results");
    setAccessibleName(tr("Search results"));
    setModel(&model_);
    setItemDelegate(delegate_);
    setSelectionBehavior(SelectRows);
    setSelectionMode(ExtendedSelection);
    setShowGrid(false);
    setWordWrap(false);
    setMouseTracking(true);
    setDragEnabled(true);
    setDragDropMode(DragOnly);
    setCornerButtonEnabled(false);
    setTabKeyNavigation(false);
    setHorizontalScrollMode(ScrollPerPixel);
    setContextMenuPolicy(Qt::CustomContextMenu);
    verticalHeader()->hide();
    verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    auto* h = horizontalHeader();
    h->setSectionsMovable(true);
    h->setHighlightSections(false);
    h->setMinimumSectionSize(60);
    h->setStretchLastSection(false);
    h->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    h->setContextMenuPolicy(Qt::CustomContextMenu);
    h->setSectionsClickable(true);
    resetColumns();
    connect(h, &QHeaderView::sectionResized, this, [this](int c, int, int) {
        if (fitting_) return;
        if (c == ResultsModel::Path) pathSized_ = true;
        else fitColumns();
    });
    connect(h, &QHeaderView::customContextMenuRequested, this, &ResultsView::headerMenu);
    connect(h, &QHeaderView::sectionClicked, this, [this](int c) {
        if (c == ResultsModel::Attributes || c == ResultsModel::Match) return;
        const SortKey k = ResultsModel::sortKey(c);
        // Sizes and dates are most useful largest or newest first. A third click returns to best matches first.
        const bool first = k == SortKey::Size || k == SortKey::Modified || k == SortKey::Created || k == SortKey::Accessed;
        if (sort_ != k) Q_EMIT sortRequested(k, first);
        else if (descending_ == first) Q_EMIT sortRequested(k, !first);
        else Q_EMIT sortRequested(SortKey::Relevance, false);
    });
    connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint& p) {
        const QModelIndex i = indexAt(p);
        if (i.isValid() && !selectionModel()->isRowSelected(i.row())) { setCurrentIndex(i); selectRow(i.row()); }
        if (i.isValid()) Q_EMIT menuRequested(viewport()->mapToGlobal(p));
    });
}

void ResultsView::resetColumns() {
    auto* h = horizontalHeader();
    for (int c = 0; c < ResultsModel::ColumnCount; ++c) h->moveSection(h->visualIndex(c), c);
    fitting_ = true;
    static constexpr int widths[] = {330, 380, 90, 140, 170, 140, 140, 120, 360};
    for (int c = 0; c < ResultsModel::ColumnCount; ++c) {
        setColumnWidth(c, widths[c]);
        setColumnHidden(c, c > ResultsModel::Type);
    }
    fitting_ = pathSized_ = false;
    fitColumns();
}
// Hiding reports a resize while the column still counts as visible; adjusting widths at that moment would bring it back.
void ResultsView::hideColumn_(int c, bool hide) {
    fitting_ = true;
    setColumnHidden(c, hide);
    fitting_ = false;
    fitColumns();
}
void ResultsView::fitColumns() {
    if (pathSized_ || fitting_) return;
    fitting_ = true;
    const bool match = !isColumnHidden(ResultsModel::Match);
    int rest = viewport()->width();
    for (int c = 0; c < ResultsModel::ColumnCount; ++c) if (c != ResultsModel::Path && c != ResultsModel::Match && !isColumnHidden(c)) rest -= columnWidth(c);
    if (match) setColumnWidth(ResultsModel::Match, qMax(220, rest * 3 / 5));
    setColumnWidth(ResultsModel::Path, qMax(140, match ? rest - columnWidth(ResultsModel::Match) : rest));
    fitting_ = false;
}
void ResultsView::resizeEvent(QResizeEvent* e) {
    QTableView::resizeEvent(e);
    fitColumns();
}
void ResultsView::restoreHeader(const QByteArray& s) {
    if (!s.isEmpty() && !horizontalHeader()->restoreState(s)) resetColumns();
    setColumnHidden(ResultsModel::Name, false);
    setColumnHidden(ResultsModel::Match, true);
    horizontalHeader()->setSectionsMovable(true);
    horizontalHeader()->setSectionsClickable(true);
    pathSized_ = false;
    fitColumns();
    setSortIndicator(SortKey::Relevance, false);
}
void ResultsView::showMatchColumn(bool on) {
    if (isColumnHidden(ResultsModel::Match) != on) return;
    hideColumn_(ResultsModel::Match, !on);
    auto* h = horizontalHeader();
    if (on) h->moveSection(h->visualIndex(ResultsModel::Match), h->visualIndex(ResultsModel::Name) + 1);
    fitColumns();
}

void ResultsView::headerMenu(const QPoint& p) {
    QMenu m;
    for (int c = 1; c < ResultsModel::Match; ++c) {
        QAction* a = m.addAction(ResultsModel::columnName(c));
        a->setCheckable(true);
        a->setChecked(!isColumnHidden(c));
        connect(a, &QAction::toggled, this, [this, c](bool on) { hideColumn_(c, !on); });
    }
    m.addSeparator();
    connect(m.addAction(tr("Reset columns")), &QAction::triggered, this, &ResultsView::resetColumns);
    m.exec(horizontalHeader()->mapToGlobal(p));
}

void ResultsView::setSortIndicator(SortKey k, bool d) {
    sort_ = k;
    descending_ = d;
    auto* h = horizontalHeader();
    int column = -1;
    for (int c = 0; c < ResultsModel::Attributes; ++c) if (k != SortKey::Relevance && ResultsModel::sortKey(c) == k) column = c;
    h->setSortIndicatorShown(column >= 0);
    if (column >= 0) h->setSortIndicator(column, d ? Qt::DescendingOrder : Qt::AscendingOrder);
}

void ResultsView::setRowHeight(int h) {
    verticalHeader()->setMinimumSectionSize(h);
    verticalHeader()->setDefaultSectionSize(h);
}

QList<int> ResultsView::selectedRows() const {
    QList<int> rows;
    for (const auto& r : selectionModel()->selection())
        for (int i = r.top(); i <= r.bottom(); ++i) rows << i;
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    return rows;
}
QStringList ResultsView::selectedPaths() const { return model_.paths(selectedRows()); }

void ResultsView::invertSelection() {
    const int n = model_.rowCount();
    if (n == 0) return;
    selectionModel()->select(QItemSelection(model_.index(0, 0), model_.index(n - 1, ResultsModel::ColumnCount - 1)), QItemSelectionModel::Toggle);
}

void ResultsView::setHover(int row) {
    if (row == hover_) return;
    const int old = std::exchange(hover_, row);
    delegate_->setHoverRow(row);
    for (int r : {old, row})
        if (r >= 0) viewport()->update(0, rowViewportPosition(r), viewport()->width(), rowHeight(r));
}
void ResultsView::mouseMoveEvent(QMouseEvent* e) {
    setHover(rowAt(e->position().toPoint().y()));
    QTableView::mouseMoveEvent(e);
}
void ResultsView::leaveEvent(QEvent* e) { setHover(-1); QTableView::leaveEvent(e); }
void ResultsView::mouseDoubleClickEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && indexAt(e->position().toPoint()).isValid()) Q_EMIT openRequested();
}

// Qt makes the first row current when the list gets the focus, but does not select it, so commands would do nothing.
void ResultsView::focusInEvent(QFocusEvent* e) {
    const bool had = currentIndex().isValid();
    QTableView::focusInEvent(e);
    if (!had && currentIndex().isValid() && e->reason() != Qt::MouseFocusReason && !selectionModel()->hasSelection()) selectRow(currentRow());
}

void ResultsView::keyPressEvent(QKeyEvent* e) {
    const bool ctrl = e->modifiers() & Qt::ControlModifier;
    if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
        if (ctrl) Q_EMIT openFolderRequested();
        else if (e->modifiers() == Qt::NoModifier || e->modifiers() == Qt::KeypadModifier) Q_EMIT openRequested();
        return;
    }
    if (e->key() == Qt::Key_Up && e->modifiers() == Qt::NoModifier && currentRow() <= 0) { Q_EMIT leaveUp(); return; }
    if (e->key() == Qt::Key_Home || e->key() == Qt::Key_End) {  // first and last result, not first and last column
        const int n = model_.rowCount();
        if (n) {
            const int row = e->key() == Qt::Key_Home ? 0 : n - 1;
            const int from = e->modifiers() & Qt::ShiftModifier ? qMax(0, currentRow()) : row;
            selectionModel()->select(QItemSelection(model_.index(qMin(from, row), 0), model_.index(qMax(from, row), ResultsModel::ColumnCount - 1)), QItemSelectionModel::ClearAndSelect);
            selectionModel()->setCurrentIndex(model_.index(row, 0), QItemSelectionModel::NoUpdate);
        }
        return;
    }
    // Typing while the list has the focus continues the query.
    const QString t = e->text();
    if (!t.isEmpty() && t[0].isPrint() && !ctrl && !(e->modifiers() & Qt::AltModifier) && t != " ") { Q_EMIT typed(t); return; }
    if (e->key() == Qt::Key_Backspace) { Q_EMIT typed(QString()); return; }
    QTableView::keyPressEvent(e);
}

}  // namespace a2::ui
