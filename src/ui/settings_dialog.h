#pragma once
#include <QDialog>
#include <QKeySequence>

#include "ui/app_context.h"
#include "ui/theme.h"

class QCheckBox;
class QComboBox;
class QKeySequenceEdit;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QSpinBox;
class QStackedWidget;
class QTableWidget;

namespace a2::ui {
class ModelPanel;

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    struct ShortcutInfo { QString id, title; QKeySequence current, standard; };
    SettingsDialog(AppContext& ctx, const QList<ShortcutInfo>& shortcuts, QWidget* parent);
    void showPage(const QString& id);  // general, indexing, content, privacy, shortcuts, about

private:
    void page(const QString& id, const QString& title, Glyph g, QWidget* w);
    QWidget* generalPage();
    QWidget* indexingPage();
    QWidget* contentPage();
    QWidget* privacyPage();
    QWidget* shortcutsPage();
    QWidget* aboutPage();
    void showFailures();
    void save();

    AppContext& ctx_;
    QList<ShortcutInfo> shortcuts_;
    QListWidget* list_;
    QStackedWidget* stack_;
    QComboBox *theme_, *density_;
    QCheckBox *hideHidden_, *hideSystem_, *tray_, *autostart_, *hotkeyOn_, *recycleConfirm_, *permanent_;
    QKeySequenceEdit* hotkey_;
    QSpinBox* delay_;
    QCheckBox *fixed_, *removable_, *skipHidden_, *skipSystem_;
    QTableWidget* drives_;
    QPlainTextEdit *extra_, *excluded_, *patterns_;
    QLineEdit* excludedExtensions_;
    QCheckBox *content_, *ocr_, *meaning_ = nullptr;
    ModelPanel* model_ = nullptr;
    QPlainTextEdit *contentFolders_, *contentExtensions_;
    QSpinBox *maxFile_, *maxPages_, *timeout_, *cpu_, *workers_;
    QCheckBox* history_;
    QVector<QPair<ShortcutInfo, QKeySequenceEdit*>> keys_;
};

}  // namespace a2::ui
