#include "StudioTheme.h"

#include <QApplication>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QPalette>
#include <QSettings>
#include <QStyleHints>

namespace Studio {

QColor hex(quint32 rgb)
{
    return QColor::fromRgb((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

// ---------------------------------------------------------------- theme data

// Per-theme color sets, ported from AppColorTheme.swift.
// Each entry: accent, hover, soft, selected, selection, highlight, rail, canvas.
struct ThemeColors {
    quint32 accent, hover, soft, selected, selection, highlight, rail, canvas;
};

static ThemeColors lightColors(Theme t)
{
    switch (t) {
    case Theme::BurntOrange: return {0xB64B22, 0x983B18, 0xFBEEE6, 0xF3E8DF, 0xF6D6C1, 0xF0AA78, 0x2B2725, 0xE9E6E2};
    case Theme::Ocean:       return {0x245EA8, 0x194B8C, 0xEBF2FC, 0xDFEAF8, 0xC8DCF7, 0x82ADE5, 0x202B3A, 0xE4E9F0};
    case Theme::Garnet:      return {0xAD304B, 0x90203B, 0xFCEEF1, 0xF6E1E7, 0xF3C9D3, 0xDF8D9E, 0x33232A, 0xEEE5E7};
    case Theme::Marigold:    return {0x805C08, 0x654700, 0xFCF5DF, 0xF4EACA, 0xF2DF9B, 0xE8C558, 0x302A1E, 0xECE8DC};
    case Theme::Iris:        return {0x7444AD, 0x5D328E, 0xF4EEFC, 0xEBE1F6, 0xDFCCF3, 0xB89BDF, 0x2C2437, 0xEAE5EF};
    case Theme::Lagoon:      return {0x086F73, 0x00565B, 0xE7F6F4, 0xD8EEEB, 0xB7E2DE, 0x6ABDB7, 0x1D3031, 0xE0EAE8};
    case Theme::Graphite:    return {0x505A68, 0x39424F, 0xF0F2F5, 0xE5E8ED, 0xD1D8E2, 0xA3AFBF, 0x25282D, 0xE6E8EB};
    }
    return lightColors(Theme::BurntOrange);
}

static ThemeColors darkColors(Theme t)
{
    switch (t) {
    case Theme::BurntOrange: return {0xFFB184, 0xFFC39F, 0x443025, 0x443329, 0x684936, 0xCE8054, 0x1C1917, 0x1E1B19};
    case Theme::Ocean:       return {0x95C2FF, 0xB3D3FF, 0x25364D, 0x2B3E56, 0x36557B, 0x608DBD, 0x161D27, 0x1B222D};
    case Theme::Garnet:      return {0xFFA1B5, 0xFFBDCA, 0x482A35, 0x4D303C, 0x714052, 0xC16C84, 0x21181D, 0x281E24};
    case Theme::Marigold:    return {0xEED16F, 0xF9E29A, 0x403820, 0x494027, 0x695B31, 0xB7A055, 0x201D15, 0x26231B};
    case Theme::Iris:        return {0xD0A9FF, 0xDFC3FF, 0x3B2B4D, 0x433254, 0x61487E, 0x9B79C4, 0x1D1725, 0x241D2D};
    case Theme::Lagoon:      return {0x7EDBD2, 0xA1EAE3, 0x203D3B, 0x284642, 0x366963, 0x59A79E, 0x142222, 0x1A2928};
    case Theme::Graphite:    return {0xC2CCDB, 0xDEE5EE, 0x303740, 0x39414C, 0x515F72, 0x8796AC, 0x181B20, 0x1F2329};
    }
    return darkColors(Theme::BurntOrange);
}

// Fixed chrome colors (same across themes), ported from StudioTheme.swift Palette.
// Each is a (light, dark) pair.
struct FixedPair { quint32 light, dark; };

static QColor resolvePair(FixedPair p, bool dark) { return hex(dark ? p.dark : p.light); }

// Blends `base` toward `accent` by `tint` amount (0..1), matching the
// surface() helper in StudioTheme.swift for non-default themes.
static QColor tinted(QColor base, QColor accent, qreal tint)
{
    return QColor::fromRgbF(
        base.redF() * (1 - tint) + accent.redF() * tint,
        base.greenF() * (1 - tint) + accent.greenF() * tint,
        base.blueF() * (1 - tint) + accent.blueF() * tint);
}

// ---------------------------------------------------------------- palette

static bool isDarkAppearance(Appearance a)
{
    if (a == Appearance::Dark)
        return true;
    if (a == Appearance::Light)
        return false;
    // System: follow the Qt style hints.
    if (QGuiApplication::styleHints())
        return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
    return false;
}

Palette paletteFor(Theme theme, Appearance appearance)
{
    const bool dark = isDarkAppearance(appearance);
    const ThemeColors tc = dark ? darkColors(theme) : lightColors(theme);
    const bool isDefault = (theme == Theme::BurntOrange);

    Palette p;
    p.rail = hex(tc.rail);
    p.railInk = resolvePair({0xB5ADA8, 0xB0A59D}, dark);
    p.railActive = hex(dark ? darkColors(theme).accent : lightColors(theme).accent);
    p.chrome = resolvePair({0xFFFFFF, 0x292522}, dark);
    p.panel = resolvePair({0xF8F7F5, 0x25211F}, dark);
    p.canvas = hex(tc.canvas);
    p.page = resolvePair({0xFFFFFF, 0x302B28}, dark);
    p.ink = resolvePair({0x2B2725, 0xF0EBE7}, dark);
    p.bodyInk = resolvePair({0x3C3734, 0xDCD4CE}, dark);
    p.secondary = resolvePair({0x6E6661, 0xB6AAA1}, dark);
    p.tertiary = resolvePair({0x7B726C, 0xA69A91}, dark);
    p.line = resolvePair({0xE4DFDA, 0x403832}, dark);
    p.lineStrong = resolvePair({0xCFC7C0, 0x554A42}, dark);

    const QColor accent = hex(tc.accent);
    const QColor pageBase = p.page;

    // Surfaces: burnt orange uses fixed values; other themes tint toward accent.
    auto surface = [&](FixedPair fixed, qreal lightTint, qreal darkTint) {
        if (isDefault)
            return resolvePair(fixed, dark);
        return tinted(pageBase, accent, dark ? darkTint : lightTint);
    };

    p.fill = surface({0xF0ECE8, 0x3B332E}, 0.07, 0.10);
    p.hover = surface({0xEFEAE5, 0x3B332E}, 0.09, 0.13);
    p.codeBlock = surface({0xF8F7F5, 0x25211F}, 0.035, 0.045);
    p.codeBlockBorder = surface({0xE4DFDA, 0x403832}, 0.16, 0.18);
    p.quote = surface({0xFCF8F5, 0x342D28}, 0.035, 0.045);
    p.decorationBorder = surface({0xCFC7C0, 0x554A42}, 0.25, 0.28);

    p.selected = hex(tc.selected);
    p.accent = accent;
    p.accentHover = hex(tc.hover);
    p.accentSoft = hex(tc.soft);
    p.onAccent = resolvePair({0xFFFFFF, 0x2B211A}, dark);
    p.textSelection = hex(tc.selection);
    p.highlight = hex(tc.highlight);
    p.link = accent;

    p.added = resolvePair({0x2F6B46, 0x7FCB9B}, dark);
    p.addedSoft = resolvePair({0xE7F1EA, 0x2C4137}, dark);
    p.removed = resolvePair({0xB23A3A, 0xF08A8A}, dark);
    p.removedSoft = resolvePair({0xFBEAE6, 0x4A2E2A}, dark);
    p.warning = resolvePair({0x9B5D2D, 0xDBB58B}, dark);

    return p;
}

// ---------------------------------------------------------------- settings

Theme currentTheme()
{
    return Theme(QSettings().value("studio/theme", int(Theme::BurntOrange)).toInt());
}

void setCurrentTheme(Theme theme)
{
    QSettings().setValue("studio/theme", int(theme));
}

Appearance currentAppearance()
{
    return Appearance(QSettings().value("studio/appearance", int(Appearance::System)).toInt());
}

void setCurrentAppearance(Appearance appearance)
{
    QSettings().setValue("studio/appearance", int(appearance));
}

Palette currentPalette()
{
    return paletteFor(currentTheme(), currentAppearance());
}

// ---------------------------------------------------------------- typography

QString Typography::uiFontFamily()
{
    static const QString family = []() -> QString {
        const QStringList candidates = {
            QStringLiteral("Adwaita Sans"),
            QStringLiteral("Inter"),
            QStringLiteral("Cantarell"),
            QStringLiteral("IBM Plex Sans"),
        };
        const QStringList available = QFontDatabase::families();
        for (const QString &name : candidates) {
            if (available.contains(name))
                return name;
        }
        return QFontDatabase::systemFont(QFontDatabase::GeneralFont).family();
    }();
    return family;
}

QFont Typography::ui(qreal size, int weight)
{
    QFont f(uiFontFamily());
    f.setPointSizeF(size);
    f.setWeight(QFont::Weight(weight));
    return f;
}

QFont Typography::mono(qreal size, int weight)
{
    QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    f.setPointSizeF(size);
    f.setWeight(QFont::Weight(weight));
    return f;
}

// ---------------------------------------------------------------- stylesheet

static QString rgba(const QColor &c)
{
    return QStringLiteral("rgba(%1,%2,%3,%4)")
        .arg(c.red()).arg(c.green()).arg(c.blue())
        .arg(c.alphaF(), 0, 'f', 3);
}

QString styleSheet(const Palette &p)
{
    const QString accent = p.accent.name();
    const QString accentHover = p.accentHover.name();
    const QString ink = p.ink.name();
    const QString bodyInk = p.bodyInk.name();
    const QString secondary = p.secondary.name();
    const QString tertiary = p.tertiary.name();
    const QString line = p.line.name();
    const QString lineStrong = p.lineStrong.name();
    const QString page = p.page.name();
    const QString panel = p.panel.name();
    const QString chrome = p.chrome.name();
    const QString canvas = p.canvas.name();
    const QString rail = p.rail.name();
    const QString railInk = p.railInk.name();
    const QString railActive = p.railActive.name();
    const QString hover = p.hover.name();
    const QString selected = p.selected.name();
    const QString fill = p.fill.name();
    const QString accentSoft = p.accentSoft.name();
    const QString onAccent = p.onAccent.name();
    const QString textSelection = p.textSelection.name();

    return QStringLiteral(R"QSS(
/* ---- Global ---- */
QWidget {
    color: %bodyInk%;
    font-family: "%uiFont%";
    font-size: %bodyPt%pt;
}
QToolTip {
    background-color: %page%;
    color: %ink%;
    border: 1px solid %lineStrong%;
    border-radius: %rowRadius%px;
    padding: 4px 8px;
    font-size: %smallPt%pt;
}

/* ---- Menu bar ---- */
QMenuBar {
    background-color: %chrome%;
    color: %bodyInk%;
    border-bottom: 1px solid %line%;
    padding: 0px;
    font-size: %bodyPt%pt;
}
QMenuBar::item {
    background-color: transparent;
    padding: 4px 12px;
    border-radius: %controlRadius%px;
    margin: 2px 1px;
}
QMenuBar::item:selected {
    background-color: %hover%;
}
QMenuBar::item:pressed {
    background-color: %fill%;
}

/* ---- Rail ---- */
StudioRail {
    background-color: %rail%;
}
StudioRail QToolButton {
    background-color: transparent;
    border: none;
    border-radius: %rowRadius%px;
    padding: 0px;
    min-width: %railButton%px;
    min-height: %railButton%px;
    max-width: %railButton%px;
    max-height: %railButton%px;
}
StudioRail QToolButton:hover {
    background-color: rgba(255,255,255,0.05);
}
StudioRail QToolButton:checked {
    background-color: rgba(255,255,255,0.06);
}
StudioRail QToolButton:pressed {
    background-color: rgba(255,255,255,0.09);
}

/* ---- Header ---- */
StudioHeader {
    background-color: %chrome%;
    border-bottom: 1px solid %line%;
}
StudioHeader QLabel#studioHeaderSeparator {
    color: %tertiary%;
    font-size: %bodyPt%pt;
}
StudioHeader QToolButton {
    background-color: transparent;
    border: none;
    border-radius: %controlRadius%px;
    padding: 0px;
    min-width: %actionSize%px;
    min-height: %actionSize%px;
    max-width: %actionSize%px;
    max-height: %actionSize%px;
}
StudioHeader QToolButton:hover {
    background-color: %hover%;
}
StudioHeader QToolButton:pressed {
    background-color: %fill%;
}
StudioHeader QToolButton:checked {
    background-color: %selected%;
    color: %accent%;
}
StudioHeader QToolButton:disabled {
    opacity: 0.38;
}

/* ---- Ribbon ---- */
StudioRibbon {
    background-color: %panel%;
    border-bottom: 1px solid %lineStrong%;
}
StudioRibbon QToolButton {
    background-color: transparent;
    border: none;
    border-radius: %controlRadius%px;
    padding: 0px;
    min-width: %toolSize%px;
    min-height: %toolSize%px;
    max-width: %toolSize%px;
    max-height: %toolSize%px;
    color: %bodyInk%;
}
StudioRibbon QToolButton:hover {
    background-color: %hover%;
}
StudioRibbon QToolButton:pressed {
    background-color: %fill%;
}
StudioRibbon QToolButton:checked {
    background-color: %selected%;
    color: %accent%;
}
StudioRibbon QToolButton:disabled {
    color: %tertiary%;
}
StudioRibbon QLabel#studioRibbonStyleButton {
    color: %ink%;
    font-size: %bodyPt%pt;
    padding: 0 8px;
    min-height: %toolSize%px;
    max-height: %toolSize%px;
    border-radius: %controlRadius%px;
}
StudioRibbon QLabel#studioRibbonStyleButton:hover {
    background-color: %hover%;
}
StudioRibbon QLabel#studioRibbonStyleButton:disabled {
    color: %tertiary%;
    background-color: transparent;
}

/* ---- Vertical hairline separator ---- */
QFrame[studioHairline="vertical"] {
    background-color: %line%;
    max-width: 1px;
    min-width: 1px;
    margin: 6px 8px;
}
QFrame[studioHairline="horizontal"] {
    background-color: %line%;
    max-height: 1px;
    min-height: 1px;
}

/* ---- Status bar ---- */
StudioStatusBar {
    background-color: %chrome%;
    border-top: 1px solid %line%;
}
StudioStatusBar QLabel {
    color: %secondary%;
    font-size: %captionPt%pt;
}
StudioStatusBar QLabel#studioStatusWords {
    color: %ink%;
    font-weight: 600;
}
StudioStatusBar QToolButton {
    background-color: transparent;
    border: none;
    border-radius: %controlRadius%px;
    color: %secondary%;
    font-size: %captionPt%pt;
    padding: 0 10px;
    min-height: %compactSize%px;
    max-height: %compactSize%px;
}
StudioStatusBar QToolButton:hover {
    background-color: %hover%;
    color: %ink%;
}
StudioStatusBar QToolButton:pressed {
    background-color: %fill%;
}
StudioStatusBar QToolButton#studioZoomButton {
    padding: 0px;
    min-width: %compactSize%px;
    max-width: %compactSize%px;
}

