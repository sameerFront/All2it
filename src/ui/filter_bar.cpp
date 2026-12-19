#include "ui/filter_bar.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QStyle>

#include "common/path.h"
#include "core/query.h"
#include "ui/theme.h"

namespace a2::ui {

static QString problemWith(const QString& query) {
    const auto p = parseQuery(query.toStdString());
    return p.diagnostics.empty() ? QString() : QString::fromStdString(p.diagnostics.front().message);
}

FilterBar::FilterBar(QWidget* parent) : QWidget(parent) {
    auto* l = new QHBoxLayout(this);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(space::s);

    auto* segments = new QHBoxLayout;
    segments->setSpacing(0);
    auto* group = new QButtonGroup(this);
    const auto segment = [&](const QString& text, const char* position, const QString& tip) {
        auto* b = new QToolButton(this);
        b->setObjectName("segment");
        b->setProperty("position", position);
        b->setText(text);
        b->setCheckable(true);
        b->setToolTip(tip);
        b->setFixedHeight(28);
        group->addButton(b);
        segments->addWidget(b);
        return b;
    };
    names_ = segment(tr("Names"), "first", tr("Search file and folder names"));
    contents_ = segment(tr("Contents"), "last", tr("Search inside documents"));
    meaning_ = segment(tr("Meaning"), "last", tr("Describe what a document is about, in your own words"));
    names_->setChecked(true);
    offerMeaning(false);
    connect(group, &QButtonGroup::buttonToggled, this, [this](QAbstractButton*, bool on) { if (on) Q_EMIT modeChanged(); });
    l->addLayout(segments);
    l->addSpacing(space::s);

    l->addWidget(chip(tr("Type"), &FilterState::kind,
                      {{tr("Documents"), "document"}, {tr("Pictures"), "image"}, {tr("Videos"), "video"}, {tr("Audio"), "audio"}, {tr("Archives"), "archive"}, {tr("Code"), "code"},
                       {tr("Programs"), "executable"}, {tr("Data files"), "data"}, {tr("Fonts"), "font"}, {tr("Folders only"), "folder"}, {tr("Files only"), "file"}}, false));
    l->addWidget(chip(tr("Size"), &FilterState::size,
                      {{tr("Empty"), "empty"}, {tr("Under 100 KB"), "<100KB"}, {tr("100 KB to 1 MB"), "100KB..1MB"}, {tr("1 to 10 MB"), "1MB..10MB"}, {tr("10 to 100 MB"), "10MB..100MB"},
                       {tr("100 MB to 1 GB"), "100MB..1GB"}, {tr("Over 1 GB"), ">1GB"}}, true));
    l->addWidget(chip(tr("Modified"), &FilterState::modified,
                      {{tr("Today"), "today"}, {tr("Yesterday"), "yesterday"}, {tr("Last 7 days"), "7d"}, {tr("Last 30 days"), "30d"}, {tr("This year"), "thisyear"}, {tr("Last year"), "lastyear"}}, true));
    l->addWidget(chip(tr("Location"), &FilterState::location, {}, true));
    more_ = new QToolButton(this);
    more_->setObjectName("chip");
    more_->setText(tr("More filters"));
    more_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    connect(more_, &QToolButton::clicked, this, &FilterBar::editAdvanced);
    l->addWidget(more_);
    reset_ = new QToolButton(this);
    reset_->setText(tr("Clear filters"));
    connect(reset_, &QToolButton::clicked, this, [this] { setState({}); Q_EMIT changed(); });
    l->addWidget(reset_);
    l->addStretch(1);
    connect(&Theme::instance(), &Theme::changed, this, &FilterBar::update);
    update();
}

bool FilterBar::contentMode() const { return contents_->isChecked(); }
bool FilterBar::meaningMode() const { return meaning_->isChecked(); }
void FilterBar::setMeaningMode(bool on) { (on ? meaning_ : names_)->setChecked(true); }
void FilterBar::offerMeaning(bool on) {
    if (!on && meaning_->isChecked()) names_->setChecked(true);
    meaning_->setVisible(on);
    contents_->setProperty("position", on ? "middle" : "last");  // only the ends of the row are rounded
    contents_->style()->unpolish(contents_);
    contents_->style()->polish(contents_);
}
void FilterBar::setContentMode(bool on) { (on ? contents_ : names_)->setChecked(true); }

QToolButton* FilterBar::chip(const QString& title, QString FilterState::*field, const QVector<Choice>& choices, bool custom) {
    auto* b = new QToolButton(this);
    b->setObjectName("chip");
    b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    b->setLayoutDirection(Qt::RightToLeft);  // puts the arrow after the text
    b->setPopupMode(QToolButton::InstantPopup);
    auto* m = new QMenu(b);
    connect(m, &QMenu::aboutToShow, this, [=, this] {
        m->clear();
        const QString now = state_.*field;
        QAction* any = m->addAction(field == &FilterState::location ? tr("Everywhere") : tr("Any"));
        any->setCheckable(true);
        any->setChecked(now.isEmpty());
        connect(any, &QAction::triggered, this, [=, this] { changeTo(field, {}); });
        m->addSeparator();
        for (const auto& c : choices) {
            QAction* a = m->addAction(c.label);
            a->setCheckable(true);
            a->setChecked(now == c.value);
            connect(a, &QAction::triggered, this, [=, this] { changeTo(field, c.value); });
        }
        if (!custom) return;
        if (!choices.isEmpty()) m->addSeparator();
        connect(m->addAction(field == &FilterState::location ? tr("Choose folder…") : tr("Custom…")), &QAction::triggered, this, [=, this] {
            if (field == &FilterState::location) {
                const QString d = QFileDialog::getExistingDirectory(window(), tr("Search in folder"), state_.location);
                if (!d.isEmpty()) changeTo(field, QDir::toNativeSeparators(d));
                return;
            }
            const bool size = field == &FilterState::size;
            QString v = state_.*field;
            for (;;) {
                bool ok = false;
                v = QInputDialog::getText(window(), title, size ? tr("Size, for example >100MB, <=2KB or 1MB..5MB:") : tr("Date, for example 2024, 2024-05, >2024-01-15 or 14d:"), QLineEdit::Normal, v, &ok);
                if (!ok || v.trimmed().isEmpty()) return;
                FilterState probe;
                probe.*field = v.trimmed();
                if (const QString p = problemWith(probe.toQuery()); p.isEmpty()) { changeTo(field, v.trimmed()); return; }
            }
        });
    });
    b->setMenu(m);
    chips_.append({b, title, field, choices});
    return b;
}

void FilterBar::changeTo(QString FilterState::*field, const QString& v) {
    if (state_.*field == v) return;
    state_.*field = v;
    update();
    Q_EMIT changed();
}
void FilterBar::setState(const FilterState& s) { state_ = s; update(); }

void FilterBar::update() {
    auto& th = Theme::instance();
    for (const Chip& c : chips_) {
        const QString v = state_.*(c.field);
        QString label = v;
        for (const auto& x : c.choices) if (x.value == v) label = x.label;
        if (c.field == &FilterState::location && label.size() > 32) label = label.left(3) + "…" + label.right(26);
        c.button->setText(v.isEmpty() ? c.title : c.title + ": " + label);
        c.button->setAccessibleName(v.isEmpty() ? tr("Filter by %1").arg(c.title.toLower()) : tr("%1 filter: %2").arg(c.title, label));
        c.button->setIcon(th.icon(Glyph::ChevronDown, th.tokens().muted));
        c.button->setIconSize({9, 9});
        c.button->setProperty("active", !v.isEmpty());
        c.button->style()->unpolish(c.button);
        c.button->style()->polish(c.button);
    }
    const int extra = !state_.extensions.isEmpty() + !state_.created.isEmpty() + !state_.attributes.isEmpty();
    more_->setText(' ' + (extra ? tr("More filters (%1)").arg(extra) : tr("More filters")));
    more_->setIcon(th.icon(Glyph::Filter, th.tokens().muted));
    more_->setIconSize({12, 12});
    more_->setProperty("active", extra > 0);
    more_->style()->unpolish(more_);
    more_->style()->polish(more_);
    reset_->setVisible(!state_.isEmpty());
}

void FilterBar::editAdvanced() {
    AdvancedFiltersDialog d(state_, window());
    if (d.exec() != QDialog::Accepted) return;
    const FilterState s = d.result();
    if (s == state_) return;
    setState(s);
    Q_EMIT changed();
}

AdvancedFiltersDialog::AdvancedFiltersDialog(const FilterState& s, QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("More filters"));
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(space::xl, space::l, space::xl, space::l);
    outer->setSpacing(space::m);
    auto* f = new QFormLayout;
    f->setHorizontalSpacing(space::l);
    f->setVerticalSpacing(space::m);
    const auto line = [&](const QString& label, const QString& value, const QString& hint) {
        auto* e = new QLineEdit(value, this);
        e->setPlaceholderText(hint);
        e->setMinimumWidth(320);
        f->addRow(label, e);
        return e;
    };
    kind_ = new QComboBox(this);
    const QPair<QString, QString> kinds[] = {{tr("Any"), ""}, {tr("Documents"), "document"}, {tr("Pictures"), "image"}, {tr("Videos"), "video"}, {tr("Audio"), "audio"}, {tr("Archives"), "archive"}, {tr("Code"), "code"},
                                             {tr("Programs"), "executable"}, {tr("Data files"), "data"}, {tr("Fonts"), "font"}, {tr("Folders only"), "folder"}, {tr("Files only"), "file"}};
    for (const auto& [label, v] : kinds) kind_->addItem(label, v);
    kind_->setCurrentIndex(qMax(0, kind_->findData(s.kind)));
    f->addRow(tr("&Type"), kind_);
    extensions_ = line(tr("&Extensions"), s.extensions, tr("pdf; docx; txt"));
    size_ = line(tr("&Size"), s.size, tr(">100MB, or 1MB..5MB"));
    modified_ = line(tr("&Modified"), s.modified, tr("today, 7d, 2024-05, or 2024-01..2024-06"));
    created_ = line(tr("&Created"), s.created, tr("same forms as Modified"));
    location_ = line(tr("&Location"), s.location, kSep == '\\' ? QStringLiteral("D:\\Projects") : QDir::homePath() + "/Projects");
    outer->addLayout(f);
    auto* grid = new QFormLayout;
    grid->setHorizontalSpacing(space::l);
    const QStringList set = s.attributes.split(' ', Qt::SkipEmptyParts);
    const QPair<QString, QString> attributes[] = {{tr("Hidden"), "hidden"}, {tr("System"), "system"}, {tr("Read-only"), "readonly"}, {tr("Encrypted"), "encrypted"}, {tr("Link or junction"), "link"}};
    for (const auto& [label, key] : attributes) {
        auto* c = new QComboBox(this);
        c->addItems({tr("Doesn't matter"), tr("Yes"), tr("No")});
        c->setCurrentIndex(set.contains(key) ? 1 : set.contains('!' + key) ? 2 : 0);
        grid->addRow(label, c);
        attributes_.append({c, key});
    }
    outer->addLayout(grid);
    problem_ = new QLabel(this);
    problem_->setObjectName("danger");
    problem_->setWordWrap(true);
    problem_->hide();
    outer->addWidget(problem_);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    auto* ok = box->addButton(tr("Apply filters"), QDialogButtonBox::AcceptRole);
    Theme::mark(ok, "primary");
    ok->setDefault(true);
    outer->addWidget(box);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(box, &QDialogButtonBox::accepted, this, [this] {
        const QString p = problemWith(result().toQuery());
        problem_->setText(p);
        problem_->setVisible(!p.isEmpty());
        if (p.isEmpty()) accept();
    });
    Theme::instance().decorate(this);
}

FilterState AdvancedFiltersDialog::result() const {
    FilterState s;
    s.kind = kind_->currentData().toString();
    s.extensions = extensions_->text().trimmed();
    s.size = size_->text().trimmed();
    s.modified = modified_->text().trimmed();
    s.created = created_->text().trimmed();
    s.location = location_->text().trimmed();
    QStringList a;
    for (const auto& [c, key] : attributes_) if (c->currentIndex()) a << (c->currentIndex() == 2 ? '!' + key : key);
    s.attributes = a.join(' ');
    return s;
}

}  // namespace a2::ui
