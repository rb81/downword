#include "DocumentLayout.h"

#include "ImageCard.h"
#include "Properties.h"

#include <QElapsedTimer>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QSignalBlocker>
#include <QTextDocument>
#include <QTextLayout>
#include <QTimerEvent>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace md {

namespace {

constexpr qreal kUnpagedWidth = 794; // for documents without a width: A4 at 96 DPI
constexpr qreal kUnbounded = 1 << 24; // page sizes from here on mean "none"
constexpr int kChunkMs = 10;

// Qt makes room in a line for images only when a layout has a handler. The
// layout itself does the work.
class ImageObject : public QObject, public QTextObjectInterface
{
    Q_OBJECT
    Q_INTERFACES(QTextObjectInterface)
public:
    using QObject::QObject;
    QSizeF intrinsicSize(QTextDocument *, int, const QTextFormat &) override { return {}; }
    void drawObject(QPainter *, const QRectF &, QTextDocument *, int, const QTextFormat &) override {}
};

bool holdsImages(const QTextBlock &block)
{
    return block.text().contains(QChar::ObjectReplacementCharacter);
}

} // namespace

DocumentLayout::DocumentLayout(QTextDocument *doc, const RenderStyle &style)
    : QAbstractTextDocumentLayout(doc), m_style(style)
{
    setPlain(false);
}

void DocumentLayout::setPlain(bool on)
{
    m_plain = on;
    if (on)
        unregisterHandler(QTextFormat::UserObject);
    else if (!handlerForObject(QTextFormat::UserObject))
        registerHandler(QTextFormat::UserObject, new ImageObject(this));
}

DocumentLayout *DocumentLayout::install(QTextDocument *doc, const RenderStyle &style)
{
    if (DocumentLayout *existing = of(doc)) {
        existing->setStyle(style);
        return existing;
    }
    auto *layout = new DocumentLayout(doc, style);
    layout->setPaintDevice(doc->documentLayout()->paintDevice());
    doc->setDocumentLayout(layout);
    return layout;
}

DocumentLayout *DocumentLayout::of(const QTextDocument *doc)
{
    return doc ? qobject_cast<DocumentLayout *>(doc->documentLayout()) : nullptr;
}

void DocumentLayout::setStyle(const RenderStyle &style)
{
    const bool sameText = m_style.body == style.body && m_style.heading == style.heading
        && m_style.mono == style.mono && m_style.ptToPx == style.ptToPx
        && m_style.rightToLeft == style.rightToLeft && m_style.link == style.link
        && m_style.codeBackground == style.codeBackground
        && m_style.highlightBackground == style.highlightBackground;
    m_style = style;
    if (!sameText) {
        m_styleChanged = m_restyled = true;
        // Not an edit, so only the layout hears of it.
        const QSignalBlocker quiet(document());
        document()->markContentsDirty(0, document()->characterCount());
    }
    emit update();
}

void DocumentLayout::setTopGutter(qreal gutter)
{
    if (m_topGutter == gutter)
        return;
    m_topGutter = gutter;
    m_placed = 0;
    advance(-1);
    m_reported = documentSize();
    emit documentSizeChanged(m_reported);
    emit update();
}

// --------------------------------------------------------------- metrics

QFontMetricsF DocumentLayout::fontMetrics(const QFont &font) const
{
    return paintDevice() ? QFontMetricsF(font, paintDevice()) : QFontMetricsF(font);
}

// Recomputes the pixel metrics; true when anything that affects line breaking
// or spacing changed.
bool DocumentLayout::updateMetrics()
{
    const QSizeF page = document()->pageSize();
    const qreal scale = paintDevice() ? paintDevice()->logicalDpiY() / 72.0 : m_style.ptToPx;
    const qreal zoom = scale / m_style.ptToPx;
    const qreal width = page.width() > 0 && page.width() < kUnbounded ? page.width() : -1;
    const qreal pageHeight = page.height() > 0 && page.height() < kUnbounded ? page.height() : 0;
    const qreal margin = qRound(document()->documentMargin() * zoom);
    if (!m_styleChanged && scale == m_metrics.scale && width == m_width
        && pageHeight == m_pageHeight && margin == m_metrics.margin)
        return false;
    m_styleChanged = false;
    m_width = width;
    m_pageHeight = pageHeight;

    Metrics &m = m_metrics;
    m = {};
    m.scale = scale;
    const auto px = [scale](qreal points) { return qreal(qRound(points * scale)); };
    if (paintDevice() && QGuiApplication::primaryScreen())
        m.tabScale = paintDevice()->logicalDpiY()
            / QGuiApplication::primaryScreen()->logicalDotsPerInchY();
    m.margin = margin;
    m.left = margin;
    m.right = std::floor(width > 0 ? width : kUnpagedWidth * zoom) - margin;

    const auto textMetrics = [this](const QFont &font, qreal multiple) {
        const QFontMetricsF fm = fontMetrics(font);
        return TextMetrics{qreal(qRound(std::ceil(fm.lineSpacing()) * multiple)),
                           qreal(qRound(-fm.tightBoundingRect(QStringLiteral("H")).top()))};
    };
    m.body = textMetrics(m_style.body, m_style.bodyLineMultiple);
    m.mono = textMetrics(m_plain ? document()->defaultFont() : m_style.mono, m_style.codeLineMultiple);
    for (int level = 1; level <= 6; ++level) {
        QFont font = m_style.heading;
        font.setPointSizeF(m_style.headingSize(level));
        font.setWeight(boldWeight(font.family()));
        m.heading[level] = textMetrics(font, m_style.headingLineMultiple);
        m.emphasis[level] = px(m_style.headingEmphasis(level));
    }

    // Two paragraphs are one line step plus the spacing constant apart;
    // every other pair gets the same visible gap.
    const qreal leading = m.body.slot - m.body.ascent;
    m.gap = leading + px(m_style.blockSpacing);
    m.rowGap = leading + px(m_style.listItemSpacing);
    m.codeRowGap = m.mono.slot - m.mono.ascent;
    m.codePad = px(m_style.codeBlockPadding);
    m.quotePad = px(m_style.blockquotePadding);
    m.quoteStep = px(m_style.blockquoteIndentStep);
    m.cellPad = px(m_style.tableCellPadding);
    m.line = qMax(1.0, px(m_style.tableBorderWidth));

    // One marker column for bullets, checkboxes and numbers up to 99, so text
    // lines up across kinds of list. Longer markers hang out to the left.
    const QFontMetricsF body = fontMetrics(m_style.body);
    qreal digit = 0;
    for (char c = '0'; c <= '9'; ++c)
        digit = qMax(digit, body.horizontalAdvance(QLatin1Char(c)));
    m.markerGap = px(m_style.markerGapEm * m_style.body.pointSizeF());
    m.markerColumn = qMax(px(m_style.listIndentStep),
                          std::ceil(2 * digit + body.horizontalAdvance(QLatin1Char('.')))
                              + m.markerGap);
    // Centred on the capitals, reaching just past them.
    m.capHeight = m.body.ascent;
    m.checkbox = m.capHeight + 2 * qMax(1.0, px(0.75));
    if (pageHeight > 0)
        m.pageInset = std::ceil(qMax(body.ascent() - m.body.ascent, body.descent()));
    return true;
}

const DocumentLayout::TextMetrics &DocumentLayout::metricsFor(const Entry &e) const
{
    if (m_plain)
        return m_metrics.mono;
    if (e.kind == Block::Heading)
        return m_metrics.heading[qBound(1, e.level, 6)];
    return e.isCode() ? m_metrics.mono : m_metrics.body;
}

// ------------------------------------------------------------- structure

