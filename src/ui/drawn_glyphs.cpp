// Interface icons as line drawings, for systems without the Windows icon fonts. Drawn for this project on a 20 x 20 grid.
#include <QPainter>
#include <QPainterPath>

#include "ui/theme.h"

namespace a2::ui {
namespace {
// M x y, L x y, C x1 y1 x2 y2 x y, Z; O cx cy r: circle; R x y w h r: rounded rectangle; F: fill instead of outline.
const char* drawing(Glyph g) {
    switch (g) {
        case Glyph::Search: return "O 8.5 8.5 5.5 M 12.5 12.5 L 17.5 17.5";
        case Glyph::Clear: return "M 4.5 4.5 L 15.5 15.5 M 15.5 4.5 L 4.5 15.5";
        case Glyph::Settings: return "M 3 6 L 9 6 M 13 6 L 17 6 O 11 6 2 M 3 14 L 5 14 M 9 14 L 17 14 O 7 14 2";
        case Glyph::More: return "F O 4 10 1.3 O 10 10 1.3 O 16 10 1.3";
        case Glyph::Filter: return "M 2.5 4 L 17.5 4 L 12 11 L 12 17 L 8 15 L 8 11 Z";
        case Glyph::History: return "O 10 10 7 M 10 6 L 10 10.5 L 13 12";
        case Glyph::ChevronDown: return "M 5 8 L 10 13 L 15 8";
        case Glyph::Star: return "M 10 2.5 L 12.3 7.4 L 17.6 8 L 13.6 11.6 L 14.7 16.9 L 10 14.2 L 5.3 16.9 L 6.4 11.6 L 2.4 8 L 7.7 7.4 Z";
        case Glyph::StarFilled: return "F M 10 2.5 L 12.3 7.4 L 17.6 8 L 13.6 11.6 L 14.7 16.9 L 10 14.2 L 5.3 16.9 L 6.4 11.6 L 2.4 8 L 7.7 7.4 Z";
        case Glyph::Globe: return "O 10 10 7.5 M 2.5 10 L 17.5 10 M 10 2.5 C 5 6 5 14 10 17.5 C 15 14 15 6 10 2.5";
        case Glyph::Drive: return "R 2 6.5 16 7 1.5 M 13 10 L 15 10";
        case Glyph::Usb: return "R 5.5 7 9 10.5 1.5 M 7.5 7 L 7.5 2.5 L 12.5 2.5 L 12.5 7 M 9 4.5 L 9 5 M 11 4.5 L 11 5";
        case Glyph::Folder: return "M 2.5 15.5 L 2.5 4.5 L 7.5 4.5 L 9.5 6.5 L 17.5 6.5 L 17.5 15.5 Z";
        case Glyph::OpenFolder: return "M 2.5 15.5 L 2.5 4.5 L 7.5 4.5 L 9.5 6.5 L 15.5 6.5 L 15.5 9 M 2.5 15.5 L 5 9 L 18.5 9 L 16 15.5 Z";
        case Glyph::OpenFile: return "M 9 3.5 L 3.5 3.5 L 3.5 16.5 L 16.5 16.5 L 16.5 11 M 12 3 L 17 3 L 17 8 M 17 3 L 10 10";
        case Glyph::Copy: return "R 7 7 10 10.5 1.5 M 4.5 13 L 3 13 L 3 2.5 L 13 2.5 L 13 4.5";
        case Glyph::Cut: return "O 5 5 2.2 O 5 15 2.2 M 7 6.2 L 17 14 M 7 13.8 L 17 6";
        case Glyph::Rename: return "M 3 17 L 3.8 13.3 L 13.5 3.5 L 16.5 6.5 L 6.7 16.2 Z M 11.5 5.5 L 14.5 8.5";
        case Glyph::Delete: return "M 3 5 L 17 5 M 7.5 5 L 7.5 2.8 L 12.5 2.8 L 12.5 5 M 4.8 5 L 5.6 17.3 L 14.4 17.3 L 15.2 5 M 8.3 8 L 8.3 14 M 11.7 8 L 11.7 14";
        case Glyph::Info: return "O 10 10 7.5 M 10 9 L 10 14 M 10 6 L 10 6.4";
        case Glyph::Refresh: return "M 16.5 8 C 14.5 2.5 6 1.8 3.7 8 M 3.5 12 C 5.5 17.5 14 18.2 16.3 12 M 16.8 3.5 L 16.5 8 L 12 7.8 M 3.2 16.5 L 3.5 12 L 8 12.2";
        case Glyph::Pause: return "M 7 4 L 7 16 M 13 4 L 13 16";
        case Glyph::Play: return "M 6 3.5 L 16 10 L 6 16.5 Z";
        case Glyph::Warning: return "M 10 3 L 18 16.5 L 2 16.5 Z M 10 8 L 10 12 M 10 14 L 10 14.3";
        case Glyph::Check: return "M 3.5 10.5 L 8 15 L 16.5 5.5";
        case Glyph::Document: return "M 4.5 2.5 L 11.5 2.5 L 15.5 6.5 L 15.5 17.5 L 4.5 17.5 Z M 11.5 2.5 L 11.5 6.5 L 15.5 6.5";
        case Glyph::Text: return "M 2.5 15.5 L 6.5 5 L 10.5 15.5 M 3.8 12 L 9.2 12 O 14.7 12.8 2.5 M 17.3 10 L 17.3 15.5";
        case Glyph::Calendar: return "R 3 4 14 13 1.5 M 3 8 L 17 8 M 7 2.5 L 7 5.5 M 13 2.5 L 13 5.5";
        case Glyph::Tag: return "M 3 3 L 10 3 L 17.5 10.5 L 10.5 17.5 L 3 10 Z O 6.7 6.7 1";
        case Glyph::Ruler: return "R 6.5 2 7 16 1 M 6.5 5.5 L 9.5 5.5 M 6.5 8.5 L 9 8.5 M 6.5 11.5 L 9.5 11.5 M 6.5 14.5 L 9 14.5";
        case Glyph::Panel: return "R 2.5 4 15 12 1.5 M 12 4 L 12 16";
        case Glyph::Command: return "M 11.5 2 L 5 11.5 L 9.5 11.5 L 8.5 18 L 15 8.5 L 10.5 8.5 Z";
        case Glyph::Save: return "M 3 3 L 14 3 L 17 6 L 17 17 L 3 17 Z M 6 3 L 6 7.5 L 12.5 7.5 L 12.5 3 M 6 17 L 6 11.5 L 14 11.5 L 14 17";
        case Glyph::Export: return "M 10 12.5 L 10 2.5 M 6 6.3 L 10 2.3 L 14 6.3 M 3.5 11 L 3.5 17 L 16.5 17 L 16.5 11";
        case Glyph::Lock: return "R 4 9 12 8.5 1.5 M 6.5 9 L 6.5 6 C 6.5 1.7 13.5 1.7 13.5 6 L 13.5 9";
        case Glyph::Tools: return "R 2.5 7 15 10 1.5 M 7 7 L 7 4 L 13 4 L 13 7 M 2.5 11.5 L 17.5 11.5 M 10 10.5 L 10 13";
        case Glyph::Pie: return "O 10 10 7.5 M 10 2.5 L 10 10 L 17.5 10";
        case Glyph::Keyboard: return "R 2 5 16 10 1.5 M 5 8 L 5.3 8 M 8 8 L 8.3 8 M 11 8 L 11.3 8 M 14 8 L 14.3 8 M 6.5 12 L 13.5 12";
        case Glyph::Hidden: return "M 2 10 C 5.5 4 14.5 4 18 10 C 14.5 16 5.5 16 2 10 O 10 10 2.4 M 4 17 L 16 3";
        case Glyph::MoveTo: return "M 2.5 8 L 2.5 4.5 L 7.5 4.5 L 9.5 6.5 L 17.5 6.5 L 17.5 15.5 L 2.5 15.5 L 2.5 13.5 M 2 11 L 11 11 M 8.5 8.5 L 11 11 L 8.5 13.5";
        case Glyph::Offline: return "O 10 10 7.5 M 4.7 4.7 L 15.3 15.3";
        case Glyph::Book: return "M 10 5 C 8 3.3 5 3 2.5 3.3 L 2.5 15.5 C 5 15.2 8 15.5 10 17 C 12 15.5 15 15.2 17.5 15.5 L 17.5 3.3 C 15 3 12 3.3 10 5 L 10 17";
    }
    return "";
}
}  // namespace

void drawGlyph(QPainter& p, Glyph g, int size, const QColor& color) {
    QPainterPath path;
    bool filled = false;
    const QStringList t = QString::fromLatin1(drawing(g)).split(' ', Qt::SkipEmptyParts);
    qsizetype i = 0;
    const auto n = [&] { return t.value(i++).toDouble(); };
    while (i < t.size()) {
        switch (t[i++][0].unicode()) {
            case 'F': filled = true; break;
            case 'M': { const double x = n(), y = n(); path.moveTo(x, y); break; }
            case 'L': { const double x = n(), y = n(); path.lineTo(x, y); break; }
            case 'C': { const double a = n(), b = n(), c = n(), d = n(), x = n(), y = n(); path.cubicTo(a, b, c, d, x, y); break; }
            case 'O': { const double x = n(), y = n(), r = n(); path.addEllipse(QPointF(x, y), r, r); break; }
            case 'R': { const double x = n(), y = n(), w = n(), h = n(), r = n(); path.addRoundedRect(QRectF(x, y, w, h), r, r); break; }
            case 'Z': path.closeSubpath(); break;
            default: return;
        }
    }
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(size / 20.0, size / 20.0);
    if (filled) p.fillPath(path, color);
    else p.strokePath(path, QPen(color, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.restore();
}

}  // namespace a2::ui