/* ---- Settings controls ---- */
QLineEdit#bareField, QSpinBox#bareField {
    background: transparent;
    color: %ink%;
    border: none;
    padding: 0px;
    margin: 0px;
    min-height: 0px;
    font-size: %bodyPt%pt;
    selection-background-color: %textSelection%;
}
QComboBox#selectBox QAbstractItemView {
    background-color: %page%;
    color: %ink%;
    border: 1px solid %lineStrong%;
    selection-background-color: %selected%;
    selection-color: %ink%;
    outline: none;
}
QComboBox#selectBox QAbstractItemView::item {
    min-height: %compactSize%px;
    padding: 0 8px;
}
QScrollArea#preferencesPage, QScrollArea#preferencesPage > QWidget > QWidget {
    background: transparent;
    border: none;
}

/* ---- Pane (sidebar) ---- */
StudioPane {
    background-color: %panel%;
}
StudioPane QLabel#studioPaneTitle {
    color: %ink%;
    font-size: %paneTitlePt%pt;
    font-weight: 600;
}
StudioPane QLineEdit {
    background-color: %page%;
    color: %ink%;
    border: 1px solid %lineStrong%;
    border-radius: %rowRadius%px;
    padding: 0 10px;
    min-height: %fieldHeight%px;
    max-height: %fieldHeight%px;
    font-size: %bodyPt%pt;
    selection-background-color: %textSelection%;
}
StudioPane QLineEdit:focus {
    border-color: %accent%;
}
StudioPane QListWidget {
    background-color: transparent;
    border: none;
    outline: none;
    font-size: %bodyPt%pt;
}
StudioPane QListWidget::item {
    color: %bodyInk%;
    border-radius: %rowRadius%px;
    padding: 8px;
    min-height: %fieldHeight%px;
    margin: 1px 0px;
}
StudioPane QListWidget::item:hover {
    background-color: %hover%;
}
StudioPane QListWidget::item:selected {
    background-color: %selected%;
    color: %ink%;
}

