#pragma once

#include "AppPreferences.h"
#include "Model.h"

#include <QColor>
#include <QFont>
#include <QTextCharFormat>
#include <QList>

#include <functional>
#include <optional>

class QTextBlock;
class QTextDocument;
class QTextTable;

namespace md {

// Visual style for rendering. Font sizes and all constants are in points;
// DocumentLayout converts them to pixels for the device it lays out on.
struct RenderStyle
{
    QFont body;
    QFont heading;
    QFont mono;
    bool rightToLeft = false;
    qreal ptToPx = 4.0 / 3.0; // logicalDpi / 72; 96 DPI -> 4/3

    // Spacing.
    qreal blockSpacing = 10;      // gap constant between blocks
    qreal listItemSpacing = 2;    // between rows of one tight list
    qreal codeBlockPadding = 16;  // code surface padding on all four sides
    qreal blockquotePadding = 10; // quote band padding above, below and right
    qreal listIndentStep = 18;    // least width of a list marker column
    qreal blockquoteIndentStep = 18; // per quote nesting level
    qreal tableBorderWidth = 0.5;
    qreal tableCellPadding = 9;
    qreal markerGapEm = 0.4;      // gap after a numbered list marker, in em

    // Boxes, bars and labels.
    qreal quoteBarWidth = 2;      // accent bar width
    qreal quoteBarInset = 0;      // accent bar offset from the band's left edge
    qreal quoteBarRadius = 0;     // accent bar corner radius
    qreal codeCornerRadius = 6;   // code surface corner radius
    qreal codeLabelInsetRight = 8; // language label offset from the surface's right edge
    qreal codeLabelInsetTop = 3;  // language label offset from the surface's top edge

    // Line-height multiples.
    qreal bodyLineMultiple = 1.4;
    qreal headingLineMultiple = 1.2;
    qreal codeLineMultiple = 1.25;

    QColor link = QColor(0x2a, 0x6f, 0xdb);
    QColor codeBackground = QColor(0, 0, 0, 20);  // inline code span tint
    QColor highlightBackground = QColor(0xF0, 0xAA, 0x78);
    QColor quoteBackground = QColor(0, 0, 0, 10); // quote band fill
    QColor quoteBar = QColor(0x99, 0x99, 0x99);   // quote accent bar
    QColor codeSurface = QColor(0, 0, 0, 20);     // code block surface fill
    QColor codeBorder = QColor(0x99, 0x99, 0x99);// code block surface border
    QColor codeLabel = QColor(0x77, 0x77, 0x77);  // code surface language label
    QColor tableBorder = QColor(0x99, 0x99, 0x99);
    QColor accent = QColor(0xB8, 0x5B, 0x2A);     // checked task box fill
    QColor onAccent = Qt::white;                  // checked task box mark
    QColor checkboxBorder = QColor(0x6E, 0x66, 0x61); // unchecked task box stroke
    // The card that stands in for an image.
    QColor imageSurface = QColor(0, 0, 0, 10);
    QColor imageBorder = QColor(0x99, 0x99, 0x99);
    QColor imageText = QColor(0x22, 0x22, 0x22);
    QColor imageDetail = QColor(0x6E, 0x66, 0x61);
    QFont labelFont; // code surface label; system() sets mono 10pt medium

    // Heading size in points for `level` (1-6): the spec's absolute sizes
    // 32/26/22/18/16/15 at a 12pt base, scaled by body/12 and rounded.
    qreal headingSize(int level) const;
    // Extra visible space above a heading: 10/8/6/4/2/0 pt at a 12pt base.
    qreal headingEmphasis(int level) const;

    // Fonts come from the platform's system settings, so a QGuiApplication must exist.
    static RenderStyle system(const DocumentPreferences &preferences = DocumentPreferences::defaults());
    static RenderStyle forPrint(const DocumentPreferences &preferences = DocumentPreferences::defaults());
    // What `doc` is shown in, or system() when it isn't laid out.
    static RenderStyle of(const QTextDocument *doc);
};

// What an image in the document refers to. It stands in the text as a single
// object character.
struct ImageReference
{
    QString url;
    QString title;
    QString alt;

    bool operator==(const ImageReference &) const = default;
};
std::optional<ImageReference> imageOf(const QTextFormat &format);
// Makes the format that of `image`, in place of the one it was for.
void setImage(QTextCharFormat &format, const ImageReference &image);
// Calls `visit` for every image in the block, with its position in the document.
void forEachImage(const QTextBlock &block, const std::function<void(int, const ImageReference &)> &visit);
// The block's text as a reader would say it: images are their descriptions.
QString readableText(const QTextBlock &block);

// Replaces the content of `target` with a rendering of `doc`. Structure that the
// text itself cannot carry (list and quote nesting, delimiter choices, fences)
// is stored as format properties so `documentToModel` can reverse the rendering.
void renderToDocument(const Document &doc, QTextDocument *target, const RenderStyle &style);

// Turns `target` into a rendering of `doc` as one undoable edit, writing only
// the blocks around what differs; the rest keeps its layout. `joinUndo` adds
// the edit to the undo step before it. False when nothing had to change.
bool replaceContent(QTextDocument *target, const Document &doc, const RenderStyle &style,
                    bool joinUndo = false);

// Shows a rendered block in `style` where its stored formats are from an older
// one. Nothing in the document changes, so its undo history stays.
void showInStyle(const QTextBlock &block, const RenderStyle &style);

// Empty lines are as tall as their stored format says. Rewriting it would end
// the undo history, so this only acts on a document that has none.
void restyleEmptyLines(QTextDocument *doc, const RenderStyle &style);

// Reads the (possibly edited) rendered document back into the model.
Document documentToModel(const QTextDocument *source);

// An id no other list, item, quote or raw block in this process uses.
int nextGroupId();

// Rewrites the blocks around [from, to] into the form a fresh render of
// their content would give: block and character formats, list markers,
// numbering and the identity of touching lists. Only what differs is
// written.
void conformRange(QTextDocument *doc, const RenderStyle &style, int from, int to);

// Sets the weight of `format`, using the family's own bold face when it has
// one: asked for QFont::Bold, Qt thickens the bold of a variable font again.
void setBold(QTextCharFormat &format, bool bold);
bool isBold(const QTextCharFormat &format);
QFont::Weight boldWeight(const QString &family);

// Reads the document range [from, to) back into a model fragment, the port
// of macOS writeSelection's serialization source. Blocks fully inside the
// range keep their structure (path tokens rebuild lists and quotes); the
// partially selected first/last block contributes an inline-only paragraph
// (Word's rule: block formatting travels only with a whole paragraph), with
// list marker prefixes stripped. Tables are included whole — Qt selections
// are frame-atomic, so a selection touching a table covers the frame.
Document modelForRange(const QTextDocument *source, int from, int to);

// Same as modelForRange, additionally reporting through `endsMidBlock`
// whether the range's last contributing block was only partially selected
// (copy strips the serializer's trailing newline in that case, matching
// macOS's inline-fragment copy).
Document modelForRange(const QTextDocument *source, int from, int to, bool *endsMidBlock);

// Inline content of one block intersected with [from, to), skipping list
// marker prefixes. Used for copy out of a single table cell.
Inlines inlinesForRange(const QTextBlock &block, int from, int to);

} // namespace md
