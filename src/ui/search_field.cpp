#include "ui/search_field.h"

#include <QAction>
#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QStyle>

#include "common/path.h"
#include "ui/theme.h"

namespace a2::ui {

QToolButton* SearchField::toggle(const QString& text, const QString& name, const QString& tip) {
    auto* b = new QToolButton(this);
    b->setText(text);
    b->setCheckable(true);
    b->setAccessibleName(name);
    b->setToolTip(tip);
    b->setFont(Theme::instance().font(12, 600));
    b->setFixedSize(34, 28);
    connect(b, &QToolButton::toggled, this, &SearchField::switchesChanged);
    return b;
}

SearchField::SearchField(QWidget* parent) : QFrame(parent) {
    setObjectName("searchField");
    setFixedHeight(46);
    auto* l = new QHBoxLayout(this);
    l->setContentsMargins(14, 0, 8, 0);
    l->setSpacing(space::xs);
    leading_ = new QLabel(this);
    edit_ = new QLineEdit(this);
    edit_->setFont(Theme::instance().font(17));
    edit_->setPlaceholderText(tr("Search files and folders"));
    edit_->setAccessibleName(tr("Search"));
    edit_->setMaxLength(4096);
    edit_->installEventFilter(this);
    clear_ = new QToolButton(this);
    clear_->setAccessibleName(tr("Clear search"));
    clear_->setToolTip(tr("Clear search (Esc)"));
    clear_->setFocusPolicy(Qt::NoFocus);
    clear_->hide();
    case_ = toggle("Aa", tr("Match case"), tr("Match case"));
    regex_ = toggle(".*", tr("Regular expression"), tr("Treat the whole search text as a regular expression"));
    path_ = toggle(kSep == '\\' ? "a\\b" : "a/b", tr("Match path"), tr("Search in the complete path, not only in names"));
    history_ = new QAction(tr("Recent searches"), this);
    history_->setShortcut(QKeySequence("Alt+Down"));
    auto* recent = new QToolButton(this);
    recent->setAccessibleName(tr("Recent searches"));
    recent->setToolTip(tr("Recent searches (Alt+Down)"));
    connect(recent, &QToolButton::clicked, history_, &QAction::trigger);
    connect(history_, &QAction::triggered, this, [this] { Q_EMIT historyRequested(mapToGlobal(QPoint(0, height() + 4))); });
    addAction(history_);
    l->addWidget(leading_);
    l->addSpacing(space::xs);
    l->addWidget(edit_, 1);
    l->addWidget(clear_);
    l->addWidget(recent);
    l->addWidget(case_);
    l->addWidget(regex_);
    l->addWidget(path_);
    connect(edit_, &QLineEdit::textChanged, this, [this](const QString& t) { clear_->setVisible(!t.isEmpty()); Q_EMIT textEdited(); });
    connect(clear_, &QToolButton::clicked, this, [this] { edit_->clear(); edit_->setFocus(); });
    const auto theme = [this, recent] {
        auto& th = Theme::instance();
        leading_->setPixmap(th.glyph(Glyph::Search, 17, th.tokens().muted, devicePixelRatioF()));
        clear_->setIcon(th.icon(Glyph::Clear));
        clear_->setIconSize({11, 11});
        recent->setIcon(th.icon(Glyph::History));
    };
    connect(&Theme::instance(), &Theme::changed, this, theme);
    theme();
}

void SearchField::setSwitches(bool c, bool r, bool p) {
    const QSignalBlocker a(case_), b(regex_), d(path_);
    case_->setChecked(c);
    regex_->setChecked(r);
    path_->setChecked(p);
}
void SearchField::insertText(const QString& t) {
    edit_->setFocus();
    if (t.isEmpty()) edit_->backspace();
    else edit_->insert(t);
}
void SearchField::setProblem(const QString& m) {
    edit_->setToolTip(m);
    edit_->setAccessibleDescription(m);
}

bool SearchField::eventFilter(QObject* o, QEvent* e) {
    if (o == edit_ && (e->type() == QEvent::FocusIn || e->type() == QEvent::FocusOut)) {
        setProperty("focused", e->type() == QEvent::FocusIn);
        style()->unpolish(this);
        style()->polish(this);
    }
    if (o == edit_ && e->type() == QEvent::KeyPress) {
        auto* k = static_cast<QKeyEvent*>(e);
        switch (k->key()) {
            case Qt::Key_Down: case Qt::Key_PageDown: if (k->modifiers() & Qt::AltModifier) break; Q_EMIT moveDown(); return true;
            case Qt::Key_Return: case Qt::Key_Enter: Q_EMIT activated(k->modifiers()); return true;
            case Qt::Key_Escape: Q_EMIT escapePressed(); return true;
            default: break;
        }
    }
    return QFrame::eventFilter(o, e);
}

}  // namespace a2::ui