void DocumentLayout::readStructure(Entry &e) const
{
    const QTextBlock block = e.isTable ? document()->findBlock(e.table->firstPosition()) : e.block;
    const QTextBlockFormat f = block.blockFormat();
    e.kind = e.isTable ? int(Block::Table) : f.intProperty(BlockKind);
    e.level = f.intProperty(BlockLevel);
    e.rawId = f.intProperty(BlockRawId);
    e.path = f.property(BlockPath).toStringList();
    e.left = m_metrics.left;
    e.right = m_metrics.right;
    qreal itemLeft = -1;
    for (const QString &token : std::as_const(e.path)) {
        if (token.startsWith(QLatin1String("q:"))) {
            e.quotes.append({token, e.left, e.right});
            e.left += m_metrics.quoteStep;
            e.right -= m_metrics.quotePad;
            e.row = false;
        } else if (token.startsWith(QLatin1String("i:"))) {
            const QStringList parts = token.split(QLatin1Char(':'));
            if (e.list.isEmpty())
                e.list = parts.value(1);
            e.item = parts.value(2);
            e.tight = (itemLeft < 0 || e.tight) && parts.value(6) != QLatin1String("1");
            e.row = true;
            itemLeft = e.left;
            e.left += m_metrics.markerColumn;
        }
    }
    e.row = e.row && (e.kind == Block::Paragraph || e.kind == Block::Heading);
    if (e.isCode()) {
        e.left += m_metrics.codePad;
        e.right -= m_metrics.codePad;
    }
    e.right = qMax(e.right, e.left + m_metrics.markerColumn);
    if (e.isTable || itemLeft < 0)
        return;

    QString marker;
    QTextCharFormat format;
    for (auto it = block.begin(); !it.atEnd() && it.fragment().charFormat().boolProperty(InlinePrefix); ++it) {
        format = it.fragment().charFormat();
        marker += it.fragment().text();
    }
    if (marker.isEmpty())
        return;
    e.marker = true;
    e.markerLeft = itemLeft;
    e.task = marker.startsWith(QChar(0x2610)) || marker.startsWith(QChar(0x2611));
    if (!e.task && (marker.size() > 4 || e.kind == Block::Heading)) { // "100." or large type
        const qreal width = std::ceil(fontMetrics(format.font()).horizontalAdvance(marker.trimmed()));
        e.markerLeft = qMin(itemLeft, itemLeft + m_metrics.markerColumn - width - m_metrics.markerGap);
    }
}

std::vector<DocumentLayout::Entry> DocumentLayout::build(int from, int to) const
{
    std::vector<QTextTable *> tables;
    const QList<QTextFrame *> frames = document()->rootFrame()->childFrames();
    for (QTextFrame *frame : frames)
        if (auto *table = qobject_cast<QTextTable *>(frame); table && table->lastPosition() >= from)
            tables.push_back(table);
    std::sort(tables.begin(), tables.end(), [](QTextTable *a, QTextTable *b) {
        return a->firstPosition() < b->firstPosition();
    });

    std::vector<Entry> out;
    auto next = tables.begin();
    for (QTextBlock b = document()->findBlock(from); b.isValid() && b.position() < to;) {
        while (next != tables.end() && (*next)->lastPosition() < b.position())
            ++next;
        Entry e;
        e.start = b.position();
        if (next != tables.end() && b.position() >= (*next)->firstPosition()) {
            e.table = *next;
            e.isTable = true;
            e.end = (*next)->lastPosition() + 1;
            b = document()->findBlock(e.end);
        } else {
            e.block = b;
            e.end = b.position() + b.length();
            b = b.next();
        }
        readStructure(e);
        out.push_back(std::move(e));
    }
    return out;
}

int DocumentLayout::visibleBefore(int index) const
{
    for (--index; index >= 0 && m_entries[index].hidden; --index) { }
    return index;
}

// Derives what depends on neighbours for the entries in [from, to].
bool DocumentLayout::takesNoSpace(const QTextBlock &block)
{
    if (!block.isValid() || block.length() != 1)
        return false;
    const QTextBlockFormat f = block.blockFormat();
    if (f.intProperty(BlockKind) != Block::Paragraph || f.boolProperty(BlockOpened)
        || !f.property(BlockPath).toStringList().isEmpty())
        return false;
    const QTextBlock above = block.previous(), below = block.next();
    // Cursors query the layout, so tables are looked up by position.
    const auto inTable = [doc = block.document()](const QTextBlock &b) {
        return b.isValid() && qobject_cast<QTextTable *>(doc->frameAt(b.position()));
    };
    return !inTable(block) && inTable(below) && (!above.isValid() || inTable(above));
}

void DocumentLayout::link(int from, int to)
{
    const int count = int(m_entries.size());
    from = qMax(0, from);
    to = qMin(count - 1, to);
    for (int i = from; i <= to; ++i) {
        Entry &e = m_entries[i];
        const Entry *prev = i > 0 ? &m_entries[i - 1] : nullptr;
        const Entry *next = i + 1 < count ? &m_entries[i + 1] : nullptr;
        // The document needs a block in front of every table. Where there is
        // no text for it, it takes no space; typing in it makes it a line.
        e.hidden = !m_plain && !e.isTable && next && next->isTable && (!prev || prev->isTable)
            && takesNoSpace(e.block);
        const auto sameRun = [&e](const Entry *o) {
            return o && !o->isTable && o->kind == e.kind && o->rawId == e.rawId && o->path == e.path;
        };
        e.codeFirst = e.isCode() && !sameRun(prev);
        e.codeLast = e.isCode() && !sameRun(next);
    }
    for (int i = from; i <= to; ++i) {
        const int above = visibleBefore(i);
        m_entries[i].gap = above < 0 ? padAbove(m_entries[i]) : gapBetween(m_entries[above], m_entries[i]);
    }
}

qreal DocumentLayout::padAbove(const Entry &e) const
{
    return (e.codeFirst ? m_metrics.codePad : 0) + e.quotes.size() * m_metrics.quotePad;
}

qreal DocumentLayout::padBelow(const Entry &e) const
{
    return (e.codeLast ? m_metrics.codePad : 0) + e.quotes.size() * m_metrics.quotePad;
}

// From the visible bottom of `u` to the visible top of `v`: the gap between
// their outer edges plus the padding of every box that ends or starts between.
qreal DocumentLayout::gapBetween(const Entry &u, const Entry &v) const
{
    if (m_plain || (v.isCode() && !v.codeFirst))
        return m_metrics.codeRowGap;
    int shared = 0;
    while (shared < u.quotes.size() && shared < v.quotes.size()
           && u.quotes[shared].token == v.quotes[shared].token)
        ++shared;
    qreal gap = m_metrics.gap;
    if (u.row && v.row && u.tight && v.tight && u.list == v.list && u.item != v.item)
        gap = m_metrics.rowGap;
    else if (v.kind == Block::Heading && u.kind != Block::Divider)
        gap += m_metrics.emphasis[qBound(1, v.level, 6)];
    return gap + padBelow(u) + padAbove(v) - 2 * shared * m_metrics.quotePad;
}

// ---------------------------------------------------------------- layout

