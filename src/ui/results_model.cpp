#include "ui/results_model.h"

#include <QDir>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QMimeData>
#include <QPointer>
#include <QUrl>

#include <unordered_map>

#include "common/unicode.h"
#include "platform/shell.h"
#include "ui/format.h"
#include "ui/theme.h"

namespace a2::ui {

ResultsModel::ResultsModel(AppContext& ctx, QObject* parent) : QAbstractTableModel(parent), ctx_(ctx) {}

int ResultsModel::rowCount(const QModelIndex& p) const {
    if (p.isValid() || !response_) return 0;
    return static_cast<int>(std::min<std::size_t>(response_->result.refs.size(), 60'000'000));  // keeps row positions within int pixels
}
int ResultsModel::columnCount(const QModelIndex& p) const { return p.isValid() ? 0 : ColumnCount; }

QString ResultsModel::columnName(int c) {
    switch (c) {
        case Name: return tr("Name");
        case Path: return tr("Path");
        case Size: return tr("Size");
        case Modified: return tr("Date modified");
        case Type: return tr("Type");
        case Created: return tr("Date created");
        case Accessed: return tr("Date accessed");
        case Attributes: return tr("Attributes");
        case Match: return tr("Matching text");
        default: return {};
    }
}
SortKey ResultsModel::sortKey(int c) {
    switch (c) {
        case Name: return SortKey::Name;
        case Path: return SortKey::Path;
        case Size: return SortKey::Size;
        case Modified: return SortKey::Modified;
        case Type: return SortKey::Type;
        case Created: return SortKey::Created;
        case Accessed: return SortKey::Accessed;
        default: return SortKey::Relevance;
    }
}

const Row* ResultsModel::row(int r) const {
    if (!response_ || r < 0 || r >= rowCount()) return nullptr;
    if (const Row* hit = cache_.object(r)) return hit;
    // Never wait here: the writer may hold the index for a moment. The view is asked to repaint shortly instead.
    const auto lock = ctx_.index.tryRead();
    if (!lock.owns_lock()) {
        if (!retryQueued_) {
            retryQueued_ = true;
            auto* self = const_cast<ResultsModel*>(this);
            QTimer::singleShot(15, self, [self] { self->retryQueued_ = false; if (self->rowCount()) Q_EMIT self->dataChanged(self->index(0, 0), self->index(self->rowCount() - 1, ColumnCount - 1)); });
        }
        return nullptr;
    }
    const FileIndex& ix = ctx_.index;
    const EntryRef e = ix.renumbered(response_->result.refs[static_cast<std::size_t>(r)], response_->result.epoch);
    if (ix.epoch() != response_->result.epoch) QMetaObject::invokeMethod(const_cast<ResultsModel*>(this), &ResultsModel::stale, Qt::QueuedConnection);
    if (e == kNoEntry) return nullptr;
    auto* row = new Row;
    const auto text = [](std::string_view v) { return QString::fromStdWString(toWide(v)); };
    row->name = text(ix.name(e));
    row->folder = text(ix.parentPath(e));
    row->extension = text(ix.extensionText(ix.extension(e)));
    row->size = ix.size(e);
    row->fileId = ix.id(e);
    row->modified = ix.modified(e);
    row->created = ix.created(e);
    row->accessed = ix.accessed(e);
    row->attributes = ix.attributes(e);
    row->volume = ix.volume(e);
    row->offline = ix.volumeInfo(row->volume).state == VolumeState::Offline;
    auto type = typeNames_.constFind(row->isFolder() ? QStringLiteral("/") : row->extension);
    if (type == typeNames_.constEnd()) type = typeNames_.insert(row->isFolder() ? QStringLiteral("/") : row->extension, shell::typeName(row->extension, row->isFolder()));
    row->typeName = *type;
    cache_.insert(r, row);
    return row;  // NOLINT(clang-analyzer-cplusplus.NewDelete): the cache holds thousands of rows of cost 1, so it never drops the one just added
}

const QPixmap& ResultsModel::icon(const Row& r, qreal dpr) const {
    const QString key = (r.isFolder() ? QStringLiteral("/") : r.extension) + '@' + QString::number(dpr);
    auto it = icons_.find(key);
    if (it == icons_.end()) {
        const int px = qRound(16 * dpr);
        QImage img = shell::typeIcon(r.extension, r.isFolder(), px);
        if (!img.isNull() && img.width() != px) img = img.scaled(px, px, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QPixmap pm = img.isNull() ? Theme::instance().glyph(r.isFolder() ? Glyph::Folder : Glyph::Document, 16, Theme::t().muted, dpr) : QPixmap::fromImage(img);
        pm.setDevicePixelRatio(dpr);
        if (icons_.size() > 2000) icons_.clear();
        it = icons_.insert(key, pm);
    }
    return *it;
}

QVariant ResultsModel::data(const QModelIndex& i, int role) const {
    if (!i.isValid()) return {};
    if (role == Qt::TextAlignmentRole) return QVariant::fromValue(i.column() == Size ? Qt::AlignRight | Qt::AlignVCenter : Qt::AlignLeft | Qt::AlignVCenter);
    if (role != Qt::DisplayRole && role != Qt::ToolTipRole && role != Qt::AccessibleTextRole) return {};
    const Row* r = row(i.row());
    if (!r) return role == Qt::DisplayRole && i.column() == Name ? QVariant(QStringLiteral("…")) : QVariant();
    if (role == Qt::ToolTipRole) {
        if (i.column() > Path && i.column() != Match) return {};
        return r->path() + (r->offline ? '\n' + tr("This drive is not connected.") : QString());
    }
    switch (i.column()) {
        case Name: return r->name;
        case Path: return r->folder;
        case Size: return r->isFolder() ? QString() : formatSize(r->size);
        case Modified: return formatDate(r->modified);
        case Type: return r->typeName;
        case Created: return formatDate(r->created);
        case Accessed: return formatDate(r->accessed);
        case Attributes: {
            QStringList a;
            if (r->attributes & attr::ReadOnly) a << tr("Read-only");
            if (r->attributes & attr::Hidden) a << tr("Hidden");
            if (r->attributes & attr::System) a << tr("System");
            if (r->attributes & attr::Compressed) a << tr("Compressed");
            if (r->attributes & attr::Encrypted) a << tr("Encrypted");
            if (r->attributes & attr::Reparse) a << tr("Link");
            return a.join(", ");
        }
        case Match: {
            if (!response_->query->usesContent()) return {};
            const auto it = snippets_.constFind(r->fileId);
            if (it != snippets_.constEnd()) return *it;
            requestSnippet(*r);
            return QStringLiteral("…");
        }
        default: return {};
    }
}

// Snippets come from the database, so they are fetched off the interface thread, only for rows that are shown.
void ResultsModel::requestSnippet(const Row& r) const {
    if (snippetsPending_.contains(r.fileId) || !ctx_.contentStore()) return;
    snippetsPending_.insert(r.fileId);
    auto* self = const_cast<ResultsModel*>(this);
    const auto response = response_;
    std::string key;
    { const auto l = ctx_.index.read(); key = ctx_.index.volumeInfo(r.volume).key; }
    ctx_.background().start([self = QPointer<ResultsModel>(self), store = ctx_.contentStore(), response, key, id = r.fileId] {
        const std::string& words = response->query->contentTerms.front();
        QString s = QString::fromStdString(store->snippet(key, id, words, words.find(' ') != std::string::npos).text).simplified();
        QMetaObject::invokeMethod(qApp, [self, response, id, s] {
            if (!self || self->response_ != response) return;
            self->snippets_.insert(id, s);
            self->snippetsPending_.remove(id);
            if (self->rowCount()) Q_EMIT self->dataChanged(self->index(0, Match), self->index(self->rowCount() - 1, Match));
        }, Qt::QueuedConnection);
    });
}

QVariant ResultsModel::headerData(int s, Qt::Orientation o, int role) const {
    if (o != Qt::Horizontal) return {};
    if (role == Qt::DisplayRole) return columnName(s);
    if (role == Qt::TextAlignmentRole) return QVariant::fromValue(s == Size ? Qt::AlignRight | Qt::AlignVCenter : Qt::AlignLeft | Qt::AlignVCenter);
    if (role == Qt::ToolTipRole && s == Accessed) return tr("The system updates access dates rarely or not at all, so treat them as approximate.");
    return {};
}
Qt::ItemFlags ResultsModel::flags(const QModelIndex& i) const {
    return i.isValid() ? Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled | Qt::ItemNeverHasChildren : Qt::NoItemFlags;
}

QStringList ResultsModel::paths(const QList<int>& rows) const {
    QStringList out;
    if (!response_) return out;
    const auto l = ctx_.index.read();
    out.reserve(rows.size());
    for (int r : rows) {
        const EntryRef old = response_->result.refs[static_cast<std::size_t>(r)], e = ctx_.index.renumbered(old, response_->result.epoch);
        if (e == kNoEntry) {  // renumbered more than once; the new result arrives in a moment
            if (const auto it = remembered_.constFind(old); it != remembered_.cend()) out << it->path();
        } else if (ctx_.index.alive(e)) out << QString::fromStdWString(toWide(ctx_.index.path(e)));
    }
    return out;
}

QMimeData* ResultsModel::mimeData(const QModelIndexList& ix) const {
    QList<int> rows;
    for (const auto& i : ix) if (i.column() == ix.first().column() && rows.size() < 10000) rows << i.row();
    QList<QUrl> urls;
    for (const auto& p : paths(rows)) urls << QUrl::fromLocalFile(QDir::fromNativeSeparators(p));
    auto* m = new QMimeData;
    m->setUrls(urls);
    return m;
}

void ResultsModel::setResponse(ResponsePtr r) {
    beginResetModel();
    response_ = std::move(r);
    cache_.clear();
    snippets_.clear();
    snippetsPending_.clear();
    remembered_.clear();
    endResetModel();
}

void ResultsModel::remember(const QList<int>& rows) {
    QHash<EntryRef, Row> keep;
    const auto lock = ctx_.index.read();
    for (int i : rows) {
        const EntryRef old = response_->result.refs[static_cast<std::size_t>(i)];
        if (const auto it = remembered_.constFind(old); it != remembered_.cend()) keep.insert(old, *it);
        else if (const EntryRef e = ctx_.index.renumbered(old, response_->result.epoch); e != kNoEntry) {
            Row r;
            r.name = QString::fromStdWString(toWide(ctx_.index.name(e)));
            r.folder = QString::fromStdWString(toWide(ctx_.index.parentPath(e)));
            r.fileId = ctx_.index.id(e);
            r.volume = ctx_.index.volume(e);
            keep.insert(old, r);
        }
    }
    remembered_ = std::move(keep);
}

// Same query, but the index was compacted in between: entry numbers differ, so rows are matched by file id and name.
void ResultsModel::renumber(ResponsePtr r) {
    Q_EMIT layoutAboutToBeChanged({}, VerticalSortHint);  // only rows move; without the hint the header rebuilds its columns and shows hidden ones
    const QModelIndexList before = persistentIndexList();
    const auto old = response_;
    response_ = std::move(r);
    cache_.clear();
    snippets_.clear();
    snippetsPending_.clear();
    QHash<EntryRef, int> rowOf;  // old entry -> new row
    QHash<EntryRef, Row> kept;
    if (!remembered_.isEmpty()) {
        QMultiHash<quint64, EntryRef> wanted;
        for (auto it = remembered_.cbegin(); it != remembered_.cend(); ++it) wanted.insert(it->fileId, it.key());
        const auto lock = ctx_.index.read();
        const FileIndex& ix = ctx_.index;
        if (ix.epoch() == response_->result.epoch)
            for (std::size_t i = 0; i < response_->result.refs.size() && rowOf.size() < remembered_.size(); ++i) {
                const EntryRef e = response_->result.refs[i];
                for (auto [it, end] = wanted.equal_range(ix.id(e)); it != end; ++it) {
                    const Row& x = remembered_[*it];
                    if (x.volume != ix.volume(e) || x.name != QString::fromStdWString(toWide(ix.name(e)))) continue;
                    rowOf.insert(*it, static_cast<int>(i));
                    kept.insert(e, x);
                }
            }
    }
    remembered_ = std::move(kept);
    QModelIndexList after;
    for (const auto& i : before) {
        const int n = rowOf.value(old->result.refs[static_cast<std::size_t>(i.row())], -1);
        after << (n < 0 ? QModelIndex() : index(n, i.column()));
    }
    changePersistentIndexList(before, after);
    Q_EMIT layoutChanged({}, VerticalSortHint);
}

void ResultsModel::refresh(ResponsePtr r) {
    if (!response_) { setResponse(std::move(r)); return; }
    if (response_->result.epoch != r->result.epoch) { renumber(std::move(r)); return; }
    if (response_->result.refs == r->result.refs) {  // same files; sizes or dates may have changed
        response_ = std::move(r);
        cache_.clear();
        if (rowCount()) Q_EMIT dataChanged(index(0, 0), index(rowCount() - 1, ColumnCount - 1));
        return;
    }
    Q_EMIT layoutAboutToBeChanged({}, VerticalSortHint);  // only rows move; without the hint the header rebuilds its columns and shows hidden ones
    const QModelIndexList before = persistentIndexList();
    std::unordered_map<EntryRef, int> rows;
    for (const auto& i : before) rows.emplace(response_->result.refs[static_cast<std::size_t>(i.row())], -1);
    if (!rows.empty())
        for (std::size_t i = 0; i < r->result.refs.size(); ++i)
            if (const auto it = rows.find(r->result.refs[i]); it != rows.end()) it->second = static_cast<int>(i);
    QModelIndexList after;
    const auto old = response_;
    response_ = std::move(r);
    cache_.clear();
    for (const auto& i : before) {
        const int n = rows.at(old->result.refs[static_cast<std::size_t>(i.row())]);
        after << (n < 0 ? QModelIndex() : index(n, i.column()));
    }
    changePersistentIndexList(before, after);
    Q_EMIT layoutChanged({}, VerticalSortHint);
}

}  // namespace a2::ui