/* ---- Editor surface (page + canvas) ---- */
DocumentTab {
    background: transparent;
    color: %bodyInk%;
    border: none;
    selection-background-color: %textSelection%;
}
QWidget#page {
    background: transparent;
}

/* ---- Tab bar ---- */
QWidget#documentTabStrip {
    background-color: %chrome%;
    border-bottom: 1px solid %line%;
}
QTabWidget::pane {
    border: none;
    background-color: %canvas%;
}
QTabBar {
    background-color: transparent;
    border: none;
}
QTabBar::tab {
    background-color: transparent;
    color: %secondary%;
    font-size: %bodyPt%pt;
    padding: 0 14px;
    min-height: %tabHeight%px;
    max-height: %tabHeight%px;
    border: none;
    border-top: 2px solid transparent;
    border-right: 1px solid %line%;
}
QTabBar::tab:hover {
    background-color: %hover%;
    color: %ink%;
}
QTabBar::tab:selected {
    background-color: %panel%;
    color: %ink%;
    border-top: 2px solid %accent%;
}
QTabBar::close-button {
    image: none;
    background-color: transparent;
    border-radius: %controlRadius%px;
    min-width: 16px;
    min-height: 16px;
}
QTabBar::close-button:hover {
    background-color: %fill%;
}
QToolButton#tabClose, QToolButton#tabAdd {
    background: transparent;
    border: none;
    border-radius: %controlRadius%px;
    padding: 2px;
}
QToolButton#tabClose {
    margin-right: 10px;
}
QToolButton#tabClose:hover, QToolButton#tabAdd:hover {
    background-color: %hover%;
}

