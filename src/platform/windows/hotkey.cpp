#include "ui/hotkey.h"

#include <windows.h>

#include <QCoreApplication>

namespace a2::ui {
static constexpr int kId = 0xA2;

static bool translate(const QString& text, UINT& modifiers, UINT& key) {
    const QKeySequence s(text, QKeySequence::PortableText);
    if (s.count() != 1) return false;
    const QKeyCombination c = s[0];
    modifiers = MOD_NOREPEAT;
    if (c.keyboardModifiers() & Qt::ControlModifier) modifiers |= MOD_CONTROL;
    if (c.keyboardModifiers() & Qt::AltModifier) modifiers |= MOD_ALT;
    if (c.keyboardModifiers() & Qt::ShiftModifier) modifiers |= MOD_SHIFT;
    if (c.keyboardModifiers() & Qt::MetaModifier) modifiers |= MOD_WIN;
    const int k = c.key();
    if ((k >= Qt::Key_0 && k <= Qt::Key_9) || (k >= Qt::Key_A && k <= Qt::Key_Z)) key = static_cast<UINT>(k);
    else if (k >= Qt::Key_F1 && k <= Qt::Key_F24) key = static_cast<UINT>(VK_F1 + k - Qt::Key_F1);
    else if (k == Qt::Key_Space) key = VK_SPACE;
    else if (k == Qt::Key_Insert) key = VK_INSERT;
    else if (k == Qt::Key_Home) key = VK_HOME;
    else if (k == Qt::Key_End) key = VK_END;
    else if (k < 128) { const SHORT v = VkKeyScanW(static_cast<wchar_t>(k)); if (v == -1) return false; key = LOBYTE(v); }
    else return false;
    // A bare letter or Shift+letter would swallow normal typing in every program.
    const bool function = key >= VK_F1 && key <= VK_F24;
    return function || (modifiers & (MOD_CONTROL | MOD_ALT | MOD_WIN));
}

GlobalHotkey::GlobalHotkey(QObject* parent) : QObject(parent) { QCoreApplication::instance()->installNativeEventFilter(this); }
GlobalHotkey::~GlobalHotkey() { set({}); if (auto* a = QCoreApplication::instance()) a->removeNativeEventFilter(this); }

bool GlobalHotkey::supported() { return true; }
bool GlobalHotkey::usable(const QKeySequence& s) { UINT m, k; return translate(s.toString(QKeySequence::PortableText), m, k); }

bool GlobalHotkey::set(const QString& s) {
    if (on_) UnregisterHotKey(nullptr, kId);
    on_ = false;
    if (s.isEmpty()) return true;
    UINT m = 0, k = 0;
    on_ = translate(s, m, k) && RegisterHotKey(nullptr, kId, m, k);
    return on_;
}
bool GlobalHotkey::nativeEventFilter(const QByteArray&, void* message, qintptr*) {
    const auto* m = static_cast<const MSG*>(message);
    if (m->message == WM_HOTKEY && m->wParam == kId) { Q_EMIT pressed(); return true; }
    return false;
}

}  // namespace a2::ui
