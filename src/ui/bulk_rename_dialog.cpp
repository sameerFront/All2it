#include "ui/bulk_rename_dialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QStyle>
#include <QTableWidget>

#include "ui/theme.h"

namespace a2::ui {

BulkRenameDialog::BulkRenameDialog(const QStringList& paths, QWidget* parent) : QDialog(parent), paths_(paths) {
    setWindowTitle(tr("Rename %1 items").arg(paths.size()));
    resize(820, 640);
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(space::xl, space::l, space::xl, space::l);
    l->setSpacing(space::m);
    auto* f = new QFormLayout;
    f->setHorizontalSpacing(space::l);
    f->setVerticalSpacing(space::s);
    pattern_ = new QLineEdit("{name}", this);
    pattern_->setToolTip(tr("{name} old name, {n} number, {n:3} number with zeros (001), {date} date modified, {parent} folder name, {ext} extension"));
    f->addRow(tr("New &name"), pattern_);
    auto* help = new QLabel(tr("Use {name}, {n}, {n:3}, {date}, {parent} or {ext} inside the name."), this);
    help->setObjectName("muted");
    f->addRow(QString(), help);
    const auto row = [&](const QString& label, std::initializer_list<QWidget*> widgets) {
        auto* h = new QHBoxLayout;
        h->setSpacing(space::m);
        for (auto* w : widgets) h->addWidget(w);
        h->addStretch(1);
        f->addRow(label, h);
        return h;
    };
    find_ = new QLineEdit(this);
    replace_ = new QLineEdit(this);
    auto* fr = new QHBoxLayout;
    fr->setSpacing(space::m);
    fr->addWidget(find_);
    fr->addWidget(new QLabel(tr("with"), this));
    fr->addWidget(replace_);
    f->addRow(tr("Replace"), fr);
    regex_ = new QCheckBox(tr("Regular expression"), this);
    case_ = new QCheckBox(tr("Match case"), this);
    row(QString(), {regex_, case_});
    start_ = new QSpinBox(this);
    start_->setRange(0, 1'000'000);
    start_->setValue(1);
    step_ = new QSpinBox(this);
    step_->setRange(1, 1000);
    letters_ = new QComboBox(this);
    letters_->addItems({tr("Keep as is"), tr("lower case"), tr("UPPER CASE"), tr("Title Case")});
    extension_ = new QLineEdit(this);
    extension_->setPlaceholderText(tr("unchanged"));
    extension_->setMaximumWidth(120);
    row(tr("Numbers from"), {start_, new QLabel(tr("step"), this), step_, new QLabel(tr("Letters"), this), letters_, new QLabel(tr("Extension"), this), extension_});
    l->addLayout(f);

    table_ = new QTableWidget(0, 3, this);
    table_->setObjectName("plain");
    table_->setHorizontalHeaderLabels({tr("Old name"), tr("New name"), tr("Problem")});
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    table_->verticalHeader()->hide();
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setShowGrid(false);
    table_->setAccessibleName(tr("Preview of the new names"));
    l->addWidget(table_, 1);
    summary_ = new QLabel(this);
    summary_->setWordWrap(true);
    l->addWidget(summary_);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    ok_ = box->addButton(tr("Rename"), QDialogButtonBox::AcceptRole);
    Theme::mark(ok_, "primary");
    l->addWidget(box);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(box, &QDialogButtonBox::accepted, this, &BulkRenameDialog::apply);
    delay_.setSingleShot(true);
    connect(&delay_, &QTimer::timeout, this, &BulkRenameDialog::preview);
    const auto later = [this] { delay_.start(150); };
    for (auto* e : {pattern_, find_, replace_, extension_}) connect(e, &QLineEdit::textChanged, this, later);
    for (auto* c : {regex_, case_}) connect(c, &QCheckBox::toggled, this, later);
    for (auto* s : {start_, step_}) connect(s, &QSpinBox::valueChanged, this, later);
    connect(letters_, &QComboBox::currentIndexChanged, this, later);
    Theme::instance().decorate(this);
    preview();
    pattern_->setFocus();
    pattern_->selectAll();
}

RenameRule BulkRenameDialog::rule() const {
    RenameRule r;
    r.find = find_->text();
    r.replace = replace_->text();
    r.useRegex = regex_->isChecked();
    r.matchCase = case_->isChecked();
    r.pattern = pattern_->text();
    r.start = start_->value();
    r.step = step_->value();
    r.letters = static_cast<RenameRule::Case>(letters_->currentIndex());
    r.extension = extension_->text().trimmed();
    return r;
}

void BulkRenameDialog::preview() {
    QString error;
    plan_ = planRename(paths_, rule(), &error);
    const Tokens& t = Theme::t();
    int changed = 0, problems = 0;
    table_->setRowCount(static_cast<int>(plan_.size()));
    for (int i = 0; i < plan_.size(); ++i) {
        const auto& p = plan_[i];
        changed += p.changed();
        problems += !p.problem.isEmpty();
        const QString text[] = {p.oldName, p.newName, p.problem};
        for (int c = 0; c < 3; ++c) {
            auto* item = new QTableWidgetItem(text[c]);
            item->setForeground(!p.problem.isEmpty() ? t.danger : c == 1 && p.changed() ? t.text : t.muted);
            item->setToolTip(text[c]);
            table_->setItem(i, c, item);
        }
    }
    ok_->setEnabled(error.isEmpty() && problems == 0 && changed > 0);
    ok_->setText(changed ? tr("Rename %1 items").arg(changed) : tr("Rename"));
    summary_->setText(!error.isEmpty() ? tr("The expression is not valid: %1").arg(error)
                      : problems      ? tr("%1 names cannot be used. Change the rule to continue.").arg(problems)
                      : changed       ? tr("%1 of %2 names will change.").arg(changed).arg(plan_.size())
                                      : tr("No name would change."));
    summary_->setObjectName(!error.isEmpty() || problems ? "danger" : "muted");
    summary_->style()->unpolish(summary_);
    summary_->style()->polish(summary_);
}

void BulkRenameDialog::apply() {
    delay_.stop();
    preview();  // the folder may have changed since the last look
    if (!ok_->isEnabled()) return;
    const RenameOutcome r = applyRename(plan_);
    if (r.error.isEmpty() && !r.cancelled) { accept(); return; }
    QMessageBox::warning(this, tr("Nothing was renamed"), r.error + "\n\n" + (r.rolledBack ? tr("All names are as they were before.") : tr("Some names could not be changed back. Please check the folder.")));
    preview();
}

}  // namespace a2::ui
