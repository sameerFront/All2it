#include "app/single_instance.h"

#include "common/crc32.h"

#ifdef _WIN32
#include <windows.h>

#include <QWinEventNotifier>

#include "platform/windows/win_util.h"

namespace a2 {
struct SingleInstance::Impl { win::UniqueHandle show, quick, quit; };

SingleInstance::SingleInstance(const QString& dataDir) : d_(std::make_unique<Impl>()) {
    const std::string folder = dataDir.toLower().toStdString();  // not qHash: its result differs between processes
    const std::wstring base = L"Local\\All2it." + std::to_wstring(crc32c(folder.data(), folder.size())) + L".";
    d_->show = win::UniqueHandle(CreateEventW(nullptr, FALSE, FALSE, (base + L"show").c_str()));
    first_ = GetLastError() != ERROR_ALREADY_EXISTS;
    d_->quick = win::UniqueHandle(CreateEventW(nullptr, FALSE, FALSE, (base + L"quick").c_str()));
    d_->quit = win::UniqueHandle(CreateEventW(nullptr, FALSE, FALSE, (base + L"quit").c_str()));
}
SingleInstance::~SingleInstance() = default;
void SingleInstance::send(Request r) {
    AllowSetForegroundWindow(ASFW_ANY);
    SetEvent((r == Request::Quit ? d_->quit : r == Request::Quick ? d_->quick : d_->show).get());
}
void SingleInstance::listen() {
    connect(new QWinEventNotifier(d_->show.get(), this), &QWinEventNotifier::activated, this, &SingleInstance::showRequested);
    connect(new QWinEventNotifier(d_->quick.get(), this), &QWinEventNotifier::activated, this, &SingleInstance::quickRequested);
    connect(new QWinEventNotifier(d_->quit.get(), this), &QWinEventNotifier::activated, this, &SingleInstance::quitRequested);
}
}  // namespace a2

#else
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>

namespace a2 {
struct SingleInstance::Impl {
    explicit Impl(const QString& dir) : lock(dir + "/instance.lock") {}
    QLockFile lock;  // also recognises the lock of a crashed instance
    QString name;
    QLocalServer server;
};

SingleInstance::SingleInstance(const QString& dataDir) : d_(std::make_unique<Impl>(dataDir)) {
    const std::string folder = dataDir.toStdString();
    d_->name = QStringLiteral("all2it-%1").arg(crc32c(folder.data(), folder.size()), 0, 16);
    d_->lock.setStaleLockTime(0);
    first_ = d_->lock.tryLock(0);
}
SingleInstance::~SingleInstance() = default;
void SingleInstance::send(Request r) {
    QLocalSocket s;
    s.connectToServer(d_->name);
    if (!s.waitForConnected(2000)) return;
    s.write(r == Request::Quit ? "x" : r == Request::Quick ? "q" : "s");
    s.waitForBytesWritten(2000);
    s.disconnectFromServer();
}
void SingleInstance::listen() {
    QLocalServer::removeServer(d_->name);  // left behind by a crash; the lock file shows that nobody uses it
    d_->server.setSocketOptions(QLocalServer::UserAccessOption);
    d_->server.listen(d_->name);
    connect(&d_->server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket* s = d_->server.nextPendingConnection()) {
            connect(s, &QLocalSocket::disconnected, s, &QObject::deleteLater);
            connect(s, &QLocalSocket::readyRead, this, [this, s] {
                const QByteArray b = s->readAll();
                if (b.contains('x')) Q_EMIT quitRequested();
                else if (b.contains('q')) Q_EMIT quickRequested();
                else if (b.contains('s')) Q_EMIT showRequested();
            });
        }
    });
}
}  // namespace a2
#endif
