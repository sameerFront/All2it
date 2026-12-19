#pragma once
#include <QDialog>
#include <QTimer>

#include "application/bulk_rename.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTableWidget;

namespace a2::ui {

// Shows every old and new name while the rule is edited. Renaming is possible only when nothing collides.
class BulkRenameDialog : public QDialog {
    Q_OBJECT
public:
    BulkRenameDialog(const QStringList& paths, QWidget* parent);

private:
    RenameRule rule() const;
    void preview();
    void apply();
    QStringList paths_;
    QVector<RenameItem> plan_;
    QTimer delay_;
    QLineEdit *find_, *replace_, *pattern_, *extension_;
    QCheckBox *regex_, *case_;
    QSpinBox *start_, *step_;
    QComboBox* letters_;
    QTableWidget* table_;
    QLabel* summary_;
    QPushButton* ok_;
};

}  // namespace a2::ui
