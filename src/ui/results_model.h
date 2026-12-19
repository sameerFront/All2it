#pragma once
#include <QAbstractTableModel>
#include <QCache>
#include <QHash>
#include <QPixmap>
#include <QSet>

#include "common/path.h"
#include "ui/app_context.h"

namespace a2::ui {

struct Row {
    QString name, folder, extension, typeName;
    quint64 size = 0, fileId = 0;
    Seconds32 modified = 0, created = 0, accessed = 0;
    quint16 attributes = 0;
    quint8 volume = 0;
    bool offline = false;
    bool isFolder() const { return attributes & attr::Directory; }
    QString path() const { return folder.isEmpty() ? name : folder.endsWith(QLatin1Char(kSep)) ? folder + name : folder + QLatin1Char(kSep) + name; }
};

// Table over the references of a search result. A row's text is fetched from the index only when it is painted or
// otherwise used; a small cache covers what is on screen.
class ResultsModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { Name, Path, Size, Modified, Type, Created, Accessed, Attributes, Match, ColumnCount };
    enum Role { RowRole = Qt::UserRole + 1 };

    explicit ResultsModel(AppContext& ctx, QObject* parent = nullptr);
    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    QMimeData* mimeData(const QModelIndexList& indexes) const override;
    QStringList mimeTypes() const override { return {"text/uri-list"}; }
    Qt::DropActions supportedDragActions() const override { return Qt::CopyAction | Qt::MoveAction | Qt::LinkAction; }

    void setResponse(ResponsePtr r);      // a new query: resets
    void refresh(ResponsePtr r);          // the same query again: keeps selection and scroll position
    const ResponsePtr& response() const { return response_; }
    const Row* row(int r) const;          // nullptr while the index is being reorganised
    QStringList paths(const QList<int>& rows) const;
    void remember(const QList<int>& rows);  // the selection; these rows can be found again after the index was renumbered
    void invalidateRows() { cache_.clear(); if (rowCount()) Q_EMIT dataChanged(index(0, 0), index(rowCount() - 1, ColumnCount - 1)); }
    const QPixmap& icon(const Row& r, qreal dpr) const;
    static QString columnName(int c);
    static SortKey sortKey(int column);

Q_SIGNALS:
    void stale();  // entry numbers changed; the query has to run again

private:
    void renumber(ResponsePtr r);
    void requestSnippet(const Row& r) const;
    AppContext& ctx_;
    ResponsePtr response_;
    mutable QCache<int, Row> cache_{4000};
    mutable QHash<QString, QPixmap> icons_;
    mutable QHash<QString, QString> typeNames_;
    mutable QHash<quint64, QString> snippets_;
    mutable QSet<quint64> snippetsPending_;
    mutable bool retryQueued_ = false;
    QHash<EntryRef, Row> remembered_;  // keys belong to the epoch of response_
};

}  // namespace a2::ui
