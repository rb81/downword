#pragma once

#include "DocumentRenderer.h"
#include "ImageSource.h"

#include <functional>
#include "Surfaces.h"

#include <QAbstractTextDocumentLayout>
#include <QBasicTimer>
#include <QFontMetricsF>
#include <QPointer>
#include <QTextBlock>
#include <QTextTable>

#include <array>
#include <climits>
#include <utility>
#include <vector>

namespace md {

class ImageCard;

// Lays out and paints a rendered Markdown document.
//
// All geometry follows from document structure (block kind, path tokens and
// code-run ids); nothing is stored in block or frame formats, so spacing is
// right after every edit without being maintained. The rules:
//
//  - Gaps are measured between visible edges: text ink, code and quote boxes,
//    table borders, rules. Every pair of neighbours is `gap` apart. A heading
//    adds its emphasis above, except below a rule; rows of a tight list use
//    `rowGap`.
//  - Containers nest: a list item indents its content by one marker column, a
//    quote by its bar and padding. Whatever sits inside starts at its
//    container's content edge.
//  - The first object's visible top sits on the page padding, whatever it is,
//    and the last one's visible bottom has the same padding below.
//  - Vertical positions are whole pixels at every zoom, so equal gaps are
//    equal on screen.
//
// The layout's paint device sets the scale (zoom). Large documents are laid
// out on demand when `setIncremental` is on.
class DocumentLayout : public QAbstractTextDocumentLayout
{
    Q_OBJECT
    Q_PROPERTY(int cursorWidth MEMBER m_cursorWidth)

public:
    DocumentLayout(QTextDocument *doc, const RenderStyle &style);

    // The document's layout, installing one when it has another kind.
    static DocumentLayout *install(QTextDocument *doc, const RenderStyle &style);
    static DocumentLayout *of(const QTextDocument *doc);

    void setStyle(const RenderStyle &style);
    const RenderStyle &style() const { return m_style; }
    // Everything in the document was just written in the layout's style.
    void contentIsCurrent() { m_restyled = false; }
    // Space above the page sheet, in device pixels (not scaled).
    void setTopGutter(qreal gutter);
    void setIncremental(bool on) { m_incremental = on; }
    // For Markdown source: every block is a line of plain text.
    void setPlain(bool on);
    // Where images come from; not owned. Without one, only their names show.
    void setImageSource(ImageSource *source);
    // Finds the words to underline as misspelled in a block, as positions in it
    // and lengths. Asked for each block that is drawn, except code.
    using Proofreader = std::function<QList<QPair<int, int>>(const QTextBlock &)>;
    void setProofreader(Proofreader proofreader, const QColor &color);
    // Images became available, went away or changed size.
    void imagesChanged();
    // The position of the image at `point`, or -1.
    int imageAt(const QPointF &point) const;
    QRectF imageRect(int position) const;
    // Where the image's card says what to do about it; empty when nothing.
    QRectF imageActionRect(int position) const;
    // Kept free at page edges of a paged document so tall glyphs are not cut.
    qreal pageInset() const { return m_metrics.pageInset; }

    // One top-level object: a text block, one line of a code block, or a table.
    struct Node
    {
        QTextBlock block; // invalid for tables
        QTextTable *table = nullptr;
        int kind = 0;        // Block::Kind
        bool hidden = false; // empty block with no line of its own
        QRectF rect;         // visible extent
        qreal gap = 0;       // from the previous object's visible edge
    };
    QList<Node> nodes() const;
    QList<SurfaceRun> surfaces() const;
    QRectF cellRect(const QTextTable *table, int row, int column) const;
    QRectF checkboxRect(const QTextBlock &block) const;
    // The empty block the document needs above a table that has no text over it.
    static bool takesNoSpace(const QTextBlock &block);
    static bool isCode(const QTextBlock &block);

    void draw(QPainter *painter, const PaintContext &context) override;
    int hitTest(const QPointF &point, Qt::HitTestAccuracy accuracy) const override;
    int pageCount() const override;
    QSizeF documentSize() const override;
    QRectF frameBoundingRect(QTextFrame *frame) const override;
    QRectF blockBoundingRect(const QTextBlock &block) const override;

protected:
    void documentChanged(int from, int charsRemoved, int charsAdded) override;
    void timerEvent(QTimerEvent *event) override;
    void resizeInlineObject(QTextInlineObject item, int position, const QTextFormat &format) override;
    void drawInlineObject(QPainter *painter, const QRectF &rect, QTextInlineObject object, int position,
                          const QTextFormat &format) override;

private:
    // Every vertical distance runs from the baseline above to the capitals
    // below, so space over and under text looks equal whatever it says.
    struct TextMetrics
    {
        qreal slot = 0;   // from baseline to baseline
        qreal ascent = 0; // height of the capitals above the baseline
    };
    struct Metrics
    {
        qreal scale = 0;    // device pixels per point
        qreal tabScale = 1; // what QTextLayout multiplies tab stops by
        qreal margin = 0, left = 0, right = 0;
        qreal gap = 0, rowGap = 0, codeRowGap = 0;
        std::array<qreal, 7> emphasis{};
        qreal codePad = 0, quotePad = 0, quoteStep = 0, cellPad = 0;
        qreal markerColumn = 0, markerGap = 0;
        qreal line = 1, checkbox = 0, capHeight = 0;
        qreal pageInset = 0;
        TextMetrics body, mono;
        std::array<TextMetrics, 7> heading{};
    };
    struct QuoteBox
    {
        QString token;
        qreal left = 0, right = 0;
    };
    struct Entry
    {
        QTextBlock block;
        QPointer<QTextTable> table;
        bool isTable = false;
        int start = 0, end = 0;
        int kind = 0, level = 0, rawId = 0;
        QStringList path;
        QList<QuoteBox> quotes;
        qreal left = 0, right = 0; // content edges
        bool marker = false;
        qreal markerLeft = 0; // where the first line starts when it has a marker
        bool tight = false, row = false, task = false;
        QString list, item; // root list id, innermost item id
        bool hidden = false, codeFirst = false, codeLast = false;
        bool laid = false, placed = false;
        qreal gap = 0;
        qreal origin = 0;          // y of the text layout's (0, 0)
        qreal top = 0, height = 0; // visible extent, without padding
        // Tables: column edges, and row and cell text positions below `top`.
        std::vector<qreal> columns, rowTop, rowBottom;
        std::vector<std::pair<int, qreal>> cellBlocks; // position after `start`, y
        qreal bottom() const { return top + height; }
        bool isCode() const
        {
            return kind == Block::CodeBlock || kind == Block::Html || kind == Block::Frontmatter;
        }
    };