/* ---- Menus ---- */
QMenu {
    background-color: %page%;
    color: %ink%;
    border: 1px solid %lineStrong%;
    border-radius: %rowRadius%px;
    padding: 4px;
    font-size: %bodyPt%pt;
}
QMenu::item {
    /* A style sheet leaves no room for the submenu arrow by itself. */
    padding: 6px 36px 6px 12px;
    border-radius: %controlRadius%px;
    min-height: %fieldHeight%px;
}
QMenu::icon, QMenu::indicator {
    left: 10px;
}
QMenu::right-arrow {
    right: 8px;
}
QMenu::item:selected {
    background-color: %selected%;
}
QMenu::item:disabled {
    color: %tertiary%;
}
QMenu::separator {
    height: 1px;
    background-color: %line%;
    margin: 4px 8px;
}

/* ---- Scroll bars ---- */
QScrollBar:vertical {
    background-color: transparent;
    width: 12px;
    margin: 2px;
}
QScrollBar::handle:vertical {
    background-color: %lineStrong%;
    border-radius: 5px;
    min-height: 32px;
}
QScrollBar::handle:vertical:hover {
    background-color: %secondary%;
}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
    height: 0px;
}
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical {
    background-color: transparent;
}
QScrollBar:horizontal {
    background-color: transparent;
    height: 12px;
    margin: 2px;
}
QScrollBar::handle:horizontal {
    background-color: %lineStrong%;
    border-radius: 5px;
    min-width: 32px;
}
QScrollBar::handle:horizontal:hover {
    background-color: %secondary%;
}
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal {
    width: 0px;
}
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal {
    background-color: transparent;
}

