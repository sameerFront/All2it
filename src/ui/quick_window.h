#pragma once
#include <QWidget>

#include "ui/results_model.h"

class QLabel;
class QLineEdit;
class QListView;

namespace a2::ui {

// Small floating search box opened by the global hotkey. Programs from the Start menu come first, then files, so it
// doubles as a launcher.
class QuickWindow : public QWidget {
    Q_OBJECT
public:
    explicit QuickWindow(AppContext& ctx);
    void toggle();
    void popUp();

Q_SIGNALS:
    void showInMainWindow(const QString& text);
    void openPath(const QString& path);
    void openFolder(const QString& path);

protected:
    bool eventFilter(QObject* o, QEvent* e) override;
    void changeEvent(QEvent* e) override;
    void paintEvent(QPaintEvent* e) override;
    void hideEvent(QHideEvent* e) override;

private:
    struct Hit { QString name, folder, path, extension; bool isFolder = false, app = false; };
    class Model;
    void search();
    void received(const ResponsePtr& r);
    QVector<Hit> collect(const ResponsePtr& r, int max, bool apps) const;
    void render();
    void activate(bool folder);
    AppContext& ctx_;
    ResultsModel icons_;  // only for its icon cache
    QLineEdit* edit_;
    QListView* list_;
    QLabel* hint_;
    Model* model_;
    QVector<Hit> apps_, files_;
    QString text_;
    bool appStage_ = false;
};

}  // namespace a2::ui
