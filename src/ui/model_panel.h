#pragma once
#include <QCryptographicHash>
#include <QFile>
#include <QNetworkAccessManager>
#include <QTimer>
#include <QWidget>
#include <memory>

class QLabel;
class QProgressBar;
class QPushButton;

namespace a2::ui {
class AppContext;

// State of the language model for search by meaning, with the only two ways to get it: a download the user starts here, or
// files the user already has. Nothing is fetched without a click, and only files with the expected checksum are accepted.
class ModelPanel : public QWidget {
    Q_OBJECT
public:
    ModelPanel(AppContext& ctx, QWidget* parent);
    ~ModelPanel() override;

private:
    void refresh();
    void download();
    void next();
    void received();
    void finished();
    void importFolder();
    void fail(const QString& why);
    QString folder() const;

    AppContext& ctx_;
    QLabel* text_;
    QProgressBar* bar_;
    QPushButton *get_, *import_, *remove_;
    QNetworkAccessManager net_;
    QNetworkReply* reply_ = nullptr;
    std::unique_ptr<QFile> part_;
    QCryptographicHash hash_{QCryptographicHash::Sha256};
    std::size_t file_ = 0;
    qint64 done_ = 0;
    QString problem_;
    QTimer poll_;
};

}  // namespace a2::ui