void DocumentLayout::breakLines(const QTextBlock &block, const TextMetrics &metrics, qreal firstLeft,
                                qreal left, qreal right, bool code, bool cell) const
{
    QTextLayout *tl = block.layout();
    QTextOption option = document()->defaultTextOption();
    if (option.wrapMode() != QTextOption::NoWrap)
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    Qt::Alignment alignment = block.blockFormat().alignment();
    // A column keeps the side it names; other text starts at the leading edge.
    if (mirrored() && !code && alignment.testFlag(Qt::AlignLeft)
        && block.blockFormat().intProperty(BlockAlign) == int(Block::Align::None))
        alignment = Qt::AlignRight;
    option.setAlignment(alignment);
    option.setTextDirection(!mirrored() ? block.textDirection() : code ? Qt::LeftToRight : Qt::RightToLeft);
    if (code)
        option.setTabStopDistance(4 * fontMetrics(m_style.mono).horizontalAdvance(QLatin1Char(' '))
                                  / m_metrics.tabScale);
    if (firstLeft != left) // Qt swaps the two kinds of stop in right-to-left text
        option.setTabs({QTextOption::Tab((left - firstLeft) / m_metrics.tabScale,
                                         option.textDirection() == Qt::RightToLeft ? QTextOption::RightTab
                                                                                   : QTextOption::LeftTab)});
    tl->setTextOption(option);

    const bool images = !m_plain && holdsImages(block);
    // The marker's tab stop may be rounded up.
    m_lineRoom = qMax(1.0, std::floor(right - left) - (firstLeft != left ? 1 : 0));
    tl->beginLayout();
    qreal baseline = 0, descent = 0;
    for (int i = 0;; ++i) {
        QTextLine line = tl->createLine();
        if (!line.isValid())
            break;
        const qreal x = i == 0 ? firstLeft : left;
        line.setLineWidth(qMax(1.0, right - x));
        baseline = i == 0 ? std::ceil(line.ascent())
                          : baseline + lineStep(metrics, descent, line.ascent(),
                                                lineInk(block, line, metrics, images));
        descent = line.descent();
        // A cell's padding is the same on both sides, so its text mirrors in place.
        line.setPosition(QPointF(mirrored() && !cell ? mirror(right) : x, baseline - line.ascent()));
    }
    tl->endLayout();
    m_lineRoom = 0;
}

// Baselines step evenly; a line only takes more when its glyphs would run into
// the line above, or for an image, which keeps the distance text has.
qreal DocumentLayout::lineStep(const TextMetrics &metrics, qreal descent, qreal ascent, qreal ink)
{
    return ink > metrics.ascent ? qMax(std::ceil(descent), metrics.slot - metrics.ascent) + ink
                                : qMax(metrics.slot, std::ceil(descent + ascent));
}

qreal DocumentLayout::lineInk(const QTextBlock &block, const QTextLine &line, const TextMetrics &metrics,
                              bool hasImages) const
{
    qreal ink = metrics.ascent;
    if (!hasImages)
        return ink;
    const qreal room = m_lineRoom > 0 ? m_lineRoom : imageRoom(block);
    const int from = block.position() + line.textStart();
    forEachImage(block, [&](int position, const ImageReference &image) {
        if (position >= from && position < from + line.textLength())
            ink = qMax(ink, imageSize(image, room).height());
    });
    return ink;
}

// ---------------------------------------------------------------- images

void DocumentLayout::setImageSource(ImageSource *source)
{
    m_images = source;
    imagesChanged();
}

ImageInfo DocumentLayout::imageInfo(const QString &url) const
{
    return m_images ? m_images->info(url) : ImageInfo();
}

ImageCard DocumentLayout::cardFor(const ImageInfo &info, const ImageReference &image, qreal width) const
{
    return ImageCard(info.state, image, m_images && m_images->interactive(), m_style, width, m_metrics.scale);
}

// The width a block leaves for an image: a line without the list marker.
qreal DocumentLayout::imageRoom(const QTextBlock &block) const
{
    const QTextLayout *tl = block.layout();
    if (tl->lineCount() == 0)
        return 1;
    const QList<QTextOption::Tab> tabs = tl->textOption().tabs();
    const qreal marker = tabs.isEmpty() ? 0 : tabs.first().position * m_metrics.tabScale + 1;
    return qMax(1.0, std::floor(tl->lineAt(0).width() - marker + 0.05));
}

QSizeF DocumentLayout::imageSize(const ImageReference &image, qreal width) const
{
    const ImageInfo info = imageInfo(image.url);
    if (info.state != ImageInfo::Loaded)
        return cardFor(info, image, width).size();
    QSizeF size = info.size * m_metrics.scale;
    qreal shrink = qMin(1.0, width / size.width());
    if (paged()) // whole on one page, whatever box it is in
        shrink = qMin(shrink, qMax(1.0, m_pageHeight - 2 * m_metrics.pageInset - 2 * m_metrics.codePad
                                            - 8 * m_metrics.quotePad) / size.height());
    size *= shrink;
    return {qMax(1.0, std::floor(size.width() + 0.01)), qMax(1.0, std::round(size.height()))};
}

void DocumentLayout::resizeInlineObject(QTextInlineObject item, int position, const QTextFormat &format)
{
    const auto image = m_plain ? std::nullopt : imageOf(format);
    if (!image) {
        QAbstractTextDocumentLayout::resizeInlineObject(item, position, format);
        return;
    }
    const QSizeF size = imageSize(*image, m_lineRoom > 0 ? m_lineRoom
                                                         : imageRoom(document()->findBlock(position)));
    item.setWidth(size.width());
    item.setAscent(size.height());
    item.setDescent(0);
}

