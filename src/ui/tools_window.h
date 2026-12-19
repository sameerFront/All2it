#pragma once
#include <QWidget>

#include <atomic>
#include <thread>

#include "application/analysis.h"
#include "ui/app_context.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QPushButton;
class QTreeWidget;

namespace a2::ui {

// Disk usage, large, old, empty, duplicate and similar files. Runs on its own thread; nothing is ever deleted automatically.
class ToolsWindow : public QWidget {
    Q_OBJECT
public:
    explicit ToolsWindow(AppContext& ctx, QWidget* parent);
    ~ToolsWindow() override;
    enum Tool { Usage, Kinds, Large, Old, Empty, Duplicates, Names, Pictures };
    void open(Tool t, const QString& scope);
    void stop();  // ends a running search for files; called before the services go away

Q_SIGNALS:
    void openPath(const QString& path);
    void openFolder(const QStringList& paths);
    void recycle(const QStringList& paths);
    void searchKind(const QString& kind, const QString& scope);

private:
    void choose(int tool);
    void run();
    void finish(const std::vector<analysis::Group>& groups, bool grouped, double seconds);
    QStringList chosen() const;
    AppContext& ctx_;
    QListWidget* tools_;
    QLabel *title_, *about_, *summary_;
    QLineEdit* scope_;
    QComboBox* option_;
    QPushButton *run_, *up_, *delete_, *folder_;
    QProgressBar* progress_;
    QTreeWidget* tree_;
    std::thread thread_;
    std::atomic<bool> cancel_{false};
    quint64 ticket_ = 0;
    bool running_ = false;
};

}  // namespace a2::ui