    QFontMetricsF fontMetrics(const QFont &font) const;
    bool updateMetrics();
    const TextMetrics &metricsFor(const Entry &entry) const;

    std::vector<Entry> build(int from, int to) const;
    void readStructure(Entry &entry) const;
    void link(int from, int to);
    int visibleBefore(int index) const;
    qreal padAbove(const Entry &entry) const;
    qreal padBelow(const Entry &entry) const;
    qreal gapBetween(const Entry &upper, const Entry &lower) const;

    void relayout();
    void showInStyle(const Entry &entry) const;
    // Entries are kept as if text ran from the left; a right-to-left document
    // is their mirror image between the page margins.
    bool mirrored() const { return m_style.rightToLeft && !m_plain; }
    qreal mirror(qreal x) const { return mirrored() ? m_metrics.left + m_metrics.right - x : x; }
    QRectF mirror(const QRectF &rect) const;
    void advance(int index, qreal y = -1, int budget = -1);
    void layOut(Entry &entry, int dirtyFrom = 0, int dirtyTo = INT_MAX) const;
    void breakLines(const QTextBlock &block, const TextMetrics &metrics, qreal firstLeft, qreal left,
                    qreal right, bool code, bool cell = false) const;
    qreal placeLines(const QTextBlock &block, const TextMetrics &metrics, qreal top, qreal pad,
                     qreal *origin) const;
    ImageInfo imageInfo(const QString &url) const;
    ImageCard cardFor(const ImageInfo &info, const ImageReference &image, qreal width) const;
    qreal imageRoom(const QTextBlock &block) const;
    QSizeF imageSize(const ImageReference &image, qreal width) const;
    // How far a line's ink reaches above its baseline.
    qreal lineInk(const QTextBlock &block, const QTextLine &line, const TextMetrics &metrics,
                  bool hasImages) const;
    static qreal lineStep(const TextMetrics &metrics, qreal descent, qreal ascent, qreal ink);
    // The ink of a block's first `lines` lines.
    qreal textHeight(const QTextBlock &block, const TextMetrics &metrics, int lines) const;
    void place(int index);
    void placeTable(Entry &entry, qreal top) const;
    qreal heightToKeep(int index) const;
    bool paged() const { return m_pageHeight > 0; }
    qreal pageEnd(qreal y) const;
    qreal boxPad(const Entry &e) const;
    qreal nextPage(qreal y) const { return pageEnd(y) + 2 * m_metrics.pageInset; }

    void ensure(int index) const { const_cast<DocumentLayout *>(this)->advance(index); }
    qreal height() const;
    int indexAt(int position) const;
    int indexAtY(qreal y) const;
    const Entry *entryOf(const QTextBlock &block) const;
    QPointF cellOrigin(const Entry &entry, const QTextBlock &block) const;
    QList<SurfaceRun> surfaces(int first, int last, qreal clipTop, qreal clipBottom) const;
    void paintSurface(QPainter &painter, const SurfaceRun &run) const;
    void drawTable(QPainter &painter, const Entry &entry, const PaintContext &context) const;
    void drawBlock(QPainter &painter, const QTextBlock &block, const QPointF &origin,
                   const PaintContext &context) const;
    void underlineMisspelled(QPainter &painter, const QTextBlock &block, const QPointF &origin) const;

    Proofreader m_proofreader;
    QColor m_misspelledColor;
    ImageSource *m_images = nullptr;
    mutable qreal m_lineRoom = 0; // for an image, while a block is broken into lines
    RenderStyle m_style;
    Metrics m_metrics;
    std::vector<Entry> m_entries;
    int m_placed = 0; // entries before this one are laid out and placed
    qreal m_topGutter = 0;
    qreal m_width = 0, m_pageHeight = 0;
    QSizeF m_reported;
    int m_cursorWidth = 1;
    bool m_incremental = false;
    bool m_plain = false;
    bool m_styleChanged = true;
    bool m_restyled = false; // some formats are from an older style
    QBasicTimer m_timer;
};

} // namespace md