/* ---- Splitter ---- */
QSplitter::handle {
    background-color: transparent;
}
)QSS")
        .replace(QStringLiteral("%accent%"), accent)
        .replace(QStringLiteral("%accentHover%"), accentHover)
        .replace(QStringLiteral("%ink%"), ink)
        .replace(QStringLiteral("%bodyInk%"), bodyInk)
        .replace(QStringLiteral("%secondary%"), secondary)
        .replace(QStringLiteral("%tertiary%"), tertiary)
        .replace(QStringLiteral("%line%"), line)
        .replace(QStringLiteral("%lineStrong%"), lineStrong)
        .replace(QStringLiteral("%page%"), page)
        .replace(QStringLiteral("%panel%"), panel)
        .replace(QStringLiteral("%chrome%"), chrome)
        .replace(QStringLiteral("%canvas%"), canvas)
        .replace(QStringLiteral("%rail%"), rail)
        .replace(QStringLiteral("%railInk%"), railInk)
        .replace(QStringLiteral("%railActive%"), railActive)
        .replace(QStringLiteral("%hover%"), hover)
        .replace(QStringLiteral("%selected%"), selected)
        .replace(QStringLiteral("%fill%"), fill)
        .replace(QStringLiteral("%accentSoft%"), accentSoft)
        .replace(QStringLiteral("%onAccent%"), onAccent)
        .replace(QStringLiteral("%textSelection%"), textSelection)
        .replace(QStringLiteral("%uiFont%"), Typography::uiFontFamily())
        .replace(QStringLiteral("%bodyPt%"), QString::number(Typography::body))
        .replace(QStringLiteral("%smallPt%"), QString::number(Typography::small))
        .replace(QStringLiteral("%captionPt%"), QString::number(Typography::caption))
        .replace(QStringLiteral("%paneTitlePt%"), QString::number(Typography::paneTitle))
        .replace(QStringLiteral("%railButton%"), QString::number(Metrics::railButton))
        .replace(QStringLiteral("%actionSize%"), QString::number(Metrics::actionSize))
        .replace(QStringLiteral("%toolSize%"), QString::number(Metrics::toolSize))
        .replace(QStringLiteral("%compactSize%"), QString::number(Metrics::compactSize))
        .replace(QStringLiteral("%fieldHeight%"), QString::number(Metrics::fieldHeight))
        .replace(QStringLiteral("%tabHeight%"), QString::number(Metrics::tabHeight))
        .replace(QStringLiteral("%controlRadius%"), QString::number(Metrics::controlRadius))
        .replace(QStringLiteral("%rowRadius%"), QString::number(Metrics::rowRadius))
        .replace(QStringLiteral("%cardRadius%"), QString::number(Metrics::cardRadius));
}

