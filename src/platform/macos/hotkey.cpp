#include "ui/hotkey.h"

#include <Carbon/Carbon.h>

#include <QHash>

namespace a2::ui {
namespace {
// Carbon wants positions of keys on the keyboard, not characters.
bool translate(const QString& text, quint32& modifiers, quint32& key) {
    const QKeySequence s(text, QKeySequence::PortableText);
    if (s.count() != 1) return false;
    const QKeyCombination c = s[0];
    modifiers = 0;
    // Qt calls Command "Control" and Control "Meta" on a Mac.
    if (c.keyboardModifiers() & Qt::ControlModifier) modifiers |= cmdKey;
    if (c.keyboardModifiers() & Qt::MetaModifier) modifiers |= controlKey;
    if (c.keyboardModifiers() & Qt::AltModifier) modifiers |= optionKey;
    if (c.keyboardModifiers() & Qt::ShiftModifier) modifiers |= shiftKey;
    static const QHash<int, quint32> keys{
        {Qt::Key_A, kVK_ANSI_A}, {Qt::Key_B, kVK_ANSI_B}, {Qt::Key_C, kVK_ANSI_C}, {Qt::Key_D, kVK_ANSI_D}, {Qt::Key_E, kVK_ANSI_E}, {Qt::Key_F, kVK_ANSI_F}, {Qt::Key_G, kVK_ANSI_G},
        {Qt::Key_H, kVK_ANSI_H}, {Qt::Key_I, kVK_ANSI_I}, {Qt::Key_J, kVK_ANSI_J}, {Qt::Key_K, kVK_ANSI_K}, {Qt::Key_L, kVK_ANSI_L}, {Qt::Key_M, kVK_ANSI_M}, {Qt::Key_N, kVK_ANSI_N},
        {Qt::Key_O, kVK_ANSI_O}, {Qt::Key_P, kVK_ANSI_P}, {Qt::Key_Q, kVK_ANSI_Q}, {Qt::Key_R, kVK_ANSI_R}, {Qt::Key_S, kVK_ANSI_S}, {Qt::Key_T, kVK_ANSI_T}, {Qt::Key_U, kVK_ANSI_U},
        {Qt::Key_V, kVK_ANSI_V}, {Qt::Key_W, kVK_ANSI_W}, {Qt::Key_X, kVK_ANSI_X}, {Qt::Key_Y, kVK_ANSI_Y}, {Qt::Key_Z, kVK_ANSI_Z}, {Qt::Key_0, kVK_ANSI_0}, {Qt::Key_1, kVK_ANSI_1},
        {Qt::Key_2, kVK_ANSI_2}, {Qt::Key_3, kVK_ANSI_3}, {Qt::Key_4, kVK_ANSI_4}, {Qt::Key_5, kVK_ANSI_5}, {Qt::Key_6, kVK_ANSI_6}, {Qt::Key_7, kVK_ANSI_7}, {Qt::Key_8, kVK_ANSI_8},
        {Qt::Key_9, kVK_ANSI_9}, {Qt::Key_Space, kVK_Space}, {Qt::Key_Home, kVK_Home}, {Qt::Key_End, kVK_End}, {Qt::Key_Period, kVK_ANSI_Period}, {Qt::Key_Comma, kVK_ANSI_Comma},
        {Qt::Key_Slash, kVK_ANSI_Slash}, {Qt::Key_F1, kVK_F1}, {Qt::Key_F2, kVK_F2}, {Qt::Key_F3, kVK_F3}, {Qt::Key_F4, kVK_F4}, {Qt::Key_F5, kVK_F5}, {Qt::Key_F6, kVK_F6},
        {Qt::Key_F7, kVK_F7}, {Qt::Key_F8, kVK_F8}, {Qt::Key_F9, kVK_F9}, {Qt::Key_F10, kVK_F10}, {Qt::Key_F11, kVK_F11}, {Qt::Key_F12, kVK_F12}};
    const auto it = keys.constFind(c.key());
    if (it == keys.cend()) return false;
    key = *it;
    return (c.key() >= Qt::Key_F1 && c.key() <= Qt::Key_F12) || (modifiers & (cmdKey | controlKey | optionKey));
}
EventHandlerRef g_handler = nullptr;
}  // namespace

GlobalHotkey::GlobalHotkey(QObject* parent) : QObject(parent) {
    const EventTypeSpec type{kEventClassKeyboard, kEventHotKeyPressed};
    InstallApplicationEventHandler([](EventHandlerCallRef, EventRef, void* self) -> OSStatus { Q_EMIT static_cast<GlobalHotkey*>(self)->pressed(); return noErr; }, 1, &type, this, &g_handler);
}
GlobalHotkey::~GlobalHotkey() {
    set({});
    if (g_handler) RemoveEventHandler(std::exchange(g_handler, nullptr));
}
bool GlobalHotkey::supported() { return true; }
bool GlobalHotkey::usable(const QKeySequence& s) { quint32 m, k; return translate(s.toString(QKeySequence::PortableText), m, k); }

bool GlobalHotkey::set(const QString& s) {
    if (on_) UnregisterEventHotKey(static_cast<EventHotKeyRef>(handle_));
    on_ = false;
    if (s.isEmpty()) return true;
    if (!translate(s, modifiers_, key_)) return false;
    EventHotKeyRef ref = nullptr;
    on_ = RegisterEventHotKey(key_, modifiers_, EventHotKeyID{'A2it', 1}, GetApplicationEventTarget(), 0, &ref) == noErr;
    handle_ = ref;
    return on_;
}
bool GlobalHotkey::nativeEventFilter(const QByteArray&, void*, qintptr*) { return false; }

}  // namespace a2::ui
