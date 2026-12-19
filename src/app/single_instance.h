#pragma once
#include <QObject>
#include <QString>
#include <memory>

namespace a2 {

// A second start hands over to the running instance and ends. Covers one user session and one data folder.
class SingleInstance : public QObject {
    Q_OBJECT
public:
    explicit SingleInstance(const QString& dataDir);
    ~SingleInstance() override;
    bool first() const { return first_; }
    enum class Request { Show, Quick, Quit };
    void send(Request r);  // to the instance that is already running
    void listen();

Q_SIGNALS:
    void showRequested();
    void quickRequested();
    void quitRequested();

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
    bool first_ = false;
};

}  // namespace a2