// Standard widgets (dialogs, menus, buttons) draw from the palette, so it
// has to match the Studio colors rather than the desktop's scheme.
static QPalette widgetPalette(const Palette &p)
{
    QPalette palette;
    palette.setColor(QPalette::Window, p.panel);
    palette.setColor(QPalette::WindowText, p.ink);
    palette.setColor(QPalette::Base, p.page);
    palette.setColor(QPalette::AlternateBase, p.panel);
    palette.setColor(QPalette::Text, p.ink);
    palette.setColor(QPalette::PlaceholderText, p.tertiary);
    palette.setColor(QPalette::Button, p.chrome);
    palette.setColor(QPalette::ButtonText, p.ink);
    palette.setColor(QPalette::ToolTipBase, p.page);
    palette.setColor(QPalette::ToolTipText, p.ink);
    palette.setColor(QPalette::Highlight, p.textSelection);
    palette.setColor(QPalette::HighlightedText, p.ink);
    palette.setColor(QPalette::Link, p.link);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    palette.setColor(QPalette::Accent, p.accent);
#endif
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        palette.setColor(QPalette::Disabled, role, p.tertiary);
    return palette;
}

void applyTo(QApplication *app)
{
    if (!app)
        return;
    // Fusion on every desktop: platform styles (Breeze under the KDE runtime)
    // draw their own tab and focus lines on top of the style sheet.
    app->setStyle(QStringLiteral("Fusion"));
    app->setFont(Typography::ui(Typography::body));
    const Palette p = currentPalette();
    app->setPalette(widgetPalette(p));
    app->setStyleSheet(styleSheet(p));
}

} // namespace Studio
