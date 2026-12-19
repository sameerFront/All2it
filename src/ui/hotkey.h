#pragma once
#include <QAbstractNativeEventFilter>
#include <QKeySequence>
#include <QObject>

namespace a2::ui {

// One system-wide keyboard shortcut . Windows: RegisterHotKey; macOS: Carbon hot keys; Linux: X11 only, because Wayland leaves this to the desktop settings.
class GlobalHotkey : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT
public:
    explicit GlobalHotkey(QObject* parent = nullptr);
    ~GlobalHotkey() override;
    bool set(const QString& sequence);  // empty: off. False when another program already uses it or it cannot be used
    static bool usable(const QKeySequence& s);
    static bool supported();  // false: nothing a program can do here; a system shortcut can run "All2it --quick" instead

Q_SIGNALS:
    void pressed();

private:
    bool nativeEventFilter(const QByteArray& type, void* message, qintptr* result) override;
    bool on_ = false;
    quint32 key_ = 0, modifiers_ = 0;  // as registered, where needed
    void* handle_ = nullptr;
};

}  // namespace a2::ui
