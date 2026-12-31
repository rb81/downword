#pragma once

#include <QColor>
#include <QFont>
#include <QString>

class QApplication;
class QWidget;

// Design tokens for the Studio interface, ported from macOS StudioTheme.swift.
// A coordinated rail and canvas, a white writing sheet, one accent color.
// Burnt Orange is the brand default.
//
// All colors are sRGB hex pairs (light, dark). The active appearance is
// resolved at application time from the system palette or an explicit override.
namespace Studio {

// ---------------------------------------------------------------- appearance

enum class Appearance { System, Light, Dark };

enum class Theme {
    BurntOrange,
    Ocean,
    Garnet,
    Marigold,
    Iris,
    Lagoon,
    Graphite,
};

// Resolved color set for one appearance of one theme.
struct Palette {
    // Chrome surfaces
    QColor rail;         // always-dark rail background
    QColor railInk;      // inactive icon color on the rail
    QColor railActive;   // active icon color on the rail (theme accent)
    QColor chrome;       // header, status bar background
    QColor panel;        // ribbon, sidebar pane background
    QColor canvas;       // editor area behind the page
    QColor page;         // the writing sheet
    QColor ink;          // primary text
    QColor bodyInk;      // body text (slightly softer than ink)
    QColor secondary;    // secondary text
    QColor tertiary;     // tertiary text (file extensions, hints)
    QColor line;         // hairline rules
    QColor lineStrong;   // stronger rules (ribbon bottom, pane header)
    QColor fill;         // subtle fill (inline code background)
    QColor hover;        // hover wash
    QColor codeBlock;    // code block surface
    QColor codeBlockBorder;
    QColor quote;        // quote block surface
    QColor decorationBorder; // quote bar, block decoration borders
    QColor selected;     // selected row fill
    QColor accent;       // theme accent
    QColor accentHover;  // accent hover state
    QColor accentSoft;   // soft accent tint
    QColor onAccent;     // text on accent fill
    QColor textSelection;
    QColor highlight;    // ==mark== highlight
    QColor link;         // links in the document
    // Semantic
    QColor added;
    QColor addedSoft;
    QColor removed;
    QColor removedSoft;
    QColor warning;
};

// Returns the resolved palette for `theme` under `appearance`.
// When appearance is System, follows the desktop's colour scheme.
Palette paletteFor(Theme theme, Appearance appearance);

// The currently active theme and appearance (persisted via QSettings).
Theme currentTheme();
void setCurrentTheme(Theme theme);
Appearance currentAppearance();
void setCurrentAppearance(Appearance appearance);

// The resolved palette for the current theme + appearance.
Palette currentPalette();

// Re-resolves colors and re-applies the stylesheet to the application.
void applyTo(QApplication *app);

// ---------------------------------------------------------------- spacing

namespace Spacing {
constexpr int row = 4;      // between rows of one list
constexpr int detail = 4;   // a label and its value
constexpr int control = 8;  // between neighbouring controls
constexpr int group = 12;   // within a group
constexpr int block = 16;   // between blocks / pane sections
constexpr int section = 24; // between sections of a full-width surface
} // namespace Spacing

// ---------------------------------------------------------------- metrics

namespace Metrics {
constexpr int railWidth = 64;
constexpr int railButton = 40;
constexpr int railIcon = 22;
constexpr int railIndicatorHeight = 20;

constexpr int paneMinWidth = 256;
constexpr int paneDefaultWidth = 296;
constexpr int paneMaxWidth = 420;

constexpr int headerHeight = 58;
constexpr int paneHeaderHeight = 58;
constexpr int ribbonHeight = 52;
constexpr int statusHeight = 40;
constexpr int tabHeight = 40;

constexpr int paneGutter = 16;
constexpr int paneHeaderLeading = 24; // where text and icons start in every pane
constexpr int paneButtonInset = 20;   // right edge of every pane's icon buttons
constexpr int headerGutter = 24;

constexpr int actionIcon = 20;
constexpr int actionSize = 32;
constexpr int compactIcon = 16;
constexpr int compactSize = 28;
constexpr int fieldHeight = 36;
constexpr int settingRowHeight = 40;
constexpr int treeIndent = 16;

constexpr int preferencesNavigation = 208;
constexpr int preferencesContent = 680;
constexpr int preferencesCompact = 980; // the navigation becomes a picker below this
constexpr int preferencesGutter = 32;
constexpr int preferencesAppearanceHeight = 88;
constexpr int preferencesPagePreview = 160;
constexpr int preferencesProviderWidth = 200;
constexpr int preferencesProviderHeight = 106;
constexpr int preferencesHeroIcon = 28;

constexpr int toolSize = 30;
constexpr int toolIcon = 18;
constexpr int controlRadius = 4;
constexpr int rowRadius = 6;
constexpr int cardRadius = 8;

// Editor page metrics
constexpr int pagePadding = 72;    // text inset inside the page (macOS)
constexpr int pageGutter = 28;     // canvas above and beside the page (macOS)
} // namespace Metrics

// ---------------------------------------------------------------- typography

namespace Typography {
// UI typeface sizes in points (tuned for 96-DPI Linux to match macOS's
// 72-DPI visual scale).
constexpr qreal caption = 8.5;
constexpr qreal small = 9.0;
constexpr qreal body = 9.5;
constexpr qreal rowTitle = 10.0;
constexpr qreal paneTitle = 11.5;
constexpr qreal sectionLabel = 9.0;
constexpr qreal preferencesTitle = 18.0;
constexpr qreal preferencesFigure = 21.0;

QString uiFontFamily();
QFont ui(qreal size, int weight = QFont::Normal);
QFont mono(qreal size, int weight = QFont::Normal);
} // namespace Typography

// ---------------------------------------------------------------- utilities

// Converts a 0xRRGGBB hex to QColor.
QColor hex(quint32 rgb);

// Returns the QSS stylesheet for the current palette, covering all
// Studio chrome widgets. Applied application-wide.
QString styleSheet(const Palette &p);

} // namespace Studio
