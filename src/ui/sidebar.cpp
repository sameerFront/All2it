#include "ui/sidebar.h"

#include <QDir>
#include <QInputDialog>
#include <QMenu>
#include <QPainter>

#include "common/path.h"
#include "platform/shell.h"
#include "ui/format.h"

namespace a2::ui {

Sidebar::Sidebar(AppContext& ctx, QWidget* parent) : QTreeWidget(parent), ctx_(ctx) {
    setObjectName("sidebar");
    setAccessibleName(tr("Locations and saved searches"));
    setHeaderHidden(true);
    setRootIsDecorated(false);
    setIndentation(0);
    setMouseTracking(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setSelectionMode(SingleSelection);
    setContextMenuPolicy(Qt::CustomContextMenu);
    setMinimumWidth(170);
    const auto choose = [this](QTreeWidgetItem* i) {
        switch (i->data(0, KindRole).toInt()) {
            case Everywhere: Q_EMIT locationChosen({}); break;
            case Drive: case Favorite: Q_EMIT locationChosen(i->data(0, ValueRole).toString()); break;
            case Saved: Q_EMIT savedChosen(i->data(0, ValueRole).toInt()); break;
            case Recent: Q_EMIT recentChosen(i->data(0, ValueRole).toString()); break;
            default: break;
        }
    };
    connect(this, &QTreeWidget::itemClicked, this, choose);
    connect(this, &QTreeWidget::itemActivated, this, choose);
    connect(this, &QWidget::customContextMenuRequested, this, &Sidebar::menu);
    connect(&ctx_, &AppContext::settingsChanged, this, &Sidebar::rebuild);
    connect(&ctx_, &AppContext::historyChanged, this, &Sidebar::rebuild);
    connect(&ctx_, &AppContext::statusChanged, this, &Sidebar::updateDrives);
    rebuild();
}

QTreeWidgetItem* Sidebar::add(QTreeWidgetItem* parent, Kind k, const QString& text, const QVariant& value, Glyph g) {
    auto* i = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(this);
    i->setText(0, text);
    i->setData(0, KindRole, k);
    i->setData(0, ValueRole, value);
    i->setData(0, GlyphRole, static_cast<int>(g));
    i->setSizeHint(0, QSize(100, k == Heading ? 34 : k == Drive ? 46 : 30));
    if (k == Heading || k == Hint) i->setFlags(Qt::ItemIsEnabled);
    return i;
}

void Sidebar::rebuild() {
    clear();
    driveKeys_.clear();
    locations_ = add(nullptr, Heading, tr("Locations"), {}, Glyph::Globe);
    add(locations_, Everywhere, tr("Everywhere"), {}, Glyph::Globe);
    auto* fav = add(nullptr, Heading, tr("Favorites"), {}, Glyph::Star);
    for (const auto& f : ctx_.settings.favorites) {
        const QString name = f.section(QLatin1Char(kSep), -1, -1, QString::SectionSkipEmpty);
        add(fav, Favorite, name.isEmpty() ? f : name, f, Glyph::Folder)->setToolTip(0, f);
    }
    if (ctx_.settings.favorites.isEmpty()) add(fav, Hint, tr("Right-click a folder to add it"), {}, Glyph::Star);
    auto* saved = add(nullptr, Heading, tr("Saved searches"), {}, Glyph::Save);
    for (int i = 0; i < ctx_.settings.saved.size(); ++i) add(saved, Saved, ctx_.settings.saved[i].name, i, Glyph::Search)->setToolTip(0, (ctx_.settings.saved[i].text + ' ' + ctx_.settings.saved[i].filters.toQuery()).trimmed());
    if (ctx_.settings.saved.isEmpty()) add(saved, Hint, tr("Ctrl+S keeps a search here"), {}, Glyph::Save);
    if (ctx_.settings.historyEnabled && !ctx_.history.items().isEmpty()) {
        auto* recent = add(nullptr, Heading, tr("Recent searches"), {}, Glyph::History);
        for (const auto& t : ctx_.history.items().mid(0, 8)) add(recent, Recent, t, t, Glyph::History);
    }
    expandAll();
    updateDrives();
}

void Sidebar::updateDrives() {
    const auto& volumes = ctx_.indexing().volumes;
    QStringList keys;
    for (const auto& v : volumes) keys << QString::fromStdString(v.key);
    if (keys != driveKeys_) {
        while (locations_->childCount() > 1) delete locations_->takeChild(1);
        for (const auto& v : volumes) add(locations_, Drive, {}, QString::fromStdString(v.root), v.removable ? Glyph::Usb : Glyph::Drive);
        driveKeys_ = keys;
        setLocation(location_);
    }
    for (std::size_t n = 0; n < volumes.size(); ++n) {
        const auto& v = volumes[n];
        auto* i = locations_->child(static_cast<int>(n) + 1);
        const QString root = QString::fromStdString(v.root), label = QString::fromStdString(v.label);
        i->setText(0, root.size() > 2 ? label : label.isEmpty() ? tr("Local disk (%1)").arg(root) : QStringLiteral("%1 (%2)").arg(label, root));
        QString detail;
        switch (v.state) {
            case VolumeState::Indexing: detail = v.scanned ? tr("Indexing, %1 items").arg(formatCount(v.scanned)) : tr("Indexing"); break;
            case VolumeState::Offline: detail = tr("Not connected"); break;
            case VolumeState::Error: detail = tr("Cannot be read"); break;
            default: detail = v.totalBytes ? tr("%1 free of %2").arg(formatSize(v.freeBytes), formatSize(v.totalBytes)) : tr("%1 items").arg(formatCount(v.entries));
        }
        i->setData(0, DetailRole, detail);
        i->setData(0, StateRole, static_cast<int>(v.state));
        i->setData(0, FractionRole, v.totalBytes ? 1.0 - double(v.freeBytes) / double(v.totalBytes) : -1.0);
        i->setToolTip(0, tr("%1\n%2 items, %3%4").arg(root, formatCount(v.entries), QString::fromStdString(v.fileSystem), v.message.empty() ? QString() : '\n' + QString::fromStdString(v.message)));
        i->setData(0, Qt::AccessibleTextRole, i->text(0) + ", " + detail);
    }
}

void Sidebar::setLocation(const QString& path) {
    location_ = path;
    const QSignalBlocker block(this);
    clearSelection();
    for (QTreeWidgetItemIterator it(this); *it; ++it) {
        const int k = (*it)->data(0, KindRole).toInt();
        if ((k == Everywhere && path.isEmpty()) || ((k == Drive || k == Favorite) && !path.isEmpty() && (*it)->data(0, ValueRole).toString().compare(path, Qt::CaseInsensitive) == 0)) {
            (*it)->setSelected(true);
            break;
        }
    }
    viewport()->update();
}

void Sidebar::drawRow(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& i) const {
    const Tokens& t = Theme::t();
    auto& th = Theme::instance();
    const int kind = i.data(KindRole).toInt();
    const qreal dpr = p->device()->devicePixelRatioF();
    const QRect r(0, o.rect.top(), viewport()->width(), o.rect.height());
    if (kind == Heading) {
        p->setFont(th.font(11, 600));
        p->setPen(t.muted);
        p->drawText(r.adjusted(16, 10, -8, 0), Qt::AlignLeft | Qt::AlignVCenter, i.data().toString());
        return;
    }
    const QRect box = r.adjusted(8, 1, -8, -1);
    const bool selected = selectionModel()->isSelected(i), hover = visualRect(i).contains(viewport()->mapFromGlobal(QCursor::pos())) && kind != Hint;
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    if (selected || hover) {
        p->setPen(Qt::NoPen);
        p->setBrush(selected ? t.accentSoft : t.hover);
        p->drawRoundedRect(box, 5, 5);
    }
    if (hasFocus() && currentIndex() == i) {
        p->setPen(QPen(t.accent, 1));
        p->setBrush(Qt::NoBrush);
        p->drawRoundedRect(QRectF(box).adjusted(0.5, 0.5, -0.5, -0.5), 5, 5);
    }
    if (kind == Hint) {
        p->setFont(th.font(11));
        p->setPen(t.faint);
        p->drawText(box.adjusted(8, 0, -4, 0), Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(p->font()).elidedText(i.data().toString(), Qt::ElideRight, box.width() - 12));
        p->restore();
        return;
    }
    const int state = i.data(StateRole).toInt();
    const bool offline = kind == Drive && state == static_cast<int>(VolumeState::Offline);
    const QColor text = offline ? t.muted : t.text;
    p->drawPixmap(box.left() + 10, box.top() + (box.height() - 16) / 2, th.glyph(static_cast<Glyph>(i.data(GlyphRole).toInt()), 16, selected ? t.accent : t.muted, dpr));
    p->setFont(th.font(12, selected ? 600 : 400));
    p->setPen(text);
    const QRect tr = box.adjusted(36, 0, -8, 0);
    const QString label = QFontMetrics(p->font()).elidedText(i.data().toString(), Qt::ElideRight, tr.width());
    if (kind != Drive) {
        p->drawText(tr, Qt::AlignLeft | Qt::AlignVCenter, label);
    } else {
        p->drawText(QRect(tr.left(), box.top() + 4, tr.width(), 17), Qt::AlignLeft | Qt::AlignVCenter, label);
        p->setFont(th.font(11));
        p->setPen(offline ? t.warning : t.muted);
        p->drawText(QRect(tr.left(), box.top() + 20, tr.width(), 15), Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(p->font()).elidedText(i.data(DetailRole).toString(), Qt::ElideRight, tr.width()));
        if (const double f = i.data(FractionRole).toDouble(); f >= 0) {
            const QRectF bar(tr.left(), box.bottom() - 5, tr.width(), 3);
            p->setPen(Qt::NoPen);
            p->setBrush(t.border);
            p->drawRoundedRect(bar, 1.5, 1.5);
            p->setBrush(f > 0.95 ? t.danger : t.borderStrong);
            p->drawRoundedRect(QRectF(bar.left(), bar.top(), bar.width() * f, bar.height()), 1.5, 1.5);
        }
    }
    p->restore();
}

void Sidebar::menu(const QPoint& pos) {
    QTreeWidgetItem* i = itemAt(pos);
    if (!i) return;
    const QString value = i->data(0, ValueRole).toString();
    QMenu m;
    auto& s = ctx_.settings;
    switch (i->data(0, KindRole).toInt()) {
        case Drive: {
            const VolumeStatus* v = nullptr;
            for (const auto& x : ctx_.indexing().volumes) if (QString::fromStdString(x.root) == value) v = &x;
            if (!v) return;
            const std::string key = v->key;
            connect(m.addAction(tr("Scan again")), &QAction::triggered, this, [this, key] { ctx_.coordinator().rescan(key); });
            if (shell::hasFastScan() && v->fileSystem == "NTFS" && v->root.size() == 2)
                connect(m.addAction(Theme::instance().icon(Glyph::Lock), tr("Fast NTFS scan (administrator)")), &QAction::triggered, this, [this, key] { ctx_.coordinator().rescan(key, true); });
            m.addSeparator();
            connect(m.addAction(tr("Stop indexing this drive")), &QAction::triggered, this, [this, key] { ctx_.settings.indexing.disabledVolumes.push_back(key); ctx_.applySettings(); });
            connect(m.addAction(tr("Indexing settings…")), &QAction::triggered, this, [this] { Q_EMIT settingsRequested("indexing"); });
            break;
        }
        case Favorite:
            connect(m.addAction(tr("Open in %1").arg(shell::fileManagerName())), &QAction::triggered, this, [value] { shell::open(value); });
            connect(m.addAction(tr("Remove from favorites")), &QAction::triggered, this, [this, value] { ctx_.settings.favorites.removeAll(value); ctx_.applySettings(); });
            break;
        case Saved: {
            const int n = value.toInt();
            connect(m.addAction(tr("Rename…")), &QAction::triggered, this, [this, n, &s] {
                bool ok = false;
                const QString name = QInputDialog::getText(window(), tr("Rename saved search"), tr("Name:"), QLineEdit::Normal, s.saved[n].name, &ok).trimmed();
                if (ok && !name.isEmpty()) { s.saved[n].name = name; ctx_.applySettings(); }
            });
            connect(m.addAction(tr("Delete")), &QAction::triggered, this, [this, n, &s] { s.saved.removeAt(n); ctx_.applySettings(); });
            break;
        }
        case Recent:
            connect(m.addAction(tr("Remove")), &QAction::triggered, this, [this, value] { ctx_.history.remove(value); Q_EMIT ctx_.historyChanged(); });
            connect(m.addAction(tr("Clear recent searches")), &QAction::triggered, this, [this] { ctx_.history.clear(); Q_EMIT ctx_.historyChanged(); });
            break;
        default: return;
    }
    m.exec(viewport()->mapToGlobal(pos));
}

}  // namespace a2::ui
