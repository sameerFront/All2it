#include "ui/command_palette.h"

#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <algorithm>

#include "ui/theme.h"

namespace a2::ui {
namespace {
class CommandDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return {200, 36}; }
    void paint(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& i) const override {
        const Tokens& t = Theme::t();
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        if (o.state & QStyle::State_Selected) { p->setPen(Qt::NoPen); p->setBrush(t.accentSoft); p->drawRoundedRect(o.rect.adjusted(6, 1, -6, -1), 5, 5); }
        qvariant_cast<QIcon>(i.data(Qt::DecorationRole)).paint(p, o.rect.left() + 18, o.rect.top() + 10, 16, 16);
        p->setFont(Theme::instance().font(13));
        p->setPen(t.text);
        p->drawText(o.rect.adjusted(46, 0, -150, 0), Qt::AlignLeft | Qt::AlignVCenter, i.data().toString());
        p->setPen(t.muted);
        p->setFont(Theme::instance().font(12));
        p->drawText(o.rect.adjusted(46, 0, -18, 0), Qt::AlignRight | Qt::AlignVCenter, i.data(Qt::UserRole + 1).toString());
        p->restore();
    }
};
}  // namespace

CommandPalette::CommandPalette(const QList<QAction*>& a, QWidget* parent) : QDialog(parent, Qt::Popup | Qt::FramelessWindowHint), actions_(a) {
    setObjectName("popup");
    setAttribute(Qt::WA_DeleteOnClose);
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(1, space::s, 1, space::s);
    l->setSpacing(space::s);
    edit_ = new QLineEdit(this);
    edit_->setPlaceholderText(tr("Type a command"));
    edit_->setAccessibleName(tr("Command"));
    edit_->setFont(Theme::instance().font(15));
    edit_->setStyleSheet("border:none; padding:6px 16px; background:transparent;");
    edit_->installEventFilter(this);
    list_ = new QListWidget(this);
    list_->setItemDelegate(new CommandDelegate(list_));
    list_->setFocusPolicy(Qt::NoFocus);
    list_->setAccessibleName(tr("Commands"));
    l->addWidget(edit_);
    l->addWidget(list_, 1);
    connect(edit_, &QLineEdit::textChanged, this, &CommandPalette::filter);
    connect(list_, &QListWidget::itemClicked, this, [this](QListWidgetItem* i) { auto* act = static_cast<QAction*>(i->data(Qt::UserRole).value<void*>()); close(); act->trigger(); });
    resize(560, 400);
    if (parent) move(parent->mapToGlobal(QPoint((parent->width() - width()) / 2, 70)));
    filter({});
    edit_->setFocus();
}

int CommandPalette::score(const QString& name, const QString& typed) {
    const QString n = name.toLower(), t = typed.toLower().simplified();
    if (t.isEmpty()) return 0;
    if (n.startsWith(t)) return 1000;
    if (n.contains(' ' + t)) return 800;
    if (const auto at = n.indexOf(t); at >= 0) return 600 - static_cast<int>(at);
    // Letters in order, as in "cfp" for "Copy full path"; word starts count more.
    int s = 100;
    qsizetype at = 0;
    for (QChar c : t) {
        if (c == ' ') continue;
        const auto p = n.indexOf(c, at);
        if (p < 0) return -1;
        s += p == 0 || n[p - 1] == ' ' ? 20 : -static_cast<int>(qMin<qsizetype>(p - at, 5));
        at = p + 1;
    }
    return qMax(1, s);
}

void CommandPalette::filter(const QString& t) {
    QVector<QPair<int, QAction*>> hits;
    for (QAction* a : actions_) {
        if (!a->isEnabled() || a->text().isEmpty()) continue;
        if (const int s = score(QString(a->text()).remove('&'), t); s >= 0) hits.append({s, a});
    }
    std::stable_sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    list_->clear();
    for (const auto& [s, a] : hits) {
        auto* i = new QListWidgetItem(a->icon(), QString(a->text()).remove('&').remove("…"), list_);
        i->setData(Qt::UserRole, QVariant::fromValue(static_cast<void*>(a)));
        i->setData(Qt::UserRole + 1, a->shortcut().toString(QKeySequence::NativeText));
    }
    list_->setCurrentRow(0);
}

bool CommandPalette::eventFilter(QObject* o, QEvent* e) {
    if (e->type() == QEvent::KeyPress) {
        const int k = static_cast<QKeyEvent*>(e)->key();
        const int n = list_->count();
        if ((k == Qt::Key_Down || k == Qt::Key_Up) && n) { list_->setCurrentRow((list_->currentRow() + (k == Qt::Key_Down ? 1 : n - 1)) % n); return true; }
        if (k == Qt::Key_Return || k == Qt::Key_Enter) { if (auto* i = list_->currentItem()) Q_EMIT list_->itemClicked(i); return true; }
    }
    return QDialog::eventFilter(o, e);
}

}  // namespace a2::ui
