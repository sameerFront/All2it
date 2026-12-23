#include <QApplication>
#include <QCommandLineParser>
#include <QElapsedTimer>
#include <QMenu>
#include <QMessageBox>
#include <QSystemTrayIcon>
#include <QTimer>
#include <array>

#include "app/single_instance.h"
#include "common/log.h"
#include "ui/app_context.h"
#include "ui/format.h"
#include "ui/hotkey.h"
#include "ui/main_window.h"
#include "ui/quick_window.h"

using namespace a2;
using namespace a2::ui;

namespace {
class Tray : public QObject {
public:
    Tray(AppContext& ctx, MainWindow& w, QuickWindow& q) : ctx_(ctx) {
        icon_.setIcon(QApplication::windowIcon());
        menu_.addAction(QObject::tr("Open All2it"), &w, &MainWindow::bringToFront);
        menu_.addAction(QObject::tr("Quick search"), &q, &QuickWindow::popUp);
        menu_.addSeparator();
        menu_.addAction(w.action("pause"));
        menu_.addAction(w.action("settings"));
        menu_.addSeparator();
        menu_.addAction(w.action("quit"));
        icon_.setContextMenu(&menu_);
        connect(&icon_, &QSystemTrayIcon::activated, &w, [&w](QSystemTrayIcon::ActivationReason r) { if (r == QSystemTrayIcon::Trigger || r == QSystemTrayIcon::DoubleClick) w.bringToFront(); });
        connect(&w, &MainWindow::hiddenToTray, this, [this] { icon_.showMessage("All2it", QObject::tr("All2it keeps running here and stays up to date. Right-click this icon to exit."), QApplication::windowIcon(), 5000); });
        connect(&ctx, &AppContext::statusChanged, this, &Tray::update);
        update();
        icon_.show();
    }
    void hide() { icon_.hide(); }

private:
    void update() {
        const auto& ix = ctx_.indexing();
        const QString t = ix.paused ? QObject::tr("All2it: indexing paused") : ix.indexing() ? QObject::tr("All2it: indexing") : QObject::tr("All2it: index up to date");
        if (icon_.toolTip() != t) icon_.setToolTip(t);
    }
    AppContext& ctx_;
    QSystemTrayIcon icon_;
    QMenu menu_;
};
}  // namespace

int main(int argc, char** argv) {
    // Milliseconds since the start at which each stage was finished; one line in the log, see docs/STARTUP_PERFORMANCE.md.
    QElapsedTimer clock;
    clock.start();
    std::array<qint64, 6> stage{};
    QApplication app(argc, argv);
    stage[0] = clock.elapsed();
    QApplication::setApplicationName("All2it");
    QApplication::setApplicationVersion(A2_VERSION);
    QApplication::setQuitOnLastWindowClosed(false);

    QCommandLineParser cli;
    cli.addOptions({{"background", "Start in the notification area."}, {"quick", "Open the quick search window."}, {"exit", "Ask the running instance to exit."},
                    {"data-dir", "Keep settings and index in this folder.", "folder"}, {"search", "Search for this text.", "text"}});
    cli.addHelpOption();
    cli.addVersionOption();
    cli.process(app);

    const DataLocation data = DataLocation::detect(cli.value("data-dir"));
    SingleInstance instance(data.dir);
    if (!instance.first()) {
        using R = SingleInstance::Request;
        instance.send(cli.isSet("exit") ? R::Quit : cli.isSet("quick") ? R::Quick : R::Show);
        return 0;
    }
    if (cli.isSet("exit")) return 0;

    Theme::instance().install(app);
    app.setWindowIcon(QIcon(":/icons/all2it.png"));
    AppContext ctx(data);
    Theme::instance().setMode(static_cast<Theme::Mode>(ctx.settings.theme));
    if (!ctx.settings.welcomeShown) {
        if (!showWelcome(ctx, nullptr)) return 0;
        ctx.applySettings();
    }

    stage[1] = clock.elapsed();
    ctx.start();  // before the windows: the index loads on its own thread while Qt spends some 0.4 s examining fonts
    stage[2] = clock.elapsed();
    MainWindow window(ctx);
    stage[3] = clock.elapsed();
    QuickWindow quick(ctx);
    Tray tray(ctx, window, quick);
    stage[4] = clock.elapsed();
    GlobalHotkey hotkey;
    const auto applyHotkey = [&] {
        const Settings& s = ctx.settings;
        if (!GlobalHotkey::supported()) return;
        if (hotkey.set(s.hotkeyEnabled ? s.hotkey : QString())) return;
        log::warn("hotkey.unavailable");
        const QString key = QKeySequence(s.hotkey, QKeySequence::PortableText).toString(QKeySequence::NativeText);
        QMessageBox::information(window.isVisible() ? &window : nullptr, QObject::tr("Shortcut already in use"), QObject::tr("%1 belongs to another program, so it cannot open quick search. Choose a different shortcut in Settings, General.").arg(key));
    };
    const auto quit = [&] {
        window.prepareToQuit();
        tray.hide();
        quick.hide();
        window.hide();
        QApplication::quit();
    };
    QObject::connect(&hotkey, &GlobalHotkey::pressed, &quick, &QuickWindow::toggle);
    QObject::connect(&window, &MainWindow::hotkeyMayHaveChanged, &window, [&, last = ctx.settings.hotkey + (ctx.settings.hotkeyEnabled ? "1" : "0")]() mutable {
        const QString now = ctx.settings.hotkey + (ctx.settings.hotkeyEnabled ? "1" : "0");
        if (now != last) { last = now; applyHotkey(); }
    });
    QObject::connect(&window, &MainWindow::quickSearchRequested, &quick, &QuickWindow::popUp);
    QObject::connect(&quick, &QuickWindow::openPath, &window, &MainWindow::openPath);
    QObject::connect(&quick, &QuickWindow::openFolder, &window, [&](const QString& p) { window.openFolder({p}); });
    QObject::connect(&quick, &QuickWindow::showInMainWindow, &window, [&](const QString& t) { window.bringToFront(); window.setQuery(t); });
    QObject::connect(&window, &MainWindow::quitRequested, &window, quit, Qt::QueuedConnection);
    // The system is shutting down or the installer closes programs: save without asking.
    QObject::connect(&app, &QGuiApplication::commitDataRequest, &app, [&] { window.prepareToQuit(); ctx.saveSettings(); }, Qt::DirectConnection);
    QObject::connect(&instance, &SingleInstance::showRequested, &window, &MainWindow::bringToFront);
    QObject::connect(&instance, &SingleInstance::quickRequested, &quick, &QuickWindow::popUp);
    QObject::connect(&instance, &SingleInstance::quitRequested, &window, quit);
    instance.listen();

    if (cli.isSet("quick")) quick.popUp();
    else if (!cli.isSet("background")) window.bringToFront();
    if (cli.isSet("search")) window.setQuery(cli.value("search"));
    QTimer::singleShot(0, &window, applyHotkey);
    stage[5] = clock.elapsed();
    QTimer::singleShot(0, &window, [&] {
        log::info("app.ready", {{"qt", stage[0]}, {"settings", stage[1]}, {"services", stage[2]}, {"main_window", stage[3]}, {"quick_and_tray", stage[4]}, {"shown", stage[5]}, {"interactive", clock.elapsed()}});
    });
    if (!data.message.isEmpty()) QMessageBox::information(&window, "All2it", data.message);
    const int r = QApplication::exec();
    ctx.shutdown();
    return r;
}
