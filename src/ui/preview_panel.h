#pragma once
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QWidget>

#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

#include "ui/results_model.h"

namespace a2::ui {

// Produces previews in the sandboxed worker. Only the newest request counts; older ones are dropped or interrupted.
class PreviewLoader : public QObject {
    Q_OBJECT
public:
    enum class Kind { None, Text, Picture };
    struct Request { quint64 ticket = 0; QString path; Kind kind = Kind::None; QSize box; int page = 0; std::vector<std::string> words; };
    struct Preview { quint64 ticket = 0; Kind kind = Kind::None; QString text, message; QImage image; int pages = 0; bool truncated = false; };
    explicit PreviewLoader(QObject* parent = nullptr);
    ~PreviewLoader() override;
    quint64 load(Request r);
    void cancel();
    static Kind kindFor(const QString& extension);

Q_SIGNALS:
    void ready(const a2::ui::PreviewLoader::Preview& p);

private:
    void loop();
    std::mutex m_;
    std::condition_variable cv_;
    std::unique_ptr<Request> next_;
    quint64 ticket_ = 0;
    bool stop_ = false;
    std::atomic<bool> abort_{false};
    std::thread thread_;
};

// Optional panel on the right: preview, facts and the most common actions for the current result.
class PreviewPanel : public QWidget {
    Q_OBJECT
public:
    PreviewPanel(AppContext& ctx, QWidget* parent = nullptr);
    void show(const Row* row, const ResponsePtr& response);
    void showSelection(int count, quint64 bytes);

Q_SIGNALS:
    void openRequested();
    void openFolderRequested();
    void copyPathRequested();

protected:
    void resizeEvent(QResizeEvent* e) override;

private:
    void start();
    void display(const PreviewLoader::Preview& p);
    void showPicture();
    AppContext& ctx_;
    PreviewLoader loader_;
    QTimer delay_;
    Row row_;
    bool has_ = false;
    ResponsePtr response_;
    quint64 waiting_ = 0;
    int page_ = 0, pages_ = 0;
    QImage picture_;
    QStackedWidget* stack_;
    QLabel *title_, *subtitle_, *message_, *image_, *facts_, *note_, *pageLabel_;
    QPlainTextEdit* text_;
    QWidget *pager_, *actions_;
};

}  // namespace a2::ui
