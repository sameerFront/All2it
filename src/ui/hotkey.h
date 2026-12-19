#pragma once
#include <QAbstractNativeEventFilter>
#include <QKeySequence>
#include <QObject>

namespace a2::ui {

// One system-wide keyboard shortcut (RegisterHotKey).
class GlobalHotkey : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT
public:
    explicit GlobalHotkey(QObject* parent = nullptr);
    ~GlobalHotkey() override;
    bool set(const QString& sequence);  // empty: off. False when another program already uses it or it cannot be used
    static bool usable(const QKeySequence& s);

Q_SIGNALS:
    void pressed();

private:
    bool nativeEventFilter(const QByteArray& type, void* message, qintptr* result) override;
    bool on_ = false;
};

}  // namespace a2::ui