void DocumentLayout::drawInlineObject(QPainter *painter, const QRectF &rect, QTextInlineObject object,
                                      int position, const QTextFormat &format)
{
    const auto image = m_plain ? std::nullopt : imageOf(format);
    if (!image) {
        QAbstractTextDocumentLayout::drawInlineObject(painter, rect, object, position, format);
        return;
    }
    const QRectF place(QPointF(std::round(rect.left()), std::round(rect.top())), rect.size());
    const ImageInfo info = imageInfo(image->url);
    painter->save();
    if (info.state == ImageInfo::Loaded) {
        const qreal density = painter->worldTransform().m11() * painter->device()->devicePixelRatio();
        const QImage picture = m_images->image(image->url, (place.size() * density).toSize());
        painter->setRenderHint(QPainter::SmoothPixmapTransform);
        if (picture.isNull())
            painter->fillRect(place, m_style.imageSurface);
        else
            painter->drawImage(place, picture);
    } else {
        cardFor(info, *image, place.width()).paint(*painter, place.topLeft(), mirrored());
    }
    // Selected, or marked as changed.
    if (const QBrush background = format.background(); background.style() != Qt::NoBrush) {
        QColor tint = background.color();
        const bool selected = tint.alphaF() > 0.9f;
        tint.setAlphaF(qMin(tint.alphaF(), 0.35f));
        painter->fillRect(place, tint);
        if (selected) {
            const qreal width = qMax(1.0, std::round(1.5 * m_metrics.scale));
            painter->setPen(QPen(m_style.accent, width, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
            painter->setBrush(Qt::NoBrush);
            painter->drawRect(place.adjusted(width / 2, width / 2, -width / 2, -width / 2));
        }
    }
    painter->restore();
}

void DocumentLayout::imagesChanged()
{
    if (m_plain || m_entries.empty())
        return;
    int first = -1;
    for (int i = 0; i < int(m_entries.size()); ++i) {
        Entry &e = m_entries[i];
        bool affected = false;
        for (QTextBlock b = document()->findBlock(e.start); !affected && b.isValid() && b.position() < e.end;
             b = b.next())
            affected = holdsImages(b);
        if (!affected)
            continue;
        e.laid = e.placed = false;
        e.columns.clear();
        if (first < 0)
            first = i;
    }
    if (first < 0)
        return;
    const int placed = m_placed;
    m_placed = qMin(m_placed, first);
    advance(placed - 1);
    m_reported = documentSize();
    emit documentSizeChanged(m_reported);
    emit update();
}

namespace {

std::optional<ImageReference> imageIn(const QTextBlock &block, int position)
{
    std::optional<ImageReference> image;
    forEachImage(block, [&](int at, const ImageReference &found) {
        if (at == position)
            image = found;
    });
    return image;
}

} // namespace

QRectF DocumentLayout::imageRect(int position) const
{
    const QTextBlock block = document()->findBlock(position);
    const auto image = m_plain ? std::nullopt : imageIn(block, position);
    const Entry *e = image ? entryOf(block) : nullptr;
    const int at = position - block.position();
    const QTextLine line = e ? block.layout()->lineForTextPosition(at) : QTextLine();
    if (!line.isValid())
        return {};
    const QPointF origin = e->isTable ? cellOrigin(*e, block) : QPointF(0, e->origin);
    const QSizeF size = imageSize(*image, imageRoom(block));
    const qreal left = qMin(line.cursorToX(at), line.cursorToX(at + 1));
    return {origin + QPointF(left, line.y() + line.ascent() - size.height()), size};
}

int DocumentLayout::imageAt(const QPointF &point) const
{
    const int hit = hitTest(point, Qt::FuzzyHit);
    if (hit < 0)
        return -1;
    int found = -1;
    forEachImage(document()->findBlock(hit), [&](int position, const ImageReference &) {
        if (qAbs(position - hit) <= 1 && imageRect(position).contains(point))
            found = position;
    });
    return found;
}

QRectF DocumentLayout::imageActionRect(int position) const
{
    const QRectF rect = imageRect(position);
    if (rect.isEmpty())
        return {};
    const ImageReference image = *imageIn(document()->findBlock(position), position);
    const ImageInfo info = imageInfo(image.url);
    if (info.state == ImageInfo::Loaded)
        return {};
    QRectF action = cardFor(info, image, rect.width()).actionRect();
    if (action.isEmpty())
        return {};
    if (mirrored())
        action.moveLeft(rect.width() - action.right());
    return action.translated(rect.topLeft());
}

// Breaks an entry into lines. In a table that was laid out before, only cell
// text touching [dirtyFrom, dirtyTo] is broken again.
void DocumentLayout::layOut(Entry &e, int dirtyFrom, int dirtyTo) const
{
    e.laid = true;
    if (!e.isTable) {
        breakLines(e.block, metricsFor(e), e.marker ? e.markerLeft : e.left, e.left, e.right, e.isCode());
        return;
    }
    if (!e.table)
        return;
    const int columns = e.table->columns();
    std::vector<qreal> edges(columns + 1);
    for (int c = 0; c <= columns; ++c)
        edges[c] = e.left + qRound((e.right - m_metrics.line - e.left) * c / columns);
    const bool reuse = edges == e.columns;
    e.columns = std::move(edges);
    const qreal left = m_metrics.line + m_metrics.cellPad;
    for (int r = 0; r < e.table->rows(); ++r) {
        for (int c = 0; c < columns; ++c) {
            const QTextTableCell cell = e.table->cellAt(r, c);
            if (cell.row() != r || cell.column() != c)
                continue;
            const qreal width = e.columns[qMin(columns, c + cell.columnSpan())] - e.columns[c];
            const qreal right = qMax(left + 8, width - m_metrics.cellPad);
            const int last = cell.lastPosition();
            for (QTextBlock b = document()->findBlock(cell.firstPosition()); b.isValid() && b.position() <= last;
                 b = b.next())
                if (!reuse || b.layout()->lineCount() == 0
                    || (b.position() <= dirtyTo && b.position() + b.length() > dirtyFrom))
                    breakLines(b, m_metrics.body, left, left, right, false, true);
        }
    }
}

// What the boxes around an entry keep free at a page edge they run across.
qreal DocumentLayout::boxPad(const Entry &e) const
{
    return (e.isCode() ? m_metrics.codePad : 0) + e.quotes.size() * m_metrics.quotePad;
}

// The y where the page holding `y` stops taking content.
qreal DocumentLayout::pageEnd(qreal y) const
{
    return (std::floor(y / m_pageHeight) + 1) * m_pageHeight - m_metrics.pageInset;
}

// Places a block's lines so that its visible top is at `top`, moving lines
// that would come closer than `pad` to the end of a page to the next one.
// Returns the visible bottom.
qreal DocumentLayout::placeLines(const QTextBlock &block, const TextMetrics &metrics, qreal top,
                                 qreal pad, qreal *origin) const
{
    const QTextLayout *tl = block.layout();
    if (tl->lineCount() == 0) {
        *origin = top;
        return top;
    }
    const auto baselineOf = [](const QTextLine &line) { return line.y() + line.ascent(); };
    const bool images = !m_plain && holdsImages(block);
    qreal ink = lineInk(block, tl->lineAt(0), metrics, images);
    if (paged() && top + ink + pad > pageEnd(top))
        top = nextPage(top) + pad;
    *origin = top + ink - baselineOf(tl->lineAt(0));
    if (paged()) {
        qreal baseline = top + ink;
        for (int i = 1; i < tl->lineCount(); ++i) {
            QTextLine line = tl->lineAt(i);
            const qreal above = baseline - ink;
            ink = lineInk(block, line, metrics, images);
            baseline += lineStep(metrics, tl->lineAt(i - 1).descent(), line.ascent(), ink);
            if (baseline + pad > pageEnd(above))
                baseline = nextPage(above) + pad + ink;
            line.setPosition(QPointF(line.x(), baseline - line.ascent() - *origin));
        }
    }
    return *origin + baselineOf(tl->lineAt(tl->lineCount() - 1));
}

qreal DocumentLayout::textHeight(const QTextBlock &block, const TextMetrics &metrics, int lines) const
{
    const QTextLayout *tl = block.layout();
    lines = qMin(lines, tl->lineCount());
    if (m_plain || lines == 0 || !holdsImages(block))
        return metrics.ascent + qMax(0, lines - 1) * metrics.slot;
    qreal height = lineInk(block, tl->lineAt(0), metrics, true);
    for (int i = 1; i < lines; ++i)
        height += lineStep(metrics, tl->lineAt(i - 1).descent(), tl->lineAt(i).ascent(),
                           lineInk(block, tl->lineAt(i), metrics, true));
    return height;
}

// How much has to fit below an entry's visible top for it to start on a page.
// Code blocks and tables stay whole when a page can hold them.
qreal DocumentLayout::heightToKeep(int index) const
{
    const Entry &e = m_entries[index];
    const TextMetrics &tm = metricsFor(e);
    const qreal ink = tm.ascent;
    const auto extraLines = [](const QTextBlock &b) { return qMax(0, b.layout()->lineCount() - 1); };
    qreal height = ink;
    if (e.isTable) {
        height = m_metrics.line;
        for (int r = 0; e.table && r < e.table->rows(); ++r) {
            qreal tallest = 0;
            for (int c = 0; c < e.table->columns(); ++c)
                tallest = qMax(tallest, textHeight(document()->findBlock(e.table->cellAt(r, c).firstPosition()),
                                                   m_metrics.body, INT_MAX));
            height += tallest + 2 * m_metrics.cellPad + m_metrics.line;
        }
    } else if (e.codeFirst) {
        height += extraLines(e.block) * tm.slot;
        for (int i = index; !m_entries[i].codeLast; ++i)
            height += tm.slot * (1 + extraLines(m_entries[i + 1].block));
    } else if (e.kind == Block::Divider) {
        height = m_metrics.line;
    } else if (!e.isCode()) {
        height = textHeight(e.block, tm, 2); // no lone first line
    }
    return height > m_pageHeight - 2 * m_metrics.pageInset - 2 * boxPad(e) ? ink : height;
}

void DocumentLayout::placeTable(Entry &e, qreal top) const
{
    e.top = top;
    e.rowTop.clear();
    e.rowBottom.clear();
    e.cellBlocks.clear();
    qreal y = top;
    const qreal pad = boxPad(e);
    const qreal leading = m_metrics.body.slot - m_metrics.body.ascent;
    for (int r = 0; e.table && r < e.table->rows(); ++r) {
        const auto fill = [&](qreal rowTop) {
            qreal bottom = rowTop;
            for (int c = 0; c < e.table->columns(); ++c) {
                const QTextTableCell cell = e.table->cellAt(r, c);
                if (cell.row() != r || cell.column() != c)
                    continue;
                qreal at = rowTop + m_metrics.line + m_metrics.cellPad;
                const int last = cell.lastPosition();
                for (QTextBlock b = document()->findBlock(cell.firstPosition());
                     b.isValid() && b.position() <= last; b = b.next()) {
                    qreal origin = 0;
                    at = placeLines(b, m_metrics.body, at, pad + m_metrics.cellPad, &origin);
                    e.cellBlocks.emplace_back(b.position() - e.start, origin - e.top);
                    bottom = qMax(bottom, at);
                    at += leading;
                }
            }
            return bottom + m_metrics.cellPad;
        };
        const size_t before = e.cellBlocks.size();
        qreal end = fill(y);
        if (paged() && r > 0 && end + m_metrics.line + pad > pageEnd(y)
            && end - y < m_pageHeight - 2 * m_metrics.pageInset - 2 * pad) {
            e.cellBlocks.resize(before);
            y = nextPage(y) + pad;
            end = fill(y);
        }
        e.rowTop.push_back(y - e.top);
        e.rowBottom.push_back(end - e.top);
        y = end;
    }
    e.height = y + m_metrics.line - e.top;
}

void DocumentLayout::place(int index)
{
    Entry &e = m_entries[index];
    const int above = visibleBefore(index);
    const qreal bottom = above < 0 ? m_topGutter + m_metrics.margin + m_metrics.pageInset
                                   : m_entries[above].bottom();
    if (e.hidden) {
        e.top = bottom;
        e.height = 0;
        const Entry &table = m_entries[index + 1];
        const qreal tableTop = bottom + (above < 0 ? padAbove(table) : gapBetween(m_entries[above], table));
        const QTextLine line = e.block.layout()->lineAt(0);
        e.origin = above < 0 ? tableTop - line.height()
                             : std::round((bottom + tableTop - line.height()) / 2);
        return;
    }

    qreal top = bottom + e.gap;
    if (paged() && above >= 0) {
        qreal height = heightToKeep(index), pad = boxPad(e);
        // Headings stay with what follows them.
        for (int i = index; m_entries[i].kind == Block::Heading && i + 1 < int(m_entries.size()); ++i) {
            height += m_entries[i + 1].gap + heightToKeep(i + 1);
            pad = boxPad(m_entries[i + 1]);
        }
        if (height > m_pageHeight - 2 * m_metrics.pageInset - boxPad(e) - pad) {
            height = heightToKeep(index);
            pad = boxPad(e);
        }
        if (top + height + pad > pageEnd(bottom))
            top = nextPage(bottom) + boxPad(e);
    } else if (!paged() && e.placed) {
        e.origin += top - e.top;
        e.top = top;
        return;
    }
    e.placed = true;

    if (e.isTable) {
        placeTable(e, top);
    } else if (e.kind == Block::Divider) {
        const QTextLine line = e.block.layout()->lineAt(0);
        e.top = top;
        e.height = m_metrics.line;
        e.origin = std::round(top + (m_metrics.line - line.height()) / 2 - line.y());
    } else {
        const TextMetrics &tm = metricsFor(e);
        const qreal end = placeLines(e.block, tm, top, boxPad(e), &e.origin);
        const QTextLine first = e.block.layout()->lineAt(0);
        e.top = e.origin + first.y() + first.ascent()
            - lineInk(e.block, first, tm, !m_plain && holdsImages(e.block));
        e.height = end - e.top;
    }
}

// Lays out and places entries through `index`, until `y` is covered, or for
// `budget` milliseconds. Following entries that kept their lines are placed
// as well.
void DocumentLayout::advance(int index, qreal y, int budget)
{
    if (m_entries.empty())
        relayout();
    QElapsedTimer timer;
    timer.start();
    const int count = int(m_entries.size());
    if (paged() && m_placed < count) { // page breaks look ahead
        for (int i = m_placed; i < count; ++i)
            if (!m_entries[i].laid)
                layOut(m_entries[i]);
    }
    while (m_placed < count) {
        Entry &e = m_entries[m_placed];
        if (!e.laid) {
            const bool wanted = m_placed <= index
                || (y >= 0 && (m_placed == 0 || m_entries[m_placed - 1].bottom() < y))
                || (budget >= 0 && timer.elapsed() < budget);
            if (!wanted)
                break;
            layOut(e);
        }
        place(m_placed++);
    }
    if (m_placed < count && m_incremental && !m_timer.isActive())
        m_timer.start(0, this);
}

void DocumentLayout::showInStyle(const Entry &e) const
{
    if (!e.isTable) {
        md::showInStyle(e.block, m_style);
        return;
    }
    for (QTextBlock b = document()->findBlock(e.start); b.isValid() && b.position() < e.end; b = b.next())
        md::showInStyle(b, m_style);
}

QRectF DocumentLayout::mirror(const QRectF &rect) const
{
    return mirrored() ? QRectF(mirror(rect.right()), rect.top(), rect.width(), rect.height()) : rect;
}

void DocumentLayout::relayout()
{
    updateMetrics();
    m_entries = build(0, document()->characterCount());
    if (m_restyled && !m_plain)
        for (const Entry &e : m_entries)
            showInStyle(e);
    link(0, int(m_entries.size()) - 1);
    m_placed = 0;
    if (m_incremental)
        advance(-1, -1, kChunkMs);
}

void DocumentLayout::documentChanged(int from, int removed, int added)
{
    const int length = document()->characterCount();
    const int delta = added - removed;
    const bool everything = from == 0 && added >= length - 1;
    bool sound = !updateMetrics() && !everything && !m_entries.empty()
        && m_entries.back().end + delta == length;
    int first = 0, last = 0, start = 0, end = 0;
    if (sound) {
        first = int(std::partition_point(m_entries.begin(), m_entries.end(),
                                         [from](const Entry &e) { return e.end <= from; })
                    - m_entries.begin());
        last = int(std::partition_point(m_entries.begin(), m_entries.end(),
                                        [&](const Entry &e) { return e.start <= from + removed; })
                   - m_entries.begin());
        last = qMax(first, last);
        start = first > 0 ? m_entries[first - 1].end : 0;
        end = last < int(m_entries.size()) ? m_entries[last].start + delta : length;
        sound = end >= start && (end == length || document()->findBlock(end).position() == end)
            && document()->findBlock(start).position() == start;
    }
    if (!sound) {
        relayout();
        m_reported = documentSize();
        emit documentSizeChanged(m_reported);
        emit update();
        if (paged())
            emit pageCountChanged(pageCount());
        return;
    }

    std::vector<Entry> fresh = build(start, end);
    if (m_restyled && !m_plain)
        for (const Entry &e : fresh)
            showInStyle(e);
    bool sameShape = int(fresh.size()) == last - first;
    for (int i = 0; sameShape && i < int(fresh.size()); ++i) {
        const Entry &a = fresh[i], &b = m_entries[first + i];
        sameShape = a.isTable == b.isTable && a.table == b.table && a.kind == b.kind
            && a.level == b.level && a.path == b.path && a.rawId == b.rawId;
    }
    for (Entry &e : fresh) {
        if (!e.isTable)
            continue;
        for (int i = first; i < last; ++i) {
            if (m_entries[i].table == e.table && m_entries[i].laid) {
                e.columns = m_entries[i].columns;
                layOut(e, from, from + added);
            }
        }
    }
    const qreal tail = last < m_placed ? m_entries[last].top : -1;
    for (int i = last; i < int(m_entries.size()); ++i) {
        m_entries[i].start += delta;
        m_entries[i].end += delta;
    }
    m_entries.erase(m_entries.begin() + first, m_entries.begin() + last);
    m_entries.insert(m_entries.begin() + first, std::make_move_iterator(fresh.begin()),
                     std::make_move_iterator(fresh.end()));
    last = first + int(fresh.size());
    link(first - 1, last + 1);
    m_placed = qMin(m_placed, qMax(0, first - 1));
    advance(last - 1);

    if (sameShape && tail >= 0 && last < m_placed && m_entries[last].top == tail) {
        const qreal top = first > 0 ? m_entries[first - 1].top : 0;
        emit update(QRectF(0, top, kUnbounded, m_entries[last].bottom() - top));
    } else {
        emit update();
    }
    const QSizeF size = documentSize();
    if (size != m_reported) {
        m_reported = size;
        emit documentSizeChanged(size);
    }
}

void DocumentLayout::timerEvent(QTimerEvent *event)
{
    if (event->timerId() != m_timer.timerId()) {
        QAbstractTextDocumentLayout::timerEvent(event);
        return;
    }
    advance(-1, -1, kChunkMs);
    if (m_placed >= int(m_entries.size()))
        m_timer.stop();
    const QSizeF size = documentSize();
    if (size != m_reported) {
        m_reported = size;
        emit documentSizeChanged(size);
    }
}

// --------------------------------------------------------------- queries

qreal DocumentLayout::height() const
{
    int last = m_placed - 1;
    while (last > 0 && m_entries[last].hidden)
        --last;
    if (last < 0)
        return m_topGutter + 2 * m_metrics.margin;
    const Entry &e = m_entries[last];
    qreal height = e.bottom() + padBelow(e) + m_metrics.margin;
    if (m_placed < int(m_entries.size())) // estimate the rest from what is known
        height += std::round(e.bottom() / qMax(1, e.end) * (m_entries.back().end - e.end));
    return height;
}

QSizeF DocumentLayout::documentSize() const
{
    ensure(m_incremental && !paged() ? -1 : INT_MAX);
    return {m_width > 0 ? m_width : m_metrics.right + m_metrics.margin,
            paged() ? pageCount() * m_pageHeight : height()};
}

int DocumentLayout::pageCount() const
{
    ensure(-1);
    if (!paged() || m_entries.empty())
        return 1;
    ensure(INT_MAX);
    // The empty line kept after a closing table does not take a page.
    int last = int(m_entries.size()) - 1;
    if (last > 0 && m_entries[last - 1].isTable && !m_entries[last].isTable
        && m_entries[last].block.length() == 1)
        --last;
    return int(std::floor(qMax(0.0, m_entries[last].bottom() - 1) / m_pageHeight)) + 1;
}

int DocumentLayout::indexAt(int position) const
{
    const auto it = std::upper_bound(m_entries.begin(), m_entries.end(), position,
                                     [](int p, const Entry &e) { return p < e.start; });
    return int(it - m_entries.begin()) - 1;
}

// The visible entry nearest to `y`; gaps split in the middle.
int DocumentLayout::indexAtY(qreal y) const
{
    int i = int(std::partition_point(m_entries.begin(), m_entries.begin() + m_placed,
                                     [y](const Entry &e) { return e.bottom() < y; })
                - m_entries.begin());
    while (i < m_placed && m_entries[i].hidden)
        ++i;
    const int above = visibleBefore(i);
    if (i >= m_placed)
        return above;
    return above >= 0 && y - m_entries[above].bottom() < m_entries[i].top - y ? above : i;
}

const DocumentLayout::Entry *DocumentLayout::entryOf(const QTextBlock &block) const
{
    if (!block.isValid())
        return nullptr;
    ensure(-1);
    const int index = indexAt(block.position());
    if (index < 0)
        return nullptr;
    ensure(index);
    const Entry &e = m_entries[index];
    // In the middle of an edit block the entries lag behind the document.
    if (index >= m_placed || block.position() >= e.end || (!e.isTable && e.block != block))
        return nullptr;
    if (e.isTable && (!e.table || !e.table->cellAt(block.position()).isValid()))
        return nullptr;
    return &e;
}

QPointF DocumentLayout::cellOrigin(const Entry &e, const QTextBlock &block) const
{
    const auto it = std::lower_bound(e.cellBlocks.begin(), e.cellBlocks.end(), block.position() - e.start,
                                     [](const auto &cell, int offset) { return cell.first < offset; });
    const int column = qMax(0, e.table->cellAt(block.position()).column());
    if (it == e.cellBlocks.end() || column >= int(e.columns.size()))
        return {mirrored() ? mirror(e.right) : e.left, e.top};
    if (!mirrored())
        return {e.columns[column], e.top + it->second};
    const int end = qMin(column + e.table->cellAt(block.position()).columnSpan(), int(e.columns.size()) - 1);
    return {mirror(e.columns[end] + m_metrics.line), e.top + it->second};
}

QRectF DocumentLayout::blockBoundingRect(const QTextBlock &block) const
{
    const Entry *e = entryOf(block);
    const QTextLayout *tl = e ? block.layout() : nullptr;
    if (!tl || tl->lineCount() == 0) {
        // The editor asks in the middle of an edit too, to keep the caret in
        // view. Without a place it would scroll to the top of the document.
        const int near = block.isValid() ? qMin(indexAt(block.position()), m_placed - 1) : -1;
        return near < 0 ? QRectF() : QRectF(0, m_entries[near].top, m_metrics.right, 0);
    }
    const QTextLine last = tl->lineAt(tl->lineCount() - 1);
    const qreal height = last.y() + last.height();
    if (!e->isTable)
        return {0, e->origin, m_metrics.right, height};
    const QTextTableCell cell = e->table->cellAt(block.position());
    const int right = qBound(0, cell.column() + cell.columnSpan(), int(e->columns.size()) - 1);
    const QPointF origin = cellOrigin(*e, block);
    return {origin, QSizeF(e->columns[right] - e->columns[qBound(0, cell.column(), right)], height)};
}

QRectF DocumentLayout::frameBoundingRect(QTextFrame *frame) const
{
    if (frame == document()->rootFrame())
        return {QPointF(), documentSize()};
    const Entry *e = entryOf(document()->findBlock(frame->firstPosition()));
    return e && e->table == frame ? mirror(QRectF(e->left, e->top, e->right - e->left, e->height)) : QRectF();
}

QRectF DocumentLayout::cellRect(const QTextTable *table, int row, int column) const
{
    const Entry *e = entryOf(document()->findBlock(table->firstPosition()));
    if (!e || e->table != table || row >= int(e->rowTop.size()) || column + 1 >= int(e->columns.size()))
        return {};
    return mirror(QRectF(QPointF(e->columns[column], e->top + e->rowTop[row]),
                         QPointF(e->columns[column + 1] + m_metrics.line,
                                 e->top + e->rowBottom[row] + m_metrics.line)));
}

QRectF DocumentLayout::checkboxRect(const QTextBlock &block) const
{
    const Entry *e = entryOf(block);
    if (!e || !e->task || block.layout()->lineCount() == 0)
        return {};
    const QTextLine line = block.layout()->lineAt(0);
    const qreal middle = e->origin + line.y() + line.ascent() - m_metrics.capHeight / 2;
    return mirror(QRectF(e->markerLeft, std::round(middle - m_metrics.checkbox / 2), m_metrics.checkbox,
                         m_metrics.checkbox));
}

QList<DocumentLayout::Node> DocumentLayout::nodes() const
{
    ensure(INT_MAX);
    QList<Node> out;
    for (const Entry &e : m_entries)
        out.append({e.block, e.table, e.kind, e.hidden,
                    mirror(QRectF(e.left, e.top, e.right - e.left, e.height)), e.gap});
    return out;
}

int DocumentLayout::hitTest(const QPointF &point, Qt::HitTestAccuracy accuracy) const
{
    const_cast<DocumentLayout *>(this)->advance(-1, qMax(0.0, point.y() + 1));
    const int none = accuracy == Qt::ExactHit ? -1 : 0;
    const int index = indexAtY(point.y());
    if (index < 0)
        return none;
    const Entry &e = m_entries[index];
    QTextBlock block = e.block;
    QPointF origin(0, e.origin);
    if (e.isTable) {
        if (!e.table)
            return none;
        const auto slotAt = [](const std::vector<qreal> &starts, qreal at, int count) {
            return qBound(0, int(std::upper_bound(starts.begin(), starts.end(), at) - starts.begin()) - 1,
                          count - 1);
        };
        const QTextTableCell cell = e.table->cellAt(slotAt(e.rowTop, point.y() - e.top, e.table->rows()),
                                                    slotAt(e.columns, mirror(point.x()), e.table->columns()));
        if (!cell.isValid())
            return none;
        block = document()->findBlock(cell.firstPosition());
        const int last = cell.lastPosition();
        for (QTextBlock b = block.next(); b.isValid() && b.position() <= last; b = b.next())
            if (cellOrigin(e, b).y() <= point.y())
                block = b;
        origin = cellOrigin(e, block);
    }
    const QTextLayout *tl = block.layout();
    if (tl->lineCount() == 0)
        return none < 0 ? none : block.position();
    const QPointF local = point - origin;
    int i = 0;
    while (i + 1 < tl->lineCount()
           && local.y() > (tl->lineAt(i).y() + tl->lineAt(i).height() + tl->lineAt(i + 1).y()) / 2)
        ++i;
    const QTextLine line = tl->lineAt(i);
    if (accuracy == Qt::ExactHit && !line.naturalTextRect().contains(local))
        return -1;
    return block.position() + line.xToCursor(local.x());
}

// -------------------------------------------------------------- surfaces

QList<SurfaceRun> DocumentLayout::surfaces() const
{
    ensure(INT_MAX);
    return surfaces(0, m_placed - 1, 0, 0);
}

// The boxes, rules and checkboxes of the entries in [first, last], outermost
// first. Boxes that continue outside that range reach the clip edge.
QList<SurfaceRun> DocumentLayout::surfaces(int first, int last, qreal clipTop, qreal clipBottom) const
{
    QList<SurfaceRun> quotes, rest;
    const qreal s = m_metrics.scale;
    const auto sharedQuotes = [](const Entry &a, const Entry &b) {
        int n = 0;
        while (n < a.quotes.size() && n < b.quotes.size() && a.quotes[n].token == b.quotes[n].token)
            ++n;
        return n;
    };
    const auto boxTop = [this](const Entry &e) { return e.top - (e.isCode() ? m_metrics.codePad : 0); };
    const auto boxBottom = [this](const Entry &e) { return e.bottom() + (e.isCode() ? m_metrics.codePad : 0); };
    QList<int> open; // indexes in `quotes`, outermost first
    const auto close = [&](const Entry &e, int keep) {
        while (open.size() > keep) {
            quotes[open.last()].band.setBottom(
                boxBottom(e) + (e.quotes.size() - open.size() + 1) * m_metrics.quotePad);
            open.removeLast();
        }
    };

    const int before = visibleBefore(first);
    const Entry *prev = before >= 0 ? &m_entries[before] : nullptr;
    int code = -1;
    for (int i = first; i <= last; ++i) {
        const Entry &e = m_entries[i];
        if (e.hidden)
            continue;
        const bool started = !prev || prev >= &m_entries[first];
        const int shared = prev ? sharedQuotes(*prev, e) : 0;
        if (prev && started)
            close(*prev, shared);
        for (int d = int(open.size()); d < e.quotes.size(); ++d) {
            const QuoteBox &box = e.quotes[d];
            SurfaceRun run;
            run.kind = SurfaceRun::Quote;
            run.key = box.token.mid(2).toInt();
            run.depth = d + 1;
            run.band = mirror(QRectF(box.left, 0, box.right - box.left, 0));
            run.band.setTop(d < shared ? clipTop : boxTop(e) - (e.quotes.size() - d) * m_metrics.quotePad);
            open.append(int(quotes.size()));
            quotes.append(run);
        }
        if (e.isCode()) {
            if (e.codeFirst || code < 0) {
                SurfaceRun run;
                run.kind = SurfaceRun::Code;
                run.key = e.rawId;
                run.label = e.kind == int(Block::Frontmatter) ? QStringLiteral("Metadata")
                                                              : e.block.blockFormat().stringProperty(BlockInfo);
                run.band = mirror(QRectF(e.left - m_metrics.codePad, e.codeFirst ? boxTop(e) : clipTop,
                                         e.right - e.left + 2 * m_metrics.codePad, 0));
                if (!run.label.isEmpty()) {
                    QFont font = m_style.labelFont;
                    font.setPixelSize(qMax(1, qRound(m_style.labelFont.pointSizeF() * s)));
                    const QFontMetricsF fm(font);
                    const qreal width = std::ceil(fm.horizontalAdvance(run.label));
                    run.labelRect = QRectF(run.band.right() - qRound(m_style.codeLabelInsetRight * s) - width,
                                           run.band.top() + qRound(m_style.codeLabelInsetTop * s), width,
                                           std::ceil(fm.height()));
                }
                code = int(rest.size());
                rest.append(run);
            }
            rest[code].band.setBottom(e.codeLast ? boxBottom(e) : clipBottom);
        } else if (e.kind == Block::Divider) {
            SurfaceRun run;
            run.kind = SurfaceRun::Divider;
            run.band = mirror(QRectF(e.left, e.top, e.right - e.left, e.height));
            rest.append(run);
        }
        if (e.task) {
            SurfaceRun run;
            run.kind = SurfaceRun::Checkbox;
            run.checked = e.block.text().startsWith(QChar(0x2611));
            run.band = checkboxRect(e.block);
            rest.append(run);
        }
        prev = &e;
    }
    if (!open.isEmpty()) {
        int after = last + 1;
        while (after < int(m_entries.size()) && m_entries[after].hidden)
            ++after;
        close(*prev, after < int(m_entries.size()) ? sharedQuotes(*prev, m_entries[after]) : 0);
        for (const int run : std::as_const(open))
            quotes[run].band.setBottom(clipBottom);
    }
    for (SurfaceRun &run : quotes)
        run.bar = mirror(QRectF((mirrored() ? mirror(run.band.right()) : run.band.left()) + qRound(m_style.quoteBarInset * s), run.band.top(),
                                qMax(1, qRound(m_style.quoteBarWidth * s)), run.band.height()));
    return quotes + rest;
}

void DocumentLayout::paintSurface(QPainter &painter, const SurfaceRun &run) const
{
    const qreal s = m_metrics.scale;
    switch (run.kind) {
    case SurfaceRun::Quote:
        painter.fillRect(run.band, m_style.quoteBackground);
        painter.setPen(Qt::NoPen);
        painter.setBrush(m_style.quoteBar);
        painter.drawRoundedRect(run.bar, m_style.quoteBarRadius * s, m_style.quoteBarRadius * s);
        break;
    case SurfaceRun::Code: {
        const qreal radius = m_style.codeCornerRadius * s;
        const qreal inset = m_metrics.line / 2;
        painter.setPen(QPen(m_style.codeBorder, m_metrics.line));
        painter.setBrush(m_style.codeSurface);
        painter.drawRoundedRect(run.band.adjusted(inset, inset, -inset, -inset), radius, radius);
        if (!run.label.isEmpty()) {
            QFont font = m_style.labelFont;
            font.setPixelSize(qMax(1, qRound(m_style.labelFont.pointSizeF() * s)));
            painter.setFont(font);
            painter.setPen(m_style.codeLabel);
            painter.drawText(run.labelRect, Qt::AlignCenter | Qt::TextDontClip, run.label);
        }
        break;
    }
    case SurfaceRun::Divider:
        painter.fillRect(run.band, m_style.tableBorder);
        break;
    case SurfaceRun::Checkbox: {
        const qreal radius = 2.25 * s;
        if (run.checked) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(m_style.accent);
            painter.drawRoundedRect(run.band, radius, radius);
            const auto at = [&run](qreal x, qreal y) {
                return QPointF(run.band.left() + run.band.width() * x, run.band.top() + run.band.height() * y);
            };
            QPainterPath check(at(0.24, 0.52));
            check.lineTo(at(0.43, 0.72));
            check.lineTo(at(0.77, 0.30));
            painter.setPen(QPen(m_style.onAccent, qMax(1.5, 1.2 * s), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(check);
        } else {
            const qreal stroke = qMax(1.25, s);
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(m_style.checkboxBorder, stroke));
            painter.drawRoundedRect(run.band.adjusted(stroke / 2, stroke / 2, -stroke / 2, -stroke / 2),
                                    radius, radius);
        }
        break;
    }
    }
}

// -------------------------------------------------------------- painting

void DocumentLayout::drawBlock(QPainter &painter, const QTextBlock &block, const QPointF &origin,
                               const PaintContext &context) const
{
    const QTextLayout *tl = block.layout();
    const int start = block.position(), length = block.length();
    QList<QTextLayout::FormatRange> selections;
    for (const Selection &selection : context.selections) {
        if (selection.cursor.hasComplexSelection())
            continue; // painted as whole cells
        const int from = qMax(0, selection.cursor.selectionStart() - start);
        const int to = qMin(length, selection.cursor.selectionEnd() - start);
        if (from < to) {
            QTextLayout::FormatRange range;
            range.start = from;
            range.length = to - from;
            range.format = selection.format;
            selections.append(range);
        }
    }
    tl->draw(&painter, origin, selections, context.clip);

    // Positions below -1 address the text an input method is composing.
    int cursor = context.cursorPosition;
    if (cursor < -1 && !tl->preeditAreaText().isEmpty())
        cursor = tl->preeditAreaPosition() - (cursor + 2);
    else if (cursor >= start && cursor < start + length)
        cursor -= start;
    else
        return;
    tl->drawCursor(&painter, origin, cursor, m_cursorWidth);
}

bool DocumentLayout::isCode(const QTextBlock &block)
{
    const int kind = block.blockFormat().intProperty(BlockKind);
    return kind == Block::CodeBlock || kind == Block::Html || kind == Block::Frontmatter;
}

void DocumentLayout::setProofreader(Proofreader proofreader, const QColor &color)
{
    m_proofreader = std::move(proofreader);
    m_misspelledColor = color;
}

void DocumentLayout::underlineMisspelled(QPainter &painter, const QTextBlock &block, const QPointF &origin) const
{
    if (!m_proofreader)
        return;
    const auto words = m_proofreader(block);
    if (words.isEmpty())
        return;
    const QTextLayout *tl = block.layout();
    const qreal step = 2 * m_metrics.scale / (4.0 / 3), wave = step * 0.6;
    QPainterPath path;
    for (const auto &[start, length] : words) {
        for (int position = start; position < start + length;) {
            const QTextLine line = tl->lineForTextPosition(position);
            if (!line.isValid())
                break;
            const int end = qMin(start + length, line.textStart() + line.textLength());
            const qreal a = line.cursorToX(position), b = line.cursorToX(end);
            const qreal y = origin.y() + line.y() + line.ascent() + wave * 2.5;
            const qreal right = origin.x() + qMax(a, b);
            qreal x = origin.x() + qMin(a, b);
            path.moveTo(x, y + wave);
            for (bool up = true; x < right; up = !up) {
                x = qMin(x + step, right);
                path.lineTo(x, up ? y - wave : y + wave);
            }
            position = qMax(end, position + 1);
        }
    }
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(m_misspelledColor, step * 0.55));
    painter.drawPath(path);
    painter.restore();
}

void DocumentLayout::drawTable(QPainter &painter, const Entry &e, const PaintContext &context) const
{
    if (!e.table)
        return;
    const qreal line = m_metrics.line;
    for (int r = 0; r < int(e.rowTop.size()); ++r) {
        const qreal top = e.top + e.rowTop[r], bottom = e.top + e.rowBottom[r];
        if (context.clip.isValid() && (bottom + line < context.clip.top() || top > context.clip.bottom()))
            continue;
        for (int c = 0; c + 1 < int(e.columns.size()); ++c) {
            const QTextTableCell cell = e.table->cellAt(r, c);
            if (cell.row() != r || cell.column() != c)
                continue;
            for (const Selection &selection : context.selections) {
                if (!selection.cursor.hasComplexSelection() || selection.cursor.currentTable() != e.table)
                    continue;
                int row = 0, rows = 0, column = 0, columns = 0;
                selection.cursor.selectedTableCells(&row, &rows, &column, &columns);
                if (r >= row && r < row + rows && c >= column && c < column + columns)
                    painter.fillRect(cellRect(e.table, r, c), selection.format.background());
            }
            const int last = cell.lastPosition();
            for (QTextBlock b = document()->findBlock(cell.firstPosition()); b.isValid() && b.position() <= last;
                 b = b.next()) {
                drawBlock(painter, b, cellOrigin(e, b), context);
                underlineMisspelled(painter, b, cellOrigin(e, b));
            }
        }
        for (const qreal x : e.columns)
            painter.fillRect(mirror(QRectF(x, top, line, bottom + line - top)), m_style.tableBorder);
        // Horizontal rules skip the crossings, which a translucent color
        // would otherwise paint twice.
        for (size_t c = 0; c + 1 < e.columns.size(); ++c) {
            const qreal x = e.columns[c] + line, width = e.columns[c + 1] - x;
            painter.fillRect(mirror(QRectF(x, top, width, line)), m_style.tableBorder);
            if (r + 1 == int(e.rowTop.size()) || e.rowTop[r + 1] != e.rowBottom[r])
                painter.fillRect(mirror(QRectF(x, bottom, width, line)), m_style.tableBorder);
        }
    }
}

void DocumentLayout::draw(QPainter *painter, const PaintContext &context)
{
    const QRectF clip = context.clip.isValid() ? context.clip : QRectF(0, 0, kUnbounded, kUnbounded);
    advance(-1, qMax(0.0, clip.bottom()));
    // Boxes and carets reach beyond an entry's ink, so look a little further.
    const qreal reach = m_metrics.gap + 2 * m_metrics.codePad;
    const auto placed = m_entries.begin() + m_placed;
    const int first = int(std::partition_point(m_entries.begin(), placed, [&](const Entry &e) {
        return e.bottom() < clip.top() - reach;
    }) - m_entries.begin());
    const int last = int(std::partition_point(m_entries.begin(), placed, [&](const Entry &e) {
        return e.top <= clip.bottom() + reach;
    }) - m_entries.begin()) - 1;
    if (last < first)
        return;

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    const QList<SurfaceRun> runs = surfaces(first, last, clip.top() - 2 * reach, clip.bottom() + 2 * reach);
    const auto paintSurfaces = [&] {
        for (const SurfaceRun &run : runs)
            paintSurface(*painter, run);
    };
    if (paged()) {
        // A box that continues on the next page stops at the margin.
        const qreal inset = m_metrics.pageInset;
        for (qreal page = std::floor(qMax(0.0, clip.top()) / m_pageHeight) * m_pageHeight;
             page < qMin(clip.bottom(), pageCount() * m_pageHeight); page += m_pageHeight) {
            painter->save();
            painter->setClipRect(QRectF(clip.left(), page + inset, clip.width(), m_pageHeight - 2 * inset),
                                 Qt::IntersectClip);
            paintSurfaces();
            painter->restore();
        }
    } else {
        paintSurfaces();
    }
    painter->setRenderHint(QPainter::Antialiasing, false);
    painter->setPen(context.palette.color(QPalette::Text));
    for (int i = first; i <= last; ++i) {
        const Entry &e = m_entries[i];
        if (e.isTable)
            drawTable(*painter, e, context);
        else
            drawBlock(*painter, e.block, QPointF(0, e.origin), context);
        if (!e.isTable && !e.isCode())
            underlineMisspelled(*painter, e.block, QPointF(0, e.origin));
    }
    painter->restore();
}

} // namespace md

#include "DocumentLayout.moc"
