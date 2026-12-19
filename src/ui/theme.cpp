#include "ui/theme.h"

#include <QApplication>
#include <QFontDatabase>
#include <QIconEngine>
#include <QPainter>
#include <QPalette>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleHints>
#include <QWidget>

#include "platform/shell.h"

static void loadResources() { Q_INIT_RESOURCE(all2it); }  // resources of a static library are not registered by themselves

namespace a2::ui {
namespace {
Tokens light() {
    return {false, "#F4F6F7", "#FFFFFF", "#EBEFF1", "#DDE3E6", "#B9C3C8", "#182126", "#55636B", "#8A979E", "#0B727A", "#FFFFFF", "#DCEFF0", "#EEF3F4", "#CFE8EA", "#FFE08A", "#B3261E", "#8A5A00", "#1E7B45"};
}
Tokens dark() {
    return {true, "#15191B", "#1C2124", "#272D31", "#31393D", "#4A555B", "#E9EEF0", "#A3B0B6", "#74828A", "#4DBBC3", "#08191B", "#17383B", "#242B2E", "#1F4A4E", "#6B5A1C", "#F2867E", "#E8B45C", "#6CC893"};
}

// Draws the glyph at whatever size and scale factor is asked for, so icons stay sharp on every monitor.
class GlyphEngine : public QIconEngine {
public:
    GlyphEngine(Glyph g, QColor c) : g_(g), c_(std::move(c)) {}
    void paint(QPainter* p, const QRect& r, QIcon::Mode mode, QIcon::State) override {
        const Tokens& t = Theme::t();
        QColor c = c_.isValid() ? c_ : t.text;
        if (mode == QIcon::Disabled) c = t.faint;
        p->drawPixmap(r, Theme::instance().glyph(g_, qMin(r.width(), r.height()), c, p->device()->devicePixelRatioF()));
    }
    QPixmap pixmap(const QSize& s, QIcon::Mode m, QIcon::State st) override { return scaledPixmap(s, m, st, 1.0); }
    QPixmap scaledPixmap(const QSize& s, QIcon::Mode m, QIcon::State st, qreal scale) override {
        Q_UNUSED(scale)  // `s` is already in device pixels
        QPixmap pm(s);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        paint(&p, QRect(QPoint(), s), m, st);
        return pm;
    }
    QIconEngine* clone() const override { return new GlyphEngine(*this); }

private:
    Glyph g_;
    QColor c_;
};
}  // namespace

Theme& Theme::instance() { static Theme t; return t; }

void Theme::install(QApplication& app) {
    app_ = &app;
    loadResources();
    const QStringList families = QFontDatabase::families();
    for (const char* f : {"Segoe Fluent Icons", "Segoe MDL2 Assets"}) if (glyphFont_.isEmpty() && families.contains(f)) glyphFont_ = f;  // Windows only
    app.setStyle(QStyleFactory::create("Fusion"));
#ifdef _WIN32
    QFont f = app.font();
    f.setFamilies({families.contains("Segoe UI Variable Text") ? "Segoe UI Variable Text" : "Segoe UI", "Segoe UI"});
    app.setFont(f);  // keeps the system size, so the Windows text-size setting is respected
#endif
    connect(app.styleHints(), &QStyleHints::colorSchemeChanged, this, [this] { if (mode_ == Mode::System) apply(); });
    apply();
}

void Theme::setMode(Mode m) {
    mode_ = m;
    apply();
}

QFont Theme::font(int pixels, int weight) const {
    QFont f = app_ ? app_->font() : QFont();
    // Sizes are given for the standard 12 px text and grow with the user's setting.
    const int base = QFontInfo(f).pixelSize();
    f.setPixelSize(qRound(pixels * qMax(1.0, base / 12.0)));
    f.setWeight(static_cast<QFont::Weight>(weight));
    return f;
}

QPixmap Theme::glyph(Glyph g, int size, const QColor& color, qreal dpr) const {
    QPixmap pm(QSize(size, size) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    if (glyphFont_.isEmpty()) { drawGlyph(p, g, size, color); return pm; }
    p.setRenderHint(QPainter::TextAntialiasing);
    QFont f(glyphFont_);
    f.setPixelSize(size);
    f.setStyleStrategy(QFont::NoFontMerging);
    p.setFont(f);
    p.setPen(color);
    p.drawText(QRect(0, 0, size, size), Qt::AlignCenter, QString(QChar(static_cast<char16_t>(g))));
    return pm;
}
QIcon Theme::icon(Glyph g, const QColor& c) const { return QIcon(new GlyphEngine(g, c)); }

void Theme::mark(QWidget* b, const char* role) {
    b->setProperty(role, true);
    b->style()->unpolish(b);  // the style sheet looks at properties only when a widget is polished
    b->style()->polish(b);
}

void Theme::decorate(QWidget* w) const {
    shell::applyWindowTheme(w, t_.dark, t_.window, t_.text);
}

void Theme::apply() {
    const bool dark_ = mode_ == Mode::Dark || (mode_ == Mode::System && shell::systemUsesDarkTheme());
    t_ = dark_ ? dark() : light();
    if (!app_) return;
    QPalette p;
    const auto set = [&](QPalette::ColorRole r, const QColor& c, const QColor& disabled) { p.setColor(r, c); p.setColor(QPalette::Disabled, r, disabled); };
    set(QPalette::Window, t_.window, t_.window);
    set(QPalette::WindowText, t_.text, t_.faint);
    set(QPalette::Base, t_.surface, t_.window);
    set(QPalette::AlternateBase, t_.raised, t_.raised);
    set(QPalette::Text, t_.text, t_.faint);
    set(QPalette::Button, t_.raised, t_.raised);
    set(QPalette::ButtonText, t_.text, t_.faint);
    set(QPalette::BrightText, t_.danger, t_.danger);
    set(QPalette::Highlight, t_.accent, t_.borderStrong);
    set(QPalette::HighlightedText, t_.onAccent, t_.text);
    set(QPalette::Accent, t_.accent, t_.borderStrong);
    set(QPalette::Link, t_.accent, t_.faint);
    set(QPalette::ToolTipBase, t_.raised, t_.raised);
    set(QPalette::ToolTipText, t_.text, t_.text);
    set(QPalette::PlaceholderText, t_.muted, t_.faint);
    set(QPalette::Light, t_.raised.lighter(110), t_.raised);
    set(QPalette::Midlight, t_.raised, t_.raised);
    set(QPalette::Mid, t_.border, t_.border);
    set(QPalette::Dark, t_.borderStrong, t_.border);
    set(QPalette::Shadow, t_.dark ? QColor("#000000") : t_.borderStrong, t_.border);
    app_->setPalette(p);
    app_->setStyleSheet(styleSheet());
    Q_EMIT changed();
    for (QWidget* w : QApplication::topLevelWidgets()) {
        if (w->isWindow() && w->testAttribute(Qt::WA_WState_Created) && !(w->windowFlags() & Qt::FramelessWindowHint) && w->windowType() != Qt::Popup && w->windowType() != Qt::ToolTip) decorate(w);
        w->update();
    }
}

QString Theme::styleSheet() const {
    QString s = QStringLiteral(R"(
QToolTip { background:@raised; color:@text; border:1px solid @borderStrong; padding:4px 8px; }
QLabel#muted, QCheckBox#muted { color:@muted; }
QLabel#title { font-weight:600; }
QLabel#danger { color:@danger; }

QFrame#searchField { background:@surface; border:1px solid @borderStrong; border-radius:8px; }
QFrame#searchField[focused="true"] { border:2px solid @accent; }
QFrame#searchField QLineEdit { border:none; background:transparent; padding:0; }
QFrame#card { background:@surface; border:1px solid @border; border-radius:8px; }
QFrame#banner { background:@accentSoft; border-bottom:1px solid @border; }
QFrame#line { background:@border; border:none; }

QLineEdit, QPlainTextEdit, QTextEdit, QSpinBox, QComboBox, QDateEdit, QKeySequenceEdit QLineEdit { background:@surface; color:@text; border:1px solid @borderStrong; border-radius:5px; padding:4px 8px; selection-background-color:@accent; selection-color:@onAccent; }
QLineEdit:focus, QPlainTextEdit:focus, QTextEdit:focus, QSpinBox:focus, QComboBox:focus, QDateEdit:focus { border:1px solid @accent; }
QLineEdit:disabled, QSpinBox:disabled, QComboBox:disabled { color:@faint; background:@window; border-color:@border; }
QComboBox { padding-right:26px; }
QComboBox::drop-down { border:none; width:24px; }
QComboBox::down-arrow { image:url(:/icons/down-@theme.png); width:10px; height:10px; }
QSpinBox { padding-right:22px; }
QSpinBox::up-button, QSpinBox::down-button { subcontrol-origin:border; width:20px; border:none; background:transparent; }
QSpinBox::up-button { subcontrol-position:top right; }
QSpinBox::down-button { subcontrol-position:bottom right; }
QSpinBox::up-button:hover, QSpinBox::down-button:hover { background:@hover; }
QSpinBox::up-arrow { image:url(:/icons/up-@theme.png); width:9px; height:9px; }
QSpinBox::down-arrow { image:url(:/icons/down-@theme.png); width:9px; height:9px; }
QDialog#popup { background:@surface; border:1px solid @borderStrong; }
QComboBox QAbstractItemView { background:@surface; color:@text; border:1px solid @borderStrong; selection-background-color:@selection; selection-color:@text; outline:none; }

QPushButton { background:@surface; color:@text; border:1px solid @borderStrong; border-radius:5px; padding:5px 14px; min-height:18px; }
QPushButton:hover { background:@hover; }
QPushButton:pressed { background:@raised; }
QPushButton:focus { border:1px solid @accent; }
QPushButton:disabled { color:@faint; border-color:@border; }
QPushButton[primary="true"], QPushButton:default[primary="true"] { background:@accent; color:@onAccent; border:1px solid @accent; font-weight:600; }
QPushButton[primary="true"]:hover { background:@accentHover; }
QPushButton[primary="true"]:focus { border:1px solid @text; }
QPushButton[primary="true"]:disabled { background:@raised; color:@faint; border-color:@border; }
QPushButton[danger="true"] { background:@danger; color:@window; border-color:@danger; font-weight:600; }
QPushButton[link="true"] { background:transparent; border:1px solid transparent; color:@accent; padding:4px 6px; }
QPushButton[link="true"]:hover { text-decoration:underline; }
QPushButton[link="true"]:focus { border-color:@accent; }

QToolButton { background:transparent; border:1px solid transparent; border-radius:5px; padding:5px; color:@text; }
QToolButton:hover { background:@hover; }
QToolButton:pressed { background:@raised; }
QToolButton:focus { border-color:@accent; }
QToolButton:checked { background:@accentSoft; color:@accent; }
QToolButton::menu-indicator { image:none; width:0; }
QToolButton#chip { border:1px solid @border; background:@surface; border-radius:13px; padding:3px 11px; color:@text; }
QToolButton#chip:hover { background:@hover; border-color:@borderStrong; }
QToolButton#chip:focus { border-color:@accent; }
QToolButton#chip[active="true"] { background:@accentSoft; border-color:@accent; color:@text; }
QToolButton#segment { border:1px solid @border; background:@surface; padding:3px 13px; border-radius:0; }
QToolButton#segment[position="first"] { border-top-left-radius:13px; border-bottom-left-radius:13px; border-right:none; }
QToolButton#segment[position="middle"] { border-right:none; }
QToolButton#segment[position="last"] { border-top-right-radius:13px; border-bottom-right-radius:13px; }
QToolButton#segment:checked { background:@accent; color:@onAccent; border-color:@accent; }
QToolButton#segment:focus { border:1px solid @text; }

QMenu { background:@surface; color:@text; border:1px solid @borderStrong; padding:4px; }
QMenu::item { padding:6px 28px 6px 10px; border-radius:4px; margin:0 2px; }
QMenu::item:selected { background:@hover; }
QMenu::item:disabled { color:@faint; }
QMenu::icon { padding-left:8px; }
QMenu::separator { height:1px; background:@border; margin:4px 8px; }

QTableView, QTreeView, QListView { background:@surface; color:@text; border:none; outline:none; selection-background-color:@selection; selection-color:@text; gridline-color:@border; }
QTreeView#sidebar { background:@window; }
QHeaderView { background:@surface; border:none; }
QHeaderView::section { background:@surface; color:@muted; border:none; border-bottom:1px solid @border; padding:6px 10px; }
QHeaderView::section:hover { background:@hover; color:@text; }
QTableView#plain, QTreeView#plain, QListView#plain { border:1px solid @border; border-radius:5px; }
QListView#plain::item, QTreeView#plain::item { padding:4px; }
QListView::item:selected, QTreeView::item:selected { background:@selection; color:@text; }
QListView#pages { background:@window; padding:8px; }
QListView#pages::item { padding:8px 10px; border-radius:5px; margin:1px 0; }
QListView#pages::item:hover { background:@hover; }
QListView#pages::item:selected { background:@accentSoft; color:@text; }

QScrollBar:vertical { background:transparent; width:12px; margin:0; }
QScrollBar:horizontal { background:transparent; height:12px; margin:0; }
QScrollBar::handle { background:@borderStrong; border-radius:3px; margin:3px; }
QScrollBar::handle:vertical { min-height:32px; }
QScrollBar::handle:horizontal { min-width:32px; }
QScrollBar::handle:hover { background:@muted; }
QScrollBar::add-line, QScrollBar::sub-line { width:0; height:0; }
QScrollBar::add-page, QScrollBar::sub-page { background:transparent; }
QScrollArea, QScrollArea > QWidget > QWidget { background:transparent; border:none; }

QSplitter::handle { background:@border; }
QSplitter::handle:horizontal { width:1px; }
QProgressBar { background:@raised; border:none; border-radius:3px; height:6px; text-align:center; }
QProgressBar::chunk { background:@accent; border-radius:3px; }
QTabWidget::pane { border:none; border-top:1px solid @border; }
QTabBar::tab { background:transparent; color:@muted; padding:8px 14px; border:none; border-bottom:2px solid transparent; }
QTabBar::tab:hover { color:@text; }
QTabBar::tab:selected { color:@text; border-bottom:2px solid @accent; }
QTabBar::tab:focus { background:@hover; }
QGroupBox { border:none; margin-top:18px; font-weight:600; }
QGroupBox::title { subcontrol-origin:margin; left:0; }
)");
    const std::pair<const char*, QColor> names[] = {{"@accentSoft", t_.accentSoft}, {"@accentHover", t_.dark ? t_.accent.lighter(112) : t_.accent.darker(112)}, {"@accent", t_.accent}, {"@borderStrong", t_.borderStrong},
                                                    {"@border", t_.border}, {"@surface", t_.surface}, {"@raised", t_.raised}, {"@window", t_.window}, {"@onAccent", t_.onAccent}, {"@selection", t_.selection},
                                                    {"@hover", t_.hover}, {"@muted", t_.muted}, {"@faint", t_.faint}, {"@danger", t_.danger}, {"@text", t_.text}};
    s.replace("@theme", t_.dark ? "dark" : "light");
    for (const auto& [k, c] : names) s.replace(QLatin1String(k), c.name());
    return s;
}

}  // namespace a2::ui
