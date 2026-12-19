#pragma once
#include <QAction>
#include <QDialog>

class QLineEdit;
class QListWidget;

namespace a2::ui {

// Ctrl+K: find any command of the application by typing part of its name. It runs application commands only.
class CommandPalette : public QDialog {
    Q_OBJECT
public:
    CommandPalette(const QList<QAction*>& actions, QWidget* parent);
    static int score(const QString& name, const QString& typed);  // higher is better, negative: no match

protected:
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    void filter(const QString& t);
    QList<QAction*> actions_;
    QLineEdit* edit_;
    QListWidget* list_;
};

}  // namespace a2::ui
