#pragma once
#include <QHeaderView>
#include <QStyledItemDelegate>
#include <QTableView>

#include "ui/format.h"
#include "ui/results_model.h"

namespace a2::ui {

// Paints rows directly: type icon, name and path with the matching parts marked, dimmed rows for drives that are away.
class ResultsDelegate : public QStyledItemDelegate {
    Q_OBJECT
public:
    ResultsDelegate(ResultsModel& model, QObject* parent) : QStyledItemDelegate(parent), model_(model) {}
    void paint(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& i) const override;
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return {80, 30}; }
    void setHoverRow(int r) { hover_ = r; }
    // Draws elided text with marked spans; `middle` elides in the middle, which suits paths.
    static void drawMarked(QPainter* p, const QRect& r, const QString& text, const QVector<Span>& spans, const QFont& font, const QColor& color, bool middle);

private:
    ResultsModel& model_;
    int hover_ = -1;
};

class ResultsView : public QTableView {
    Q_OBJECT
public:
    explicit ResultsView(AppContext& ctx, QWidget* parent = nullptr);
    ResultsModel& results() { return model_; }
    QList<int> selectedRows() const;         // ascending
    QStringList selectedPaths() const;
    int currentRow() const { return currentIndex().isValid() ? currentIndex().row() : -1; }
    void setRowHeight(int h);
    void invertSelection();
    void setSortIndicator(SortKey key, bool descending);
    void showMatchColumn(bool on);
    void resetColumns();
    QByteArray headerState() const { return horizontalHeader()->saveState(); }
    void restoreHeader(const QByteArray& s);

Q_SIGNALS:
    void openRequested();
    void openFolderRequested();
    void sortRequested(a2::SortKey key, bool descending);
    void menuRequested(const QPoint& global);
    void leaveUp();  // Up pressed on the first row
    void typed(const QString& text);

protected:
    void focusInEvent(QFocusEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;

private:
    void headerMenu(const QPoint& p);
    void setHover(int row);
    void hideColumn_(int column, bool hide);
    void fitColumns();  // the path takes whatever the other columns leave, until the user sizes it
    AppContext& ctx_;
    ResultsModel model_;
    ResultsDelegate* delegate_;
    int hover_ = -1;
    SortKey sort_ = SortKey::Relevance;
    bool descending_ = false, pathSized_ = false, fitting_ = false;
};

}  // namespace a2::ui
