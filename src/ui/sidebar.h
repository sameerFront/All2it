#pragma once
#include <QTreeWidget>

#include "ui/app_context.h"
#include "ui/theme.h"

namespace a2::ui {

// Drives, favourites, saved and recent searches.
class Sidebar : public QTreeWidget {
    Q_OBJECT
public:
    explicit Sidebar(AppContext& ctx, QWidget* parent = nullptr);
    void setLocation(const QString& path);  // marks the active location

Q_SIGNALS:
    void locationChosen(const QString& path);  // empty: everywhere
    void savedChosen(int index);
    void recentChosen(const QString& text);
    void settingsRequested(const QString& page);

protected:
    void drawRow(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& i) const override;
    QSize sizeHint() const override { return {216, 400}; }

private:
    enum Kind { Heading, Everywhere, Drive, Favorite, Saved, Recent, Hint };
    enum { KindRole = Qt::UserRole, ValueRole, DetailRole, StateRole, FractionRole, GlyphRole };
    void rebuild();
    void updateDrives();
    void menu(const QPoint& p);
    QTreeWidgetItem* add(QTreeWidgetItem* parent, Kind k, const QString& text, const QVariant& value, Glyph g);
    AppContext& ctx_;
    QTreeWidgetItem* locations_ = nullptr;
    QString location_;
    QStringList driveKeys_;
};

}  // namespace a2::ui
