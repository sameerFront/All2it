#include "ui/hotkey.h"

#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <xcb/xcb.h>

#include <QCoreApplication>
#include <QGuiApplication>

// Xlib defines these as macros, which breaks Qt names.
#undef Bool
#undef None
#undef KeyPress

namespace a2::ui {

static Display* display() {
    const auto* x = qGuiApp ? qGuiApp->nativeInterface<QNativeInterface::QX11Application>() : nullptr;
    return x ? x->display() : nullptr;
}

static bool translate(const QString& text, quint32& modifiers, KeySym& key) {
    const QKeySequence s(text, QKeySequence::PortableText);
    if (s.count() != 1) return false;
    const QKeyCombination c = s[0];
    modifiers = 0;
    if (c.keyboardModifiers() & Qt::ControlModifier) modifiers |= ControlMask;
    if (c.keyboardModifiers() & Qt::AltModifier) modifiers |= Mod1Mask;
    if (c.keyboardModifiers() & Qt::ShiftModifier) modifiers |= ShiftMask;
    if (c.keyboardModifiers() & Qt::MetaModifier) modifiers |= Mod4Mask;
    const int k = c.key();
    const bool function = k >= Qt::Key_F1 && k <= Qt::Key_F24;
    if (k >= Qt::Key_A && k <= Qt::Key_Z) key = static_cast<KeySym>(k - Qt::Key_A + XK_a);
    else if (k >= 0x20 && k < 0x7F) key = static_cast<KeySym>(k);  // Latin-1 key symbols equal their characters
    else if (function) key = static_cast<KeySym>(XK_F1 + k - Qt::Key_F1);
    else if (k == Qt::Key_Insert) key = XK_Insert;
    else if (k == Qt::Key_Home) key = XK_Home;
    else if (k == Qt::Key_End) key = XK_End;
    else return false;
    return function || (modifiers & (ControlMask | Mod1Mask | Mod4Mask));
}

GlobalHotkey::GlobalHotkey(QObject* parent) : QObject(parent) { QCoreApplication::instance()->installNativeEventFilter(this); }
GlobalHotkey::~GlobalHotkey() { set({}); if (auto* a = QCoreApplication::instance()) a->removeNativeEventFilter(this); }

bool GlobalHotkey::supported() { return display() != nullptr; }
bool GlobalHotkey::usable(const QKeySequence& s) { quint32 m; KeySym k; return translate(s.toString(QKeySequence::PortableText), m, k); }

static bool g_refused = false;
bool GlobalHotkey::set(const QString& s) {
    Display* d = display();
    // Caps Lock and Num Lock count as modifiers, so every combination with them is taken as well.
    static constexpr unsigned locks[] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask};
    if (on_ && d) for (unsigned l : locks) XUngrabKey(d, static_cast<int>(key_), modifiers_ | l, DefaultRootWindow(d));
    on_ = false;
    if (s.isEmpty()) return true;
    KeySym key = 0;
    if (!d || !translate(s, modifiers_, key)) return false;
    key_ = XKeysymToKeycode(d, key);
    if (!key_) return false;
    g_refused = false;
    const auto old = XSetErrorHandler([](Display*, XErrorEvent* e) { if (e->error_code == BadAccess) g_refused = true; return 0; });
    for (unsigned l : locks) XGrabKey(d, static_cast<int>(key_), modifiers_ | l, DefaultRootWindow(d), True, GrabModeAsync, GrabModeAsync);
    XSync(d, False);  // errors arrive now
    if (g_refused) { for (unsigned l : locks) XUngrabKey(d, static_cast<int>(key_), modifiers_ | l, DefaultRootWindow(d)); XSync(d, False); }
    XSetErrorHandler(old);
    on_ = !g_refused;
    return on_;
}

bool GlobalHotkey::nativeEventFilter(const QByteArray& type, void* message, qintptr*) {
    if (!on_ || type != "xcb_generic_event_t") return false;
    const auto* e = static_cast<const xcb_generic_event_t*>(message);
    if ((e->response_type & 0x7F) != XCB_KEY_PRESS) return false;
    const auto* k = reinterpret_cast<const xcb_key_press_event_t*>(e);
    if (k->detail != key_ || (k->state & (ControlMask | Mod1Mask | ShiftMask | Mod4Mask)) != modifiers_) return false;
    Q_EMIT pressed();
    return true;
}

}  // namespace a2::ui
