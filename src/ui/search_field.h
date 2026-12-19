#pragma once
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QToolButton>

namespace a2::ui {

// The big search box: text, clear button and the switches for case, regular expressions and path matching.
class SearchField : public QFrame {
    Q_OBJECT
public:
    explicit SearchField(QWidget* parent = nullptr);
    QLineEdit& edit() { return *edit_; }
    QString text() const { return edit_->text(); }
    void setText(const QString& t) { edit_->setText(t); }
    void insertText(const QString& t);  // empty: delete one character
    bool caseSensitive() const { return case_->isChecked(); }
    bool regex() const { return regex_->isChecked(); }
    bool matchPath() const { return path_->isChecked(); }
    void setSwitches(bool caseSensitive, bool regex, bool matchPath);
    QAction* historyAction() const { return history_; }
    void setProblem(const QString& message);

Q_SIGNALS:
    void textEdited();
    void switchesChanged();
    void activated(Qt::KeyboardModifiers modifiers);  // Enter
    void moveDown();
    void escapePressed();
    void historyRequested(const QPoint& global);

protected:
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    QToolButton* toggle(const QString& text, const QString& name, const QString& tip);
    QLineEdit* edit_;
    QToolButton *clear_, *case_, *regex_, *path_;
    QAction* history_;
    QLabel* leading_;
};

}  // namespace a2::ui
