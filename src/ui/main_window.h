#pragma once
#include <QElapsedTimer>
#include <QHash>
#include <QKeySequence>
#include <QMainWindow>
#include <QTimer>

#include <functional>

#include "ui/app_context.h"
#include "ui/theme.h"

class QLabel;
class QMenu;
class QProgressBar;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QToolButton;

namespace a2::ui {

class FilterBar;
class PreviewPanel;
class ResultsView;
class SearchField;
class Sidebar;
class ToolsWindow;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(AppContext& ctx, QWidget* parent = nullptr);
    ~MainWindow() override;

    void bringToFront();
    void setQuery(const QString& text);
    void openPath(const QString& path);
    void openFolder(const QStringList& paths);
    void recycle(const QStringList& paths);
    QAction* action(const QString& id) const { return actions_.value(id); }
    ResultsView& view() { return *view_; }
    SearchField& field() { return *search_; }
    FilterBar& filters() { return *filters_; }
    void prepareToQuit();

Q_SIGNALS:
    void quitRequested();
    void quickSearchRequested();
    void hiddenToTray();
    void hotkeyMayHaveChanged();

protected:
    void closeEvent(QCloseEvent* e) override;
    void showEvent(QShowEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;

private:
    // layout and search (main_window.cpp)
    void buildLayout();
    QWidget* buildEmptyPage();
    QWidget* buildBanner();
    QWidget* buildOperationBar();
    QWidget* buildStatusBar();
    void applyTheme();
    void searchSoon();
    void searchNow(bool refresh);
    SearchRequest request() const;
    void received(const ResponsePtr& r);
    void indexChanged();
    void updateState();
    void updateStatus();
    void updateSelection();
    void showEmpty(Glyph g, const QString& title, const QString& text, const QString& button = {}, const std::function<void()>& run = {}, bool examples = false);

    // commands (main_window_commands.cpp)
    void buildActions();
    QAction* add(const QString& id, const QString& text, Glyph g, const QString& shortcut, const std::function<void()>& run, QWidget* scope = nullptr);
    void applyShortcuts();
    void showHistory(const QPoint& global);
    void remember();
    void saveSearch();
    void applySaved(int index);
    void openSettings(const QString& page = {});
    void openPalette();
    void openTools(int tool);
    QMenu* moreMenu();

    // things done to files (main_window_files.cpp)
    void contextMenu(const QPoint& global);
    void openSelected();
    void openWithDialog();
    void copyText(bool namesOnly);
    void copyFiles();
    void transfer(bool move);
    void renameSelected();
    void removePermanently();
    void showProperties();
    void exportList(bool selectedOnly);
    void addFavorite();
    bool startOperation(const FileOperation& op);
    void operationFinished(const FileOperation& op, const FileOperationResult& r);
    void notify(const QString& text);
    QString listed(const QStringList& paths) const;

    AppContext& ctx_;
    SearchField* search_;
    FilterBar* filters_;
    Sidebar* sidebar_;
    ResultsView* view_;
    PreviewPanel* preview_;
    ToolsWindow* tools_ = nullptr;
    QSplitter* splitter_;
    QStackedWidget* stack_;
    QWidget *banner_, *operation_, *examples_;
    QLabel *bannerIcon_, *bannerText_, *count_, *problem_, *time_, *emptyIcon_, *emptyTitle_, *emptyText_, *operationText_;
    QPushButton *emptyButton_, *operationCancel_;
    QProgressBar* operationProgress_;
    QToolButton *moreButton_, *previewButton_, *paletteButton_;
    QLabel *stateIcon_, *state_, *items_, *contentState_, *memory_;
    std::function<void()> emptyRun_;
    QString bannerDismissed_;

    QHash<QString, QAction*> actions_;
    QStringList actionOrder_;
    QHash<QString, QKeySequence> standardKeys_;
    QTimer debounce_, refresh_, slow_, noticeTimer_;
    QElapsedTimer sinceRefresh_;
    quint64 ticket_ = 0;
    bool refreshing_ = false, waiting_ = false, stale_ = false, quitting_ = false, trayHintShown_ = false;
    double lastMs_ = 0;
    SortKey sort_ = SortKey::Relevance;
    bool descending_ = false;
};

// First start: what will be indexed, and the choice about reading file contents. Returns false when the user closes it.
bool showWelcome(AppContext& ctx, QWidget* parent);

}  // namespace a2::ui
