#pragma once
#include <QColor>
#include <QIcon>
#include <QObject>
#include <QPixmap>

class QApplication;
class QWidget;

class QPainter;

namespace a2::ui {

// Design tokens. Every colour and distance used in the interface comes from here.
struct Tokens {
    bool dark;
    QColor window, surface, raised, border, borderStrong, text, muted, faint;
    QColor accent, onAccent, accentSoft, hover, selection, match, danger, warning, success;
};
namespace space { inline constexpr int xs = 4, s = 8, m = 12, l = 16, xl = 24; }

// Glyphs of Segoe Fluent Icons (Windows 11) / Segoe MDL2 Assets (Windows 10); both fonts share these code points.
enum class Glyph : char16_t {
    Search = 0xE721, Clear = 0xE711, Settings = 0xE713, More = 0xE712, Filter = 0xE71C, History = 0xE81C, ChevronDown = 0xE70D, Star = 0xE734, StarFilled = 0xE735,
    Globe = 0xE774, Drive = 0xEDA2, Usb = 0xE88E, Folder = 0xE8B7, OpenFolder = 0xE838, OpenFile = 0xE8E5, Copy = 0xE8C8, Cut = 0xE8C6, Rename = 0xE8AC, Delete = 0xE74D, Info = 0xE946,
    Refresh = 0xE72C, Pause = 0xE769, Play = 0xE768, Warning = 0xE7BA, Check = 0xE73E, Document = 0xE8A5, Text = 0xE8D2, Calendar = 0xE787, Tag = 0xE8EC, Ruler = 0xECC6,
    Panel = 0xE8A0, Command = 0xE945, Save = 0xE74E, Export = 0xEDE1, Lock = 0xE72E, Tools = 0xE90F, Pie = 0xEB05, Keyboard = 0xE765, Hidden = 0xED1A, MoveTo = 0xE8DE, Offline = 0xEB5E, Book = 0xE82D
};

void drawGlyph(QPainter& p, Glyph g, int size, const QColor& color);  // without an icon font

class Theme : public QObject {
    Q_OBJECT
public:
    enum class Mode { System, Light, Dark };
    static Theme& instance();
    void install(QApplication& app);
    void setMode(Mode m);
    const Tokens& tokens() const { return t_; }
    static const Tokens& t() { return instance().tokens(); }

    QIcon icon(Glyph g, const QColor& color = {}) const;  // default: text colour, greyed when disabled
    QPixmap glyph(Glyph g, int size, const QColor& color, qreal dpr) const;
    QFont font(int pixels, int weight = 400) const;
    static void mark(QWidget* button, const char* role);  // "primary", "danger" or "link"
    void decorate(QWidget* window) const;  // title bar colours of a top-level window

Q_SIGNALS:
    void changed();

private:
    void apply();
    QString styleSheet() const;
    Mode mode_ = Mode::System;
    Tokens t_{};
    QApplication* app_ = nullptr;
    QString glyphFont_;
};

}  // namespace a2::ui
